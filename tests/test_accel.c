#define _GNU_SOURCE
/* Accelerometer discovery and the orientation classifier.
   Names below are the checks a revert must fail. */
#include "accel.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "tmp_sweep.h"

#define EXPECT(name, cond) do { \
    (*n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, name); \
        (*fail)++; \
    } \
} while (0)

static int write_file(const char *path, const char *body);
static int write_file_at(const char *dir, const char *name, const char *body);
static int unlinkat_scale(const char *dir, const char *name);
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

/* Real directory under <root>/devices/platform/. The bus entry is a
   relative symlink, which is how sysfs publishes iio:deviceN. */
static int make_dev(const char *devs, const char *entry, const char *name,
                    const char *x, const char *y, const char *z, char *dir, size_t cap) {
    char root[512];
    char top[640], plat[700], linkpath[800], target[160];
    const char *suf = "/bus/iio/devices";
    size_t dl, sl;
    if (!devs || !entry || !dir) return -1;
    dl = strlen(devs);
    sl = strlen(suf);
    if (dl < sl || strcmp(devs + (dl - sl), suf) != 0) return -1;
    if (dl - sl >= sizeof root) return -1;
    memcpy(root, devs, dl - sl);
    root[dl - sl] = 0;
    if (snprintf(top, sizeof top, "%s/devices", root) >= (int)sizeof top) return -1;
    if (snprintf(plat, sizeof plat, "%s/devices/platform", root) >= (int)sizeof plat) return -1;
    if (snprintf(dir, cap, "%s/%s", plat, entry) >= (int)cap) return -1;
    if (snprintf(linkpath, sizeof linkpath, "%s/%s", devs, entry) >= (int)sizeof linkpath)
        return -1;
    if (snprintf(target, sizeof target, "../../../devices/platform/%s", entry) >= (int)sizeof target)
        return -1;
    if (ensure_dir(top) != 0 || ensure_dir(plat) != 0 || ensure_dir(dir) != 0) return -1;
    if (name && write_file_at(dir, "name", name) != 0) return -1;
    if (x && write_file_at(dir, "in_accel_x_raw", x) != 0) return -1;
    if (y && write_file_at(dir, "in_accel_y_raw", y) != 0) return -1;
    if (z && write_file_at(dir, "in_accel_z_raw", z) != 0) return -1;
    unlink(linkpath);
    if (symlink(target, linkpath) != 0) return -1;
    return 0;
}

static int write_file_at(const char *dir, const char *name, const char *body) {
    char path[768];
    if (snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path) return -1;
    return write_file(path, body);
}

static void clear_root(void) { pf_accel_set_root(NULL); }

static void test_missing(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-miss-XXXXXX") != 0) root[0] = 0;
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
    pf_accel_set_root(root);
    EXPECT("accel_missing", pf_accel_present() == 0);
    if (make_dev(devs, "iio:device0", "sc7a20\n", NULL, "0\n", "0\n", dir, sizeof dir) != 0) {
        EXPECT("accel_missing", 0);
        clear_root();
        return;
    }
    pf_accel_set_root(root);
    EXPECT("accel_missing", pf_accel_present() == 1);
    EXPECT("accel_missing", pf_accel_read(&x, &y, &z) != 0);
    clear_root();
}

static void test_wrong_name(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-name-XXXXXX") != 0) root[0] = 0;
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

static int begin_err(const char *path, int *saved) {
    int fd;
    fflush(stderr);
    *saved = dup(STDERR_FILENO);
    if (*saved < 0) return -1;
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        close(*saved);
        *saved = -1;
        return -1;
    }
    if (dup2(fd, STDERR_FILENO) < 0) {
        close(fd);
        close(*saved);
        *saved = -1;
        return -1;
    }
    close(fd);
    return 0;
}

static void end_err(int saved) {
    fflush(stderr);
    if (saved >= 0) {
        dup2(saved, STDERR_FILENO);
        close(saved);
    }
    setvbuf(stderr, NULL, _IONBF, 0);
}

static int count_line(const char *path, const char *line) {
    FILE *f;
    char buf[256];
    int n = 0;
    f = fopen(path, "r");
    if (!f) return -1;
    while (fgets(buf, sizeof buf, f)) {
        if (strcmp(buf, line) == 0) n++;
    }
    fclose(f);
    return n;
}

static void test_two_devices(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-two-XXXXXX") != 0) root[0] = 0;
    char devs[640], dir[700], log1[700], log2[700];
    int x = 0, y = 0, z = 0;
    int saved = -1;
    int rc;
    const char *line = "pf1007: more than one sc7a20\n";
    if (!mkdtemp(root) || devices_dir(root, devs, sizeof devs) != 0) {
        EXPECT("accel_two_devices", 0);
        return;
    }
    /* "iio:device10" is lexicographically before "iio:device2". */
    if (make_dev(devs, "iio:device10", "sc7a20\n", "-10\n", "1\n", "1\n", dir, sizeof dir) != 0 ||
        make_dev(devs, "iio:device2", "sc7a20\n", "-2\n", "5\n", "6\n", dir, sizeof dir) != 0 ||
        make_dev(devs, "iio:device0", "lis3dh\n", "7\n", "8\n", "9\n", dir, sizeof dir) != 0) {
        EXPECT("accel_two_devices", 0);
        clear_root();
        return;
    }
    if (snprintf(log1, sizeof log1, "%s/log1", root) >= (int)sizeof log1 ||
        snprintf(log2, sizeof log2, "%s/log2", root) >= (int)sizeof log2) {
        EXPECT("accel_two_devices", 0);
        clear_root();
        return;
    }
    pf_accel_set_root(root);
    if (begin_err(log1, &saved) != 0) {
        EXPECT("accel_two_devices", 0);
        clear_root();
        return;
    }
    rc = pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_two_devices", rc == 0 && x == -2 && y == 5 && z == 6);
    EXPECT("accel_multi_log", count_line(log1, line) == 1);
    if (make_dev(devs, "iio:device0", "sc7a20\n", "-111\n", "1\n", "2\n", dir, sizeof dir) != 0) {
        EXPECT("accel_cache", 0);
        clear_root();
        return;
    }
    x = y = z = 0;
    EXPECT("accel_cache", pf_accel_read(&x, &y, &z) == 0 && x == -2 && y == 5 && z == 6);
    EXPECT("accel_cache", pf_accel_present() == 1);
    pf_accel_set_root(root);
    if (begin_err(log2, &saved) != 0) {
        EXPECT("accel_multi_log", 0);
        clear_root();
        return;
    }
    x = y = z = 0;
    rc = pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_two_devices", rc == 0 && x == -111 && y == 1 && z == 2);
    EXPECT("accel_multi_log", count_line(log2, line) == 0);
    clear_root();
}

static void test_rescan(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-scan-XXXXXX") != 0) root[0] = 0;
    char devs[640], dir2[700], dir0[700], raw[800];
    int x = 0, y = 0, z = 0;
    if (!mkdtemp(root) || devices_dir(root, devs, sizeof devs) != 0 ||
        make_dev(devs, "iio:device2", "sc7a20\n", "-1000\n", "0\n", "0\n", dir2, sizeof dir2) != 0 ||
        make_dev(devs, "iio:device0", "lis3dh\n", "1\n", "2\n", "3\n", dir0, sizeof dir0) != 0) {
        EXPECT("accel_rescan_limit", 0);
        return;
    }
    pf_accel_set_root(root);
    EXPECT("accel_rescan_limit", pf_accel_read(&x, &y, &z) == 0 && x == -1000);
    if (snprintf(raw, sizeof raw, "%s/in_accel_x_raw", dir2) >= (int)sizeof raw ||
        unlink(raw) != 0 ||
        make_dev(devs, "iio:device0", "sc7a20\n", "-111\n", "3\n", "4\n", dir0, sizeof dir0) != 0) {
        EXPECT("accel_rescan_limit", 0);
        clear_root();
        return;
    }
    x = y = z = 7;
    EXPECT("accel_rescan_limit", pf_accel_read(&x, &y, &z) != 0);
    EXPECT("accel_rescan_limit", pf_accel_present() == 0);
    EXPECT("accel_rescan_limit", pf_accel_read(&x, &y, &z) != 0);
    {
        struct timespec ts;
        ts.tv_sec = 3;
        ts.tv_nsec = 200000000;
        nanosleep(&ts, NULL);
    }
    x = y = z = 7;
    EXPECT("accel_rescan_after", pf_accel_read(&x, &y, &z) == 0 && x == -111 && y == 3 && z == 4);
    clear_root();
}

static void test_garbage(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-bad-XXXXXX") != 0) root[0] = 0;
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
    /* A bad integer stays on the cached device. The next poll can succeed
       without the 3 s rescan backoff. */
    EXPECT("accel_garbage", write_file_at(dir, "in_accel_x_raw", "-1000\n") == 0);
    x = y = z = 7;
    EXPECT("accel_garbage", pf_accel_read(&x, &y, &z) == 0 && x == -1000 && y == 0 && z == 0);
    clear_root();
}

static void test_range(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-rng-XXXXXX") != 0) root[0] = 0;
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

static int plant_named(const char *dir, const char *x) {
    if (ensure_dir(dir) != 0) return -1;
    if (write_file_at(dir, "name", "sc7a20\n") != 0) return -1;
    if (write_file_at(dir, "in_accel_x_raw", x) != 0) return -1;
    if (write_file_at(dir, "in_accel_y_raw", "0\n") != 0) return -1;
    if (write_file_at(dir, "in_accel_z_raw", "0\n") != 0) return -1;
    return 0;
}

static void test_symlink(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-lnk-XXXXXX") != 0) root[0] = 0;
    char outside[384];
    if (pf_tmp_template(outside, sizeof outside, "pf1007-accel-out-XXXXXX") != 0) outside[0] = 0;
    char devs[640], dir[700], linkpath[800], raw[800], namepath[800];
    char side[700], extra[700], outdir[700], busdir[800];
    struct stat st;
    int x = 0, y = 0, z = 0;
    if (!mkdtemp(root) || !mkdtemp(outside) || devices_dir(root, devs, sizeof devs) != 0) {
        EXPECT("accel_symlink", 0);
        return;
    }
    if (make_dev(devs, "iio:device0", "sc7a20\n", "-1000\n", "0\n", "0\n", dir, sizeof dir) != 0) {
        EXPECT("accel_symlink", 0);
        return;
    }
    snprintf(linkpath, sizeof linkpath, "%s/iio:device0", devs);
    EXPECT("accel_symlink", lstat(linkpath, &st) == 0 && S_ISLNK(st.st_mode));
    EXPECT("accel_symlink", lstat(dir, &st) == 0 && S_ISDIR(st.st_mode));
    {
        char got[160];
        ssize_t ln = readlink(linkpath, got, sizeof got - 1);
        if (ln < 0) ln = 0;
        got[ln] = 0;
        /* From bus/iio/devices, three ".." is <root>, then devices/. */
        EXPECT("accel_symlink", strcmp(got, "../../../devices/platform/iio:device0") == 0);
    }
    pf_accel_set_root(root);
    EXPECT("accel_symlink", pf_accel_present() == 1);
    EXPECT("accel_symlink", pf_accel_read(&x, &y, &z) == 0 && x == -1000 && y == 0 && z == 0);

    /* Outside <root>/devices, including a devices- prefix and another root. */
    if (unlink(linkpath) != 0) {
        EXPECT("accel_symlink_outside", 0);
        clear_root();
        return;
    }
    if (snprintf(side, sizeof side, "%s/side/iio:device1", root) >= (int)sizeof side ||
        snprintf(extra, sizeof extra, "%s/devices-extra/iio:device2", root) >= (int)sizeof extra ||
        snprintf(outdir, sizeof outdir, "%s/iio:device3", outside) >= (int)sizeof outdir ||
        snprintf(busdir, sizeof busdir, "%s/iio:device4", devs) >= (int)sizeof busdir) {
        EXPECT("accel_symlink_outside", 0);
        clear_root();
        return;
    }
    {
        char parent[700];
        snprintf(parent, sizeof parent, "%s/side", root);
        if (ensure_dir(parent) != 0 || plant_named(side, "-1000\n") != 0) {
            EXPECT("accel_symlink_outside", 0);
            clear_root();
            return;
        }
        snprintf(parent, sizeof parent, "%s/devices-extra", root);
        if (ensure_dir(parent) != 0 || plant_named(extra, "-1000\n") != 0 ||
            plant_named(outdir, "-1000\n") != 0 || plant_named(busdir, "-1000\n") != 0) {
            EXPECT("accel_symlink_outside", 0);
            clear_root();
            return;
        }
    }
    {
        char l1[800], l2[800], l3[800];
        snprintf(l1, sizeof l1, "%s/iio:device1", devs);
        snprintf(l2, sizeof l2, "%s/iio:device2", devs);
        snprintf(l3, sizeof l3, "%s/iio:device3", devs);
        /* iio:device4 is a real directory on the bus, not under devices/. */
        if (symlink("../../../side/iio:device1", l1) != 0 ||
            symlink("../../../devices-extra/iio:device2", l2) != 0 ||
            symlink(outdir, l3) != 0) {
            EXPECT("accel_symlink_outside", 0);
            clear_root();
            return;
        }
    }
    pf_accel_set_root(root);
    EXPECT("accel_symlink_outside", pf_accel_present() == 0);
    EXPECT("accel_symlink_outside", pf_accel_read(&x, &y, &z) != 0);
    clear_root();

    /* The good device again, with name as a symlink to a regular file. */
    {
        char realname[800];
        if (make_dev(devs, "iio:device0", "sc7a20\n", "-1000\n", "0\n", "0\n", dir, sizeof dir) != 0 ||
            snprintf(namepath, sizeof namepath, "%s/name", dir) >= (int)sizeof namepath ||
            snprintf(realname, sizeof realname, "%s/name.real", dir) >= (int)sizeof realname ||
            rename(namepath, realname) != 0 ||
            symlink("name.real", namepath) != 0) {
            EXPECT("accel_symlink_name", 0);
            clear_root();
            return;
        }
        EXPECT("accel_symlink_name", lstat(namepath, &st) == 0 && S_ISLNK(st.st_mode));
        pf_accel_set_root(root);
        EXPECT("accel_symlink_name", pf_accel_present() == 0);
        EXPECT("accel_symlink_name", pf_accel_read(&x, &y, &z) != 0);
        clear_root();
        if (unlink(namepath) != 0 || rename(realname, namepath) != 0) {
            EXPECT("accel_symlink_raw", 0);
            return;
        }
    }
    if (snprintf(raw, sizeof raw, "%s/in_accel_x_raw", dir) >= (int)sizeof raw ||
        unlink(raw) != 0 ||
        write_file_at(dir, "xval", "-1000\n") != 0 ||
        symlink("xval", raw) != 0) {
        EXPECT("accel_symlink_raw", 0);
        clear_root();
        return;
    }
    EXPECT("accel_symlink_raw", lstat(raw, &st) == 0 && S_ISLNK(st.st_mode));
    pf_accel_set_root(root);
    EXPECT("accel_symlink_raw", pf_accel_present() == 1);
    EXPECT("accel_symlink_raw", pf_accel_read(&x, &y, &z) != 0);
    clear_root();
}

static void test_not_reg(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-fifo-XXXXXX") != 0) root[0] = 0;
    char devs[640], dir[700], raw[800];
    int w = -1;
    int x = 1, y = 1, z = 1;
    if (!mkdtemp(root) || devices_dir(root, devs, sizeof devs) != 0 ||
        make_dev(devs, "iio:device0", "sc7a20\n", NULL, "0\n", "0\n", dir, sizeof dir) != 0) {
        EXPECT("accel_not_reg", 0);
        return;
    }
    if (snprintf(raw, sizeof raw, "%s/in_accel_x_raw", dir) >= (int)sizeof raw ||
        mkfifo(raw, 0644) != 0) {
        EXPECT("accel_not_reg", 0);
        return;
    }
    w = open(raw, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (w < 0 || write(w, "-1000\n", 6) != 6) {
        EXPECT("accel_not_reg", 0);
        if (w >= 0) close(w);
        return;
    }
    pf_accel_set_root(root);
    EXPECT("accel_not_reg", pf_accel_present() == 1);
    EXPECT("accel_not_reg", pf_accel_read(&x, &y, &z) != 0);
    close(w);
    clear_root();
}

static int cand(int x, int y, int z, int *rot) {
    return pf_accel_candidate(x, y, z, rot);
}

/* 1 if any sample in [t0, t1] switches. Steps of 250 ms, then t1. */
static int feed_every(pf_accel_cls_t *c, int x, int y, int z,
                      int64_t t0, int64_t t1, int blocked) {
    int64_t t;
    int sw = 0;
    for (t = t0; t < t1; t += 250) {
        if (pf_accel_cls_feed(c, x, y, z, t, blocked)) sw = 1;
    }
    if (pf_accel_cls_feed(c, x, y, z, t1, blocked)) sw = 1;
    return sw;
}

static void test_cls(int *n, int *fail) {
    pf_accel_cls_t c;
    int rot = -1;
    EXPECT("accel_cls_neg_x", cand(-1000, 50, 100, &rot) == 1 && rot == 0);
    EXPECT("accel_cls_neg_x", cand(-800, -600, 0, &rot) == 1 && rot == 0);
    EXPECT("accel_cls_pos_y", cand(-4, 1000, 257, &rot) == 1 && rot == 3);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_pos_y", pf_accel_cls_feed(&c, -4, 1000, 257, 0, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_pos_y", pf_accel_cls_feed(&c, -4, 1000, 257, 1500, 0) == 1 && c.pose == 3);
    EXPECT("accel_cls_neg_y", cand(-4, -1020, 257, &rot) == 1 && rot == 1);
    EXPECT("accel_cls_pos_x", cand(1000, -4, 257, &rot) == 1 && rot == 2);
    pf_accel_cls_init(&c, 1);
    EXPECT("accel_cls_pos_x", pf_accel_cls_feed(&c, 1000, 0, 0, 0, 0) == 0 && c.pose == 1);
    EXPECT("accel_cls_pos_x", pf_accel_cls_feed(&c, 1000, 0, 0, 1500, 0) == 1 && c.pose == 2);
    EXPECT("accel_cls_flat", cand(100, -200, 1000, &rot) == 0);
    EXPECT("accel_cls_flat", cand(0, 0, -1000, &rot) == 0);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_flat", feed_every(&c, 0, -1000, 0, 0, 1000, 0) == 0);
    EXPECT("accel_cls_flat", pf_accel_cls_feed(&c, 100, 0, 1000, 1000, 0) == 0 && c.cand_valid == 0);
    EXPECT("accel_cls_flat", feed_every(&c, 0, -1000, 0, 1000, 2499, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_flat", pf_accel_cls_feed(&c, 0, -1000, 0, 2500, 0) == 1 && c.pose == 1);
    EXPECT("accel_cls_ambiguous", cand(-799, -600, 0, &rot) == 0);
    EXPECT("accel_cls_ambiguous", cand(-1000, -1000, 0, &rot) == 0);
    EXPECT("accel_cls_ambiguous", cand(-1000, 0, -1000, &rot) == 0);
    EXPECT("accel_cls_below", cand(-599, 0, 0, &rot) == 0);
    EXPECT("accel_cls_below", cand(0, 599, 0, &rot) == 0);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_debounce_short", feed_every(&c, 0, -1020, 0, 1000, 2499, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_debounce_met", pf_accel_cls_feed(&c, 0, -1020, 0, 2500, 0) == 1 && c.pose == 1);
    /* 1500 ms between samples is inside the 2000 ms gap, so this switches.
       A gap limit of 500 ms would restart and stay on pose 0. */
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_sparse", pf_accel_cls_feed(&c, 0, -1020, 0, 1000, 0) == 0);
    EXPECT("accel_cls_sparse", pf_accel_cls_feed(&c, 0, -1020, 0, 2500, 0) == 1 && c.pose == 1);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_gap_exact", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_gap_exact", pf_accel_cls_feed(&c, 0, -1020, 0, 2000, 0) == 1 && c.pose == 1);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_gap_restart", pf_accel_cls_feed(&c, 0, -1020, 0, 1000, 0) == 0);
    EXPECT("accel_cls_gap_restart", pf_accel_cls_feed(&c, 0, -1020, 0, 3001, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_gap_restart", pf_accel_cls_feed(&c, 0, -1020, 0, 4501, 0) == 1 && c.pose == 1);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_cadence", pf_accel_cls_feed(&c, 0, 1000, 0, 0, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_cadence", pf_accel_cls_feed(&c, 0, 1000, 0, 1100, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_cadence", pf_accel_cls_feed(&c, 0, 1000, 0, 2200, 0) == 1 && c.pose == 3);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_window", feed_every(&c, 0, -1020, 0, 0, 1000, 0) == 0);
    EXPECT("accel_cls_window", pf_accel_cls_feed(&c, 100, 0, 1000, 1250, 0) == 0 && c.cand_valid == 0);
    EXPECT("accel_cls_window", pf_accel_cls_feed(&c, 0, -1020, 0, 1250, 0) == 0);
    EXPECT("accel_cls_window", pf_accel_cls_feed(&c, 0, -1020, 0, 2750, 0) == 1 && c.pose == 1);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_window_restart", pf_accel_cls_feed(&c, 0, -1020, 0, 1250, 0) == 0);
    EXPECT("accel_cls_window_restart", pf_accel_cls_feed(&c, 0, -1020, 0, 3251, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_window_restart", pf_accel_cls_feed(&c, 0, -1020, 0, 4751, 0) == 1 && c.pose == 1);
    pf_accel_cls_init(&c, 1);
    EXPECT("accel_cls_neg_x", feed_every(&c, -1000, 0, 0, 0, 1500, 0) == 1 && c.pose == 0);
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_blocked", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_blocked", pf_accel_cls_feed(&c, 0, -1020, 0, 5000, 1) == 0 && c.pose == 0 && c.cand_valid == 0);
    EXPECT("accel_cls_blocked", feed_every(&c, 0, -1020, 0, 5000, 6499, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_blocked", pf_accel_cls_feed(&c, 0, -1020, 0, 6500, 0) == 1 && c.pose == 1);

    /* read_ms 0 keeps the 2000 ms floor. 2.5x widens it. The cap is 30 s. */
    EXPECT("accel_gap_limit", pf_accel_gap_limit(0) == PF_ACCEL_GAP_MS);
    EXPECT("accel_gap_limit", pf_accel_gap_limit(-1) == PF_ACCEL_GAP_MS);
    EXPECT("accel_gap_limit", pf_accel_gap_limit(800) == 2000);
    EXPECT("accel_gap_limit", pf_accel_gap_limit(801) == 2002);
    EXPECT("accel_gap_limit", pf_accel_gap_limit(6000) == 15000);
    EXPECT("accel_gap_limit", pf_accel_gap_limit(6800) == 17000);
    EXPECT("accel_gap_limit", pf_accel_gap_limit(12000) == PF_ACCEL_GAP_CAP_MS);
    EXPECT("accel_gap_limit", pf_accel_gap_limit(40000) == PF_ACCEL_GAP_CAP_MS);

    /* A 6 s read (1 Hz, three axes) accepts the 6.8 s until the next sample.
       The same stamps with an unmeasured read still restart. */
    pf_accel_cls_init(&c, 0);
    EXPECT("accel_cls_slow_floor", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_slow_floor",
           pf_accel_cls_feed(&c, 0, -1020, 0, 6800, 0) == 0 && c.pose == 0);
    pf_accel_cls_init(&c, 0);
    pf_accel_cls_set_read_ms(&c, 6000);
    EXPECT("accel_cls_slow", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_slow",
           pf_accel_cls_feed(&c, 0, -1020, 0, 6800, 0) == 1 && c.pose == 1);
    /* A wide limit does not shrink the 1500 ms span. */
    pf_accel_cls_init(&c, 0);
    pf_accel_cls_set_read_ms(&c, 6000);
    EXPECT("accel_cls_slow_span", pf_accel_cls_feed(&c, 0, 1000, 0, 0, 0) == 0);
    EXPECT("accel_cls_slow_span", pf_accel_cls_feed(&c, 0, 1000, 0, 1100, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_slow_span", pf_accel_cls_feed(&c, 0, 1000, 0, 2200, 0) == 1 && c.pose == 3);
    /* Exact scaled edge commits. One millisecond past it restarts. */
    pf_accel_cls_init(&c, 0);
    pf_accel_cls_set_read_ms(&c, 6000);
    EXPECT("accel_cls_slow_edge", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_slow_edge",
           pf_accel_cls_feed(&c, 0, -1020, 0, 15000, 0) == 1 && c.pose == 1);
    pf_accel_cls_init(&c, 0);
    pf_accel_cls_set_read_ms(&c, 6000);
    EXPECT("accel_cls_slow_gap", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_slow_gap",
           pf_accel_cls_feed(&c, 0, -1020, 0, 15001, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_slow_gap",
           pf_accel_cls_feed(&c, 0, -1020, 0, 15001 + 6800, 0) == 1 && c.pose == 1);
    /* A fast read stays on the 2000 ms floor. */
    pf_accel_cls_init(&c, 0);
    pf_accel_cls_set_read_ms(&c, 200);
    EXPECT("accel_cls_slow_fast", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_slow_fast",
           pf_accel_cls_feed(&c, 0, -1020, 0, 2000, 0) == 1 && c.pose == 1);
    pf_accel_cls_init(&c, 0);
    pf_accel_cls_set_read_ms(&c, 200);
    EXPECT("accel_cls_slow_fast", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_slow_fast",
           pf_accel_cls_feed(&c, 0, -1020, 0, 2001, 0) == 0 && c.pose == 0);
    /* Cap: 2.5 times a very long read is 30 s, not more. */
    pf_accel_cls_init(&c, 0);
    pf_accel_cls_set_read_ms(&c, 40000);
    EXPECT("accel_cls_slow_cap", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_slow_cap",
           pf_accel_cls_feed(&c, 0, -1020, 0, PF_ACCEL_GAP_CAP_MS, 0) == 1 && c.pose == 1);
    pf_accel_cls_init(&c, 0);
    pf_accel_cls_set_read_ms(&c, 40000);
    EXPECT("accel_cls_slow_cap", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_slow_cap",
           pf_accel_cls_feed(&c, 0, -1020, 0, PF_ACCEL_GAP_CAP_MS + 1, 0) == 0 && c.pose == 0);
    /* A different pose, a flat sample, or a block drops the slow window. */
    pf_accel_cls_init(&c, 0);
    pf_accel_cls_set_read_ms(&c, 6000);
    EXPECT("accel_cls_slow_flip", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_slow_flip",
           pf_accel_cls_feed(&c, 0, 1000, 0, 6800, 0) == 0 && c.pose == 0 && c.cand == 3);
    EXPECT("accel_cls_slow_flip",
           pf_accel_cls_feed(&c, 0, 1000, 0, 13600, 0) == 1 && c.pose == 3);
    pf_accel_cls_init(&c, 0);
    pf_accel_cls_set_read_ms(&c, 6000);
    EXPECT("accel_cls_slow_flat", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_slow_flat",
           pf_accel_cls_feed(&c, 0, 0, 1000, 6800, 0) == 0 && c.cand_valid == 0 && c.pose == 0);
    EXPECT("accel_cls_slow_flat",
           pf_accel_cls_feed(&c, 0, -1020, 0, 13600, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_slow_flat",
           pf_accel_cls_feed(&c, 0, -1020, 0, 20400, 0) == 1 && c.pose == 1);
    pf_accel_cls_init(&c, 0);
    pf_accel_cls_set_read_ms(&c, 6000);
    EXPECT("accel_cls_slow_block", pf_accel_cls_feed(&c, 0, -1020, 0, 0, 0) == 0);
    EXPECT("accel_cls_slow_block",
           pf_accel_cls_feed(&c, 0, -1020, 0, 6800, 1) == 0 && c.cand_valid == 0 && c.pose == 0);
    EXPECT("accel_cls_slow_block",
           pf_accel_cls_feed(&c, 0, -1020, 0, 13600, 0) == 0 && c.pose == 0);
    EXPECT("accel_cls_slow_block",
           pf_accel_cls_feed(&c, 0, -1020, 0, 20400, 0) == 1 && c.pose == 1);
}

static void test_parse(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-par-XXXXXX") != 0) root[0] = 0;
    char devs[640], dir[700];
    int x, y, z;
    const char *good[] = {"-0\n", "+1000\n", "0100\n", "1000\r\n"};
    const int want[] = {0, 1000, 100, 1000};
    size_t i;
    if (!mkdtemp(root) || devices_dir(root, devs, sizeof devs) != 0 ||
        make_dev(devs, "iio:device0", "sc7a20\n", "0\n", "0\n", "0\n", dir, sizeof dir) != 0) {
        EXPECT("accel_parse", 0);
        return;
    }
    pf_accel_set_root(root);
    for (i = 0; i < sizeof good / sizeof good[0]; i++) {
        x = y = z = 7;
        if (write_file_at(dir, "in_accel_x_raw", good[i]) != 0) {
            EXPECT("accel_parse", 0);
            break;
        }
        EXPECT("accel_parse", pf_accel_read(&x, &y, &z) == 0 && x == want[i]);
    }
    EXPECT("accel_parse", write_file_at(dir, "in_accel_x_raw", "9223372036854775808\n") == 0);
    x = 7;
    EXPECT("accel_parse", pf_accel_read(&x, &y, &z) != 0);
    clear_root();
}

static void test_scale(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-scl-XXXXXX") != 0) root[0] = 0;
    char devs[640], dir[700], raw[800];
    int x = 0, y = 0, z = 0;
    int r90 = -1;
    struct stat st;
    if (!mkdtemp(root) || devices_dir(root, devs, sizeof devs) != 0 ||
        make_dev(devs, "iio:device0", "sc7a20\n", "-1000\n", "0\n", "0\n", dir, sizeof dir) != 0) {
        EXPECT("accel_scale_2g", 0);
        return;
    }
    pf_accel_set_root(root);
    EXPECT("accel_scale_2g", pf_accel_read(&x, &y, &z) == 0 && x == -1000);
    EXPECT("accel_scale_2g", write_file_at(dir, "in_accel_scale", "0.00980665\n") == 0);
    EXPECT("accel_scale_2g", pf_accel_read(&x, &y, &z) == 0 && x == -1000 && y == 0 && z == 0);
    EXPECT("accel_scale_2g", cand(x, y, z, &r90) == 1 && r90 == 0);
    EXPECT("accel_scale_4g", write_file_at(dir, "in_accel_scale", "0.0196133\n") == 0);
    EXPECT("accel_scale_4g", write_file_at(dir, "in_accel_x_raw", "-500\n") == 0);
    EXPECT("accel_scale_4g", pf_accel_read(&x, &y, &z) == 0 && x == -1000);
    EXPECT("accel_scale_4g", cand(x, y, z, &r90) == 1 && r90 == 0);
    EXPECT("accel_scale_4g", write_file_at(dir, "in_accel_x_raw", "-300\n") == 0);
    EXPECT("accel_scale_4g", pf_accel_read(&x, &y, &z) == 0 && x == -600);
    EXPECT("accel_scale_4g", cand(x, y, z, &r90) == 1 && r90 == 0);
    EXPECT("accel_scale_4g", write_file_at(dir, "in_accel_x_raw", "-299\n") == 0);
    EXPECT("accel_scale_4g", pf_accel_read(&x, &y, &z) == 0 && x == -598);
    EXPECT("accel_scale_4g", cand(x, y, z, &r90) == 0);
    EXPECT("accel_scale_axis", write_file_at(dir, "in_accel_scale", "0.00980665\n") == 0);
    EXPECT("accel_scale_axis", write_file_at(dir, "in_accel_x_scale", "0.0196133\n") == 0);
    EXPECT("accel_scale_axis", write_file_at(dir, "in_accel_x_raw", "-300\n") == 0);
    EXPECT("accel_scale_axis", pf_accel_read(&x, &y, &z) == 0 && x == -600 && y == 0);
    EXPECT("accel_scale_axis", cand(x, y, z, &r90) == 1 && r90 == 0);
    EXPECT("accel_scale_axis", write_file_at(dir, "in_accel_y_scale", "0.0196133\r\n") == 0);
    EXPECT("accel_scale_axis", write_file_at(dir, "in_accel_x_raw", "0\n") == 0);
    EXPECT("accel_scale_axis", write_file_at(dir, "in_accel_y_raw", "-300\n") == 0);
    EXPECT("accel_scale_axis", pf_accel_read(&x, &y, &z) == 0 && x == 0 && y == -600);
    EXPECT("accel_scale_axis", cand(x, y, z, &r90) == 1 && r90 == 1);
    EXPECT("accel_scale_junk", write_file_at(dir, "in_accel_scale", "nope\n") == 0);
    EXPECT("accel_scale_junk", unlinkat_scale(dir, "in_accel_x_scale") == 0);
    EXPECT("accel_scale_junk", unlinkat_scale(dir, "in_accel_y_scale") == 0);
    x = 7;
    EXPECT("accel_scale_junk", pf_accel_read(&x, &y, &z) != 0);
    EXPECT("accel_scale_junk", pf_accel_present() == 1);
    if (snprintf(raw, sizeof raw, "%s/in_accel_scale", dir) >= (int)sizeof raw ||
        unlink(raw) != 0 ||
        write_file_at(dir, "scale.real", "0.00980665\n") != 0 ||
        symlink("scale.real", raw) != 0) {
        EXPECT("accel_scale_link", 0);
        clear_root();
        return;
    }
    EXPECT("accel_scale_link", lstat(raw, &st) == 0 && S_ISLNK(st.st_mode));
    EXPECT("accel_scale_link", pf_accel_read(&x, &y, &z) != 0);
    clear_root();
}

static int unlinkat_scale(const char *dir, const char *name) {
    char path[800];
    if (snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path) return -1;
    if (unlink(path) != 0 && errno != ENOENT) return -1;
    return 0;
}

static void test_cached(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-cfd-XXXXXX") != 0) root[0] = 0;
    char devs[640], dir[700], linkpath[800];
    int x = 0, y = 0, z = 0;
    if (!mkdtemp(root) || devices_dir(root, devs, sizeof devs) != 0 ||
        make_dev(devs, "iio:device0", "sc7a20\n", "-1000\n", "0\n", "0\n", dir, sizeof dir) != 0) {
        EXPECT("accel_cached_fd", 0);
        return;
    }
    pf_accel_set_root(root);
    EXPECT("accel_cached_fd", pf_accel_read(&x, &y, &z) == 0 && x == -1000);
    if (snprintf(linkpath, sizeof linkpath, "%s/iio:device0", devs) >= (int)sizeof linkpath ||
        unlink(linkpath) != 0) {
        EXPECT("accel_cached_fd", 0);
        clear_root();
        return;
    }
    x = y = z = 7;
    EXPECT("accel_cached_fd", pf_accel_read(&x, &y, &z) == 0 && x == -1000 && y == 0 && z == 0);
    clear_root();
}

static int attr_path(const char *dir, const char *name, char *out, size_t cap) {
    return snprintf(out, cap, "%s/%s", dir, name) < (int)cap ? 0 : -1;
}

static int clear_attr(const char *dir, const char *name) {
    char path[800];
    struct stat st;
    if (attr_path(dir, name, path, sizeof path) != 0) return -1;
    if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
    if (S_ISDIR(st.st_mode)) return rmdir(path) == 0 ? 0 : -1;
    return unlink(path) == 0 ? 0 : -1;
}

static int set_attr(const char *dir, const char *name, const char *body) {
    if (clear_attr(dir, name) != 0) return -1;
    if (!body) return 0;
    return write_file_at(dir, name, body);
}

static int attr_is(const char *dir, const char *name, const char *body) {
    char path[800], buf[128];
    int fd;
    ssize_t n;
    if (!body || attr_path(dir, name, path, sizeof path) != 0) return 0;
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    n = read(fd, buf, sizeof buf - 1);
    if (close(fd) != 0 || n < 0 || (size_t)n >= sizeof buf) return 0;
    buf[n] = 0;
    return strcmp(buf, body) == 0;
}

static int count_prefix(const char *path, const char *prefix) {
    FILE *f;
    char buf[256];
    int n = 0;
    size_t k;
    if (!prefix) return -1;
    k = strlen(prefix);
    f = fopen(path, "r");
    if (!f) return -1;
    while (fgets(buf, sizeof buf, f)) {
        if (strncmp(buf, prefix, k) == 0) n++;
    }
    fclose(f);
    return n;
}

static void rate_quiet(void) {
    pf_accel_reader_stop();
    pf_accel_test_script(1);
    pf_accel_test_block(0);
    pf_accel_set_watch(0);
}

/* ODR choice. test_missing already opened a device with no rate file, so
   the once-only line is latched. Reset it here. */
static void test_rate(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-accel-odr-XXXXXX") != 0) root[0] = 0;
    char devs[640], dir[700], logp[700], freq[800], realp[800];
    char denied[160];
    const char *full = "1 10 25 50 100 200 400 1600\n";
    const char *prefix = "pf1007: accel rate:";
    int x = 0, y = 0, z = 0;
    int saved = -1;
    int rc;
    if (!mkdtemp(root) || devices_dir(root, devs, sizeof devs) != 0 ||
        make_dev(devs, "iio:device0", "sc7a20\n", "-1000\n", "0\n", "0\n", dir, sizeof dir) != 0 ||
        snprintf(logp, sizeof logp, "%s/log", root) >= (int)sizeof logp) {
        EXPECT("accel_rate_25", 0);
        return;
    }
    pf_accel_test_reset_rate_log();

    if (set_attr(dir, "sampling_frequency_available", full) != 0 ||
        set_attr(dir, "sampling_frequency", "1\n") != 0) {
        EXPECT("accel_rate_25", 0);
        goto out;
    }
    pf_accel_set_root(root);
    if (begin_err(logp, &saved) != 0) {
        EXPECT("accel_rate_25", 0);
        goto out;
    }
    rc = pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_rate_25", rc == 0 && x == -1000 && y == 0 && z == 0);
    EXPECT("accel_rate_25", attr_is(dir, "sampling_frequency", "25\n"));
    EXPECT("accel_rate_25", count_prefix(logp, prefix) == 0);

    /* 100 is listed and already >= 20. A mode of 0444 would log if we wrote. */
    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency_available", full) != 0 ||
        set_attr(dir, "sampling_frequency", "100\n") != 0 ||
        attr_path(dir, "sampling_frequency", freq, sizeof freq) != 0 ||
        chmod(freq, 0444) != 0) {
        EXPECT("accel_rate_keep", 0);
        goto out;
    }
    pf_accel_set_root(root);
    if (begin_err(logp, &saved) != 0) {
        EXPECT("accel_rate_keep", 0);
        goto out;
    }
    rc = pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_rate_keep", rc == 0 && x == -1000);
    EXPECT("accel_rate_keep", attr_is(dir, "sampling_frequency", "100\n"));
    EXPECT("accel_rate_keep", count_prefix(logp, prefix) == 0);

    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency", "50\n") != 0) {
        EXPECT("accel_rate_keep50", 0);
        goto out;
    }
    pf_accel_set_root(root);
    if (begin_err(logp, &saved) != 0) {
        EXPECT("accel_rate_keep50", 0);
        goto out;
    }
    rc = pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_rate_keep50", rc == 0 && attr_is(dir, "sampling_frequency", "50\n"));
    EXPECT("accel_rate_keep50", count_prefix(logp, prefix) == 0);

    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency_available", "1 10 50 100\n") != 0 ||
        set_attr(dir, "sampling_frequency", "1\n") != 0) {
        EXPECT("accel_rate_lowest", 0);
        goto out;
    }
    pf_accel_set_root(root);
    EXPECT("accel_rate_lowest", pf_accel_read(&x, &y, &z) == 0);
    EXPECT("accel_rate_lowest", attr_is(dir, "sampling_frequency", "50\n"));

    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency_available", "1 10 30 40\n") != 0 ||
        set_attr(dir, "sampling_frequency", "1\n") != 0) {
        EXPECT("accel_rate_lowest", 0);
        goto out;
    }
    pf_accel_set_root(root);
    EXPECT("accel_rate_lowest", pf_accel_read(&x, &y, &z) == 0);
    EXPECT("accel_rate_lowest", attr_is(dir, "sampling_frequency", "30\n"));

    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency_available", "1 10\n") != 0 ||
        set_attr(dir, "sampling_frequency", "1\n") != 0) {
        EXPECT("accel_rate_slow", 0);
        goto out;
    }
    pf_accel_set_root(root);
    if (begin_err(logp, &saved) != 0) {
        EXPECT("accel_rate_slow", 0);
        goto out;
    }
    rc = pf_accel_read(&x, &y, &z);
    pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_rate_slow", rc == 0 && attr_is(dir, "sampling_frequency", "10\n"));
    EXPECT("accel_rate_slow", count_line(logp, "pf1007: accel rate: sampling_frequency too slow\n") == 1);

    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency_available", "1 10\n") != 0 ||
        set_attr(dir, "sampling_frequency", "10\n") != 0) {
        EXPECT("accel_rate_slow", 0);
        goto out;
    }
    pf_accel_set_root(root);
    if (begin_err(logp, &saved) != 0) {
        EXPECT("accel_rate_slow", 0);
        goto out;
    }
    rc = pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_rate_slow", rc == 0 && attr_is(dir, "sampling_frequency", "10\n"));
    EXPECT("accel_rate_slow", count_line(logp, "pf1007: accel rate: sampling_frequency too slow\n") == 1);

    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency_available", full) != 0 ||
        set_attr(dir, "sampling_frequency", "1\n") != 0 ||
        attr_path(dir, "sampling_frequency", freq, sizeof freq) != 0 ||
        chmod(freq, 0444) != 0) {
        EXPECT("accel_rate_ro", 0);
        goto out;
    }
    pf_accel_set_root(root);
    if (begin_err(logp, &saved) != 0) {
        EXPECT("accel_rate_ro", 0);
        goto out;
    }
    rc = pf_accel_read(&x, &y, &z);
    pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_rate_ro", rc == 0 && x == -1000);
    if (geteuid() == 0) {
        /* Mode bits do not stop root. The refused-write cases below still run. */
        EXPECT("accel_rate_ro", attr_is(dir, "sampling_frequency", "25\n"));
        EXPECT("accel_rate_ro", count_prefix(logp, prefix) == 0);
    } else {
        snprintf(denied, sizeof denied, "pf1007: accel rate: sampling_frequency: %s\n",
                 strerror(EACCES));
        EXPECT("accel_rate_ro", attr_is(dir, "sampling_frequency", "1\n"));
        EXPECT("accel_rate_ro", count_line(logp, denied) == 1);
    }

    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency_available", NULL) != 0 ||
        set_attr(dir, "sampling_frequency", "1\n") != 0) {
        EXPECT("accel_rate_missing", 0);
        goto out;
    }
    pf_accel_set_root(root);
    if (begin_err(logp, &saved) != 0) {
        EXPECT("accel_rate_missing", 0);
        goto out;
    }
    rc = pf_accel_read(&x, &y, &z);
    pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_rate_missing", rc == 0 && x == -1000);
    EXPECT("accel_rate_missing", attr_is(dir, "sampling_frequency", "1\n"));
    EXPECT("accel_rate_missing",
           count_line(logp, "pf1007: accel rate: sampling_frequency_available unreadable\n") == 1);

    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency_available", full) != 0 ||
        set_attr(dir, "sampling_frequency", NULL) != 0) {
        EXPECT("accel_rate_missing", 0);
        goto out;
    }
    pf_accel_set_root(root);
    if (begin_err(logp, &saved) != 0) {
        EXPECT("accel_rate_missing", 0);
        goto out;
    }
    rc = pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_rate_missing", rc == 0);
    EXPECT("accel_rate_missing",
           count_line(logp, "pf1007: accel rate: sampling_frequency unreadable\n") == 1);

    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency_available", "1,10,25\n") != 0 ||
        set_attr(dir, "sampling_frequency", "1\n") != 0) {
        EXPECT("accel_rate_bad", 0);
        goto out;
    }
    pf_accel_set_root(root);
    if (begin_err(logp, &saved) != 0) {
        EXPECT("accel_rate_bad", 0);
        goto out;
    }
    rc = pf_accel_read(&x, &y, &z);
    pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_rate_bad", rc == 0 && attr_is(dir, "sampling_frequency", "1\n"));
    EXPECT("accel_rate_bad",
           count_line(logp, "pf1007: accel rate: sampling_frequency_available bad\n") == 1);

    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency_available", "25.000000\n") != 0 ||
        set_attr(dir, "sampling_frequency", "1\n") != 0) {
        EXPECT("accel_rate_bad", 0);
        goto out;
    }
    pf_accel_set_root(root);
    if (begin_err(logp, &saved) != 0) {
        EXPECT("accel_rate_bad", 0);
        goto out;
    }
    rc = pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_rate_bad", rc == 0 && attr_is(dir, "sampling_frequency", "1\n"));
    EXPECT("accel_rate_bad",
           count_line(logp, "pf1007: accel rate: sampling_frequency_available bad\n") == 1);

    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency_available", full) != 0 ||
        set_attr(dir, "sampling_frequency", NULL) != 0 ||
        write_file_at(dir, "freq.real", "1\n") != 0 ||
        attr_path(dir, "sampling_frequency", freq, sizeof freq) != 0 ||
        attr_path(dir, "freq.real", realp, sizeof realp) != 0 ||
        symlink("freq.real", freq) != 0) {
        EXPECT("accel_rate_link", 0);
        goto out;
    }
    pf_accel_set_root(root);
    if (begin_err(logp, &saved) != 0) {
        EXPECT("accel_rate_link", 0);
        goto out;
    }
    rc = pf_accel_read(&x, &y, &z);
    end_err(saved);
    EXPECT("accel_rate_link", rc == 0 && x == -1000);
    EXPECT("accel_rate_link", attr_is(dir, "freq.real", "1\n"));
    EXPECT("accel_rate_link",
           count_line(logp, "pf1007: accel rate: sampling_frequency unreadable\n") == 1);
    (void)realp;

    /* A refused rate does not stop the reader or the axis read. */
    pf_accel_test_reset_rate_log();
    if (set_attr(dir, "sampling_frequency", NULL) != 0 ||
        set_attr(dir, "sampling_frequency_available", NULL) != 0) {
        EXPECT("accel_rate_reader", 0);
        goto out;
    }
    pf_accel_set_root(root);
    EXPECT("accel_rate_reader", pf_accel_read(&x, &y, &z) == 0 && x == -1000);
    pf_accel_test_script(0);
    pf_accel_set_watch(1);
    pf_accel_reader_start();
    usleep(200000);
    pf_accel_reader_stop();
    pf_accel_test_script(1);
    pf_accel_set_watch(0);
    x = 7;
    EXPECT("accel_rate_reader", pf_accel_read(&x, &y, &z) == 0 && x == -1000);
    EXPECT("accel_rate_reader", pf_accel_present() == 1);
out:
    rate_quiet();
    clear_root();
}

/* Producer publishes through pf_accel_test_publish (publish_locked under
   g_pub_mu). Consumer copies with pf_accel_latest. Both run together.
   Dropping the g_pub_mu lock on either side is a TSan data race. */
struct accel_pub_job {
    int go;
    int iters;
};

static void *accel_publish_thread(void *arg) {
    struct accel_pub_job *job = arg;
    int i;
    while (__atomic_load_n(&job->go, __ATOMIC_ACQUIRE) == 0) {
    }
    for (i = 0; i < job->iters; i++)
        pf_accel_test_publish(1000, 0, 0, 1, (int64_t)i);
    return NULL;
}

static void *accel_latest_thread(void *arg) {
    struct accel_pub_job *job = arg;
    int i;
    while (__atomic_load_n(&job->go, __ATOMIC_ACQUIRE) == 0) {
    }
    for (i = 0; i < job->iters; i++) {
        pf_accel_sample_t s;
        (void)pf_accel_latest(&s);
    }
    return NULL;
}

static void test_publish_latest(int *n, int *fail) {
    struct accel_pub_job job;
    pthread_t pub, sub;
    pf_accel_sample_t s;
    int iters = 40000;
    job.go = 0;
    job.iters = iters;
    if (pthread_create(&pub, NULL, accel_publish_thread, &job) != 0) {
        EXPECT("accel_publish_latest", 0);
        return;
    }
    if (pthread_create(&sub, NULL, accel_latest_thread, &job) != 0) {
        __atomic_store_n(&job.go, 1, __ATOMIC_RELEASE);
        EXPECT("accel_publish_latest", pthread_join(pub, NULL) == 0);
        EXPECT("accel_publish_latest", 0);
        return;
    }
    __atomic_store_n(&job.go, 1, __ATOMIC_RELEASE);
    EXPECT("accel_publish_latest", pthread_join(pub, NULL) == 0);
    EXPECT("accel_publish_latest", pthread_join(sub, NULL) == 0);
    EXPECT("accel_publish_latest", pf_accel_latest(&s) == 0 && s.ok == 1 && s.x == 1000);
    EXPECT("accel_publish_latest", s.seq != 0);
}

void test_accel(int *n, int *fail) {
    test_missing(n, fail);
    test_wrong_name(n, fail);
    test_two_devices(n, fail);
    test_rescan(n, fail);
    test_garbage(n, fail);
    test_range(n, fail);
    test_symlink(n, fail);
    test_not_reg(n, fail);
    test_parse(n, fail);
    test_scale(n, fail);
    test_cached(n, fail);
    test_cls(n, fail);
    test_rate(n, fail);
    test_publish_latest(n, fail);
    clear_root();
}
