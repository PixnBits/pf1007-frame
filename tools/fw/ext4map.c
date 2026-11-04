#include "fw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* debugfs 1.47.2 unix_io accepts offset= and has no length. A block
 * pointer past the filesystem reads the next bytes of the image.
 * This command checks the inode map against the partition before a dump.
 *
 * The files extract-firmware copies are small Wi-Fi blobs, one module,
 * and one touch blob. 4 MiB is above those and stops a sparse inode
 * from filling the disk.
 */
#define EXT4_SUPER_MAGIC 0xEF53u
#define EXT4_FEATURE_INCOMPAT_FILETYPE 0x2u
#define EXT4_FEATURE_INCOMPAT_META_BG 0x10u
#define EXT4_FEATURE_INCOMPAT_EXTENTS 0x40u
#define EXT4_FEATURE_INCOMPAT_64BIT 0x80u
#define EXT4_FEATURE_RO_HUGE_FILE 0x8u
#define EXT4_EXTENTS_FL 0x80000u
#define EXT4_INDEX_FL 0x1000u
#define EXT4_INLINE_DATA_FL 0x10000000u
#define EXT4_EXTENT_MAGIC 0xF30Au
#define FW_EXT4_FILE_CAP (4u * 1024u * 1024u)
#define FW_EXT4_MAX_NODES 64
#define FW_EXT4_MAX_DEPTH 5

typedef struct {
    int fd;
    uint64_t image_size;
    uint64_t part_off;
    uint64_t part_bytes;
    uint64_t block_size;
    uint64_t blocks;
    uint64_t first_data;
    uint32_t inodes_count;
    uint32_t inodes_per_group;
    uint32_t blocks_per_group;
    uint16_t inode_size;
    uint16_t desc_size;
    uint32_t incompat;
    uint32_t ro_compat;
    unsigned char *gdt;
    uint64_t gdt_bytes;
    unsigned char *block;
    int nodes;
    int data_blocks;
    int max_data;
} Ext4;

static int bad(const char *msg)
{
    fprintf(stderr, "%s\n", msg);
    return -1;
}

static int block_in_range(Ext4 *fs, uint64_t b)
{
    uint64_t off = 0;
    uint64_t end = 0;
    int outside = 0;

    if (fw_mul_u64(b, fs->block_size, &off) != 0
        || fw_add_u64(off, fs->block_size, &end) != 0) {
        return bad("block map out of range");
    }
    // # mutation-anchor: ext4-block-bound
    if (b < fs->first_data || b >= fs->blocks || end > fs->part_bytes) {
        outside = 1;
    }
    // # mutation-anchor: ext4-block-bound-end
    if (outside) {
        return bad("block map out of range");
    }
    if (fw_add_u64(fs->part_off, end, &end) != 0 || end > fs->image_size) {
        return bad("past end of image");
    }
    return 0;
}

static int read_block(Ext4 *fs, uint64_t b)
{
    uint64_t off = 0;
    uint64_t abs = 0;

    if (block_in_range(fs, b) != 0) {
        return -1;
    }
    if (fw_mul_u64(b, fs->block_size, &off) != 0
        || fw_add_u64(fs->part_off, off, &abs) != 0) {
        return bad("block map out of range");
    }
    if (fw_pread(fs->fd, fs->block, (size_t)fs->block_size, abs) != 0) {
        return bad("short read");
    }
    return 0;
}

static int note_data(Ext4 *fs, uint64_t n)
{
    if (n == 0 || n > (uint64_t)fs->max_data) {
        return bad("file is too large");
    }
    fs->data_blocks += (int)n;
    if (fs->data_blocks > fs->max_data) {
        return bad("file is too large");
    }
    return 0;
}

static int note_node(Ext4 *fs)
{
    fs->nodes++;
    if (fs->nodes > FW_EXT4_MAX_NODES) {
        return bad("block map out of range");
    }
    return 0;
}

static int extent_range(Ext4 *fs, uint64_t start, uint64_t len)
{
    uint64_t last = 0;

    if (len == 0 || fw_add_u64(start, len - 1, &last) != 0) {
        return bad("bad ext4");
    }
    if (block_in_range(fs, start) != 0 || block_in_range(fs, last) != 0) {
        return -1;
    }
    if (note_data(fs, len) != 0) {
        return -1;
    }
    return 0;
}

static int walk_extent(Ext4 *fs, const unsigned char *buf, size_t len, int depth)
{
    uint16_t magic = 0;
    uint16_t entries = 0;
    uint16_t max = 0;
    uint16_t eh_depth = 0;
    uint64_t bytes = 0;
    unsigned i;

    if (depth > FW_EXT4_MAX_DEPTH) {
        return bad("bad ext4");
    }
    if (len < 12 || fw_u16(buf, len, 0, &magic) != 0 || magic != EXT4_EXTENT_MAGIC) {
        return bad("bad ext4");
    }
    if (fw_u16(buf, len, 2, &entries) != 0
        || fw_u16(buf, len, 4, &max) != 0
        || fw_u16(buf, len, 6, &eh_depth) != 0) {
        return bad("bad ext4");
    }
    if (eh_depth != (uint16_t)depth || entries > max) {
        return bad("bad ext4");
    }
    if (fw_mul_u64(entries, 12, &bytes) != 0
        || fw_add_u64(bytes, 12, &bytes) != 0
        || bytes > len) {
        return bad("bad ext4");
    }
    if (depth == 0) {
        for (i = 0; i < entries; i++) {
            size_t at = 12u + (size_t)i * 12u;
            uint32_t lo = 0;
            uint16_t hi = 0;
            uint16_t elen = 0;
            uint64_t phys;
            uint64_t n;

            if (fw_u16(buf, len, at + 4, &elen) != 0
                || fw_u16(buf, len, at + 6, &hi) != 0
                || fw_u32(buf, len, at + 8, &lo) != 0) {
                return bad("bad ext4");
            }
            n = (uint64_t)(elen & 0x7fffu);
            phys = ((uint64_t)hi << 32) | lo;
            if (extent_range(fs, phys, n) != 0) {
                return -1;
            }
        }
        return 0;
    }
    if (note_node(fs) != 0) {
        return -1;
    }
    if (entries == 0) {
        return 0;
    }
    {
        /* The child read uses fs->block. Copy the index first so a later
         * sibling is not parsed out of that block. */
        uint64_t *leaves = calloc(entries, sizeof *leaves);
        unsigned n;

        if (!leaves) {
            return bad("bad ext4");
        }
        for (n = 0; n < entries; n++) {
            size_t at = 12u + (size_t)n * 12u;
            uint32_t lo = 0;
            uint16_t hi = 0;

            if (fw_u32(buf, len, at + 4, &lo) != 0 || fw_u16(buf, len, at + 8, &hi) != 0) {
                free(leaves);
                return bad("bad ext4");
            }
            leaves[n] = ((uint64_t)hi << 32) | lo;
            if (block_in_range(fs, leaves[n]) != 0) {
                free(leaves);
                return -1;
            }
        }
        for (n = 0; n < entries; n++) {
            if (read_block(fs, leaves[n]) != 0
                || walk_extent(fs, fs->block, (size_t)fs->block_size, depth - 1) != 0) {
                free(leaves);
                return -1;
            }
        }
        free(leaves);
    }
    return 0;
}

static int walk_indirect(Ext4 *fs, uint64_t blk, int level)
{
    uint64_t nptr;
    uint64_t i;
    uint32_t *saved = NULL;
    int rc = -1;

    if (level < 1 || note_node(fs) != 0) {
        return -1;
    }
    if (read_block(fs, blk) != 0) {
        return -1;
    }
    nptr = fs->block_size / 4u;
    if (level == 1) {
        for (i = 0; i < nptr; i++) {
            uint32_t ptr = 0;
            if (fw_u32(fs->block, (size_t)fs->block_size, (size_t)i * 4u, &ptr) != 0) {
                return bad("bad ext4");
            }
            if (ptr == 0) {
                continue;
            }
            if (block_in_range(fs, ptr) != 0 || note_data(fs, 1) != 0) {
                return -1;
            }
        }
        return 0;
    }
    saved = calloc((size_t)nptr, sizeof *saved);
    if (!saved) {
        return bad("bad ext4");
    }
    for (i = 0; i < nptr; i++) {
        uint32_t ptr = 0;
        if (fw_u32(fs->block, (size_t)fs->block_size, (size_t)i * 4u, &ptr) != 0) {
            bad("bad ext4");
            goto done;
        }
        saved[i] = ptr;
    }
    for (i = 0; i < nptr; i++) {
        if (saved[i] == 0) {
            continue;
        }
        if (block_in_range(fs, saved[i]) != 0) {
            goto done;
        }
        if (walk_indirect(fs, saved[i], level - 1) != 0) {
            goto done;
        }
    }
    rc = 0;
done:
    free(saved);
    return rc;
}

static int validate_map(Ext4 *fs, const unsigned char *ino)
{
    uint32_t flags = 0;
    int i;

    fs->nodes = 0;
    fs->data_blocks = 0;
    if (fw_u32(ino, fs->inode_size, 0x20, &flags) != 0) {
        return bad("bad ext4");
    }
    if (flags & EXT4_INLINE_DATA_FL) {
        return bad("inline data");
    }
    if (flags & EXT4_EXTENTS_FL) {
        uint16_t depth = 0;
        if (fs->inode_size < 0x28u + 12u) {
            return bad("bad ext4");
        }
        if (fw_u16(ino, fs->inode_size, 0x28u + 6u, &depth) != 0) {
            return bad("bad ext4");
        }
        return walk_extent(fs, ino + 0x28, 60, depth);
    }
    for (i = 0; i < 12; i++) {
        uint32_t ptr = 0;
        if (fw_u32(ino, fs->inode_size, 0x28u + (size_t)i * 4u, &ptr) != 0) {
            return bad("bad ext4");
        }
        if (ptr == 0) {
            continue;
        }
        if (block_in_range(fs, ptr) != 0 || note_data(fs, 1) != 0) {
            return -1;
        }
    }
    for (i = 0; i < 3; i++) {
        uint32_t ptr = 0;
        if (fw_u32(ino, fs->inode_size, 0x28u + (12u + (size_t)i) * 4u, &ptr) != 0) {
            return bad("bad ext4");
        }
        if (ptr == 0) {
            continue;
        }
        if (block_in_range(fs, ptr) != 0) {
            return -1;
        }
        if (walk_indirect(fs, ptr, i + 1) != 0) {
            return -1;
        }
    }
    return 0;
}

static int map_extent_logical(Ext4 *fs, const unsigned char *buf, size_t len,
    int depth, uint64_t logical, uint64_t *phys, int *hole)
{
    uint16_t magic = 0;
    uint16_t entries = 0;
    uint16_t max = 0;
    uint16_t eh_depth = 0;
    uint64_t bytes = 0;
    unsigned i;
    int found = 0;
    uint64_t child = 0;

    if (len < 12 || fw_u16(buf, len, 0, &magic) != 0 || magic != EXT4_EXTENT_MAGIC) {
        return bad("bad ext4");
    }
    if (fw_u16(buf, len, 2, &entries) != 0
        || fw_u16(buf, len, 4, &max) != 0
        || fw_u16(buf, len, 6, &eh_depth) != 0
        || eh_depth != (uint16_t)depth || entries > max) {
        return bad("bad ext4");
    }
    if (fw_mul_u64(entries, 12, &bytes) != 0
        || fw_add_u64(bytes, 12, &bytes) != 0
        || bytes > len) {
        return bad("bad ext4");
    }
    if (depth == 0) {
        for (i = 0; i < entries; i++) {
            size_t at = 12u + (size_t)i * 12u;
            uint32_t ee_block = 0;
            uint32_t lo = 0;
            uint16_t hi = 0;
            uint16_t elen = 0;
            uint64_t n;
            uint64_t start;
            uint64_t last;

            if (fw_u32(buf, len, at, &ee_block) != 0
                || fw_u16(buf, len, at + 4, &elen) != 0
                || fw_u16(buf, len, at + 6, &hi) != 0
                || fw_u32(buf, len, at + 8, &lo) != 0) {
                return bad("bad ext4");
            }
            n = (uint64_t)(elen & 0x7fffu);
            if (n == 0 || fw_add_u64(ee_block, n - 1, &last) != 0) {
                return bad("bad ext4");
            }
            if (logical < ee_block || logical > last) {
                continue;
            }
            start = ((uint64_t)hi << 32) | lo;
            if (fw_add_u64(start, logical - ee_block, phys) != 0) {
                return bad("bad ext4");
            }
            *hole = 0;
            return 0;
        }
        *hole = 1;
        *phys = 0;
        return 0;
    }
    for (i = 0; i < entries; i++) {
        size_t at = 12u + (size_t)i * 12u;
        uint32_t ei_block = 0;
        uint32_t lo = 0;
        uint16_t hi = 0;

        if (fw_u32(buf, len, at, &ei_block) != 0
            || fw_u32(buf, len, at + 4, &lo) != 0
            || fw_u16(buf, len, at + 8, &hi) != 0) {
            return bad("bad ext4");
        }
        if (logical < ei_block) {
            break;
        }
        child = ((uint64_t)hi << 32) | lo;
        found = 1;
    }
    if (!found) {
        return bad("bad ext4");
    }
    if (read_block(fs, child) != 0) {
        return -1;
    }
    return map_extent_logical(fs, fs->block, (size_t)fs->block_size, depth - 1,
        logical, phys, hole);
}

static int map_classic_logical(Ext4 *fs, const unsigned char *ino,
    uint64_t logical, uint64_t *phys, int *hole)
{
    uint64_t per = fs->block_size / 4u;
    uint64_t left = logical;
    uint32_t ptr = 0;
    int level;
    int slot;

    if (logical < 12) {
        if (fw_u32(ino, fs->inode_size, 0x28u + (size_t)logical * 4u, &ptr) != 0) {
            return bad("bad ext4");
        }
        if (ptr == 0) {
            *hole = 1;
            *phys = 0;
            return 0;
        }
        *hole = 0;
        *phys = ptr;
        return 0;
    }
    left = logical - 12;
    slot = 12;
    level = 1;
    while (level <= 3) {
        uint64_t span = 1;
        int d;
        for (d = 1; d < level; d++) {
            if (fw_mul_u64(span, per, &span) != 0) {
                return bad("bad ext4");
            }
        }
        if (left < span * per || level == 3) {
            break;
        }
        if (fw_mul_u64(span, per, &span) != 0 || left < span) {
            return bad("bad ext4");
        }
        left -= span;
        slot++;
        level++;
    }
    if (slot > 14) {
        return bad("bad ext4");
    }
    if (fw_u32(ino, fs->inode_size, 0x28u + (size_t)slot * 4u, &ptr) != 0) {
        return bad("bad ext4");
    }
    while (level > 0) {
        uint64_t span = 1;
        uint64_t index;
        int d;
        if (ptr == 0) {
            *hole = 1;
            *phys = 0;
            return 0;
        }
        for (d = 1; d < level; d++) {
            if (fw_mul_u64(span, per, &span) != 0) {
                return bad("bad ext4");
            }
        }
        index = left / span;
        left = left % span;
        if (index >= per) {
            return bad("bad ext4");
        }
        if (read_block(fs, ptr) != 0) {
            return -1;
        }
        if (fw_u32(fs->block, (size_t)fs->block_size, (size_t)index * 4u, &ptr) != 0) {
            return bad("bad ext4");
        }
        level--;
    }
    if (ptr == 0) {
        *hole = 1;
        *phys = 0;
        return 0;
    }
    *hole = 0;
    *phys = ptr;
    return 0;
}

static int read_logical(Ext4 *fs, const unsigned char *ino, uint64_t logical,
    unsigned char *out)
{
    uint32_t flags = 0;
    uint64_t phys = 0;
    int hole = 0;

    if (fw_u32(ino, fs->inode_size, 0x20, &flags) != 0) {
        return bad("bad ext4");
    }
    if (flags & EXT4_EXTENTS_FL) {
        uint16_t depth = 0;
        if (fw_u16(ino, fs->inode_size, 0x28u + 6u, &depth) != 0) {
            return bad("bad ext4");
        }
        if (map_extent_logical(fs, ino + 0x28, 60, depth, logical, &phys, &hole) != 0) {
            return -1;
        }
    } else if (map_classic_logical(fs, ino, logical, &phys, &hole) != 0) {
        return -1;
    }
    if (hole) {
        memset(out, 0, (size_t)fs->block_size);
        return 0;
    }
    if (read_block(fs, phys) != 0) {
        return -1;
    }
    memcpy(out, fs->block, (size_t)fs->block_size);
    return 0;
}

static int dir_find(Ext4 *fs, const unsigned char *ino, const char *name, uint32_t *out)
{
    uint64_t size = 0;
    uint32_t size_lo = 0;
    uint32_t size_hi = 0;
    uint64_t blocks;
    uint64_t logical;
    size_t nlen;
    unsigned char *buf;

    nlen = strlen(name);
    if (nlen == 0 || nlen > 255) {
        return bad("bad path");
    }
    if (fw_u32(ino, fs->inode_size, 4, &size_lo) != 0) {
        return bad("bad ext4");
    }
    size = size_lo;
    if ((fs->ro_compat & EXT4_FEATURE_RO_HUGE_FILE) && fs->inode_size >= 0x70) {
        if (fw_u32(ino, fs->inode_size, 0x6c, &size_hi) != 0) {
            return bad("bad ext4");
        }
        size |= (uint64_t)size_hi << 32;
    }
    if (size > FW_EXT4_FILE_CAP) {
        return bad("bad ext4");
    }
    if (validate_map(fs, ino) != 0) {
        return -1;
    }
    blocks = size / fs->block_size;
    if (size % fs->block_size) {
        blocks++;
    }
    buf = malloc((size_t)fs->block_size);
    if (!buf) {
        return bad("bad ext4");
    }
    for (logical = 0; logical < blocks; logical++) {
        size_t off = 0;
        if (read_logical(fs, ino, logical, buf) != 0) {
            free(buf);
            return -1;
        }
        while (off + 8 <= (size_t)fs->block_size) {
            uint32_t ent_ino = 0;
            uint16_t rec = 0;
            uint16_t name_len = 0;
            if (fw_u32(buf, (size_t)fs->block_size, off, &ent_ino) != 0
                || fw_u16(buf, (size_t)fs->block_size, off + 4, &rec) != 0) {
                free(buf);
                return bad("bad ext4");
            }
            if (rec < 8 || (rec & 3u) != 0 || off + rec > (size_t)fs->block_size) {
                free(buf);
                return bad("bad ext4");
            }
            if (fs->incompat & EXT4_FEATURE_INCOMPAT_FILETYPE) {
                name_len = buf[off + 6];
            } else if (fw_u16(buf, (size_t)fs->block_size, off + 6, &name_len) != 0) {
                free(buf);
                return bad("bad ext4");
            }
            if ((size_t)name_len > rec - 8u) {
                free(buf);
                return bad("bad ext4");
            }
            if (ent_ino != 0 && name_len == nlen
                && memcmp(buf + off + 8, name, nlen) == 0) {
                *out = ent_ino;
                free(buf);
                return 0;
            }
            off += rec;
        }
    }
    free(buf);
    return bad("path not found");
}

static int read_inode(Ext4 *fs, uint32_t ino, unsigned char *out)
{
    uint64_t group;
    uint64_t index;
    uint64_t gd;
    uint32_t lo = 0;
    uint32_t hi = 0;
    uint64_t itable;
    uint64_t table_off = 0;
    uint64_t ino_off = 0;
    uint64_t end = 0;
    uint64_t abs = 0;
    uint64_t blk;

    if (ino == 0 || ino > fs->inodes_count || fs->inodes_per_group == 0) {
        return bad("bad ext4");
    }
    group = (uint64_t)(ino - 1) / fs->inodes_per_group;
    index = (uint64_t)(ino - 1) % fs->inodes_per_group;
    if (fw_mul_u64(group, fs->desc_size, &gd) != 0 || gd + 8 > fs->gdt_bytes) {
        return bad("bad ext4");
    }
    if (fw_u32(fs->gdt, (size_t)fs->gdt_bytes, (size_t)gd + 8, &lo) != 0) {
        return bad("bad ext4");
    }
    if ((fs->incompat & EXT4_FEATURE_INCOMPAT_64BIT) && fs->desc_size >= 0x2c) {
        if (fw_u32(fs->gdt, (size_t)fs->gdt_bytes, (size_t)gd + 0x28, &hi) != 0) {
            return bad("bad ext4");
        }
    }
    itable = ((uint64_t)hi << 32) | lo;
    if (block_in_range(fs, itable) != 0) {
        return -1;
    }
    if (fw_mul_u64(itable, fs->block_size, &table_off) != 0
        || fw_mul_u64(index, fs->inode_size, &ino_off) != 0
        || fw_add_u64(table_off, ino_off, &ino_off) != 0
        || fw_add_u64(ino_off, fs->inode_size, &end) != 0
        || end > fs->part_bytes) {
        return bad("outside partition");
    }
    blk = ino_off / fs->block_size;
    if (block_in_range(fs, blk) != 0) {
        return -1;
    }
    if (fw_add_u64(fs->part_off, ino_off, &abs) != 0
        || fw_pread(fs->fd, out, fs->inode_size, abs) != 0) {
        return bad("short read");
    }
    return 0;
}

static int inode_mode(const unsigned char *ino, uint16_t *mode)
{
    return fw_u16(ino, 128, 0, mode);
}

static int check_dir_inode(Ext4 *fs, const unsigned char *ino)
{
    uint16_t mode = 0;
    uint32_t flags = 0;

    if (inode_mode(ino, &mode) != 0) {
        return bad("bad ext4");
    }
    if ((mode & 0170000) != 0040000) {
        return bad("not a directory");
    }
    if (fw_u32(ino, fs->inode_size, 0x20, &flags) != 0) {
        return bad("bad ext4");
    }
    if (flags & EXT4_INLINE_DATA_FL) {
        return bad("inline data");
    }
    if (flags & EXT4_INDEX_FL) {
        return bad("unsupported directory index");
    }
    return 0;
}

static uint64_t inode_size(Ext4 *fs, const unsigned char *ino)
{
    uint32_t lo = 0;
    uint32_t hi = 0;
    uint64_t size;

    if (fw_u32(ino, fs->inode_size, 4, &lo) != 0) {
        return UINT64_MAX;
    }
    size = lo;
    if ((fs->ro_compat & EXT4_FEATURE_RO_HUGE_FILE) && fs->inode_size >= 0x70) {
        if (fw_u32(ino, fs->inode_size, 0x6c, &hi) != 0) {
            return UINT64_MAX;
        }
        size |= (uint64_t)hi << 32;
    }
    return size;
}

static int load_super(Ext4 *fs)
{
    unsigned char sb[1024];
    uint64_t sb_off = 0;
    uint64_t sb_end = 0;
    uint64_t gdt_off = 0;
    uint64_t gdt_end = 0;
    uint64_t gdt_abs = 0;
    uint16_t magic = 0;
    uint32_t logb = 0;
    uint32_t logc = 0;
    uint32_t blocks_lo = 0;
    uint32_t blocks_hi = 0;
    uint32_t first = 0;
    uint32_t rev = 0;
    uint64_t groups;
    uint64_t fs_bytes = 0;
    uint64_t fs_end = 0;
    int power;

    if (fw_add_u64(fs->part_off, 1024, &sb_off) != 0
        || fw_add_u64(sb_off, 1024, &sb_end) != 0
        || sb_end > fs->image_size) {
        return bad("past end of image");
    }
    if (fs->part_bytes < 2048 || sb_end - fs->part_off > fs->part_bytes) {
        return bad("outside partition");
    }
    if (fw_pread(fs->fd, sb, sizeof sb, sb_off) != 0) {
        return bad("short read");
    }
    if (fw_u16(sb, sizeof sb, 0x38, &magic) != 0 || magic != EXT4_SUPER_MAGIC) {
        return bad("bad ext4");
    }
    if (fw_u32(sb, sizeof sb, 0, &fs->inodes_count) != 0
        || fw_u32(sb, sizeof sb, 4, &blocks_lo) != 0
        || fw_u32(sb, sizeof sb, 0x14, &first) != 0
        || fw_u32(sb, sizeof sb, 0x18, &logb) != 0
        || fw_u32(sb, sizeof sb, 0x1c, &logc) != 0
        || fw_u32(sb, sizeof sb, 0x20, &fs->blocks_per_group) != 0
        || fw_u32(sb, sizeof sb, 0x28, &fs->inodes_per_group) != 0
        || fw_u32(sb, sizeof sb, 0x4c, &rev) != 0
        || fw_u32(sb, sizeof sb, 0x60, &fs->incompat) != 0
        || fw_u32(sb, sizeof sb, 0x64, &fs->ro_compat) != 0) {
        return bad("bad ext4");
    }
    if (logb > 6 || logc != logb) {
        return bad("bad ext4");
    }
    if (fs->incompat & EXT4_FEATURE_INCOMPAT_META_BG) {
        return bad("bad ext4");
    }
    fs->block_size = 1024ull << logb;
    fs->blocks = blocks_lo;
    if (fs->incompat & EXT4_FEATURE_INCOMPAT_64BIT) {
        if (fw_u32(sb, sizeof sb, 0x150, &blocks_hi) != 0) {
            return bad("bad ext4");
        }
        fs->blocks |= (uint64_t)blocks_hi << 32;
    }
    fs->first_data = first;
    if (fs->blocks == 0 || fs->blocks_per_group == 0 || fs->inodes_per_group == 0) {
        return bad("bad ext4");
    }
    if (fw_mul_u64(fs->blocks, fs->block_size, &fs_bytes) != 0
        || fw_add_u64(fs->part_off, fs_bytes, &fs_end) != 0) {
        return bad("bad ext4");
    }
    if (fs_end > fs->image_size) {
        return bad("past end of image");
    }
    if (fs_bytes > fs->part_bytes) {
        return bad("ext4 exceeds partition");
    }
    if (rev == 0) {
        fs->inode_size = 128;
        fs->desc_size = 32;
    } else {
        uint16_t isize = 0;
        if (fw_u16(sb, sizeof sb, 0x58, &isize) != 0 || isize < 128) {
            return bad("bad ext4");
        }
        fs->inode_size = isize;
        fs->desc_size = 32;
        if (fs->incompat & EXT4_FEATURE_INCOMPAT_64BIT) {
            uint16_t dsize = 0;
            if (fw_u16(sb, sizeof sb, 0xfe, &dsize) != 0 || dsize < 64) {
                return bad("bad ext4");
            }
            fs->desc_size = dsize;
        }
    }
    if (fs->inode_size > fs->block_size || (fs->inode_size & (fs->inode_size - 1u)) != 0) {
        return bad("bad ext4");
    }
    power = fs->desc_size;
    if (power == 0 || (power & (power - 1)) != 0 || fs->desc_size > 1024) {
        return bad("bad ext4");
    }
    if (fw_add_u64(fs->blocks, (uint64_t)fs->blocks_per_group - 1ull, &groups) != 0) {
        return bad("bad ext4");
    }
    groups /= fs->blocks_per_group;
    if (groups == 0 || fw_mul_u64(groups, fs->desc_size, &fs->gdt_bytes) != 0
        || fs->gdt_bytes == 0 || fs->gdt_bytes > 1024ull * 1024ull) {
        return bad("bad ext4");
    }
    {
        uint64_t gdt_blk = 0;
        if (fw_add_u64(fs->first_data, 1, &gdt_blk) != 0
            || fw_mul_u64(gdt_blk, fs->block_size, &gdt_off) != 0) {
            return bad("bad ext4");
        }
    }
    if (fw_add_u64(gdt_off, fs->gdt_bytes, &gdt_end) != 0 || gdt_end > fs->part_bytes) {
        return bad("outside partition");
    }
    if (fw_add_u64(fs->part_off, gdt_end, &gdt_end) != 0 || gdt_end > fs->image_size) {
        return bad("past end of image");
    }
    fs->gdt = malloc((size_t)fs->gdt_bytes);
    if (!fs->gdt) {
        return bad("bad ext4");
    }
    if (fw_add_u64(fs->part_off, gdt_off, &gdt_abs) != 0
        || fw_pread(fs->fd, fs->gdt, (size_t)fs->gdt_bytes, gdt_abs) != 0) {
        return bad("short read");
    }
    (void)EXT4_FEATURE_INCOMPAT_EXTENTS;
    return 0;
}

static int component_ok(const char *s, size_t n)
{
    if (n == 0 || n > 255) {
        return 0;
    }
    if (n == 1 && s[0] == '.') {
        return 0;
    }
    if (n == 2 && s[0] == '.' && s[1] == '.') {
        return 0;
    }
    return 1;
}

static int lookup_path(Ext4 *fs, const char *path, unsigned char *ino)
{
    const char *p;
    uint32_t cur = 2;

    if (!path || path[0] != '/') {
        return bad("bad path");
    }
    if (read_inode(fs, cur, ino) != 0) {
        return -1;
    }
    p = path + 1;
    if (*p == '\0') {
        return 0;
    }
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t n = slash ? (size_t)(slash - p) : strlen(p);
        char name[256];
        uint32_t next = 0;

        if (!component_ok(p, n)) {
            return bad("bad path");
        }
        memcpy(name, p, n);
        name[n] = '\0';
        if (check_dir_inode(fs, ino) != 0) {
            return -1;
        }
        if (dir_find(fs, ino, name, &next) != 0) {
            return -1;
        }
        if (read_inode(fs, next, ino) != 0) {
            return -1;
        }
        p += n;
        if (*p == '/') {
            p++;
            if (*p == '\0') {
                return bad("bad path");
            }
        }
    }
    return 0;
}

int fw_cmd_ext4map(const char *path, uint64_t start_sec, uint64_t count_sec,
    const char *inode_path)
{
    Ext4 fs;
    unsigned char *ino = NULL;
    uint16_t mode = 0;
    uint32_t flags = 0;
    uint64_t size;
    int rc = 1;

    memset(&fs, 0, sizeof fs);
    fs.fd = -1;
    fs.fd = fw_open_reg(path, &fs.image_size);
    if (fs.fd < 0) {
        return 1;
    }
    if (fw_mul_u64(start_sec, 512, &fs.part_off) != 0
        || fw_mul_u64(count_sec, 512, &fs.part_bytes) != 0) {
        bad("bad ext4");
        goto out;
    }
    if (load_super(&fs) != 0) {
        goto out;
    }
    fs.block = malloc((size_t)fs.block_size);
    ino = malloc(fs.inode_size);
    if (!fs.block || !ino) {
        bad("bad ext4");
        goto out;
    }
    if (fs.block_size == 0 || FW_EXT4_FILE_CAP / fs.block_size == 0) {
        bad("bad ext4");
        goto out;
    }
    fs.max_data = (int)(FW_EXT4_FILE_CAP / fs.block_size);
    if (lookup_path(&fs, inode_path, ino) != 0) {
        goto out;
    }
    if (fw_u32(ino, fs.inode_size, 0x20, &flags) != 0) {
        bad("bad ext4");
        goto out;
    }
    if (flags & EXT4_INLINE_DATA_FL) {
        bad("inline data");
        goto out;
    }
    if (inode_mode(ino, &mode) != 0) {
        bad("bad ext4");
        goto out;
    }
    // # mutation-anchor: ext4-regular
    if ((mode & 0170000) != 0100000) {
        bad("not a regular file");
        goto out;
    }
    // # mutation-anchor: ext4-regular-end
    (void)mode;
    size = inode_size(&fs, ino);
    if (size == UINT64_MAX) {
        bad("bad ext4");
        goto out;
    }
    // # mutation-anchor: ext4-file-cap
    if (size > FW_EXT4_FILE_CAP) {
        bad("file is too large");
        goto out;
    }
    // # mutation-anchor: ext4-file-cap-end
    if (validate_map(&fs, ino) != 0) {
        goto out;
    }
    rc = 0;
out:
    free(ino);
    free(fs.block);
    free(fs.gdt);
    if (fs.fd >= 0) {
        close(fs.fd);
    }
    return rc;
}
