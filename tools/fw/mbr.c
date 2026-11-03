#include "fw.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* DOS MBR and extended boot records. Logical starts are relative to the
 * current EBR. The next EBR start is relative to the extended partition base.
 */
#define MBR_SEEN_MAX 64

static int is_extended(unsigned type)
{
    return type == 0x05 || type == 0x0f || type == 0x85;
}

static int load_sector(int fd, uint64_t size, uint64_t lba, unsigned char sec[512])
{
    uint64_t off;

    if (fw_mul_u64(lba, 512, &off) != 0 || off > size || size - off < 512) {
        fprintf(stderr, "sector out of range\n");
        return -1;
    }
    if (fw_pread(fd, sec, 512, off) != 0) {
        fprintf(stderr, "sector read failed\n");
        return -1;
    }
    if (sec[510] != 0x55 || sec[511] != 0xaa) {
        fprintf(stderr, "bad MBR signature\n");
        return -1;
    }
    return 0;
}

static int entry_at(const unsigned char sec[512], int slot,
    uint32_t *start, uint32_t *count, unsigned *type)
{
    const unsigned char *e = sec + 446 + slot * 16;
    uint32_t s, c;

    if (fw_u32(e, 16, 8, &s) != 0 || fw_u32(e, 16, 12, &c) != 0) {
        return -1;
    }
    *start = s;
    *count = c;
    *type = e[4];
    return 0;
}

static int nonempty(uint32_t count, unsigned type)
{
    return type != 0 && count != 0;
}

static int chain_ok(uint32_t start, uint32_t count, uint64_t sectors)
{
    uint64_t end;

    if (fw_add_u64(start, count, &end) != 0 || end > sectors) {
        fprintf(stderr, "partition exceeds image\n");
        return -1;
    }
    return 0;
}

int fw_cmd_mbr(const char *path)
{
    unsigned char sec[512];
    uint64_t size = 0;
    uint64_t sectors;
    uint64_t seen[MBR_SEEN_MAX];
    int fd;
    int i;
    int nseen = 0;
    int have_ext = 0;
    uint32_t ext_base = 0;
    uint32_t ext_size = 0;
    uint64_t ebr;

    fd = fw_open_reg(path, &size);
    if (fd < 0) {
        return 1;
    }
    if (size < 512 || size / 512 == 0) {
        fprintf(stderr, "image is too small\n");
        close(fd);
        return 1;
    }
    sectors = size / 512;
    if (load_sector(fd, size, 0, sec) != 0) {
        close(fd);
        return 1;
    }
    for (i = 0; i < 4; i++) {
        uint32_t start, count;
        unsigned type;

        if (entry_at(sec, i, &start, &count, &type) != 0) {
            close(fd);
            return 1;
        }
        if (!nonempty(count, type)) {
            continue;
        }
        if (chain_ok(start, count, sectors) != 0) {
            close(fd);
            return 1;
        }
        printf("p%d %" PRIu32 " %" PRIu32 " %02x\n", i + 1, start, count, type);
        if (is_extended(type)) {
            if (have_ext) {
                fprintf(stderr, "more than one extended partition\n");
                close(fd);
                return 1;
            }
            have_ext = 1;
            ext_base = start;
            ext_size = count;
        }
    }
    if (!have_ext) {
        close(fd);
        return 0;
    }
    ebr = ext_base;
    for (;;) {
        uint32_t lstart, lcount, nstart, ncount;
        unsigned ltype, ntype;
        int s;
        uint64_t logical;
        uint64_t next;

        if (nseen >= MBR_SEEN_MAX) {
            fprintf(stderr, "extended chain too long\n");
            close(fd);
            return 1;
        }
        for (s = 0; s < nseen; s++) {
            if (seen[s] == ebr) {
                fprintf(stderr, "extended chain loop\n");
                close(fd);
                return 1;
            }
        }
        seen[nseen++] = ebr;
        if (ebr < ext_base || ebr >= (uint64_t)ext_base + ext_size) {
            fprintf(stderr, "EBR outside extended partition\n");
            close(fd);
            return 1;
        }
        if (load_sector(fd, size, ebr, sec) != 0) {
            close(fd);
            return 1;
        }
        for (i = 2; i < 4; i++) {
            uint32_t st, cnt;
            unsigned ty;
            if (entry_at(sec, i, &st, &cnt, &ty) != 0) {
                close(fd);
                return 1;
            }
            if (nonempty(cnt, ty)) {
                fprintf(stderr, "EBR has extra entries\n");
                close(fd);
                return 1;
            }
        }
        if (entry_at(sec, 0, &lstart, &lcount, &ltype) != 0
            || entry_at(sec, 1, &nstart, &ncount, &ntype) != 0) {
            close(fd);
            return 1;
        }
        if (nonempty(lcount, ltype)) {
            if (fw_add_u64(ebr, lstart, &logical) != 0 || logical > UINT32_MAX) {
                fprintf(stderr, "logical start overflow\n");
                close(fd);
                return 1;
            }
            if (chain_ok((uint32_t)logical, lcount, sectors) != 0) {
                close(fd);
                return 1;
            }
            printf("p%d %" PRIu32 " %" PRIu32 " %02x\n",
                5 + (nseen - 1), (uint32_t)logical, lcount, ltype);
        }
        if (!nonempty(ncount, ntype)) {
            break;
        }
        if (!is_extended(ntype)) {
            fprintf(stderr, "extended link has a data type\n");
            close(fd);
            return 1;
        }
        if (fw_add_u64(ext_base, nstart, &next) != 0) {
            fprintf(stderr, "extended link overflow\n");
            close(fd);
            return 1;
        }
        ebr = next;
    }
    close(fd);
    return 0;
}
