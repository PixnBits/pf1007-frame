#define _GNU_SOURCE
/* Host checks for reset, the privileged request file, and the power-key bands.
   The run directory lives under the temp root. Nothing here opens a device node. */
#include "backend.h"
#include "config.h"
#include "input.h"
#include "priv.h"
#include "reset.h"
#include "store.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "tmp_sweep.h"

static int *g_n;
static int *g_fail;
static char g_root[256];
static char g_run[300];

static const char *k_sources = "home\tsynology\tHome\tnas.local\t1\n";
static const char *k_quick = "count=2\nsplash_ms=10\n";
static const char *k_slot = "valid=1\nslot=b\n";
static const char *k_orient_old = "enabled=1\nfixed=R90\n";
static const char *k_orient_new = "enabled=0\nfixed=R0\n";
static const char *k_share =
    "share_url=https://example.invalid/mo/sharing/demo\npassword=pw\n";

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static int write_abs(const char *path, const char *data) {
    int fd;
    size_t len, off = 0;
    if (!path || !data) return -1;
    fd = open(path, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    len = strlen(data);
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        off += (size_t)w;
    }
    if (close(fd) != 0) return -1;
    return 0;
}

static int rel_stat(const char *rel, struct stat *st) {
    char path[768];
    snprintf(path, sizeof path, "%s/%s", pf_config_dir(), rel);
    return lstat(path, st);
}

static int rel_exists(const char *rel) {
    struct stat st;
    return rel_stat(rel, &st) == 0;
}

static int rel_size(const char *rel, off_t *sz) {
    struct stat st;
    if (rel_stat(rel, &st) != 0) return -1;
    if (sz) *sz = st.st_size;
    return 0;
}

static int count_dir(const char *path) {
    DIR *d;
    struct dirent *de;
    int n = 0;
    d = opendir(path);
    if (!d) return -1;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.' &&
            (de->d_name[1] == 0 || (de->d_name[1] == '.' && de->d_name[2] == 0)))
            continue;
        n++;
    }
    closedir(d);
    return n;
}

static int count_rel(const char *rel) {
    char path[768];
    snprintf(path, sizeof path, "%s/%s", pf_config_dir(), rel);
    return count_dir(path);
}

static int read_text(const char *path, char *buf, size_t cap) {
    int fd;
    size_t off = 0;
    if (!buf || cap == 0) return -1;
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    while (off + 1 < cap) {
        ssize_t r = read(fd, buf + off, cap - 1 - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    close(fd);
    buf[off] = 0;
    return 0;
}

static int marker_is(const char *phase, int erase) {
    char buf[256];
    char want[64];
    if (pf_config_read("ui/reset.pending", buf, sizeof buf, NULL) != 0) return 0;
    snprintf(want, sizeof want, "phase=%s\n", phase);
    if (!strstr(buf, "v=1\n") || !strstr(buf, want)) return 0;
    if (erase) return strstr(buf, "erase_sources=1\n") != NULL;
    return strstr(buf, "erase_sources=0\n") != NULL;
}

static int prefs_are(int setup, int theme, int bright, int interval) {
    be_prefs_t p;
    if (pf_store_prefs_get(&p) != 0) return 0;
    return p.setup_done == setup && p.theme == theme && p.brightness == bright &&
           p.interval_s == interval && p.shuffle == 1 && p.captions == 1 &&
           p.dark_off == 1 && p.sleep_scheduled == 1 &&
           p.sleep_off_min == 22 * 60 && p.sleep_on_min == 7 * 60;
}

static int no_request(void) {
    char path[768];
    struct stat st;
    snprintf(path, sizeof path, "%s/priv-request", g_run);
    return lstat(path, &st) != 0;
}

static int request_body(char *buf, size_t cap) {
    char path[768];
    snprintf(path, sizeof path, "%s/priv-request", g_run);
    return read_text(path, buf, cap);
}

static void write_ack(unsigned id, const char *result) {
    char tmp[800];
    char dst[768];
    char body[64];
    int fd, n;
    size_t off = 0;
    n = snprintf(body, sizeof body, "id=%u\nresult=%s\n", id, result);
    if (n < 0 || (size_t)n >= sizeof body) return;
    snprintf(tmp, sizeof tmp, "%s/.ack.tmp.%ld", g_run, (long)getpid());
    snprintf(dst, sizeof dst, "%s/priv-ack", g_run);
    fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
    if (fd < 0) return;
    while (off < (size_t)n) {
        ssize_t w = write(fd, body + off, (size_t)n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp);
            return;
        }
        off += (size_t)w;
    }
    if (fsync(fd) != 0) {
        close(fd);
        unlink(tmp);
        return;
    }
    if (close(fd) != 0) {
        unlink(tmp);
        return;
    }
    if (rename(tmp, dst) != 0) unlink(tmp);
}

static int g_ack_ok;
static int g_ack_bad;

static void on_ack(unsigned id, const char *verb, const char *slot, void *ud) {
    (void)verb;
    (void)slot;
    (void)ud;
    if (g_ack_ok) write_ack(id, "ok");
    if (g_ack_bad) write_ack(id, "no");
}

static int plant(const char *photos) {
    be_prefs_t prefs;
    char path[768];
    char stage[768];
    char photo_line[512];
    int n;
    if (pf_store_init(pf_config_dir()) != 0) return -1;
    pf_store_prefs_defaults(&prefs);
    prefs.setup_done = 1;
    prefs.theme = 2;
    prefs.brightness = 3;
    prefs.interval_s = 300;
    if (pf_store_prefs_set(&prefs) != 0) return -1;
    if (pf_config_write("orientation.txt", k_orient_old, strlen(k_orient_old), 0) != 0)
        return -1;
    if (pf_config_write("sources.txt", k_sources, strlen(k_sources), 0) != 0) return -1;
    if (pf_store_secret_put("wifi", "home", "secret-wifi") != 0) return -1;
    if (pf_config_write("secrets/wifi.conf", "v=1\n", 4, 1) != 0) return -1;
    if (pf_store_secret_put("synology", "nas", "share-secret") != 0) return -1;
    if (pf_config_write("secrets/synology.conf", k_share, strlen(k_share), 1) != 0)
        return -1;
    if (pf_store_secret_put("pin", "home", "1234") != 0) return -1;
    if (pf_config_write("wifi.txt", "connected=1\nssid=Home\n", 22, 0) != 0) return -1;
    if (pf_config_write("cache/nas", "m\n", 2, 0) != 0) return -1;
    if (pf_config_write("cache/kept", "k\n", 2, 0) != 0) return -1;
    if (pf_config_write("synology.state", "ok\n", 3, 0) != 0) return -1;
    n = snprintf(photo_line, sizeof photo_line, "%s\n", photos);
    if (n < 0 || (size_t)n >= sizeof photo_line) return -1;
    if (pf_config_write("photo_dir", photo_line, (size_t)n, 0) != 0) return -1;
    if (pf_config_write("ui/upgrade_available", "1\n", 2, 0) != 0) return -1;
    if (pf_config_write("ui/quick_restarts", k_quick, strlen(k_quick), 0) != 0) return -1;
    if (pf_config_write("ui/other_slot", k_slot, strlen(k_slot), 0) != 0) return -1;
    if (pf_config_write("ui/keep.txt", "stay\n", 5, 0) != 0) return -1;
    snprintf(path, sizeof path, "%s/a.jpg", photos);
    if (write_abs(path, "a") != 0) return -1;
    snprintf(path, sizeof path, "%s/b.jpg", photos);
    if (write_abs(path, "b") != 0) return -1;
    snprintf(stage, sizeof stage, "%s/stage", photos);
    if (mkdir(stage, 0755) != 0 && errno != EEXIST) return -1;
    snprintf(path, sizeof path, "%s/stage/keep.bin", photos);
    if (write_abs(path, "k") != 0) return -1;
    return 0;
}

static int make_case(const char *name, char *cfg, size_t ncfg, char *photos, size_t nph) {
    snprintf(cfg, ncfg, "%s/%s", g_root, name);
    snprintf(photos, nph, "%s/%s-photos", g_root, name);
    if (mkdir(cfg, 0755) != 0) return -1;
    if (mkdir(photos, 0755) != 0) return -1;
    pf_config_set_dir(cfg);
    pf_reset_set_photo_dir(photos);
    pf_reset_test_stop(PF_RESET_STOP_NONE);
    pf_reset_test_fail_config(0);
    pf_config_debug_fail(0);
    return plant(photos);
}

static void check_survivors(void) {
    char buf[128];
    char slot[8];
    CHECK(pf_config_read("ui/quick_restarts", buf, sizeof buf, NULL) == 0);
    CHECK(strcmp(buf, k_quick) == 0);
    CHECK(pf_config_read("ui/upgrade_available", buf, sizeof buf, NULL) == 0);
    CHECK(strcmp(buf, "1\n") == 0);
    CHECK(pf_config_read("ui/other_slot", buf, sizeof buf, NULL) == 0);
    CHECK(strcmp(buf, k_slot) == 0);
    CHECK(pf_config_read("ui/keep.txt", buf, sizeof buf, NULL) == 0);
    CHECK(strcmp(buf, "stay\n") == 0);
    CHECK(rel_exists("photo_dir"));
    CHECK(pf_reset_other_slot(slot, sizeof slot) == 1);
    CHECK(strcmp(slot, "b") == 0);
    CHECK(!rel_exists("ui/reset.pending"));
    CHECK(no_request());
}

static void check_defaults(void) {
    char buf[64];
    CHECK(prefs_are(0, 0, 0, 60));
    CHECK(pf_config_read("orientation.txt", buf, sizeof buf, NULL) == 0);
    CHECK(strcmp(buf, k_orient_new) == 0);
    CHECK(!rel_exists("wifi.txt"));
    CHECK(!rel_exists("secrets/wifi.conf"));
    CHECK(!rel_exists("secrets/wifi-home"));
}

static void check_kept_sources(const char *photos) {
    char buf[256];
    CHECK(pf_config_read("sources.txt", buf, sizeof buf, NULL) == 0);
    CHECK(strcmp(buf, k_sources) == 0);
    CHECK(rel_exists("secrets/synology.conf"));
    CHECK(rel_exists("secrets/synology-nas"));
    CHECK(rel_exists("secrets/pin-home"));
    CHECK(rel_exists("cache/nas"));
    CHECK(rel_exists("cache/kept"));
    CHECK(rel_exists("synology.state"));
    CHECK(count_dir(photos) == 3);
}

static void check_erased(const char *photos) {
    off_t sz = -1;
    be_source_t list[4];
    int n = 0;
    CHECK(rel_size("sources.txt", &sz) == 0 && sz == 0);
    CHECK(pf_store_init(pf_config_dir()) == 0);
    CHECK(rel_size("sources.txt", &sz) == 0 && sz == 0);
    CHECK(pf_store_sources(list, 4, &n) == 0);
    CHECK(n == 0);
    CHECK(count_rel("secrets") == 0);
    CHECK(count_rel("cache") == 0);
    CHECK(!rel_exists("synology.state"));
    CHECK(count_dir(photos) == 0);
    CHECK(rel_exists("secrets"));
    CHECK(rel_exists("cache"));
}

static void test_power_bands(void) {
    pf_power_t pwr;
    pf_power_init(&pwr);
    CHECK(pf_power_event(&pwr, 0, 1) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 999, 0) == PF_PWR_SHORT);
    CHECK(pf_power_event(&pwr, 2000, 1) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 2999, 0) == PF_PWR_SHORT);
    CHECK(pf_power_event(&pwr, 4000, 1) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 5000, 0) == PF_PWR_DEAD);
    CHECK(pf_power_event(&pwr, 6000, 1) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 7499, 0) == PF_PWR_DEAD);
    CHECK(pf_power_event(&pwr, 8000, 1) == PF_PWR_NONE);
    CHECK(pf_power_tick(&pwr, 9499) == PF_PWR_NONE);
    CHECK(pf_power_tick(&pwr, 9500) == PF_PWR_LONG);
    CHECK(pf_power_tick(&pwr, 9600) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 10000, 0) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 11000, 1) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 12500, 0) == PF_PWR_LONG);
    CHECK(pf_power_event(&pwr, 13000, 1) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 15200, 0) == PF_PWR_LONG);
}

static void test_reset_keep(void) {
    char cfg[300], photos[300], slot[8];
    CHECK(make_case("keep", cfg, sizeof cfg, photos, sizeof photos) == 0);
    CHECK(pf_config_remove("ui/other_slot") == 0);
    CHECK(pf_reset_other_slot(slot, sizeof slot) == 0);
    CHECK(pf_config_write("ui/other_slot", "valid=0\nslot=b\n", 15, 0) == 0);
    CHECK(pf_reset_other_slot(slot, sizeof slot) == 0);
    CHECK(pf_config_write("ui/other_slot", "valid=1\nslot=c\n", 15, 0) == 0);
    CHECK(pf_reset_other_slot(slot, sizeof slot) == 0);
    CHECK(pf_config_write("ui/other_slot", "valid=1 \nslot=b\n", 16, 0) == 0);
    CHECK(pf_reset_other_slot(slot, sizeof slot) == 0);
    CHECK(pf_config_write("ui/other_slot", k_slot, strlen(k_slot), 0) == 0);
    CHECK(pf_reset_other_slot(slot, sizeof slot) == 1);
    CHECK(strcmp(slot, "b") == 0);
    CHECK(pf_reset_run(0) == 0);
    check_defaults();
    check_kept_sources(photos);
    check_survivors();
}

static void test_reset_erase(void) {
    char cfg[300], photos[300];
    CHECK(make_case("erase", cfg, sizeof cfg, photos, sizeof photos) == 0);
    CHECK(pf_reset_run(1) == 0);
    check_defaults();
    check_erased(photos);
    check_survivors();
}

static void test_reset_crash_marker(void) {
    char cfg[300], photos[300];
    CHECK(make_case("marker", cfg, sizeof cfg, photos, sizeof photos) == 0);
    pf_reset_test_stop(PF_RESET_STOP_AFTER_MARKER);
    CHECK(pf_reset_run(0) == 1);
    pf_reset_test_stop(PF_RESET_STOP_NONE);
    CHECK(prefs_are(1, 2, 3, 300));
    CHECK(marker_is("config", 0));
    CHECK(rel_exists("secrets/wifi-home"));
    CHECK(pf_reset_resume() == 0);
    check_defaults();
    check_kept_sources(photos);
    check_survivors();
}

static void test_reset_crash_config(void) {
    char cfg[300], photos[300];
    CHECK(make_case("config", cfg, sizeof cfg, photos, sizeof photos) == 0);
    pf_reset_test_stop(PF_RESET_STOP_AFTER_CONFIG);
    CHECK(pf_reset_run(0) == 1);
    pf_reset_test_stop(PF_RESET_STOP_NONE);
    CHECK(prefs_are(0, 0, 0, 60));
    CHECK(rel_exists("secrets/wifi-home"));
    CHECK(rel_exists("wifi.txt"));
    CHECK(marker_is("config", 0));
    CHECK(pf_reset_resume() == 0);
    check_defaults();
    check_kept_sources(photos);
    check_survivors();
}

static void test_reset_crash_unlink(void) {
    char cfg[300], photos[300];
    CHECK(make_case("unlink", cfg, sizeof cfg, photos, sizeof photos) == 0);
    pf_reset_test_stop(PF_RESET_STOP_AFTER_UNLINK);
    CHECK(pf_reset_run(1) == 1);
    pf_reset_test_stop(PF_RESET_STOP_NONE);
    CHECK(count_rel("secrets") == 0);
    CHECK(count_rel("cache") == 0);
    CHECK(!rel_exists("synology.state"));
    CHECK(count_dir(photos) == 3);
    CHECK(marker_is("files", 1));
    {
        off_t sz = -1;
        CHECK(rel_size("sources.txt", &sz) == 0 && sz == 0);
    }
    CHECK(pf_reset_resume() == 0);
    check_defaults();
    check_erased(photos);
    check_survivors();
}

static void test_reset_crash_cache(void) {
    char cfg[300], photos[300];
    int left;
    CHECK(make_case("cache", cfg, sizeof cfg, photos, sizeof photos) == 0);
    pf_reset_test_stop(PF_RESET_STOP_MID_CACHE);
    CHECK(pf_reset_run(1) == 1);
    pf_reset_test_stop(PF_RESET_STOP_NONE);
    left = count_dir(photos);
    CHECK(left == 2);
    CHECK(marker_is("cache", 1));
    CHECK(pf_reset_resume() == 0);
    CHECK(count_dir(photos) == 0);
    check_defaults();
    check_erased(photos);
    check_survivors();
}

static void test_reset_crash_sync(void) {
    char cfg[300], photos[300];
    CHECK(make_case("sync", cfg, sizeof cfg, photos, sizeof photos) == 0);
    pf_reset_test_stop(PF_RESET_STOP_AFTER_SYNC);
    CHECK(pf_reset_run(1) == 1);
    pf_reset_test_stop(PF_RESET_STOP_NONE);
    CHECK(count_dir(photos) == 0);
    CHECK(count_rel("secrets") == 0);
    CHECK(marker_is("cache", 1));
    CHECK(pf_reset_resume() == 0);
    CHECK(!rel_exists("ui/reset.pending"));
    check_defaults();
    check_erased(photos);
    check_survivors();
}

static void test_reset_torn_config(void) {
    char cfg[300], photos[300];
    CHECK(make_case("torn", cfg, sizeof cfg, photos, sizeof photos) == 0);
    pf_config_debug_fail(1);
    CHECK(pf_reset_run(0) == -1);
    pf_config_debug_fail(0);
    CHECK(!rel_exists("ui/reset.pending"));
    CHECK(prefs_are(1, 2, 3, 300));
    CHECK(rel_exists("secrets/wifi-home"));
    CHECK(pf_reset_resume() == 0);
    CHECK(prefs_are(1, 2, 3, 300));
    CHECK(no_request());

    pf_reset_test_fail_config(1);
    CHECK(pf_reset_run(0) == -1);
    pf_reset_test_fail_config(0);
    pf_config_debug_fail(0);
    CHECK(marker_is("config", 0));
    CHECK(prefs_are(1, 2, 3, 300));
    CHECK(pf_reset_resume() == 0);
    check_defaults();
    check_kept_sources(photos);
    check_survivors();
}

static void test_reset_resume(void) {
    char cfg[300], photos[300];
    char buf[64];
    CHECK(make_case("resume", cfg, sizeof cfg, photos, sizeof photos) == 0);
    CHECK(pf_config_remove("ui/reset.pending") == 0);
    CHECK(pf_reset_resume() == 0);
    CHECK(prefs_are(1, 2, 3, 300));
    CHECK(pf_config_write("ui/reset.pending", "nope\n", 5, 0) == 0);
    CHECK(pf_reset_resume() == -1);
    CHECK(pf_config_read("ui/reset.pending", buf, sizeof buf, NULL) == 0);
    CHECK(strcmp(buf, "nope\n") == 0);
    CHECK(prefs_are(1, 2, 3, 300));
    CHECK(pf_config_remove("ui/reset.pending") == 0);
    {
        const char *pend = "v=1\nerase_sources=1\nphase=cache\n";
        CHECK(pf_config_write("ui/reset.pending", pend, strlen(pend), 0) == 0);
    }
    CHECK(pf_reset_resume() == 0);
    CHECK(count_dir(photos) == 0);
    CHECK(!rel_exists("ui/reset.pending"));
    CHECK(no_request());
}

static int body_has(const char *verb, const char *slot) {
    char buf[256];
    char line[64];
    struct stat st;
    char path[768];
    if (request_body(buf, sizeof buf) != 0) return 0;
    snprintf(line, sizeof line, "verb=%s\n", verb);
    if (!strstr(buf, line)) return 0;
    if (slot) {
        snprintf(line, sizeof line, "slot=%s\n", slot);
        if (!strstr(buf, line)) return 0;
    } else if (strstr(buf, "slot=")) {
        return 0;
    }
    snprintf(path, sizeof path, "%s/priv-request", g_run);
    if (stat(path, &st) != 0) return 0;
    return (st.st_mode & 0777) == 0644;
}

static void test_priv_reboot(void) {
    unsigned before = pf_priv_last_id();
    g_ack_ok = 1;
    g_ack_bad = 0;
    pf_priv_test_hook(on_ack, NULL);
    pf_priv_set_timeout_ms(0);
    CHECK(pf_priv_request(PF_PRIV_REBOOT, NULL) == 0);
    CHECK(pf_priv_last_id() == before + 1);
    CHECK(body_has("reboot", NULL));
    g_ack_ok = 0;
}

static void test_priv_poweroff(void) {
    unsigned before = pf_priv_last_id();
    g_ack_ok = 1;
    g_ack_bad = 0;
    CHECK(pf_priv_request(PF_PRIV_POWEROFF, NULL) == 0);
    CHECK(pf_priv_last_id() == before + 1);
    CHECK(body_has("poweroff", NULL));
    g_ack_ok = 0;
}

static void test_priv_rollback(void) {
    unsigned before = pf_priv_last_id();
    g_ack_ok = 0;
    CHECK(pf_priv_request(PF_PRIV_ROLLBACK, NULL) == -1);
    CHECK(pf_priv_request(PF_PRIV_ROLLBACK, "c") == -1);
    CHECK(pf_priv_last_id() == before);
    g_ack_ok = 1;
    CHECK(pf_priv_request(PF_PRIV_ROLLBACK, "b") == 0);
    CHECK(pf_priv_last_id() == before + 1);
    CHECK(body_has("rollback", "b"));
    g_ack_ok = 0;
}

static void test_priv_timeout(void) {
    unsigned before = pf_priv_last_id();
    char ack[768];
    g_ack_ok = 0;
    g_ack_bad = 0;
    write_ack(1, "ok");
    pf_priv_set_timeout_ms(0);
    CHECK(pf_priv_request(PF_PRIV_REBOOT, NULL) == -1);
    CHECK(pf_priv_last_id() == before + 1);
    CHECK(body_has("reboot", NULL));
    g_ack_bad = 1;
    CHECK(pf_priv_request(PF_PRIV_POWEROFF, NULL) == -1);
    CHECK(pf_priv_last_id() == before + 2);
    g_ack_bad = 0;
    snprintf(ack, sizeof ack, "%s/priv-ack", g_run);
    unlink(ack);
}

static void test_priv_missing_dir(void) {
    char missing[300];
    unsigned before = pf_priv_last_id();
    struct stat st;
    snprintf(missing, sizeof missing, "%s/no-such-run", g_root);
    pf_priv_set_dir(missing);
    CHECK(pf_priv_request(PF_PRIV_REBOOT, NULL) == -1);
    CHECK(pf_priv_last_id() == before);
    CHECK(lstat(missing, &st) != 0);
    pf_priv_set_dir(g_run);
}

static int ends_c(const char *name) {
    size_t n = strlen(name);
    return n >= 2 && name[n - 2] == '.' && name[n - 1] == 'c';
}

static int file_has_needle(const char *path, char needles[][32], int nn, char *hit, size_t hitn) {
    FILE *f;
    char buf[4096 + 64];
    size_t carry = 0;
    int i;
    f = fopen(path, "rb");
    if (!f) return 0;
    for (;;) {
        size_t n = fread(buf + carry, 1, 4096, f);
        size_t total;
        buf[carry + n] = 0;
        for (i = 0; i < nn; i++) {
            if (strstr(buf, needles[i])) {
                snprintf(hit, hitn, "%s contains a privileged call", path);
                fclose(f);
                return 1;
            }
        }
        if (n == 0) break;
        total = carry + n;
        carry = total > 63 ? 63 : total;
        memmove(buf, buf + total - carry, carry);
    }
    fclose(f);
    return 0;
}

static int walk_c(const char *dir, char needles[][32], int nn, char *hit, size_t hitn) {
    DIR *d;
    struct dirent *de;
    d = opendir(dir);
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        char path[768];
        struct stat st;
        int n;
        if (de->d_name[0] == '.') continue;
        n = snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (n < 0 || (size_t)n >= sizeof path) continue;
        if (lstat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (walk_c(path, needles, nn, hit, hitn)) {
                closedir(d);
                return 1;
            }
        } else if (S_ISREG(st.st_mode) && ends_c(de->d_name)) {
            if (file_has_needle(path, needles, nn, hit, hitn)) {
                closedir(d);
                return 1;
            }
        }
    }
    closedir(d);
    return 0;
}

static void test_no_priv_syscall(void) {
    char needles[7][32];
    char hit[1024];
    const char *roots[] = {
        "ui", "platform", "backend", "config", "input", "photo", "src"
    };
    int i, found = 0;
    snprintf(needles[0], sizeof needles[0], "%s%s", "rebo", "ot(");
    snprintf(needles[1], sizeof needles[1], "%s%s", "setu", "id(");
    snprintf(needles[2], sizeof needles[2], "%s%s", "setre", "uid(");
    snprintf(needles[3], sizeof needles[3], "%s%s", "sete", "uid(");
    snprintf(needles[4], sizeof needles[4], "%s%s", "fw_set", "env");
    snprintf(needles[5], sizeof needles[5], "%s%s", "fw_print", "env");
    snprintf(needles[6], sizeof needles[6], "%s%s", "LINUX_", "REBOOT");
    hit[0] = 0;
    CHECK(access("ui/app.c", R_OK) == 0);
    for (i = 0; i < 7; i++) {
        if (walk_c(roots[i], needles, 7, hit, sizeof hit)) found = 1;
    }
    if (found) fprintf(stderr, "priv syscall %s\n", hit);
    CHECK(!found);
}

static int rm_cb(const char *path, const struct stat *st, int type, struct FTW *ft) {
    (void)st;
    (void)ft;
    if (type == FTW_DP || type == FTW_D) rmdir(path);
    else unlink(path);
    return 0;
}

void test_task5(int *n, int *fail) {
    g_n = n;
    g_fail = fail;
    if (pf_tmp_template(g_root, sizeof g_root, "pf1007-task5-XXXXXX") != 0) g_root[0] = 0;
    if (!mkdtemp(g_root)) {
        CHECK(0);
        return;
    }
    snprintf(g_run, sizeof g_run, "%s/run", g_root);
    if (mkdir(g_run, 0755) != 0) {
        CHECK(0);
        return;
    }
    pf_priv_set_dir(g_run);
    pf_priv_set_timeout_ms(0);
    pf_priv_test_hook(on_ack, NULL);
    test_power_bands();
    test_reset_keep();
    test_reset_erase();
    test_reset_crash_marker();
    test_reset_crash_config();
    test_reset_crash_unlink();
    test_reset_crash_cache();
    test_reset_crash_sync();
    test_reset_torn_config();
    test_reset_resume();
    test_priv_reboot();
    test_priv_poweroff();
    test_priv_rollback();
    test_priv_timeout();
    test_priv_missing_dir();
    test_no_priv_syscall();
    pf_reset_test_stop(PF_RESET_STOP_NONE);
    pf_reset_test_fail_config(0);
    pf_config_debug_fail(0);
    pf_reset_set_photo_dir(NULL);
    pf_priv_test_hook(NULL, NULL);
    pf_priv_set_timeout_ms(-1);
    pf_priv_set_dir(NULL);
    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
}
