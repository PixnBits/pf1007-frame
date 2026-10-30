#define _POSIX_C_SOURCE 200809L
/* sc7a20 via sysfs. Read-only. No helper and no device script.
   1000 counts is about 1 g. A pose needs |axis| >= 600 and a lead of
   200 on each other axis, then 1500 ms. -X is landscape R0. -Y is the
   one portrait (R90): that present path is identity, so the portrait
   bottom is the landscape right edge (right-edge-down). +Y would need
   a 180 portrait this UI does not have. +X was not measured. Both keep
   the current orientation.

   bus/iio/devices/iio:deviceN is a symlink into <root>/devices/. Follow
   it only when realpath stays under <root>/devices/. name and the raw
   files stay O_NOFOLLOW and must be regular files. The open device
   directory is cached; a failed read may rescan, at most once every
   few seconds. */

#include "accel.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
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
#define PF_ACCEL_ABS_MAX 4096
#define PF_ACCEL_FILE 32
#define PF_ACCEL_RESCAN_MS 3000

enum {
    ACC_NONE = 0,
    ACC_ABSENT,
    ACC_OPEN,
    ACC_BACKOFF
};

static int g_state;
static int g_fd = -1;
static int64_t g_fail_ms;

#ifdef PF_TEST
static const char *g_root;
static int g_root_set;

static void cache_clear(void) {
    if (g_fd >= 0) close(g_fd);
    g_fd = -1;
    g_state = ACC_NONE;
    g_fail_ms = 0;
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
    return open_under_root(rootfd, best_rel);
}

static int open_device(void) {
    char canon[PATH_MAX];
    int root, bus, iio, devs, dfd;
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
    return dfd;
}

static void note_io_fail(void) {
    int clock_ok = 0;
    if (g_fd >= 0) close(g_fd);
    g_fd = -1;
    g_state = ACC_BACKOFF;
    g_fail_ms = mono_ms(&clock_ok);
    if (!clock_ok) g_fail_ms = 0;
}

static int ensure_device(void) {
    if (g_state == ACC_OPEN && g_fd >= 0) return 0;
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
        g_state = ACC_ABSENT;
        return -1;
    }
    g_state = ACC_OPEN;
    return 0;
}

int pf_accel_present(void) {
    return ensure_device() == 0;
}

static int parse_raw(const char *buf, size_t n, int *out) {
    size_t i = 0;
    int neg = 0;
    int v = 0;
    int digits = 0;
    if (!buf || !out || n == 0) return -1;
    if (buf[i] == '+' || buf[i] == '-') {
        neg = buf[i] == '-';
        i++;
    }
    if (i >= n || buf[i] < '0' || buf[i] > '9') return -1;
    while (i < n && buf[i] >= '0' && buf[i] <= '9') {
        int digit = buf[i] - '0';
        /* Stop before v can pass 4096 or wrap. */
        if (v > PF_ACCEL_ABS_MAX / 10) return -1;
        if (v == PF_ACCEL_ABS_MAX / 10 && digit > PF_ACCEL_ABS_MAX % 10) return -1;
        v = v * 10 + digit;
        digits++;
        i++;
    }
    if (digits == 0) return -1;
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
    if (neg) v = -v;
    if (v > PF_ACCEL_ABS_MAX || v < -PF_ACCEL_ABS_MAX) return -1;
    *out = v;
    return 0;
}

int pf_accel_read(int *x, int *y, int *z) {
    char buf[PF_ACCEL_FILE];
    size_t n = 0;
    int xv, yv, zv;
    static const char *const axis[] = {
        "in_accel_x_raw", "in_accel_y_raw", "in_accel_z_raw"
    };
    int val[3];
    int i;
    if (!x || !y || !z) return -1;
    if (ensure_device() != 0) return -1;
    for (i = 0; i < 3; i++) {
        n = 0;
        if (read_exact(g_fd, axis[i], buf, sizeof buf, &n) != 0) {
            note_io_fail();
            return -1;
        }
        if (parse_raw(buf, n, &val[i]) != 0) return -1;
    }
    xv = val[0];
    yv = val[1];
    zv = val[2];
    *x = xv;
    *y = yv;
    *z = zv;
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
    if (!c->cand_valid || c->cand_r90 != r90 || now_ms < c->cand_ms) {
        c->cand_valid = 1;
        c->cand_r90 = r90;
        c->cand_ms = now_ms;
        return 0;
    }
    if (now_ms - c->cand_ms < PF_ACCEL_STABLE_MS) return 0;
    c->pose_r90 = r90;
    c->cand_valid = 0;
    return 1;
}
