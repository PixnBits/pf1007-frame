#include "fw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Read-only FAT12/16. 8.3 names, case-insensitive. Root directory and
 * one level of subdirectory chain. Cluster loops and a bad BPB fail.
 */
#define FAT_FILE_MAX (16u * 1024u * 1024u)
#define FAT_DIR_MAX (256u * 1024u)
#define FAT_DEPTH_MAX 16

typedef struct {
    int fd;
    uint64_t size;
    uint32_t bps;
    uint32_t spc;
    uint32_t reserved;
    uint32_t nfats;
    uint32_t root_entries;
    uint32_t fat_sz;
    uint32_t tot;
    uint32_t root_secs;
    uint32_t first_data;
    uint32_t clusters;
    int fat12;
    unsigned char *fat;
    size_t fat_bytes;
    uint64_t base;
    uint64_t bound;
} Fat;

static void fat_close(Fat *f)
{
    if (f->fd >= 0) {
        close(f->fd);
        f->fd = -1;
    }
    free(f->fat);
    f->fat = NULL;
}

static int pow2_u8(unsigned v)
{
    return v != 0 && (v & (v - 1)) == 0;
}

/* rel is a byte offset from the start of the volume. The partition window
 * is [base, base+bound) in the image. A read outside that window is refused
 * even when the BPB claims the byte and the image contains it.
 */
static int vol_read(Fat *f, void *buf, size_t n, uint64_t rel)
{
    uint64_t end;
    uint64_t abs;

    if (n == 0) {
        return 0;
    }
    if (fw_add_u64(rel, n, &end) != 0) {
        fprintf(stderr, "outside partition\n");
        return -1;
    }
    // # mutation-anchor: fat-outside-part
    if (end > f->bound) {
        fprintf(stderr, "outside partition\n");
        return -1;
    }
    // # mutation-anchor: fat-outside-part-end
    if (fw_add_u64(f->base, rel, &abs) != 0 || abs > f->size || f->size - abs < n) {
        fprintf(stderr, "past end of image\n");
        return -1;
    }
    if (fw_pread(f->fd, buf, n, abs) != 0) {
        fprintf(stderr, "short read\n");
        return -1;
    }
    return 0;
}

static int fat_entry(const Fat *f, uint32_t clus, uint32_t *next, int *eoc)
{
    if (f->fat12) {
        uint64_t off = (uint64_t)clus + (uint64_t)clus / 2;
        uint32_t v;
        if (off > f->fat_bytes || f->fat_bytes - off < 2) {
            return -1;
        }
        if (clus & 1u) {
            v = ((uint32_t)f->fat[off] >> 4) | ((uint32_t)f->fat[off + 1] << 4);
        } else {
            v = (uint32_t)f->fat[off] | (((uint32_t)f->fat[off + 1] & 0x0fu) << 8);
        }
        v &= 0x0fffu;
        if (v == 0x0ff7u) {
            return -1;
        }
        *eoc = v >= 0x0ff8u;
        *next = v;
        return 0;
    }
    {
        uint64_t off;
        uint32_t v;
        if (fw_mul_u64(clus, 2, &off) != 0 || off > f->fat_bytes || f->fat_bytes - off < 2) {
            return -1;
        }
        v = (uint32_t)f->fat[off] | ((uint32_t)f->fat[off + 1] << 8);
        if (v == 0xfff7u) {
            return -1;
        }
        *eoc = v >= 0xfff8u;
        *next = v;
        return 0;
    }
}

static int cluster_offset(const Fat *f, uint32_t clus, uint64_t *off)
{
    uint64_t sec;
    uint64_t bytes;

    if (clus < 2 || clus >= f->clusters + 2) {
        return -1;
    }
    if (fw_mul_u64(clus - 2, f->spc, &sec) != 0
        || fw_add_u64(f->first_data, sec, &sec) != 0
        || fw_mul_u64(sec, f->bps, &bytes) != 0) {
        return -1;
    }
    *off = bytes;
    return 0;
}

static int read_chain(Fat *f, uint32_t start, uint32_t nbytes, unsigned char *dst, int to_stdout)
{
    unsigned char *seen;
    size_t seen_bytes;
    uint32_t clus = start;
    uint32_t left = nbytes;
    uint32_t steps = 0;
    uint64_t cluster_bytes;

    if (nbytes == 0) {
        return 0;
    }
    if (start < 2) {
        fprintf(stderr, "bad start cluster\n");
        return -1;
    }
    if (fw_mul_u64(f->spc, f->bps, &cluster_bytes) != 0 || cluster_bytes == 0
        || cluster_bytes > FAT_DIR_MAX) {
        fprintf(stderr, "bad cluster size\n");
        return -1;
    }
    seen_bytes = ((size_t)f->clusters + 2u + 7u) / 8u;
    seen = calloc(seen_bytes ? seen_bytes : 1, 1);
    if (!seen) {
        return -1;
    }
    while (left > 0) {
        uint64_t off;
        uint32_t chunk;
        uint32_t next;
        int eoc = 0;
        size_t bit;
        unsigned char *block;

        if (steps++ > f->clusters) {
            fprintf(stderr, "cluster chain too long\n");
            free(seen);
            return -1;
        }
        if (clus < 2 || clus >= f->clusters + 2) {
            fprintf(stderr, "cluster out of range\n");
            free(seen);
            return -1;
        }
        bit = clus / 8u;
        if (bit >= seen_bytes || (seen[bit] & (unsigned char)(1u << (clus % 8u)))) {
            fprintf(stderr, "cluster chain loop\n");
            free(seen);
            return -1;
        }
        seen[bit] |= (unsigned char)(1u << (clus % 8u));
        if (cluster_offset(f, clus, &off) != 0) {
            free(seen);
            return -1;
        }
        chunk = left > cluster_bytes ? (uint32_t)cluster_bytes : left;
        block = malloc(chunk ? chunk : 1);
        if (!block) {
            free(seen);
            return -1;
        }
        if (vol_read(f, block, chunk, off) != 0) {
            free(block);
            free(seen);
            return -1;
        }
        if (to_stdout) {
            if (fwrite(block, 1, chunk, stdout) != chunk) {
                free(block);
                free(seen);
                fprintf(stderr, "write failed\n");
                return -1;
            }
        } else if (dst) {
            memcpy(dst + (nbytes - left), block, chunk);
        }
        free(block);
        left -= chunk;
        if (left == 0) {
            break;
        }
        if (fat_entry(f, clus, &next, &eoc) != 0 || eoc || next < 2) {
            fprintf(stderr, "cluster chain ended early\n");
            free(seen);
            return -1;
        }
        clus = next;
    }
    free(seen);
    return 0;
}

static int component_83(const char *s, size_t n, char out[11])
{
    size_t dot = n;
    size_t i;
    size_t name_len;
    size_t ext_len;

    memset(out, ' ', 11);
    if (n == 1 && s[0] == '.') {
        out[0] = '.';
        return 0;
    }
    if (n == 2 && s[0] == '.' && s[1] == '.') {
        out[0] = '.';
        out[1] = '.';
        return 0;
    }
    for (i = 0; i < n; i++) {
        if (s[i] == '.') {
            dot = i;
        }
    }
    if (dot == n) {
        name_len = n;
        ext_len = 0;
    } else {
        name_len = dot;
        ext_len = n - dot - 1;
    }
    if (name_len == 0 || name_len > 8 || ext_len > 3) {
        return -1;
    }
    for (i = 0; i < name_len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 'a' && c <= 'z') {
            c = (unsigned char)(c - 'a' + 'A');
        }
        out[i] = (char)c;
    }
    for (i = 0; i < ext_len; i++) {
        unsigned char c = (unsigned char)s[dot + 1 + i];
        if (c >= 'a' && c <= 'z') {
            c = (unsigned char)(c - 'a' + 'A');
        }
        out[8 + i] = (char)c;
    }
    return 0;
}

static int name_eq_83(const unsigned char raw[11], const char want[11])
{
    int i;
    for (i = 0; i < 11; i++) {
        unsigned char a = raw[i];
        unsigned char b = (unsigned char)want[i];
        if (a >= 'a' && a <= 'z') {
            a = (unsigned char)(a - 'a' + 'A');
        }
        if (a != b) {
            return 0;
        }
    }
    return 1;
}

static int lookup_dir(const unsigned char *dir, size_t dir_len, const char comp[11],
    int *is_dir, uint32_t *clus, uint32_t *file_size)
{
    size_t off;
    int found = 0;

    if (dir_len % 32u != 0) {
        return -1;
    }
    for (off = 0; off + 32 <= dir_len; off += 32) {
        unsigned char name[11];
        unsigned attr;
        uint16_t lo;
        uint16_t hi;
        uint32_t sz;
        memcpy(name, dir + off, 11);
        if (name[0] == 0x00) {
            break;
        }
        if (name[0] == 0xe5) {
            continue;
        }
        if (name[0] == 0x05) {
            name[0] = 0xe5;
        }
        attr = dir[off + 11];
        if (attr == 0x0f || (attr & 0x08u)) {
            continue;
        }
        if (!name_eq_83(name, comp)) {
            continue;
        }
        if (fw_u16(dir, dir_len, off + 26, &lo) != 0
            || fw_u16(dir, dir_len, off + 20, &hi) != 0
            || fw_u32(dir, dir_len, off + 28, &sz) != 0) {
            return -1;
        }
        if (hi != 0) {
            fprintf(stderr, "FAT32 directory entry\n");
            return -1;
        }
        *is_dir = (attr & 0x10u) ? 1 : 0;
        *clus = lo;
        *file_size = sz;
        found = 1;
        break;
    }
    if (!found) {
        fprintf(stderr, "path not found\n");
        return -1;
    }
    return 0;
}

static int load_subdir(Fat *f, uint32_t clus, unsigned char **out, size_t *out_len)
{
    uint32_t probe;
    uint32_t next;
    int eoc = 0;
    uint32_t count = 0;
    uint64_t cluster_bytes;
    uint64_t nbytes;
    unsigned char *buf;

    *out = NULL;
    *out_len = 0;
    if (fw_mul_u64(f->spc, f->bps, &cluster_bytes) != 0 || cluster_bytes == 0) {
        return -1;
    }
    probe = clus;
    while (count <= f->clusters) {
        count++;
        if (fat_entry(f, probe, &next, &eoc) != 0) {
            return -1;
        }
        if (eoc) {
            break;
        }
        if (next < 2) {
            return -1;
        }
        probe = next;
    }
    if (!eoc) {
        fprintf(stderr, "directory chain loop\n");
        return -1;
    }
    if (fw_mul_u64(count, cluster_bytes, &nbytes) != 0 || nbytes > FAT_DIR_MAX || nbytes > UINT32_MAX) {
        fprintf(stderr, "directory is too large\n");
        return -1;
    }
    buf = malloc((size_t)nbytes ? (size_t)nbytes : 1);
    if (!buf) {
        return -1;
    }
    if (read_chain(f, clus, (uint32_t)nbytes, buf, 0) != 0) {
        free(buf);
        return -1;
    }
    *out = buf;
    *out_len = (size_t)nbytes;
    return 0;
}

static int open_fat(Fat *f, const char *img, int window, uint64_t start_sec, uint64_t count_sec)
{
    unsigned char first[512];
    unsigned char *boot = NULL;
    uint16_t bps = 0;
    uint16_t reserved = 0;
    uint16_t root_entries = 0;
    uint16_t tot16 = 0;
    uint16_t fat16 = 0;
    uint32_t tot32 = 0;
    uint32_t hidden = 0;
    uint8_t spc;
    uint8_t nfats;
    uint32_t root_secs;
    uint32_t data_sec;
    uint64_t fat_bytes;
    uint64_t fat_off;
    uint64_t vol_bytes;

    memset(f, 0, sizeof(*f));
    f->fd = -1;
    f->fd = fw_open_reg(img, &f->size);
    if (f->fd < 0) {
        return -1;
    }
    if (window) {
        if (count_sec == 0 || fw_mul_u64(start_sec, 512, &f->base) != 0
            || fw_mul_u64(count_sec, 512, &f->bound) != 0) {
            fprintf(stderr, "bad partition window\n");
            return -1;
        }
    } else {
        f->base = 0;
        f->bound = f->size;
    }
    if (!window && f->size < 512) {
        fprintf(stderr, "bad BPB\n");
        return -1;
    }
    if (vol_read(f, first, 512, 0) != 0) {
        return -1;
    }
    if (first[0] != 0xeb && first[0] != 0xe9) {
        fprintf(stderr, "bad BPB jump\n");
        return -1;
    }
    if (fw_u16(first, 512, 11, &bps) != 0) {
        return -1;
    }
    if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) {
        fprintf(stderr, "bad bytes per sector\n");
        return -1;
    }
    boot = malloc(bps);
    if (!boot) {
        return -1;
    }
    if (vol_read(f, boot, bps, 0) != 0) {
        free(boot);
        return -1;
    }
    if (boot[bps - 2] != 0x55 || boot[bps - 1] != 0xaa) {
        fprintf(stderr, "bad BPB signature\n");
        free(boot);
        return -1;
    }
    spc = boot[13];
    nfats = boot[16];
    if (!pow2_u8(spc) || nfats == 0 || nfats > 4) {
        fprintf(stderr, "bad BPB\n");
        free(boot);
        return -1;
    }
    if (fw_u16(boot, bps, 14, &reserved) != 0
        || fw_u16(boot, bps, 17, &root_entries) != 0
        || fw_u16(boot, bps, 19, &tot16) != 0
        || fw_u16(boot, bps, 22, &fat16) != 0
        || fw_u32(boot, bps, 28, &hidden) != 0
        || fw_u32(boot, bps, 32, &tot32) != 0) {
        free(boot);
        return -1;
    }
    (void)hidden;
    if (reserved == 0 || root_entries == 0 || fat16 == 0) {
        fprintf(stderr, "bad BPB\n");
        free(boot);
        return -1;
    }
    f->bps = bps;
    f->spc = spc;
    f->reserved = reserved;
    f->nfats = nfats;
    f->root_entries = root_entries;
    f->fat_sz = fat16;
    f->tot = tot16 ? tot16 : tot32;
    if (f->tot == 0) {
        fprintf(stderr, "bad BPB size\n");
        free(boot);
        return -1;
    }
    root_secs = ((uint32_t)root_entries * 32u + (bps - 1u)) / bps;
    {
        uint64_t fat_secs;
        uint64_t used;
        if (fw_mul_u64(f->nfats, f->fat_sz, &fat_secs) != 0
            || fw_add_u64(f->reserved, fat_secs, &used) != 0
            || fw_add_u64(used, root_secs, &used) != 0
            || used >= f->tot || used > UINT32_MAX) {
            fprintf(stderr, "bad BPB layout\n");
            free(boot);
            return -1;
        }
        data_sec = f->tot - (uint32_t)used;
        f->first_data = (uint32_t)used;
    }
    if (f->spc == 0 || data_sec / f->spc == 0) {
        fprintf(stderr, "bad BPB clusters\n");
        free(boot);
        return -1;
    }
    f->clusters = data_sec / f->spc;
    f->root_secs = root_secs;
    if (f->clusters < 4085u) {
        f->fat12 = 1;
    } else if (f->clusters < 65525u) {
        f->fat12 = 0;
    } else {
        fprintf(stderr, "FAT32 is not supported\n");
        free(boot);
        return -1;
    }
    if (fw_mul_u64(f->tot, f->bps, &vol_bytes) != 0) {
        fprintf(stderr, "bad BPB size\n");
        free(boot);
        return -1;
    }
    if (vol_bytes > f->bound) {
        fprintf(stderr, "oversized BPB\n");
    }
    if (fw_mul_u64(f->fat_sz, f->bps, &fat_bytes) != 0 || fat_bytes > 1024u * 1024u || fat_bytes > SIZE_MAX) {
        fprintf(stderr, "FAT is too large\n");
        free(boot);
        return -1;
    }
    f->fat_bytes = (size_t)fat_bytes;
    f->fat = malloc(f->fat_bytes ? f->fat_bytes : 1);
    if (!f->fat) {
        free(boot);
        return -1;
    }
    if (fw_mul_u64(f->reserved, f->bps, &fat_off) != 0
        || vol_read(f, f->fat, f->fat_bytes, fat_off) != 0) {
        free(boot);
        return -1;
    }
    free(boot);
    return 0;
}

int fw_cmd_fat(const char *img, const char *want, int window,
    uint64_t start_sec, uint64_t count_sec)
{
    Fat f;
    unsigned char *dir = NULL;
    size_t dir_len = 0;
    const char *p;
    int depth = 0;
    uint64_t root_off;
    uint64_t root_bytes;

    if (!want || !want[0]) {
        fprintf(stderr, "missing path\n");
        return 1;
    }
    memset(&f, 0, sizeof(f));
    f.fd = -1;
    if (open_fat(&f, img, window, start_sec, count_sec) != 0) {
        fat_close(&f);
        return 1;
    }
    if (fw_mul_u64(f.root_entries, 32, &root_bytes) != 0 || root_bytes > FAT_DIR_MAX
        || f.first_data < f.root_secs
        || fw_mul_u64(f.first_data - f.root_secs, f.bps, &root_off) != 0) {
        fprintf(stderr, "bad root directory\n");
        fat_close(&f);
        return 1;
    }
    dir = malloc((size_t)root_bytes ? (size_t)root_bytes : 1);
    if (!dir) {
        fprintf(stderr, "root read failed\n");
        fat_close(&f);
        return 1;
    }
    if (vol_read(&f, dir, (size_t)root_bytes, root_off) != 0) {
        free(dir);
        fat_close(&f);
        return 1;
    }
    dir_len = (size_t)root_bytes;
    p = want;
    while (*p == '/') {
        p++;
    }
    if (!*p) {
        fprintf(stderr, "missing path\n");
        free(dir);
        fat_close(&f);
        return 1;
    }
    for (;;) {
        const char *slash;
        size_t n;
        char comp[11];
        int last;
        int is_dir = 0;
        uint32_t clus = 0;
        uint32_t file_size = 0;
        unsigned char *next = NULL;
        size_t next_len = 0;

        if (depth++ >= FAT_DEPTH_MAX) {
            fprintf(stderr, "path is too deep\n");
            free(dir);
            fat_close(&f);
            return 1;
        }
        slash = strchr(p, '/');
        n = slash ? (size_t)(slash - p) : strlen(p);
        if (n == 0) {
            fprintf(stderr, "bad path\n");
            free(dir);
            fat_close(&f);
            return 1;
        }
        if (n == 1 && p[0] == '.') {
            p = slash ? slash + 1 : p + n;
            if (!slash) {
                fprintf(stderr, "path not found\n");
                free(dir);
                fat_close(&f);
                return 1;
            }
            continue;
        }
        if (n == 2 && p[0] == '.' && p[1] == '.') {
            fprintf(stderr, "bad path\n");
            free(dir);
            fat_close(&f);
            return 1;
        }
        if (component_83(p, n, comp) != 0) {
            fprintf(stderr, "not an 8.3 name\n");
            free(dir);
            fat_close(&f);
            return 1;
        }
        last = slash == NULL || slash[1] == '\0';
        if (lookup_dir(dir, dir_len, comp, &is_dir, &clus, &file_size) != 0) {
            free(dir);
            fat_close(&f);
            return 1;
        }
        if (last) {
            if (is_dir) {
                fprintf(stderr, "path is a directory\n");
                free(dir);
                fat_close(&f);
                return 1;
            }
            if (file_size > FAT_FILE_MAX) {
                fprintf(stderr, "file is too large\n");
                free(dir);
                fat_close(&f);
                return 1;
            }
            free(dir);
            dir = NULL;
            if (read_chain(&f, clus, file_size, NULL, 1) != 0) {
                fat_close(&f);
                return 1;
            }
            fat_close(&f);
            return 0;
        }
        if (!is_dir) {
            fprintf(stderr, "not a directory\n");
            free(dir);
            fat_close(&f);
            return 1;
        }
        if (load_subdir(&f, clus, &next, &next_len) != 0) {
            free(dir);
            fat_close(&f);
            return 1;
        }
        free(dir);
        dir = next;
        dir_len = next_len;
        p = slash + 1;
    }
}
