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

int fw_u16(const unsigned char *p, size_t n, size_t off, uint16_t *out);
int fw_u32(const unsigned char *p, size_t n, size_t off, uint32_t *out);
int fw_add_u64(uint64_t a, uint64_t b, uint64_t *out);
int fw_mul_u64(uint64_t a, uint64_t b, uint64_t *out);
int fw_open_reg(const char *path, uint64_t *size);
int fw_pread(int fd, void *buf, size_t n, uint64_t off);
int fw_slurp(const char *path, unsigned char **out, size_t *len, size_t cap);

int fw_cmd_mbr(const char *path);
int fw_cmd_fat(const char *img, const char *want);
int fw_cmd_scriptbin(const char *path, const char *section, const char *key);
int fw_cmd_gsl(const char *path, const char *variant, const char *out_path, int do_list);

#endif
