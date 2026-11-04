#include "fw.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* ext4 superblock, 1024 bytes at byte 1024 of the partition. Read in place.
 * The filesystem size must lie inside the image and inside the partition.
 */
#define EXT4_SUPER_MAGIC 0xEF53u
#define EXT4_FEATURE_INCOMPAT_64BIT 0x80u

int fw_cmd_ext4(const char *path, uint64_t start_sec, uint64_t count_sec)
{
    unsigned char sb[1024];
    uint64_t size = 0;
    uint64_t part_off = 0;
    uint64_t part_bytes = 0;
    uint64_t sb_off = 0;
    uint64_t sb_end = 0;
    uint64_t block_size;
    uint64_t blocks;
    uint64_t fs_bytes = 0;
    uint64_t fs_end = 0;
    uint32_t blocks_lo = 0;
    uint32_t blocks_hi = 0;
    uint32_t logb = 0;
    uint32_t incompat = 0;
    uint16_t magic = 0;
    char name[17];
    int fd;
    int i;
    int n = 0;

    fd = fw_open_reg(path, &size);
    if (fd < 0) {
        return 1;
    }
    if (fw_mul_u64(start_sec, 512, &part_off) != 0
        || fw_mul_u64(count_sec, 512, &part_bytes) != 0
        || fw_add_u64(part_off, 1024, &sb_off) != 0
        || fw_add_u64(sb_off, 1024, &sb_end) != 0
        || sb_end > size) {
        fprintf(stderr, "past end of image\n");
        close(fd);
        return 1;
    }
    if (part_bytes < 2048 || sb_end - part_off > part_bytes) {
        fprintf(stderr, "outside partition\n");
        close(fd);
        return 1;
    }
    if (fw_pread(fd, sb, sizeof sb, sb_off) != 0) {
        fprintf(stderr, "short read\n");
        close(fd);
        return 1;
    }
    close(fd);
    if (fw_u16(sb, sizeof sb, 0x38, &magic) != 0 || magic != EXT4_SUPER_MAGIC) {
        fprintf(stderr, "bad ext4\n");
        return 1;
    }
    if (fw_u32(sb, sizeof sb, 4, &blocks_lo) != 0
        || fw_u32(sb, sizeof sb, 0x18, &logb) != 0
        || fw_u32(sb, sizeof sb, 0x60, &incompat) != 0) {
        fprintf(stderr, "bad ext4\n");
        return 1;
    }
    if (logb > 20) {
        fprintf(stderr, "bad ext4\n");
        return 1;
    }
    block_size = 1024ull << logb;
    blocks = blocks_lo;
    if (incompat & EXT4_FEATURE_INCOMPAT_64BIT) {
        if (fw_u32(sb, sizeof sb, 0x150, &blocks_hi) != 0) {
            fprintf(stderr, "bad ext4\n");
            return 1;
        }
        blocks |= (uint64_t)blocks_hi << 32;
    }
    if (blocks == 0 || fw_mul_u64(blocks, block_size, &fs_bytes) != 0
        || fw_add_u64(part_off, fs_bytes, &fs_end) != 0) {
        fprintf(stderr, "bad ext4\n");
        return 1;
    }
    // # mutation-anchor: ext4-past-eof
    if (fs_end > size) {
        fprintf(stderr, "past end of image\n");
        return 1;
    }
    // # mutation-anchor: ext4-past-eof-end
    // # mutation-anchor: ext4-size-bound
    if (fs_bytes > part_bytes) {
        fprintf(stderr, "ext4 exceeds partition\n");
        return 1;
    }
    // # mutation-anchor: ext4-size-bound-end
    for (i = 0; i < 16; i++) {
        unsigned char c = sb[0x78 + i];
        if (c == 0) {
            break;
        }
        if (c == '\n' || c == '\r') {
            fprintf(stderr, "bad ext4\n");
            return 1;
        }
        name[n++] = (char)c;
    }
    name[n] = '\0';
    if (printf("%s\n", name) < 0) {
        fprintf(stderr, "write failed\n");
        return 1;
    }
    return 0;
}
