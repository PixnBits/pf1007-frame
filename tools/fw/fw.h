#ifndef FW_TOOL_H
#define FW_TOOL_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif

#include <stddef.h>
#include <stdint.h>

/* 4 primaries + one logical and one EBR sector per chain step. */
#define FW_PART_MAX 136
#define FW_KIND_DATA 0
#define FW_KIND_EXT 1
#define FW_KIND_EBR 2

typedef struct {
    uint32_t start;
    uint32_t count;
    unsigned type;
    int clamped;
    int number;
    int logical;
    int kind;
} FwPart;

int fw_u16(const unsigned char *p, size_t n, size_t off, uint16_t *out);
int fw_u32(const unsigned char *p, size_t n, size_t off, uint32_t *out);
int fw_add_u64(uint64_t a, uint64_t b, uint64_t *out);
int fw_mul_u64(uint64_t a, uint64_t b, uint64_t *out);
int fw_open_reg(const char *path, uint64_t *size);
int fw_pread(int fd, void *buf, size_t n, uint64_t off);
int fw_slurp(const char *path, unsigned char **out, size_t *len, size_t cap);

int fw_mbr_scan(const char *path, FwPart *parts, int cap, int *nparts, uint64_t *img_size);
int fw_cmd_mbr(const char *path);
int fw_cmd_fat(const char *img, const char *want, int window,
    uint64_t start_sec, uint64_t count_sec);
int fw_script_lookup(const unsigned char *buf, size_t len,
    const char *section, const char *key, char *out, size_t cap, size_t *n);
int fw_cmd_scriptbin(const char *path, const char *section, const char *key);
int fw_cmd_gsl(const char *path, const char *variant, const char *out_path, int do_list);
int fw_cmd_ext4(const char *path, uint64_t start_sec, uint64_t count_sec);
int fw_cmd_ext4map(const char *path, uint64_t start_sec, uint64_t count_sec,
    const char *inode_path);
int fw_cmd_bootpkg(const char *path, int has_off, uint64_t offset);

#endif
