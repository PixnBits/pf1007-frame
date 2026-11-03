#include "fw.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ELF32 LE ARM relocatable. The Silead name table starts at .data+4.
 * Each entry is {char *name; u32 n_pairs; const pairs *fw}. Pointers are
 * R_ARM_ABS32 relocations in .rel.data. The addend lives in the place.
 * Output is the selected le32 addr,val pairs.
 */
#define ET_REL 1
#define EM_ARM 40
#define SHT_PROGBITS 1
#define SHT_SYMTAB 2
#define SHT_NOBITS 8
#define SHT_REL 9
#define R_ARM_ABS32 2
#define ENTRY_SIZE 12
#define DATA_SKIP 4
#define MAX_ENTRIES 256
#define MAX_PAIRS 100000u
#define GSL_CAP (32u << 20)
#define NAME_MAX 256

typedef struct {
    uint32_t type;
    uint32_t offset;
    uint32_t size;
    uint32_t link;
    uint32_t info;
    uint32_t entsize;
    uint32_t name;
} Sec;

static int load_secs(const unsigned char *buf, size_t len, Sec **out, uint32_t *nsec, uint32_t *shstrndx)
{
    uint16_t ehsize, shentsize, shnum, shstr;
    uint32_t shoff;
    uint16_t type, machine;
    Sec *secs;
    uint32_t i;

    if (len < 52 || buf[0] != 0x7f || buf[1] != 'E' || buf[2] != 'L' || buf[3] != 'F'
        || buf[4] != 1 || buf[5] != 1 || buf[6] != 1) {
        fprintf(stderr, "not an ELF32 LE file\n");
        return -1;
    }
    if (fw_u16(buf, len, 16, &type) != 0 || fw_u16(buf, len, 18, &machine) != 0
        || fw_u32(buf, len, 32, &shoff) != 0
        || fw_u16(buf, len, 40, &ehsize) != 0
        || fw_u16(buf, len, 46, &shentsize) != 0
        || fw_u16(buf, len, 48, &shnum) != 0
        || fw_u16(buf, len, 50, &shstr) != 0) {
        return -1;
    }
    if (type != ET_REL || machine != EM_ARM || ehsize < 52 || shentsize < 40 || shnum == 0
        || shnum > 1024 || shstr >= shnum) {
        fprintf(stderr, "unexpected ELF header\n");
        return -1;
    }
    if ((uint64_t)shoff > len || (uint64_t)shentsize * shnum > len - shoff) {
        fprintf(stderr, "section headers out of range\n");
        return -1;
    }
    secs = calloc(shnum, sizeof(*secs));
    if (!secs) {
        return -1;
    }
    for (i = 0; i < shnum; i++) {
        size_t off = (size_t)shoff + (size_t)i * shentsize;
        uint32_t offset, size;
        if (fw_u32(buf, len, off, &secs[i].name) != 0
            || fw_u32(buf, len, off + 4, &secs[i].type) != 0
            || fw_u32(buf, len, off + 16, &offset) != 0
            || fw_u32(buf, len, off + 20, &size) != 0
            || fw_u32(buf, len, off + 24, &secs[i].link) != 0
            || fw_u32(buf, len, off + 28, &secs[i].info) != 0
            || fw_u32(buf, len, off + 36, &secs[i].entsize) != 0) {
            free(secs);
            return -1;
        }
        secs[i].offset = offset;
        secs[i].size = size;
        if (secs[i].type == SHT_NOBITS) {
            continue;
        }
        if ((uint64_t)offset + size < offset || (uint64_t)offset + size > len) {
            fprintf(stderr, "section out of range\n");
            free(secs);
            return -1;
        }
    }
    *out = secs;
    *nsec = shnum;
    *shstrndx = shstr;
    return 0;
}

static int sec_name_eq(const unsigned char *buf, size_t len, const Sec *shstr, uint32_t name_off, const char *want)
{
    size_t wlen = strlen(want);
    size_t i;
    uint64_t start;

    if (name_off >= shstr->size) {
        return -1;
    }
    start = (uint64_t)shstr->offset + name_off;
    if (start > len) {
        return -1;
    }
    for (i = 0; i < wlen; i++) {
        if (name_off + i >= shstr->size || start + i >= len) {
            return 0;
        }
        if (buf[start + i] != (unsigned char)want[i]) {
            return 0;
        }
    }
    if (name_off + wlen >= shstr->size || start + wlen >= len || buf[start + wlen] != 0) {
        return 0;
    }
    return 1;
}

static int find_named(const unsigned char *buf, size_t len, Sec *secs, uint32_t nsec,
    uint32_t shstrndx, const char *name, uint32_t *index)
{
    uint32_t i;
    if (shstrndx >= nsec) {
        return -1;
    }
    for (i = 0; i < nsec; i++) {
        int eq = sec_name_eq(buf, len, &secs[shstrndx], secs[i].name, name);
        if (eq < 0) {
            return -1;
        }
        if (eq == 1) {
            *index = i;
            return 0;
        }
    }
    fprintf(stderr, "missing section %s\n", name);
    return -1;
}

static int reloc_at(const unsigned char *buf, size_t len, const Sec *rel, uint32_t target, uint32_t *info)
{
    uint32_t entsize;
    uint32_t i;
    uint32_t n;
    int hits = 0;
    uint32_t found = 0;

    entsize = rel->entsize ? rel->entsize : 8;
    if (entsize < 8 || rel->size % entsize != 0) {
        return -1;
    }
    n = rel->size / entsize;
    for (i = 0; i < n; i++) {
        uint32_t roff, rinfo;
        size_t off = (size_t)rel->offset + (size_t)i * entsize;
        if (fw_u32(buf, len, off, &roff) != 0 || fw_u32(buf, len, off + 4, &rinfo) != 0) {
            return -1;
        }
        if (roff == target) {
            hits++;
            found = rinfo;
        }
    }
    if (hits > 1) {
        fprintf(stderr, "duplicate relocation\n");
        return -1;
    }
    if (hits == 0) {
        return 1;
    }
    *info = found;
    return 0;
}

static int resolve_ptr(const unsigned char *buf, size_t len, Sec *secs, uint32_t nsec,
    const Sec *data, const Sec *symtab, uint32_t rinfo, uint32_t place, uint64_t *file_off, uint32_t *room)
{
    uint32_t sym = rinfo >> 8;
    uint32_t typ = rinfo & 0xffu;
    uint32_t entsize;
    uint32_t nsyms;
    size_t soff;
    uint32_t value, addend;
    uint16_t shndx;
    uint64_t within;
    uint64_t abs;

    if (typ != R_ARM_ABS32) {
        fprintf(stderr, "relocation is not R_ARM_ABS32\n");
        return -1;
    }
    entsize = symtab->entsize ? symtab->entsize : 16;
    if (entsize < 16 || symtab->type != SHT_SYMTAB || symtab->size % entsize != 0) {
        fprintf(stderr, "bad symbol table\n");
        return -1;
    }
    nsyms = symtab->size / entsize;
    if (sym == 0 || sym >= nsyms) {
        fprintf(stderr, "bad relocation index\n");
        return -1;
    }
    soff = (size_t)symtab->offset + (size_t)sym * entsize;
    if (fw_u32(buf, len, soff + 4, &value) != 0 || fw_u16(buf, len, soff + 14, &shndx) != 0) {
        return -1;
    }
    if (shndx == 0 || shndx >= nsec || shndx >= 0xff00u) {
        fprintf(stderr, "bad symbol section\n");
        return -1;
    }
    if (secs[shndx].type == SHT_NOBITS) {
        fprintf(stderr, "symbol has no file bytes\n");
        return -1;
    }
    if (place > data->size || data->size - place < 4) {
        return -1;
    }
    if (fw_u32(buf, len, (size_t)data->offset + place, &addend) != 0) {
        return -1;
    }
    if (fw_add_u64(value, addend, &within) != 0 || within > secs[shndx].size) {
        fprintf(stderr, "resolved offset out of range\n");
        return -1;
    }
    if (fw_add_u64(secs[shndx].offset, within, &abs) != 0 || abs > len) {
        return -1;
    }
    *file_off = abs;
    *room = secs[shndx].size - (uint32_t)within;
    return 0;
}

static int read_cstr(const unsigned char *buf, size_t len, uint64_t off, uint32_t room, char *dst, size_t dst_cap)
{
    size_t i;
    size_t limit;

    if (off > len || room == 0) {
        return -1;
    }
    if (room > len - off) {
        room = (uint32_t)(len - off);
    }
    limit = room < dst_cap ? room : dst_cap;
    for (i = 0; i < limit; i++) {
        dst[i] = (char)buf[off + i];
        if (dst[i] == '\0') {
            return 0;
        }
    }
    if (room > limit) {
        return -1;
    }
    return -1;
}

int fw_cmd_gsl(const char *path, const char *variant, const char *out_path, int do_list)
{
    unsigned char *buf = NULL;
    size_t len = 0;
    Sec *secs = NULL;
    uint32_t nsec = 0;
    uint32_t shstrndx = 0;
    uint32_t data_i = 0;
    uint32_t rel_i = 0;
    uint32_t i;
    int found = 0;
    unsigned char *picked = NULL;
    size_t picked_len = 0;
    int rc = 1;

    if (!do_list && (!variant || !out_path)) {
        fprintf(stderr, "missing variant\n");
        return 1;
    }
    if (fw_slurp(path, &buf, &len, GSL_CAP) != 0) {
        return 1;
    }
    if (load_secs(buf, len, &secs, &nsec, &shstrndx) != 0) {
        free(buf);
        return 1;
    }
    if (find_named(buf, len, secs, nsec, shstrndx, ".data", &data_i) != 0
        || find_named(buf, len, secs, nsec, shstrndx, ".rel.data", &rel_i) != 0) {
        goto out;
    }
    if (secs[data_i].type != SHT_PROGBITS || secs[rel_i].type != SHT_REL) {
        fprintf(stderr, "unexpected section type\n");
        goto out;
    }
    if (secs[rel_i].link >= nsec) {
        fprintf(stderr, "bad symbol table link\n");
        goto out;
    }
    if (secs[data_i].size < DATA_SKIP) {
        fprintf(stderr, ".data is too small\n");
        goto out;
    }
    for (i = 0; i < MAX_ENTRIES; i++) {
        uint32_t name_off = DATA_SKIP + i * ENTRY_SIZE;
        uint32_t rinfo = 0;
        uint32_t n_pairs = 0;
        uint64_t name_file = 0;
        uint64_t fw_file = 0;
        uint32_t name_room = 0;
        uint32_t fw_room = 0;
        char name[NAME_MAX];
        int rel;
        uint64_t bytes;

        if (name_off > secs[data_i].size || secs[data_i].size - name_off < ENTRY_SIZE) {
            rel = reloc_at(buf, len, &secs[rel_i], name_off, &rinfo);
            if (rel == 0) {
                fprintf(stderr, "truncated name table\n");
                goto out;
            }
            break;
        }
        rel = reloc_at(buf, len, &secs[rel_i], name_off, &rinfo);
        if (rel < 0) {
            goto out;
        }
        if (rel > 0) {
            break;
        }
        if (resolve_ptr(buf, len, secs, nsec, &secs[data_i], &secs[secs[rel_i].link],
                rinfo, name_off, &name_file, &name_room) != 0) {
            goto out;
        }
        if (read_cstr(buf, len, name_file, name_room, name, sizeof(name)) != 0) {
            fprintf(stderr, "name is not a string\n");
            goto out;
        }
        if (fw_u32(buf, len, (size_t)secs[data_i].offset + name_off + 4, &n_pairs) != 0) {
            goto out;
        }
        if (n_pairs > MAX_PAIRS) {
            fprintf(stderr, "too many pairs\n");
            goto out;
        }
        rel = reloc_at(buf, len, &secs[rel_i], name_off + 8, &rinfo);
        if (rel != 0) {
            fprintf(stderr, "missing firmware relocation\n");
            goto out;
        }
        if (resolve_ptr(buf, len, secs, nsec, &secs[data_i], &secs[secs[rel_i].link],
                rinfo, name_off + 8, &fw_file, &fw_room) != 0) {
            goto out;
        }
        if (fw_mul_u64(n_pairs, 8, &bytes) != 0 || bytes > fw_room) {
            fprintf(stderr, "firmware pairs out of range\n");
            goto out;
        }
        if (do_list) {
            printf("%s\n", name);
        } else if (!found && strcmp(name, variant) == 0) {
            picked = malloc(bytes ? (size_t)bytes : 1);
            if (!picked) {
                goto out;
            }
            if (bytes > 0) {
                memcpy(picked, buf + fw_file, (size_t)bytes);
            }
            picked_len = (size_t)bytes;
            found = 1;
        }
    }
    if (i == MAX_ENTRIES) {
        fprintf(stderr, "name table is too long\n");
        goto out;
    }
    if (do_list) {
        rc = 0;
        goto out;
    }
    if (!found) {
        fprintf(stderr, "variant not found\n");
        goto out;
    }
    {
        FILE *fp;
        int fd;
        // # mutation-anchor: gsl-open-excl
        fd = open(out_path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
        // # mutation-anchor: gsl-open-excl-end
        if (fd < 0) {
            fprintf(stderr, "open output failed\n");
            goto out;
        }
        fp = fdopen(fd, "wb");
        if (!fp) {
            fprintf(stderr, "open output failed\n");
            close(fd);
            unlink(out_path);
            goto out;
        }
        if (picked_len > 0 && fwrite(picked, 1, picked_len, fp) != picked_len) {
            fprintf(stderr, "write failed\n");
            fclose(fp);
            unlink(out_path);
            goto out;
        }
        if (fclose(fp) != 0) {
            fprintf(stderr, "write failed\n");
            unlink(out_path);
            goto out;
        }
    }
    rc = 0;
out:
    free(picked);
    free(secs);
    free(buf);
    return rc;
}
