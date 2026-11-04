#include "fw.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* DOS MBR and extended boot records. The extended entry only locates EBRs.
 * The next EBR is extended_start + relative start. A logical start is
 * EBR_LBA + relative start. Data ranges are non-extended primaries, logicals,
 * and each EBR's one sector. Those must be pairwise disjoint. Logicals are
 * not required to lie inside the extended entry's declared size. A primary
 * may sit inside that declared range. A partition whose start is inside the
 * image and whose end is past EOF is clamped to the image. A start at or
 * past EOF is refused. MBR_SEEN_MAX caps the chain and therefore the logicals.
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

static int ranges_overlap(uint32_t a, uint32_t ac, uint32_t b, uint32_t bc)
{
    uint64_t ae, be;

    if (ac == 0 || bc == 0) {
        return 0;
    }
    if (fw_add_u64(a, ac, &ae) != 0 || fw_add_u64(b, bc, &be) != 0) {
        return 1;
    }
    return a < be && b < ae;
}

static int bound_part(uint32_t start, uint32_t count, uint64_t sectors,
    uint32_t *out_count, int *clamped)
{
    uint64_t end;

    *clamped = 0;
    *out_count = count;
    if (fw_add_u64(start, count, &end) != 0) {
        fprintf(stderr, "partition exceeds image\n");
        return -1;
    }
    // # mutation-anchor: mbr-start-past-eof
    if ((uint64_t)start >= sectors) {
        fprintf(stderr, "partition exceeds image\n");
        return -1;
    }
    // # mutation-anchor: mbr-start-past-eof-end
    // # mutation-anchor: mbr-lba0
    if (start == 0) {
        fprintf(stderr, "partition overlaps MBR\n");
        return -1;
    }
    // # mutation-anchor: mbr-lba0-end
    // # mutation-anchor: mbr-clamp-tail
    if (end > sectors) {
        *out_count = (uint32_t)(sectors - (uint64_t)start);
        *clamped = 1;
        return 0;
    }
    // # mutation-anchor: mbr-clamp-tail-end
    return 0;
}

static int add_part(FwPart *parts, int *n, int cap, int number,
    uint32_t start, uint32_t count, unsigned type, int clamped, int logical,
    int kind)
{
    int i;

    if (*n >= cap) {
        fprintf(stderr, "too many partitions\n");
        return -1;
    }
    if (kind != FW_KIND_EXT) {
        // # mutation-anchor: mbr-data-overlap
        if (kind == FW_KIND_DATA) {
            for (i = 0; i < *n; i++) {
                if (parts[i].kind != FW_KIND_DATA) {
                    continue;
                }
                if (ranges_overlap(start, count, parts[i].start, parts[i].count)) {
                    fprintf(stderr, "partition overlap\n");
                    return -1;
                }
            }
        }
        // # mutation-anchor: mbr-data-overlap-end
        // # mutation-anchor: mbr-ebr-overlap
        for (i = 0; i < *n; i++) {
            int hit = 0;
            if (kind == FW_KIND_EBR && parts[i].kind != FW_KIND_EXT) {
                hit = 1;
            }
            if (kind == FW_KIND_DATA && parts[i].kind == FW_KIND_EBR) {
                hit = 1;
            }
            if (!hit) {
                continue;
            }
            if (ranges_overlap(start, count, parts[i].start, parts[i].count)) {
                fprintf(stderr, "partition overlap\n");
                return -1;
            }
        }
        // # mutation-anchor: mbr-ebr-overlap-end
    }
    parts[*n].start = start;
    parts[*n].count = count;
    parts[*n].type = type;
    parts[*n].clamped = clamped;
    parts[*n].number = number;
    parts[*n].logical = logical;
    parts[*n].kind = kind;
    (*n)++;
    return 0;
}

int fw_mbr_scan(const char *path, FwPart *parts, int cap, int *nparts, uint64_t *img_size)
{
    unsigned char sec[512];
    uint64_t size = 0;
    uint64_t sectors;
    uint64_t seen[MBR_SEEN_MAX];
    int fd;
    int i;
    int nseen = 0;
    int have_ext = 0;
    int n = 0;
    uint32_t ext_base = 0;
    uint32_t ext_size = 0;
    uint64_t ebr;

    *nparts = 0;
    if (img_size) {
        *img_size = 0;
    }
    fd = fw_open_reg(path, &size);
    if (fd < 0) {
        return -1;
    }
    if (img_size) {
        *img_size = size;
    }
    if (size < 512 || size / 512 == 0) {
        fprintf(stderr, "image is too small\n");
        close(fd);
        return -1;
    }
    sectors = size / 512;
    if (load_sector(fd, size, 0, sec) != 0) {
        close(fd);
        return -1;
    }
    for (i = 0; i < 4; i++) {
        uint32_t start, count, used;
        unsigned type;
        int clamped = 0;

        if (entry_at(sec, i, &start, &count, &type) != 0) {
            close(fd);
            return -1;
        }
        if (!nonempty(count, type)) {
            continue;
        }
        if (bound_part(start, count, sectors, &used, &clamped) != 0) {
            close(fd);
            return -1;
        }
        if (add_part(parts, &n, cap, i + 1, start, used, type, clamped, 0,
                is_extended(type) ? FW_KIND_EXT : FW_KIND_DATA) != 0) {
            close(fd);
            return -1;
        }
        if (is_extended(type)) {
            if (have_ext) {
                fprintf(stderr, "more than one extended partition\n");
                close(fd);
                return -1;
            }
            have_ext = 1;
            ext_base = start;
            ext_size = used;
        }
    }
    if (!have_ext) {
        close(fd);
        *nparts = n;
        return 0;
    }
    ebr = ext_base;
    for (;;) {
        uint32_t lstart, lcount, nstart, ncount, used;
        unsigned ltype, ntype;
        int s;
        int clamped = 0;
        int repeated = 0;
        int nlogical = 0;
        uint64_t logical;
        uint64_t next;
        uint64_t ext_end;

        for (s = 0; s < n; s++) {
            if (parts[s].logical) {
                nlogical++;
            }
        }
        for (s = 0; s < nseen; s++) {
            if (seen[s] == ebr) {
                repeated = 1;
            }
        }
        if (nseen >= MBR_SEEN_MAX || nlogical >= MBR_SEEN_MAX || repeated) {
            int refused = 0;
            // # mutation-anchor: mbr-ebr-chain
            if (repeated) {
                fprintf(stderr, "extended chain loop\n");
            } else {
                fprintf(stderr, "extended chain too long\n");
            }
            refused = 1;
            // # mutation-anchor: mbr-ebr-chain-end
            if (refused) {
                close(fd);
                return -1;
            }
            break;
        }
        seen[nseen++] = ebr;
        if (ebr > UINT32_MAX
            || fw_add_u64(ext_base, ext_size, &ext_end) != 0
            || ebr < ext_base || ebr >= ext_end) {
            fprintf(stderr, "EBR outside extended partition\n");
            close(fd);
            return -1;
        }
        if (load_sector(fd, size, ebr, sec) != 0) {
            close(fd);
            return -1;
        }
        for (i = 2; i < 4; i++) {
            uint32_t st, cnt;
            unsigned ty;
            if (entry_at(sec, i, &st, &cnt, &ty) != 0) {
                close(fd);
                return -1;
            }
            if (nonempty(cnt, ty)) {
                fprintf(stderr, "EBR has extra entries\n");
                close(fd);
                return -1;
            }
        }
        if (add_part(parts, &n, cap, 0, (uint32_t)ebr, 1, 0, 0, 0, FW_KIND_EBR) != 0) {
            close(fd);
            return -1;
        }
        if (entry_at(sec, 0, &lstart, &lcount, &ltype) != 0
            || entry_at(sec, 1, &nstart, &ncount, &ntype) != 0) {
            close(fd);
            return -1;
        }
        if (nonempty(lcount, ltype)) {
            if (fw_add_u64(ebr, lstart, &logical) != 0 || logical > UINT32_MAX) {
                fprintf(stderr, "logical start overflow\n");
                close(fd);
                return -1;
            }
            if (bound_part((uint32_t)logical, lcount, sectors, &used, &clamped) != 0) {
                close(fd);
                return -1;
            }
            if (add_part(parts, &n, cap, 5 + (nseen - 1), (uint32_t)logical, used,
                    ltype, clamped, 1, FW_KIND_DATA) != 0) {
                close(fd);
                return -1;
            }
        }
        if (!nonempty(ncount, ntype)) {
            break;
        }
        if (!is_extended(ntype)) {
            fprintf(stderr, "extended link has a data type\n");
            close(fd);
            return -1;
        }
        if (fw_add_u64(ext_base, nstart, &next) != 0) {
            fprintf(stderr, "extended link overflow\n");
            close(fd);
            return -1;
        }
        ebr = next;
    }
    close(fd);
    *nparts = n;
    return 0;
}

int fw_cmd_mbr(const char *path)
{
    FwPart parts[FW_PART_MAX];
    uint64_t size = 0;
    int n = 0;
    int i;

    if (fw_mbr_scan(path, parts, FW_PART_MAX, &n, &size) != 0) {
        return 1;
    }
    for (i = 0; i < n; i++) {
        if (parts[i].kind == FW_KIND_EBR) {
            continue;
        }
        if (parts[i].clamped) {
            printf("p%d %" PRIu32 " %" PRIu32 " %02x clamped\n",
                parts[i].number, parts[i].start, parts[i].count, parts[i].type);
        } else {
            printf("p%d %" PRIu32 " %" PRIu32 " %02x\n",
                parts[i].number, parts[i].start, parts[i].count, parts[i].type);
        }
    }
    return 0;
}
