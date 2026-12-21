#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "state.h"

#include "manifest.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mbedtls/sha256.h"

enum { PF_UPD_COUNT_MAX = 1000000, PF_UPD_PATH_MAX = 512, PF_UPD_MANIFEST_CAP = 4096 };

static int parse_u64(const char *s, size_t n, uint64_t *out, uint64_t max) {
    uint64_t v = 0;
    size_t i;
    if (!s || n == 0 || !out) return -1;
    if (s[0] == '0' && n != 1) return -1;
    for (i = 0; i < n; i++) {
        unsigned d;
        if (s[i] < '0' || s[i] > '9') return -1;
        d = (unsigned)(s[i] - '0');
        if (v > max / 10ull || (v == max / 10ull && (uint64_t)d > max % 10ull)) return -1;
        v = v * 10ull + d;
    }
    *out = v;
    return 0;
}

static int join2(char *dst, size_t n, const char *dir, const char *name) {
    int k;
    if (!dst || n < 2 || !dir || !dir[0] || !name || !name[0] || strchr(name, '/')) return -1;
    if (strlen(dir) + 1 + strlen(name) + 1 > n) return -1;
    k = snprintf(dst, n, "%s/%s", dir, name);
    if (k < 0 || (size_t)k >= n) return -1;
    return 0;
}

int pf_upd_open_reg(const char *path, int *missing) {
    struct stat st;
    int fd, fl;
    if (missing) *missing = 0;
    if (!path || !path[0]) return -1;
    /* mutation-anchor: nonreg-open */
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    /* mutation-anchor: nonreg-open-end */
    if (fd < 0) {
        if (missing && errno == ENOENT) *missing = 1;
        return -1;
    }
    /* mutation-anchor: nonreg-isreg */
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        close(fd);
        return -1;
    }
    /* mutation-anchor: nonreg-isreg-end */
    fl = fcntl(fd, F_GETFL);
    if (fl < 0 || fcntl(fd, F_SETFL, fl & ~O_NONBLOCK) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int pf_upd_read_reg(const char *path, unsigned char *buf, size_t cap, size_t *n, int *missing) {
    struct stat st;
    size_t got = 0;
    int fd;
    if (n) *n = 0;
    if (missing) *missing = 0;
    fd = pf_upd_open_reg(path, missing);
    if (fd < 0) return (missing && *missing) ? 0 : -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uint64_t)st.st_size > (uint64_t)cap) {
        close(fd);
        return -1;
    }
    while (got < (size_t)st.st_size) {
        ssize_t r = read(fd, buf + got, (size_t)st.st_size - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got != (size_t)st.st_size) return -1;
    if (n) *n = got;
    return 0;
}

static int read_reg(const char *path, unsigned char *buf, size_t cap, size_t *n, int *missing) {
    return pf_upd_read_reg(path, buf, cap, n, missing);
}

static int one_line(const unsigned char *buf, size_t n, const char **a, size_t *an) {
    if (n < 2 || buf[n - 1] != '\n') return -1;
    if (memchr(buf, '\r', n) || memchr(buf, '\0', n - 1) || memchr(buf, '\n', n - 1)) return -1;
    *a = (const char *)buf;
    *an = n - 1;
    return *an ? 0 : -1;
}

static int two_lines(const unsigned char *buf, size_t n, const char **a, size_t *an, const char **b,
                     size_t *bn) {
    const unsigned char *nl;
    if (n < 4 || memchr(buf, '\r', n)) return -1;
    nl = memchr(buf, '\n', n);
    if (!nl || nl == buf) return -1;
    *a = (const char *)buf;
    *an = (size_t)(nl - buf);
    *b = (const char *)nl + 1;
    *bn = n - (*an + 1);
    if (*bn < 2 || (*b)[*bn - 1] != '\n') return -1;
    *bn -= 1;
    if (*bn == 0 || memchr(*b, '\n', *bn) || memchr(buf, '\0', n)) return -1;
    return 0;
}

static int load_u64_file(const char *path, int pair, uint64_t *a, uint64_t *b, uint64_t amax,
                         uint64_t bmax) {
    unsigned char buf[128];
    size_t n = 0;
    int missing = 0;
    const char *as, *bs;
    size_t an, bn;
    if (read_reg(path, buf, sizeof buf - 1, &n, &missing) != 0) return -1;
    if (missing) {
        *a = 0;
        if (pair) *b = 0;
        return 0;
    }
    if (pair) {
        if (two_lines(buf, n, &as, &an, &bs, &bn) != 0) return -1;
        if (parse_u64(as, an, a, amax) != 0 || parse_u64(bs, bn, b, bmax) != 0) return -1;
        return 0;
    }
    if (one_line(buf, n, &as, &an) != 0 || parse_u64(as, an, a, amax) != 0) return -1;
    return 0;
}

static int hex_ok(const char *s, size_t n) {
    size_t i;
    if (n != 64) return 0;
    for (i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

static int load_rejected(const char *path, char *hex) {
    unsigned char buf[80];
    size_t n = 0;
    int missing = 0;
    hex[0] = 0;
    if (read_reg(path, buf, sizeof buf - 1, &n, &missing) != 0) return -1;
    if (missing) return 0;
    if (n != 65 || buf[64] != '\n' || memchr(buf, '\r', n) || memchr(buf, '\0', 64)) return -1;
    if (!hex_ok((const char *)buf, 64)) return -1;
    memcpy(hex, buf, 64);
    hex[64] = 0;
    return 0;
}

static int load_marker(const char *path, int *present, size_t cap) {
    unsigned char buf[64];
    size_t n = 0;
    int missing = 0;
    if (cap > sizeof buf) cap = sizeof buf;
    if (read_reg(path, buf, cap, &n, &missing) != 0) return -1;
    *present = missing ? 0 : 1;
    return 0;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int parse_hex32(const char *s, unsigned char out[32]) {
    size_t i;
    for (i = 0; i < 32; i++) {
        int hi = hex_nibble(s[i * 2]);
        int lo = hex_nibble(s[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    return 0;
}

static void hex32(const unsigned char dig[32], char out[65]) {
    static const char *hexd = "0123456789abcdef";
    size_t i;
    for (i = 0; i < 32; i++) {
        out[i * 2] = hexd[dig[i] >> 4];
        out[i * 2 + 1] = hexd[dig[i] & 0x0f];
    }
    out[64] = 0;
}

/* 0 missing, 1 canonical build, 2 present but not a build, -1 hard I/O.
   Oversize, non-regular, and non-canonical text are 2 so a bad notice
   does not wedge load. */
static int load_canon_u32(const char *path, uint32_t *out) {
    unsigned char buf[32];
    size_t n = 0;
    int missing = 0;
    const char *as;
    size_t an;
    uint64_t v = 0;
    *out = 0;
    if (read_reg(path, buf, 16, &n, &missing) != 0) return 2;
    if (missing) return 0;
    if (one_line(buf, n, &as, &an) != 0 || parse_u64(as, an, &v, 0xffffffffull) != 0) return 2;
    *out = (uint32_t)v;
    return 1;
}

/* Old one-number files count as 0 for an unknown hash. */
static int load_attempts(const char *path, int *count, unsigned char sha[32], int *have) {
    unsigned char buf[96];
    size_t n = 0, i;
    int missing = 0;
    const char *as;
    size_t an;
    uint64_t v = 0;
    *count = 0;
    *have = 0;
    memset(sha, 0, 32);
    if (read_reg(path, buf, sizeof buf - 1, &n, &missing) != 0) return -1;
    if (missing) return 0;
    if (one_line(buf, n, &as, &an) != 0) return -1;
    for (i = 0; i < an; i++) {
        if (as[i] == ' ') break;
    }
    if (i == an) {
        if (parse_u64(as, an, &v, PF_UPD_COUNT_MAX) != 0) return -1;
        return 0;
    }
    if (parse_u64(as, i, &v, PF_UPD_COUNT_MAX) != 0) return -1;
    if (an != i + 1 + 64 || !hex_ok(as + i + 1, 64)) return -1;
    if (parse_hex32(as + i + 1, sha) != 0) return -1;
    *count = (int)v;
    *have = 1;
    return 0;
}

static int load_manifest_sha(const char *path, unsigned char dig[32], int *have) {
    unsigned char buf[PF_UPD_MANIFEST_CAP];
    size_t n = 0;
    int missing = 0;
    *have = 0;
    memset(dig, 0, 32);
    if (read_reg(path, buf, sizeof buf, &n, &missing) != 0) return -1;
    if (missing) return 0;
    if (mbedtls_sha256(buf, n, dig, 0) != 0) return -1;
    *have = 1;
    return 0;
}

static int load_build(const char *path, uint32_t *out) {
    unsigned char buf[4096];
    size_t n = 0, i = 0;
    int missing = 0, seen = 0;
    uint32_t val = 0;
    *out = 0;
    if (!path || !path[0]) return 0;
    if (read_reg(path, buf, sizeof buf, &n, &missing) != 0) return -1;
    if (missing) return 0;
    if (memchr(buf, '\r', n)) return -1;
    while (i < n) {
        size_t start = i, len;
        const char *line;
        while (i < n && buf[i] != '\n') i++;
        len = i - start;
        line = (const char *)buf + start;
        if (i < n && buf[i] == '\n') i++;
        if (len >= 13 && memcmp(line, "PF_BUILD_NUM=", 13) == 0) {
            uint64_t v = 0;
            if (seen) return -1;
            if (parse_u64(line + 13, len - 13, &v, 0xffffffffull) != 0) return -1;
            val = (uint32_t)v;
            seen = 1;
        }
    }
    *out = val;
    return 0;
}

/* Dotted version: 2 to 4 components, digits only, no leading zero. */
static int version_dotted(const char *s, size_t n) {
    size_t i = 0, clen = 0, start = 0;
    int dots = 0;
    if (n < 3 || n > 32) return 0;
    if (s[0] == '.' || s[n - 1] == '.') return 0;
    for (i = 0; i < n; i++) {
        char c = s[i];
        if (c == '.') {
            if (clen == 0 || (clen > 1 && s[start] == '0')) return 0;
            dots++;
            if (dots > 3) return 0;
            clen = 0;
            start = i + 1;
            continue;
        }
        if (c < '0' || c > '9') return 0;
        clen++;
        if (clen > 10) return 0;
    }
    if (dots < 1 || clen == 0 || (clen > 1 && s[start] == '0')) return 0;
    return 1;
}

int pf_upd_build_file_read(const char *path, char *ver, size_t nver, uint32_t *build) {
    unsigned char buf[4096];
    size_t n = 0, i = 0;
    int missing = 0, seen_b = 0, seen_v = 0, bad_ver = 0;
    uint32_t val = 0;
    if (ver && nver) ver[0] = 0;
    if (build) *build = 0;
    if (!path || !path[0]) return 0;
    if (read_reg(path, buf, sizeof buf, &n, &missing) != 0) return -1;
    if (missing) return 0;
    if (memchr(buf, '\r', n)) return -1;
    while (i < n) {
        size_t start = i, len;
        const char *line;
        while (i < n && buf[i] != '\n') i++;
        len = i - start;
        line = (const char *)buf + start;
        if (i < n && buf[i] == '\n') i++;
        if (len >= 13 && memcmp(line, "PF_BUILD_NUM=", 13) == 0) {
            uint64_t v = 0;
            if (seen_b) return -1;
            if (parse_u64(line + 13, len - 13, &v, 0xffffffffull) != 0) return -1;
            val = (uint32_t)v;
            seen_b = 1;
        } else if (len >= 11 && memcmp(line, "PF_VERSION=", 11) == 0) {
            size_t vn = len - 11;
            if (seen_v) return -1;
            seen_v = 1;
            if (!ver || nver < 2 || !version_dotted(line + 11, vn) || vn >= nver) {
                bad_ver = 1;
            } else {
                memcpy(ver, line + 11, vn);
                ver[vn] = 0;
            }
        }
    }
    if (build) *build = val;
    if (bad_ver && ver && nver) ver[0] = 0;
    return 0;
}

int pf_upd_state_load(const pf_upd_state_paths *p, pf_upd_state *out) {
    pf_upd_state tmp;
    char path[PF_UPD_PATH_MAX];
    uint64_t a = 0, b = 0;
    int present = 0;
    if (!out || !p || !p->update_dir || !p->update_dir[0] || !p->floor_dir || !p->floor_dir[0])
        return -1;
    memset(&tmp, 0, sizeof tmp);
    if (join2(path, sizeof path, p->update_dir, "last_check") != 0) return -1;
    if (load_u64_file(path, 1, &a, &b, (uint64_t)INT64_MAX, (uint64_t)INT64_MAX) != 0) return -1;
    tmp.last_check_wall = (int64_t)a;
    tmp.last_ok_wall = (int64_t)b;
    if (join2(path, sizeof path, p->update_dir, "backoff") != 0) return -1;
    a = 0;
    b = 0;
    if (load_u64_file(path, 1, &a, &b, PF_UPD_COUNT_MAX, (uint64_t)INT64_MAX) != 0) return -1;
    tmp.fail_count = (int)a;
    tmp.next_check_mono = (int64_t)b;
    if (join2(path, sizeof path, p->update_dir, "apply.attempts") != 0) return -1;
    if (load_attempts(path, &tmp.apply_attempts, tmp.attempts_sha, &tmp.have_attempts_sha) != 0)
        return -1;
    if (join2(path, sizeof path, p->update_dir, "rejected") != 0) return -1;
    if (load_rejected(path, tmp.rejected_hex) != 0) return -1;
    {
        uint32_t notice = 0, ack = 0;
        int nr, ar;
        if (join2(path, sizeof path, p->floor_dir, "rollback_notice") != 0) return -1;
        nr = load_canon_u32(path, &notice);
        if (nr < 0) return -1;
        if (join2(path, sizeof path, p->update_dir, "rollback_ack") != 0) return -1;
        ar = load_canon_u32(path, &ack);
        if (ar < 0) return -1;
        if (nr == 1) {
            tmp.have_rollback_build = 1;
            tmp.rollback_build = notice;
            tmp.rollback_notice = !(ar == 1 && ack == notice);
        }
    }
    if (join2(path, sizeof path, p->floor_dir, "update.floor") != 0) return -1;
    a = 0;
    if (load_u64_file(path, 0, &a, NULL, 0xffffffffull, 0) != 0) return -1;
    tmp.floor = (uint32_t)a;
    if (join2(path, sizeof path, p->floor_dir, "bad_build") != 0) return -1;
    a = 0;
    if (load_u64_file(path, 0, &a, NULL, 0xffffffffull, 0) != 0) return -1;
    tmp.bad_build = (uint32_t)a;
    if (join2(path, sizeof path, p->floor_dir, "update.issued_at") != 0) return -1;
    a = 0;
    if (load_u64_file(path, 0, &a, NULL, PF_UPD_ISSUED_MAX, 0) != 0) return -1;
    tmp.issued_at = a;
    if (load_build(p->build_file, &tmp.running_build) != 0) return -1;
    {
        char staged[PF_UPD_PATH_MAX];
        struct stat stg;
        if (join2(staged, sizeof staged, p->update_dir, "staged") != 0) return -1;
        if (lstat(staged, &stg) == 0 && !S_ISDIR(stg.st_mode)) return -1;
        if (join2(path, sizeof path, staged, "READY") != 0) return -1;
        if (load_marker(path, &present, 64) != 0) return -1;
        tmp.staged_ready = present;
        if (join2(path, sizeof path, staged, "update-manifest.txt") != 0) return -1;
        if (load_manifest_sha(path, tmp.staged_manifest_sha, &tmp.have_manifest_sha) != 0)
            return -1;
    }
    *out = tmp;
    return 0;
}

int pf_upd_write_atomic(const char *dir, const char *name, const void *data, size_t n) {
    char leaf[80];
    struct stat st;
    int dfd = -1, fd = -1, tries;
    size_t off = 0;
    int kn;
    if (!dir || !dir[0] || !name || !name[0] || strchr(name, '/') || (n > 0 && !data)) return -1;
    kn = snprintf(leaf, sizeof leaf, ".%s.tmp", name);
    if (kn < 0 || (size_t)kn >= sizeof leaf) return -1;
    dfd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0) return -1;
    if (fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) {
            close(dfd);
            return -1;
        }
    } else if (errno != ENOENT) {
        close(dfd);
        return -1;
    }
    for (tries = 0; tries < 2; tries++) {
        /* mutation-anchor: write-atomic-nofollow */
        fd = openat(dfd, leaf, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
        /* mutation-anchor: write-atomic-nofollow-end */
        if (fd >= 0) break;
        if (errno != EEXIST) {
            close(dfd);
            return -1;
        }
        /* A regular leftover may be replaced once. A symlink fails closed.
           That check runs only after EEXIST, so dropping O_EXCL|O_NOFOLLOW
           follows the temp symlink instead of landing here. */
        if (fstatat(dfd, leaf, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode)) {
            close(dfd);
            return -1;
        }
        if (unlinkat(dfd, leaf, 0) != 0) {
            close(dfd);
            return -1;
        }
    }
    if (fd < 0) {
        close(dfd);
        return -1;
    }
    if (fchmod(fd, 0644) != 0) {
        close(fd);
        unlinkat(dfd, leaf, 0);
        close(dfd);
        return -1;
    }
    while (off < n) {
        ssize_t w = write(fd, (const unsigned char *)data + off, n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlinkat(dfd, leaf, 0);
            close(dfd);
            return -1;
        }
        off += (size_t)w;
    }
    if (fsync(fd) != 0 || close(fd) != 0) {
        unlinkat(dfd, leaf, 0);
        close(dfd);
        return -1;
    }
    fd = -1;
    if (fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) {
            unlinkat(dfd, leaf, 0);
            close(dfd);
            return -1;
        }
    } else if (errno != ENOENT) {
        unlinkat(dfd, leaf, 0);
        close(dfd);
        return -1;
    }
    if (renameat(dfd, leaf, dfd, name) != 0) {
        unlinkat(dfd, leaf, 0);
        close(dfd);
        return -1;
    }
    if (fsync(dfd) != 0) {
        close(dfd);
        return -1;
    }
    return close(dfd) == 0 ? 0 : -1;
}

static int write_atomic(const char *dir, const char *name, const void *data, size_t n) {
    return pf_upd_write_atomic(dir, name, data, n);
}

static int remove_reg(const char *dir, const char *name) {
    struct stat st;
    int dfd;
    if (!dir || !name || strchr(name, '/')) return -1;
    dfd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0) return -1;
    if (fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        int e = errno;
        close(dfd);
        return e == ENOENT ? 0 : -1;
    }
    if (!S_ISREG(st.st_mode)) {
        close(dfd);
        return -1;
    }
    if (unlinkat(dfd, name, 0) != 0 && errno != ENOENT) {
        close(dfd);
        return -1;
    }
    if (fsync(dfd) != 0) {
        close(dfd);
        return -1;
    }
    return close(dfd) == 0 ? 0 : -1;
}

static int fmt_num(char *dst, size_t n, uint64_t v) {
    int k = snprintf(dst, n, "%llu\n", (unsigned long long)v);
    if (k < 0 || (size_t)k >= n) return -1;
    return k;
}

int pf_upd_state_save(const pf_upd_state_paths *p, const pf_upd_state *in) {
    char buf[160];
    int n;
    if (!p || !in || !p->update_dir || !p->update_dir[0] || !p->floor_dir || !p->floor_dir[0])
        return -1;
    if (in->last_check_wall < 0 || in->last_ok_wall < 0 || in->next_check_mono < 0) return -1;
    if (in->fail_count < 0 || in->fail_count > PF_UPD_COUNT_MAX) return -1;
    if (in->apply_attempts < 0 || in->apply_attempts > PF_UPD_COUNT_MAX) return -1;
    if (in->rejected_hex[0] &&
        (in->rejected_hex[64] != 0 || !hex_ok(in->rejected_hex, 64)))
        return -1;
    n = snprintf(buf, sizeof buf, "%lld\n%lld\n", (long long)in->last_check_wall,
                 (long long)in->last_ok_wall);
    if (n < 0 || (size_t)n >= sizeof buf) return -1;
    if (write_atomic(p->update_dir, "last_check", buf, (size_t)n) != 0) return -1;
    n = snprintf(buf, sizeof buf, "%d\n%lld\n", in->fail_count, (long long)in->next_check_mono);
    if (n < 0 || (size_t)n >= sizeof buf) return -1;
    if (write_atomic(p->update_dir, "backoff", buf, (size_t)n) != 0) return -1;
    if (in->have_attempts_sha) {
        char hex[65];
        hex32(in->attempts_sha, hex);
        n = snprintf(buf, sizeof buf, "%d %s\n", in->apply_attempts, hex);
        if (n < 0 || (size_t)n >= sizeof buf ||
            write_atomic(p->update_dir, "apply.attempts", buf, (size_t)n) != 0)
            return -1;
    } else if (remove_reg(p->update_dir, "apply.attempts") != 0) {
        return -1;
    }
    /* mutation-anchor: ui-no-floor-write */
    /* mutation-anchor: ui-no-floor-write-end */
    if (in->rejected_hex[0]) {
        char hex[66];
        memcpy(hex, in->rejected_hex, 64);
        hex[64] = '\n';
        hex[65] = 0;
        if (write_atomic(p->update_dir, "rejected", hex, 65) != 0) return -1;
    } else if (remove_reg(p->update_dir, "rejected") != 0) {
        return -1;
    }
    /* The notice lives in the floor directory and is written by root.
       A cleared pending flag with a known build is the UI acknowledgement. */
    /* mutation-anchor: ack-clears-notice */
    if (!in->rollback_notice && in->have_rollback_build) {
        n = fmt_num(buf, sizeof buf, in->rollback_build);
        if (n < 0 || write_atomic(p->update_dir, "rollback_ack", buf, (size_t)n) != 0) return -1;
    }
    /* mutation-anchor: ack-clears-notice-end */
    return 0;
}
