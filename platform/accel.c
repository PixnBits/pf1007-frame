#define _POSIX_C_SOURCE 200809L
/* sc7a20 via sysfs. Read-only. No helper and no device script.
   With no scale file, 1000 counts is 1 g. in_accel_scale (and
   in_accel_{x,y,z}_scale) converts raw to milli-g before the
   thresholds. A pose needs |axis| >= 600 and a lead of 200 on each
   other axis, then 1500 ms with every sample in that window steady.
   A gap over 500 ms restarts it. -X is landscape R0. -Y is the one
   portrait (R90): that present path is identity, so the portrait
   bottom is the landscape right edge (right-edge-down). +Y would need
   a 180 portrait this UI does not have. +X was not measured. Both keep
   the current orientation.

   bus/iio/devices/iio:deviceN is a symlink into <root>/devices/
   (kernel layout: ../../../devices/...). Follow it only when realpath
   stays under <root>/devices/. name, scale, and the raw files stay
   O_NOFOLLOW and must be regular files. The open directory fd and its
   relative path are cached. A failed read may rescan, at most once
   every few seconds. A bad integer does not drop the cache. */

#include "accel.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <dirent.h>

#define PF_ACCEL_MIN 600
#define PF_ACCEL_MARGIN 200
#define PF_ACCEL_STABLE_MS 1500
#define PF_ACCEL_GAP_MS 500
#define PF_ACCEL_ABS_MAX 4096
#define PF_ACCEL_FILE 64
#define PF_ACCEL_RESCAN_MS 3000
/* 9.80665 m/s^2 = 980665/100000. scale is milli-g per count after this. */
#define PF_ACCEL_G_NUM 980665
#define PF_ACCEL_G_DEN 100000

enum {
    ACC_NONE = 0,
    ACC_ABSENT,
    ACC_OPEN,
    ACC_BACKOFF
};

static int g_state;
static int g_fd = -1;
static int64_t g_fail_ms;
static char g_rel[PATH_MAX];

#ifdef PF_TEST
static const char *g_root;
static int g_root_set;

static void cache_clear(void) {
    if (g_fd >= 0) close(g_fd);
    g_fd = -1;
    g_state = ACC_NONE;
    g_fail_ms = 0;
    g_rel[0] = 0;
}

void pf_accel_set_root(const char *root) {
    g_root = (root && root[0]) ? root : NULL;
    g_root_set = 1;
    cache_clear();
}
#endif

static const char *accel_root(void) {
#ifdef PF_TEST
    if (g_root_set) return g_root;
#endif
#ifdef PF_TARGET_FRAME
    return "/sys";
#else
    return NULL;
#endif
}

static int64_t mono_ms(int *ok) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        if (ok) *ok = 0;
        return 0;
    }
    if (ok) *ok = 1;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

static int open_dir_at(int dirfd, const char *name) {
    return openat(dirfd, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
}

static int read_exact(int dirfd, const char *name, char *buf, size_t cap, size_t *out) {
    int fd;
    ssize_t n;
    struct stat st;
    if (!name || !buf || cap == 0) return -1;
    fd = openat(dirfd, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return -1;
    }
    for (;;) {
        n = read(fd, buf, cap);
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    close(fd);
    if (n < 0 || (size_t)n >= cap) return -1;
    *out = (size_t)n;
    return 0;
}

static int name_is_sc7a20(const char *buf, size_t n) {
    static const char k[] = "sc7a20";
    if (n == sizeof k - 1) return memcmp(buf, k, sizeof k - 1) == 0;
    if (n == sizeof k && memcmp(buf, k, sizeof k - 1) == 0 && buf[n - 1] == '\n')
        return 1;
    if (n == sizeof k + 1 && memcmp(buf, k, sizeof k - 1) == 0 &&
        buf[n - 2] == '\r' && buf[n - 1] == '\n')
        return 1;
    return 0;
}

static int is_iio_device(const char *name) {
    static const char p[] = "iio:device";
    size_t i;
    if (!name || strncmp(name, p, sizeof p - 1) != 0) return 0;
    name += sizeof p - 1;
    if (name[0] < '0' || name[0] > '9') return 0;
    for (i = 0; name[i]; i++) {
        if (name[i] < '0' || name[i] > '9') return 0;
    }
    return 1;
}

static int device_index(const char *name, int *idx) {
    const char *p;
    int v = 0;
    if (!is_iio_device(name) || !idx) return -1;
    p = name + (sizeof "iio:device" - 1);
    for (; *p; p++) {
        int digit = *p - '0';
        if (v > (INT_MAX - digit) / 10) return -1;
        v = v * 10 + digit;
    }
    *idx = v;
    return 0;
}

static int open_canon_root(char *canon, size_t cap) {
    const char *root_path = accel_root();
    char *rp;
    size_t n;
    if (!canon || cap < 2 || !root_path) return -1;
    rp = realpath(root_path, NULL);
    if (!rp) return -1;
    n = strlen(rp);
    if (n + 1 > cap) {
        free(rp);
        return -1;
    }
    memcpy(canon, rp, n + 1);
    free(rp);
    return open(canon, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
}

/* rel is "devices/..." with a non-empty remainder. */
static int rel_under_devices(const char *canon, const char *resolved,
                             char *rel, size_t cap) {
    size_t cl;
    const char *rest;
    int n;
    if (!canon || !resolved || !rel) return -1;
    cl = strlen(canon);
    if (strncmp(resolved, canon, cl) != 0) return -1;
    if (resolved[cl] != '/') return -1;
    if (strncmp(resolved + cl + 1, "devices/", 8) != 0) return -1;
    rest = resolved + cl + 1 + 8;
    if (rest[0] == '\0') return -1;
    n = snprintf(rel, cap, "devices/%s", rest);
    if (n < 0 || (size_t)n >= cap) return -1;
    return 0;
}

static int open_under_root(int rootfd, const char *rel) {
    int cur = -1;
    char buf[PATH_MAX];
    char *p;
    size_t len;
    if (rootfd < 0 || !rel || !rel[0]) return -1;
    len = strlen(rel);
    if (len >= sizeof buf) return -1;
    memcpy(buf, rel, len + 1);
    p = buf;
    while (*p) {
        char *slash = strchr(p, '/');
        int next;
        int parent;
        if (slash) *slash = 0;
        if (p[0] == '\0' || strcmp(p, ".") == 0 || strcmp(p, "..") == 0) {
            if (cur >= 0) close(cur);
            return -1;
        }
        parent = (cur >= 0) ? cur : rootfd;
        next = openat(parent, p, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (cur >= 0) close(cur);
        if (next < 0) return -1;
        cur = next;
        if (!slash) break;
        p = slash + 1;
    }
    return cur;
}

static void log_multi(void) {
    static int logged;
    if (logged) return;
    logged = 1;
    fprintf(stderr, "pf1007: more than one sc7a20\n");
}

/* Lowest iio:deviceN whose name file is exactly sc7a20 and whose link
   resolves under <canon>/devices/. */
static int pick_device(int rootfd, int devs, const char *canon) {
    int dupfd;
    int found = 0;
    int matches = 0;
    int best_idx = 0;
    DIR *d;
    struct dirent *de;
    char best_rel[PATH_MAX];
    char best_name[64];
    dupfd = fcntl(devs, F_DUPFD_CLOEXEC, 0);
    if (dupfd < 0) return -1;
    d = fdopendir(dupfd);
    if (!d) {
        close(dupfd);
        return -1;
    }
    best_rel[0] = 0;
    best_name[0] = 0;
    while ((de = readdir(d)) != NULL) {
        int idx = 0;
        int dfd;
        int np;
        char rel[PATH_MAX];
        char linkpath[PATH_MAX];
        char nb[PF_ACCEL_FILE];
        char *resolved;
        size_t nlen = 0;
        if (!is_iio_device(de->d_name)) continue;
        if (device_index(de->d_name, &idx) != 0) continue;
        if (strlen(de->d_name) >= sizeof best_name) continue;
        np = snprintf(linkpath, sizeof linkpath, "%s/bus/iio/devices/%s",
                      canon, de->d_name);
        if (np < 0 || (size_t)np >= sizeof linkpath) continue;
        resolved = realpath(linkpath, NULL);
        if (!resolved) continue;
        if (rel_under_devices(canon, resolved, rel, sizeof rel) != 0) {
            free(resolved);
            continue;
        }
        free(resolved);
        dfd = open_under_root(rootfd, rel);
        if (dfd < 0) continue;
        if (read_exact(dfd, "name", nb, sizeof nb, &nlen) != 0 ||
            !name_is_sc7a20(nb, nlen)) {
            close(dfd);
            continue;
        }
        close(dfd);
        matches++;
        if (!found || idx < best_idx ||
            (idx == best_idx && strcmp(de->d_name, best_name) < 0)) {
            memcpy(best_rel, rel, strlen(rel) + 1);
            memcpy(best_name, de->d_name, strlen(de->d_name) + 1);
            best_idx = idx;
            found = 1;
        }
    }
    closedir(d);
    if (matches > 1) log_multi();
    if (!found) return -1;
    memcpy(g_rel, best_rel, strlen(best_rel) + 1);
    return open_under_root(rootfd, best_rel);
}

static int open_device(void) {
    char canon[PATH_MAX];
    int root, bus, iio, devs, dfd;
    g_rel[0] = 0;
    root = open_canon_root(canon, sizeof canon);
    if (root < 0) return -1;
    bus = open_dir_at(root, "bus");
    if (bus < 0) {
        close(root);
        return -1;
    }
    iio = open_dir_at(bus, "iio");
    close(bus);
    if (iio < 0) {
        close(root);
        return -1;
    }
    devs = open_dir_at(iio, "devices");
    close(iio);
    if (devs < 0) {
        close(root);
        return -1;
    }
    dfd = pick_device(root, devs, canon);
    close(devs);
    close(root);
    if (dfd < 0) g_rel[0] = 0;
    return dfd;
}

static void note_io_fail(void) {
    int clock_ok = 0;
    if (g_fd >= 0) close(g_fd);
    g_fd = -1;
    g_rel[0] = 0;
    g_state = ACC_BACKOFF;
    g_fail_ms = mono_ms(&clock_ok);
    if (!clock_ok) g_fail_ms = 0;
}

static int ensure_device(void) {
    if (g_state == ACC_OPEN && g_fd >= 0 && g_rel[0]) return 0;
    if (g_state == ACC_ABSENT) return -1;
    if (g_state == ACC_BACKOFF) {
        int clock_ok = 0;
        int64_t now = mono_ms(&clock_ok);
        if (!clock_ok || now - g_fail_ms < PF_ACCEL_RESCAN_MS) return -1;
        g_fd = open_device();
        if (g_fd < 0) {
            g_fd = -1;
            g_fail_ms = now;
            return -1;
        }
        g_state = ACC_OPEN;
        return 0;
    }
    g_fd = open_device();
    if (g_fd < 0) {
        g_fd = -1;
        g_rel[0] = 0;
        g_state = ACC_ABSENT;
        return -1;
    }
    g_state = ACC_OPEN;
    return 0;
}

int pf_accel_present(void) {
    return ensure_device() == 0;
}

/* Full consume. strtol would skip a leading space; that is rejected here.
   One optional newline or CRLF. |v| <= 4096. */
static int parse_raw(const char *buf, size_t n, int *out) {
    char tmp[PF_ACCEL_FILE];
    char *end = NULL;
    long v;
    if (!buf || !out || n == 0 || n >= sizeof tmp) return -1;
    if (buf[0] == ' ' || buf[0] == '\t' || buf[0] == '\n' || buf[0] == '\r')
        return -1;
    memcpy(tmp, buf, n);
    tmp[n] = 0;
    errno = 0;
    v = strtol(tmp, &end, 10);
    if (!end || end == tmp || errno == ERANGE) return -1;
    if (*end == '\n') {
        end++;
    } else if (*end == '\r' && end[1] == '\n') {
        end += 2;
    }
    if (*end != '\0') return -1;
    if (v > PF_ACCEL_ABS_MAX || v < -PF_ACCEL_ABS_MAX) return -1;
    *out = (int)v;
    return 0;
}

/* Plain decimal, optional sign, one newline or CRLF. No exponent.
   mag is the absolute integer of the digits. places is the fraction length. */
static int parse_scale(const char *buf, size_t n, int64_t *mag, int *places, int *neg) {
    size_t i = 0;
    int64_t v = 0;
    int saw = 0;
    int p = 0;
    int sign = 0;
    if (!buf || !mag || !places || !neg || n == 0) return -1;
    if (buf[0] == ' ' || buf[0] == '\t') return -1;
    if (buf[i] == '+' || buf[i] == '-') {
        sign = buf[i] == '-';
        i++;
    }
    while (i < n && buf[i] >= '0' && buf[i] <= '9') {
        if (v > (INT64_MAX - 9) / 10) return -1;
        v = v * 10 + (buf[i] - '0');
        saw = 1;
        i++;
    }
    if (i < n && buf[i] == '.') {
        i++;
        while (i < n && buf[i] >= '0' && buf[i] <= '9') {
            if (p >= 12) return -1;
            if (v > (INT64_MAX - 9) / 10) return -1;
            v = v * 10 + (buf[i] - '0');
            p++;
            saw = 1;
            i++;
        }
    }
    if (!saw) return -1;
    if (i < n) {
        if (buf[i] == '\n') {
            i++;
        } else if (buf[i] == '\r' && i + 1 < n && buf[i + 1] == '\n') {
            i += 2;
        } else {
            return -1;
        }
        if (i != n) return -1;
    }
    *mag = v;
    *places = p;
    *neg = sign;
    return 0;
}

static int64_t pow10_places(int places) {
    int64_t p = 1;
    int i;
    for (i = 0; i < places; i++) p *= 10;
    return p;
}

/* armhf gcc has no __int128. These stay inside 128 bits. */
static void mul_u64(uint64_t a, uint64_t b, uint64_t *hi, uint64_t *lo) {
    uint64_t a0 = a & 0xffffffffull;
    uint64_t a1 = a >> 32;
    uint64_t b0 = b & 0xffffffffull;
    uint64_t b1 = b >> 32;
    uint64_t p0 = a0 * b0;
    uint64_t p1 = a0 * b1;
    uint64_t p2 = a1 * b0;
    uint64_t p3 = a1 * b1;
    uint64_t mid = (p0 >> 32) + (p1 & 0xffffffffull) + (p2 & 0xffffffffull);
    *lo = (mid << 32) | (p0 & 0xffffffffull);
    *hi = p3 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);
}

/* -1 when (hi:lo) * m does not fit in 128 bits. */
static int mul_u128_u64(uint64_t hi, uint64_t lo, uint64_t m,
                        uint64_t *ohi, uint64_t *olo) {
    uint64_t h1, l1, h2, l2, sum;
    mul_u64(lo, m, &h1, &l1);
    mul_u64(hi, m, &h2, &l2);
    if (h2 != 0) return -1;
    sum = l2 + h1;
    if (sum < h1) return -1;
    *olo = l1;
    *ohi = sum;
    return 0;
}

/* (hi<<64|lo) / den. hi must be < den so the quotient fits in 64 bits. */
static int div_u128_u64(uint64_t hi, uint64_t lo, uint64_t den,
                        uint64_t *q_out, uint64_t *r_out) {
    uint64_t q = 0;
    uint64_t r = hi;
    int i;
    if (den == 0 || hi >= den) return -1;
    for (i = 63; i >= 0; i--) {
        uint64_t bit = (lo >> i) & 1ull;
        if (r > (UINT64_MAX >> 1)) {
            /* 2*r + bit >= 2^64 > den, so subtract once. The subtract wraps. */
            r = ((r << 1) | bit) - den;
            q |= 1ull << i;
        } else {
            r = (r << 1) | bit;
            if (r >= den) {
                r -= den;
                q |= 1ull << i;
            }
        }
    }
    *q_out = q;
    *r_out = r;
    return 0;
}

/* milli-g = raw * scale_m_s2 / 9.80665 * 1000, half away from zero.
   identity skips math. */
static int to_mg(int raw, int identity, int64_t mag, int places, int neg, int *out) {
    uint64_t p10, den, hi, lo, q, rem;
    int sign = 0;
    if (!out) return -1;
    if (identity) {
        *out = raw;
        return 0;
    }
    if (places < 0 || places > 12 || mag < 0) return -1;
    if (raw < 0) {
        sign = 1;
        raw = -raw;
    }
    if (neg) sign = !sign;
    p10 = (uint64_t)pow10_places(places);
    if (p10 == 0 || (uint64_t)PF_ACCEL_G_NUM > UINT64_MAX / p10) return -1;
    den = p10 * (uint64_t)PF_ACCEL_G_NUM;
    if (den == 0) return -1;
    mul_u64((uint64_t)raw, (uint64_t)mag, &hi, &lo);
    if (mul_u128_u64(hi, lo, 1000ull, &hi, &lo) != 0) return -1;
    if (mul_u128_u64(hi, lo, (uint64_t)PF_ACCEL_G_DEN, &hi, &lo) != 0) return -1;
    if (div_u128_u64(hi, lo, den, &q, &rem) != 0) return -1;
    /* rem * 2 >= den, without a 128-bit type. */
    if (rem > (den - 1) / 2) {
        if (q == UINT64_MAX) return -1;
        q++;
    }
    if (q > (uint64_t)PF_ACCEL_ABS_MAX) return -1;
    *out = sign ? -(int)q : (int)q;
    return 0;
}

/* 0 and the scale. ENOENT sets *missing and returns -1. Other errors leave
   *missing at 0. */
static int read_scale_file(int dirfd, const char *name, int *missing,
                           int64_t *mag, int *places, int *neg) {
    char buf[PF_ACCEL_FILE];
    size_t n = 0;
    int fd;
    struct stat st;
    ssize_t got;
    if (missing) *missing = 0;
    if (!name) return -1;
    fd = openat(dirfd, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        if (missing && errno == ENOENT) *missing = 1;
        return -1;
    }
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return -1;
    }
    for (;;) {
        got = read(fd, buf, sizeof buf);
        if (got < 0 && errno == EINTR) continue;
        break;
    }
    close(fd);
    if (got < 0 || (size_t)got >= sizeof buf) return -1;
    n = (size_t)got;
    return parse_scale(buf, n, mag, places, neg);
}

/* Per-axis file wins. Shared in_accel_scale is the fallback. Both missing
   is the 1000 counts = 1 g identity. A present but bad file fails. */
static int axis_scale(int dirfd, const char *specific, int *identity,
                      int64_t *mag, int *places, int *neg) {
    int missing = 0;
    if (!identity || !mag || !places || !neg) return -1;
    *identity = 0;
    if (read_scale_file(dirfd, specific, &missing, mag, places, neg) == 0)
        return 0;
    if (!missing) return -1;
    missing = 0;
    if (read_scale_file(dirfd, "in_accel_scale", &missing, mag, places, neg) == 0)
        return 0;
    if (!missing) return -1;
    *identity = 1;
    *mag = 0;
    *places = 0;
    *neg = 0;
    return 0;
}

int pf_accel_read(int *x, int *y, int *z) {
    char buf[PF_ACCEL_FILE];
    size_t n = 0;
    static const char *const raw_name[] = {
        "in_accel_x_raw", "in_accel_y_raw", "in_accel_z_raw"
    };
    static const char *const scale_name[] = {
        "in_accel_x_scale", "in_accel_y_scale", "in_accel_z_scale"
    };
    int val[3];
    int i;
    if (!x || !y || !z) return -1;
    if (ensure_device() != 0) return -1;
    for (i = 0; i < 3; i++) {
        int raw = 0;
        int mg = 0;
        int identity = 0;
        int places = 0;
        int neg = 0;
        int64_t mag = 0;
        n = 0;
        if (read_exact(g_fd, raw_name[i], buf, sizeof buf, &n) != 0) {
            note_io_fail();
            return -1;
        }
        if (parse_raw(buf, n, &raw) != 0) return -1;
        if (axis_scale(g_fd, scale_name[i], &identity, &mag, &places, &neg) != 0)
            return -1;
        if (to_mg(raw, identity, mag, places, neg, &mg) != 0) return -1;
        val[i] = mg;
    }
    *x = val[0];
    *y = val[1];
    *z = val[2];
    return 0;
}

static int mag(int v) {
    if (v >= 0) return v;
    return -v;
}

static int beats(int winner, int other_a, int other_b) {
    if (winner < PF_ACCEL_MIN) return 0;
    if (other_a > winner - PF_ACCEL_MARGIN) return 0;
    if (other_b > winner - PF_ACCEL_MARGIN) return 0;
    return 1;
}

int pf_accel_candidate(int x, int y, int z, int *r90) {
    int ax, ay, az;
    if (x > PF_ACCEL_ABS_MAX || x < -PF_ACCEL_ABS_MAX ||
        y > PF_ACCEL_ABS_MAX || y < -PF_ACCEL_ABS_MAX ||
        z > PF_ACCEL_ABS_MAX || z < -PF_ACCEL_ABS_MAX)
        return 0;
    ax = mag(x);
    ay = mag(y);
    az = mag(z);
    if (beats(ax, ay, az)) {
        /* +X is upside-down landscape. Not measured. Keep the picture. */
        if (x >= 0) return 0;
        if (r90) *r90 = 0;
        return 1;
    }
    if (beats(ay, ax, az)) {
        /* +Y is left-edge-down. There is no 180 portrait. */
        if (y >= 0) return 0;
        if (r90) *r90 = 1;
        return 1;
    }
    return 0;
}

void pf_accel_cls_init(pf_accel_cls_t *c, int pose_r90) {
    if (!c) return;
    memset(c, 0, sizeof *c);
    c->pose_r90 = pose_r90 ? 1 : 0;
}

void pf_accel_cls_cancel(pf_accel_cls_t *c) {
    if (!c) return;
    c->cand_valid = 0;
}

int pf_accel_cls_feed(pf_accel_cls_t *c, int x, int y, int z,
                      int64_t now_ms, int blocked) {
    int r90 = 0;
    if (!c) return 0;
    if (blocked) {
        c->cand_valid = 0;
        return 0;
    }
    if (!pf_accel_candidate(x, y, z, &r90) || r90 == c->pose_r90) {
        c->cand_valid = 0;
        return 0;
    }
    /* A gap is an unobserved stretch. Two tilts 1500 ms apart do not count
       as a held pose. One late poll (500 ms) still does. */
    if (!c->cand_valid || c->cand_r90 != r90 || now_ms < c->last_ms ||
        now_ms - c->last_ms > PF_ACCEL_GAP_MS) {
        c->cand_valid = 1;
        c->cand_r90 = r90;
        c->cand_ms = now_ms;
        c->last_ms = now_ms;
        return 0;
    }
    c->last_ms = now_ms;
    if (now_ms - c->cand_ms < PF_ACCEL_STABLE_MS) return 0;
    c->pose_r90 = r90;
    c->cand_valid = 0;
    return 1;
}
