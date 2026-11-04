#include "fw.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

int fw_u16(const unsigned char *p, size_t n, size_t off, uint16_t *out)
{
    if (off > n || n - off < 2) {
        return -1;
    }
    *out = (uint16_t)p[off] | ((uint16_t)p[off + 1] << 8);
    return 0;
}

int fw_u32(const unsigned char *p, size_t n, size_t off, uint32_t *out)
{
    if (off > n || n - off < 4) {
        return -1;
    }
    *out = (uint32_t)p[off]
        | ((uint32_t)p[off + 1] << 8)
        | ((uint32_t)p[off + 2] << 16)
        | ((uint32_t)p[off + 3] << 24);
    return 0;
}

int fw_add_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a > UINT64_MAX - b) {
        return -1;
    }
    *out = a + b;
    return 0;
}

int fw_mul_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a != 0 && b > UINT64_MAX / a) {
        return -1;
    }
    *out = a * b;
    return 0;
}

int fw_open_reg(const char *path, uint64_t *size)
{
    struct stat st;
    int fd;

    // # mutation-anchor: fw-open-nofollow
    fd = open(path, O_RDONLY | O_NOFOLLOW);
    // # mutation-anchor: fw-open-nofollow-end
    if (fd < 0) {
        fprintf(stderr, "open failed\n");
        return -1;
    }
    // # mutation-anchor: fw-open-isreg
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        // # mutation-anchor: fw-open-isreg-end
        fprintf(stderr, "not a regular file\n");
        close(fd);
        return -1;
    }
    *size = (uint64_t)st.st_size;
    return fd;
}

int fw_pread(int fd, void *buf, size_t n, uint64_t off)
{
    unsigned char *p = buf;
    size_t got = 0;

    if (n > UINT64_MAX - off) {
        return -1;
    }
    while (got < n) {
        ssize_t r = pread(fd, p + got, n - got, (off_t)(off + got));
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (r == 0) {
            return -1;
        }
        got += (size_t)r;
    }
    return 0;
}

int fw_slurp(const char *path, unsigned char **out, size_t *len, size_t cap)
{
    uint64_t size = 0;
    unsigned char *buf;
    int fd;

    *out = NULL;
    *len = 0;
    fd = fw_open_reg(path, &size);
    if (fd < 0) {
        return -1;
    }
    if (size > cap) {
        fprintf(stderr, "file is too large\n");
        close(fd);
        return -1;
    }
    buf = malloc(size ? (size_t)size : 1);
    if (!buf) {
        close(fd);
        return -1;
    }
    if (size > 0 && fw_pread(fd, buf, (size_t)size, 0) != 0) {
        fprintf(stderr, "short read\n");
        free(buf);
        close(fd);
        return -1;
    }
    close(fd);
    *out = buf;
    *len = (size_t)size;
    return 0;
}
