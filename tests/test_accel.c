#define _GNU_SOURCE
/* Accelerometer discovery and the orientation classifier.
   Names below are the checks a revert must fail. */
#include "accel.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define EXPECT(name, cond) do { \
    (*n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, name); \
        (*fail)++; \
    } \
} while (0)

static int write_file(const char *path, const char *body);
static int write_file_at(const char *dir, const char *name, const char *body);
static int ensure_dir(const char *path);
static int ensure_dir_join(const char *root, const char *name);

static int write_file(const char *path, const char *body) {
    int fd;
    size_t n;
    ssize_t w;
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    n = strlen(body);
    w = write(fd, body, n);
    if (close(fd) != 0) return -1;
    return w == (ssize_t)n ? 0 : -1;
}

static int ensure_dir(const char *path) {
    if (mkdir(path, 0755) == 0 || errno == EEXIST) return 0;
    return -1;
}

static int devices_dir(const char *root, char *out, size_t cap) {
    char bus[512], iio[512];
    if (snprintf(bus, sizeof bus, "%s/bus", root) >= (int)sizeof bus) return -1;
    if (snprintf(iio, sizeof iio, "%s/bus/iio", root) >= (int)sizeof iio) return -1;
    if (snprintf(out, cap, "%s/bus/iio/devices", root) >= (int)cap) return -1;
    if (ensure_dir(bus) != 0 || ensure_dir(iio) != 0 || ensure_dir(out) != 0) return -1;
    return 0;
}

static int make_dev(const char *devs, const char *entry, const char *name,
                    const char *x, const char *y, const char *z, char *dir, size_t cap) {
    if (snprintf(dir, cap, "%s/%s", devs, entry) >= (int)cap) return -1;
    if (ensure_dir(dir) != 0) return -1;
    if (name && write_file_at(dir, "name", name) != 0) return -1;
    if (x && write_file_at(dir, "in_accel_x_raw", x) != 0) return -1;
    if (y && write_file_at(dir, "in_accel_y_raw", y) != 0) return -1;
    if (z && write_file_at(dir, "in_accel_z_raw", z) != 0) return -1;
    return 0;
}

static int write_file_at(const char *dir, const char *name, const char *body) {
    char path[768];
    if (snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path) return -1;
    return write_file(path, body);
}

static void clear_root(void) { pf_accel_set_root(NULL); }

static void test_missing(int *n, int *fail) {
    char root[] = "/tmp/pf1007-accel-miss-XXXXXX";
    char devs[640], dir[700];
    int x = 1, y = 1, z = 1;
    EXPECT("accel_missing", pf_accel_present() == 0);
    EXPECT("accel_missing", pf_accel_read(&x, &y, &z) != 0);
    clear_root();
    EXPECT("accel_missing", pf_accel_present() == 0);
    if (!mkdtemp(root)) {
        EXPECT("accel_missing", 0);
        return;
    }
    pf_accel_set_root(root);
    EXPECT("accel_missing", pf_accel_present() == 0);
    EXPECT("accel_missing", pf_accel_read(&x, &y, &z) != 0);
    if (devices_dir(root, devs, sizeof devs) != 0) {
        EXPECT("accel_missing", 0);
        clear_root();
        return;
    }
    EXPECT("accel_missing", pf_accel_present() == 0);
    if (make_dev(devs, "iio:device0", "sc7a20\n", NULL, "0\n", "0\n", dir, sizeof dir) != 0) {
        EXPECT("accel_missing", 0);
        clear_root();
        return;
    }
    EXPECT("accel_missing", pf_accel_present() == 1);
    EXPECT("accel_missing", pf_accel_read(&x, &y, &z) != 0);
    clear_root();
}

static void test_wrong_name(int *n, int *fail) {
    char root[] = "/tmp/pf1007-accel-name-XXXXXX";
    char devs[640], dir[700];
    if (!mkdtemp(root)) {
        EXPECT("accel_wrong_name", 0);
        return;
    }
    if (devices_dir(root, devs, sizeof devs) != 0 ||
        make_dev(devs, "iio:device0", "sc7a21\n", "-1000\n", "0\n", "0\n", dir, sizeof dir) != 0 ||
        ensure_dir_join(root, "sensor") != 0) {
        EXPECT("accel_wrong_name", 0);
        clear_root();
        return;
    }
    {
        char sensor[700];
        snprintf(sensor, sizeof sensor, "%s/sensor", root);
        if (write_file_at(sensor, "name", "sc7a20\n") != 0 ||
            write_file_at(sensor, "in_accel_x_raw", "-1000\n") != 0) {
            EXPECT("accel_wrong_name", 0);
            clear_root();
            return;
        }
    }
    pf_accel_set_root(root);
    EXPECT("accel_wrong_name", pf_accel_present() == 0);
    {
        int x = 0, y = 0, z = 0;
        EXPECT("accel_wrong_name", pf_accel_read(&x, &y, &z) != 0);
    }
    clear_root();
}

static int ensure_dir_join(const char *root, const char *name) {
    char path[700];
    if (snprintf(path, sizeof path, "%s/%s", root, name) >= (int)sizeof path) return -1;
    return ensure_dir(path);
}

static void test_two_devices(int *n, int *fail) {
    char root[] = "/tmp/pf1007-accel-two-XXXXXX";
    char devs[640], dir[700];
    int x = 0, y = 0, z = 0;
    if (!mkdtemp(root) || devices_dir(root, devs, sizeof devs) != 0) {
        EXPECT("accel_two_devices", 0);
        return;
    }
    if (make_dev(devs, "iio:device0", "lis3dh\n", "7\n", "8\n", "9\n", dir, sizeof dir) != 0 ||
        make_dev(devs, "iio:device2", "sc7a20\n", "-1000\n", "5\n", "6\n", dir, sizeof dir) != 0) {
        EXPECT("accel_two_devices", 0);
        clear_root();
        return;
    }
    pf_accel_set_root(root);
    EXPECT("accel_two_devices", pf_accel_read(&x, &y, &z) == 0 && x == -1000 && y == 5 && z == 6);
    if (make_dev(devs, "iio:device0", "sc7a20\n", "-111\n", "1\n", "2\n", dir, sizeof dir) != 0 ||
        make_dev(devs, "iio:device1", "sc7a20\n", "-222\n", "3\n", "4\n", dir, sizeof dir) != 0) {
        EXPECT("accel_two_devices", 0);
        clear_root();
        return;
    }
    x = y = z = 0;
    EXPECT("accel_two_devices", pf_accel_read(&x, &y, &z) == 0 && x == -111 && y == 1 && z == 2);
    clear_root();
}

static void test_garbage(int *n, int *fail) {
    char root[] = "/tmp/pf1007-accel-bad-XXXXXX";
    char devs[640], dir[700];
    int x, y, z;
    const char *bads[] = {"12ab\n", " 1000\n", "1000 \n", "", "+\n", "1.5\n", "1000\n\n", "++1\n"};
    size_t i;
    if (!mkdtemp(root) || devices_dir(root, devs, sizeof devs) != 0 ||
        make_dev(devs, "iio:device0", "sc7a20\n", "0\n", "0\n", "0\n", dir, sizeof dir) != 0) {
        EXPECT("accel_garbage", 0);
        return;
    }
    pf_accel_set_root(root);
    for (i = 0; i < sizeof bads / sizeof bads[0]; i++) {
        x = y = z = 7;
        if (write_file_at(dir, "in_accel_x_raw", bads[i]) != 0) {
            EXPECT("accel_garbage", 0);
            break;
        }
        EXPECT("accel_garbage", pf_accel_present() == 1);
        EXPECT("accel_garbage", pf_accel_read(&x, &y, &z) != 0);
    }
    clear_root();
}

static void test_range(int *n, int *fail) {
    char root[] = "/tmp/pf1007-accel-rng-XXXXXX";
    char devs[640], dir[700];
    int x = 0, y = 0, z = 0;
    if (!mkdtemp(root) || devices_dir(root, devs, sizeof devs) != 0 ||
        make_dev(devs, "iio:device0", "sc7a20\n", "4096\n", "0\n", "0\n", dir, sizeof dir) != 0) {
        EXPECT("accel_out_of_range", 0);
        return;
    }
    pf_accel_set_root(root);
    EXPECT("accel_out_of_range", pf_accel_read(&x, &y, &z) == 0 && x == 4096 && y == 0 && z == 0);
    EXPECT("accel_out_of_range", write_file_at(dir, "in_accel_x_raw", "-4096\n") == 0);
    EXPECT("accel_out_of_range", pf_accel_read(&x, &y, &z) == 0 && x == -4096);
    EXPECT("accel_out_of_range", write_file_at(dir, "in_accel_x_raw", "4097\n") == 0);
    EXPECT("accel_out_of_range", pf_accel_read(&x, &y, &z) != 0);
    EXPECT("accel_out_of_range", write_file_at(dir, "in_accel_x_raw", "-4097\n") == 0);
    EXPECT("accel_out_of_range", pf_accel_read(&x, &y, &z) != 0);
    EXPECT("accel_out_of_range", pf_accel_candidate(4097, 0, 0, NULL) == 0);
    EXPECT("accel_out_of_range", pf_accel_candidate(-4097, 0, 0, NULL) == 0);
    clear_root();
}

static void test_symlink(int *n, int *fail) {
    char root[] = "/tmp/pf1007-accel-lnk-XXXXXX";
    char devs[640], real[700], linkpath[700], raw[800];
    struct stat st;
    int x = 0, y = 0, z = 0;
    if (!mkdtemp(root) || devices_dir(root, devs, sizeof devs) != 0) {
        EXPECT("accel_symlink", 0);
        return;
    }
    snprintf(real, sizeof real, "%s/realdev", root);
    if (ensure_dir(real) != 0 ||
        write_file_at(real, "name", "sc7a20\n") != 0 ||
        write_file_at(real, "in_accel_x_raw", "-1000\n") != 0 ||
        write_file_at(real, "in_accel_y_raw", "0\n") != 0 ||
        write_file_at(real, "in_accel_z_raw", "0\n") != 0) {
        EXPECT("accel_symlink", 0);
        return;
    }
    snprintf(linkpath, sizeof linkpath, "%s/iio:device0", devs);
    if (symlink(real, linkpath) != 0) {
        EXPECT("accel_symlink", 0);
        return;
    }
    EXPECT("accel_symlink", lstat(linkpath, &st) == 0 && S_ISLNK(st.st_mode));
    pf_accel_set_root(root);
    EXPECT("accel_symlink", pf_accel_present() == 0);
    EXPECT("accel_symlink", pf_accel_read(&x, &y, &z) != 0);
    if (unlink(linkpath) != 0 || ensure_dir(linkpath) != 0 ||
        write_file_at(linkpath, "name", "sc7a20\n") != 0 ||
        write_file_at(linkpath, "in_accel_y_raw", "0\n") != 0 ||
        write_file_at(linkpath, "in_accel_z_raw", "0\n") != 0 ||
        write_file_at(linkpath, "xval", "-1000\n") != 0) {
        EXPECT("accel_symlink", 0);
        clear_root();
        return;
    }
    if (snprintf(raw, sizeof raw, "%s/in_accel_x_raw", linkpath) >= (int)sizeof raw ||
        symlink("xval", raw) != 0) {
        EXPECT("accel_symlink", 0);
        clear_root();
        return;
    }
    EXPECT("accel_symlink", lstat(raw, &st) == 0 && S_ISLNK(st.st_mode));
    EXPECT("accel_symlink", pf_accel_present() == 1);
    EXPECT("accel_symlink", pf_accel_read(&x, &y, &z) != 0);
    clear_root();
}

static int cand(int x, int y, int z, int *r90) {
    return pf_accel_candidate(x, y, z, r90);
}

static void test_cls(int *n, int *fail) {
    pf_accel_cls_t c;
    int r90 = -1;
    EXPECT("accel_cls_neg_x", cand(-1000, 50, 100, &r90) == 1 && r90 == 0);
    EXPECT("accel_cls_neg_x", cand(-800, -600, 0, &r90) == 1 && r90 == 0);
    EXPECT("accel_cls_pos_y", cand(-4, 1000, 257, &r90) == 0);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_pos_y", pf_accel_cls_feed(&c, -4, 1000, 257, 0, 0) == 0 && c.pose_r90 == 0);
    EXPECT("accel_cls_pos_y", pf_accel_cls_feed(&c, -4, 1000, 257, 5000, 0) == 0 && c.pose_r90 == 0);
    EXPECT("accel_cls_neg_y", cand(-4, -1020, 257, &r90) == 1 && r90 == 1);
    EXPECT("accel_cls_pos_x", cand(1000, -4, 257, &r90) == 0);
    pf_accel_cls_init(&c, 1);
    EXPECT("accel_cls_pos_x", pf_accel_cls_feed(&c, 1000, 0, 0, 0, 0) == 0 && c.pose_r90 == 1);
    EXPECT("accel_cls_pos_x", pf_accel_cls_feed(&c, 1000, 0, 0, 10000, 0) == 0 && c.pose_r90 == 1);
    EXPECT("accel_cls_flat", cand(100, -200, 1000, &r90) == 0);
    EXPECT("accel_cls_flat", cand(0, 0, -1000, &r90) == 0);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_flat", pf_accel_cls_feed(&c, 0, -1000, 0, 0, 0) == 0);
    EXPECT("accel_cls_flat", pf_accel_cls_feed(&c, 100, 0, 1000, 1000, 0) == 0 && c.cand_valid == 0);
    EXPECT("accel_cls_flat", pf_accel_cls_feed(&c, 0, -1000, 0, 1000, 0) == 0 && c.pose_r90 == 0);
    EXPECT("accel_cls_flat", pf_accel_cls_feed(&c, 0, -1000, 0, 2499, 0) == 0);
    EXPECT("accel_cls_flat", pf_accel_cls_feed(&c, 0, -1000, 0, 2500, 0) == 1 && c.pose_r90 == 1);
    EXPECT("accel_cls_ambiguous", cand(-799, -600, 0, &r90) == 0);
    EXPECT("accel_cls_ambiguous", cand(-1000, -1000, 0, &r90) == 0);
    EXPECT("accel_cls_ambiguous", cand(-1000, 0, -1000, &r90) == 0);
    EXPECT("accel_cls_below", cand(-599, 0, 0, &r90) == 0);
    EXPECT("accel_cls_below", cand(0, 599, 0, &r90) == 0);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_debounce_short", pf_accel_cls_feed(&c, 0, -1020, 0, 1000, 0) == 0);
    EXPECT("accel_cls_debounce_short", pf_accel_cls_feed(&c, 0, -1020, 0, 1500, 0) == 0);
    EXPECT("accel_cls_debounce_short", pf_accel_cls_feed(&c, 0, -1020, 0, 2499, 0) == 0 && c.pose_r90 == 0);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_debounce_met", pf_accel_cls_feed(&c, 0, -1020, 0, 1000, 0) == 0);
    EXPECT("accel_cls_debounce_met", pf_accel_cls_feed(&c, 0, -1020, 0, 2500, 0) == 1 && c.pose_r90 == 1);
    pf_accel_cls_init(&c, 1);
    EXPECT("accel_cls_neg_x", pf_accel_cls_feed(&c, -1000, 0, 0, 0, 0) == 0 && c.pose_r90 == 1);
    EXPECT("accel_cls_neg_x", pf_accel_cls_feed(&c, -1000, 0, 0, 1500, 0) == 1 && c.pose_r90 == 0);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_blocked", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_blocked", pf_accel_cls_feed(&c, 0, -1020, 0, 5000, 1) == 0 && c.pose_r90 == 0 && c.cand_valid == 0);
    EXPECT("accel_cls_blocked", pf_accel_cls_feed(&c, 0, -1020, 0, 5000, 0) == 0 && c.pose_r90 == 0);
    EXPECT("accel_cls_blocked", pf_accel_cls_feed(&c, 0, -1020, 0, 6499, 0) == 0 && c.pose_r90 == 0);
    EXPECT("accel_cls_blocked", pf_accel_cls_feed(&c, 0, -1020, 0, 6500, 0) == 1 && c.pose_r90 == 1);
}

void test_accel(int *n, int *fail) {
    test_missing(n, fail);
    test_wrong_name(n, fail);
    test_two_devices(n, fail);
    test_garbage(n, fail);
    test_range(n, fail);
    test_symlink(n, fail);
    test_cls(n, fail);
    clear_root();
}
