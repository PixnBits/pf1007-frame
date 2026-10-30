#define _POSIX_C_SOURCE 200809L
/* sc7a20 via sysfs. Read-only. No helper and no device script.
   1000 counts is about 1 g. A pose needs |axis| >= 600 and a lead of
   200 on each other axis, then 1500 ms. -X is landscape R0. -Y is the
   one portrait (R90): that present path is identity, so the portrait
   bottom is the landscape right edge (right-edge-down). +Y would need
   a 180 portrait this UI does not have. +X was not measured. Both keep
   the current orientation. */

#include "accel.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <dirent.h>

#define PF_ACCEL_MIN 600
#define PF_ACCEL_MARGIN 200
#define PF_ACCEL_STABLE_MS 1500
#define PF_ACCEL_ABS_MAX 4096
#define PF_ACCEL_FILE 32

static const char *g_root;
static int g_root_set;

void pf_accel_set_root(const char *root) {
    g_root = (root && root[0]) ? root : NULL;
    g_root_set = 1;
}

static const char *accel_root(void) {
    if (g_root_set) return g_root;
#ifdef PF_TARGET_FRAME
    return "/sys";
#else
    return NULL;
#endif
}

static int open_dir_at(int dirfd, const char *name) {
    return openat(dirfd, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
}

static int read_exact(int dirfd, const char *name, char *buf, size_t cap, size_t *out) {
    int fd;
    ssize_t n;
    if (!name || !buf || cap == 0) return -1;
    fd = openat(dirfd, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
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

/* Smallest iio:deviceN whose name file is exactly sc7a20. */
static int pick_device(int devs, char *best, size_t cap) {
    int dupfd;
    int found = 0;
    DIR *d;
    struct dirent *de;
    if (!best || cap < 2) return -1;
    best[0] = 0;
    dupfd = fcntl(devs, F_DUPFD_CLOEXEC, 0);
    if (dupfd < 0) return -1;
    d = fdopendir(dupfd);
    if (!d) {
        close(dupfd);
        return -1;
    }
    while ((de = readdir(d)) != NULL) {
        int dfd;
        char nb[PF_ACCEL_FILE];
        size_t n = 0;
        if (!is_iio_device(de->d_name)) continue;
        if (strlen(de->d_name) + 1 > cap) continue;
        dfd = open_dir_at(devs, de->d_name);
        if (dfd < 0) continue;
        if (read_exact(dfd, "name", nb, sizeof nb, &n) != 0 || !name_is_sc7a20(nb, n)) {
            close(dfd);
            continue;
        }
        close(dfd);
        if (!found || strcmp(de->d_name, best) < 0) {
            memcpy(best, de->d_name, strlen(de->d_name) + 1);
            found = 1;
        }
    }
    closedir(d);
    return found ? 0 : -1;
}

static int open_device(void) {
    int root, bus, iio, devs, dfd;
    char best[64];
    const char *root_path = accel_root();
    if (!root_path) return -1;
    root = open(root_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (root < 0) return -1;
    bus = open_dir_at(root, "bus");
    close(root);
    if (bus < 0) return -1;
    iio = open_dir_at(bus, "iio");
    close(bus);
    if (iio < 0) return -1;
    devs = open_dir_at(iio, "devices");
    close(iio);
    if (devs < 0) return -1;
    if (pick_device(devs, best, sizeof best) != 0) {
        close(devs);
        return -1;
    }
    dfd = open_dir_at(devs, best);
    close(devs);
    return dfd;
}

int pf_accel_present(void) {
    int fd = open_device();
    if (fd < 0) return 0;
    close(fd);
    return 1;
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
    int fd;
    char buf[PF_ACCEL_FILE];
    size_t n = 0;
    int xv, yv, zv;
    static const char *const axis[] = {
        "in_accel_x_raw", "in_accel_y_raw", "in_accel_z_raw"
    };
    int *out[3];
    int val[3];
    int i;
    if (!x || !y || !z) return -1;
    fd = open_device();
    if (fd < 0) return -1;
    out[0] = &xv;
    out[1] = &yv;
    out[2] = &zv;
    for (i = 0; i < 3; i++) {
        n = 0;
        if (read_exact(fd, axis[i], buf, sizeof buf, &n) != 0 ||
            parse_raw(buf, n, &val[i]) != 0) {
            close(fd);
            return -1;
        }
        *out[i] = val[i];
    }
    close(fd);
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
