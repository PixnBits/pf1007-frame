#define _GNU_SOURCE
#include "backend.h"
#include "config.h"
#include "input.h"
#include "ready.h"
#include "supervise.h"
#include "worker.h"
#include "decoder.h"
#include "frame_wait.h"

#include "tmp_sweep.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

static int g_n;
static int g_fail;

void test_follow(int *n, int *fail);
void test_task4(int *n, int *fail);
void test_net(int *n, int *fail);
void test_net_get_allowlist(int *n, int *fail);
void test_update(int *n, int *fail);
void test_update_svc(int *n, int *fail);
void test_update_ui(int *n, int *fail);
void test_apply(int *n, int *fail);
void test_wpa(int *n, int *fail);
/* PF_REAPPLY_MARKER_DIR: write one marker and return. run.sh reads that file. */
int test_wpa_write_reapply_marker(const char *dir);
void test_fake_wpa(int *n, int *fail);
void test_dev_hook(int *n, int *fail);
void test_flow_parse(int *n, int *fail);
void test_single(int *n, int *fail);
void test_source(int *n, int *fail, const char *dir);
void test_status(int *n, int *fail);
void test_accel(int *n, int *fail);
void test_source_photos(int *n, int *fail);

#define CHECK(cond) do { \
    g_n++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        g_fail++; \
    } \
} while (0)

static int near_eq(float a, float b) {
    float d = a - b;
    if (d < 0) d = -d;
    return d < 0.02f;
}

static void test_config(const char *dir) {
    struct stat st;
    char path[512];
    char buf[64];
    size_t n = 0;
    DIR *d;
    struct dirent *de;
    int temps = 0;

    pf_config_set_dir(dir);
    CHECK(pf_config_write("a.txt", "one", 3, 0) == 0);
    CHECK(pf_config_write("a.txt", "two", 3, 0) == 0);
    CHECK(pf_config_read("a.txt", buf, sizeof buf, &n) == 0);
    CHECK(n == 3 && strcmp(buf, "two") == 0);

    CHECK(pf_config_write("secrets/wifi-example", "home-wifi!", 10, 1) == 0);
    snprintf(path, sizeof path, "%s/secrets/wifi-example", dir);
    CHECK(stat(path, &st) == 0);
    CHECK((st.st_mode & 0777) == 0600);

    d = opendir(dir);
    CHECK(d != NULL);
    if (d) {
        while ((de = readdir(d)) != NULL) {
            if (strstr(de->d_name, ".tmp.")) temps++;
        }
        closedir(d);
    }
    CHECK(temps == 0);

    {
        mode_t old = umask(0);
        char secdir[512];
        CHECK(pf_config_write("secrets/umask-zero", "psk-example", 11, 1) == 0);
        CHECK(pf_config_write("umask-plain.txt", "plain", 5, 0) == 0);
        umask(old);
        snprintf(path, sizeof path, "%s/secrets/umask-zero", dir);
        CHECK(stat(path, &st) == 0);
        CHECK(S_ISREG(st.st_mode));
        CHECK((st.st_mode & 0777) == 0600);
        CHECK(pf_config_read("secrets/umask-zero", buf, sizeof buf, &n) == 0);
        CHECK(n == 11 && memcmp(buf, "psk-example", 11) == 0);
        snprintf(path, sizeof path, "%s/umask-plain.txt", dir);
        CHECK(stat(path, &st) == 0);
        CHECK((st.st_mode & 0777) == 0644);
        temps = 0;
        snprintf(secdir, sizeof secdir, "%s/secrets", dir);
        d = opendir(secdir);
        CHECK(d != NULL);
        if (d) {
            while ((de = readdir(d)) != NULL)
                if (strstr(de->d_name, ".tmp.")) temps++;
            closedir(d);
        }
        d = opendir(dir);
        if (d) {
            while ((de = readdir(d)) != NULL)
                if (strstr(de->d_name, ".tmp.")) temps++;
            closedir(d);
        }
        CHECK(temps == 0);
    }

    CHECK(pf_config_write("keep.txt", "old", 3, 0) == 0);
    pf_config_debug_fail(1);
    CHECK(pf_config_write("keep.txt", "new", 3, 0) != 0);
    pf_config_debug_fail(0);
    CHECK(pf_config_read("keep.txt", buf, sizeof buf, &n) == 0);
    CHECK(strcmp(buf, "old") == 0);
    temps = 0;
    d = opendir(dir);
    if (d) {
        while ((de = readdir(d)) != NULL) if (strstr(de->d_name, ".tmp.")) temps++;
        closedir(d);
    }
    CHECK(temps == 0);
}

static int fake_name(const char *path, char *buf, size_t n, void *ud) {
    (void)ud;
    if (strstr(path, "event2")) {
        snprintf(buf, n, "silead_ts");
        return 0;
    }
    if (strstr(path, "event0")) {
        snprintf(buf, n, "other");
        return 0;
    }
    return -1;
}

static int temp_opens_guarded(void) {
    FILE *f = fopen("config/config.c", "r");
    char line[1024];
    int n = 0;
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        if (!strstr(line, "open(tmp,")) continue;
        if (!strstr(line, "O_NOFOLLOW") || !strstr(line, "O_CLOEXEC")) {
            fclose(f);
            return 0;
        }
        n++;
    }
    fclose(f);
    return n == 2;
}

static int read_exact(const char *path, char *buf, size_t n) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t r;
    if (fd < 0 || n == 0) {
        if (fd >= 0) close(fd);
        return -1;
    }
    r = read(fd, buf, n);
    close(fd);
    return (int)r;
}

/* Both temp names are symlinks, so neither open may follow one. */
static void test_config_temp_nofollow(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-cfg-nf-XXXXXX") != 0) dir[0] = 0;
    char sentinel[512], link1[512], link2[512], dest[512], saved[512];
    char got[8];
    const char *prev;
    int fd;
    const char *body = "safe";
    prev = pf_config_dir();
    snprintf(saved, sizeof saved, "%s", prev ? prev : "");
    CHECK(temp_opens_guarded());
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    snprintf(sentinel, sizeof sentinel, "%s/sentinel", dir);
    snprintf(link1, sizeof link1, "%s/.nofollow.txt.tmp.%d", dir, (int)getpid());
    snprintf(link2, sizeof link2, "%s/.nofollow.txt.tmp.%d.%d", dir, (int)getpid(),
             (int)strlen(body));
    snprintf(dest, sizeof dest, "%s/nofollow.txt", dir);
    fd = open(sentinel, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(write(fd, "KEEP", 4) == 4);
        close(fd);
    }
    CHECK(symlink(sentinel, link1) == 0);
    CHECK(symlink(sentinel, link2) == 0);
    pf_config_set_dir(dir);
    CHECK(pf_config_write("nofollow.txt", body, strlen(body), 0) != 0);
    CHECK(read_exact(sentinel, got, sizeof got) == 4);
    CHECK(memcmp(got, "KEEP", 4) == 0);
    CHECK(access(dest, F_OK) != 0);
    CHECK(unlink(link2) == 0);
    CHECK(pf_config_write("nofollow.txt", body, strlen(body), 0) == 0);
    CHECK(read_exact(sentinel, got, sizeof got) == 4);
    CHECK(memcmp(got, "KEEP", 4) == 0);
    CHECK(read_exact(dest, got, sizeof got) == 4);
    CHECK(memcmp(got, "safe", 4) == 0);
    unlink(link1);
    unlink(dest);
    unlink(sentinel);
    rmdir(dir);
    if (saved[0]) pf_config_set_dir(saved);
}

static void test_input(const char *dir) {
    int lx, ly, px, py;
    char path[512];
    pf_named_dev_t devs[2];
    pf_hold_t *h;
    pf_power_t pwr;
    FILE *f;

    pf_touch_raw_to_panel(0, 0, &px, &py);
    CHECK(px == 0 && py == 0);
    pf_touch_raw_to_panel(639, 0, &px, &py);
    CHECK(px == 798 && py == 0);
    pf_touch_raw_to_panel(0, 959, &px, &py);
    CHECK(px == 0 && py == 1278);
    pf_touch_raw_to_panel(639, 959, &px, &py);
    CHECK(px == 798 && py == 1278);

    pf_panel_to_logical(PF_ROT_R0, 0, 0, &lx, &ly);
    CHECK(lx == 0 && ly == 799);
    pf_panel_to_logical(PF_ROT_R0, 799, 0, &lx, &ly);
    CHECK(lx == 0 && ly == 0);
    pf_panel_to_logical(PF_ROT_R0, 0, 1279, &lx, &ly);
    CHECK(lx == 1279 && ly == 799);
    pf_panel_to_logical(PF_ROT_R0, 799, 1279, &lx, &ly);
    CHECK(lx == 1279 && ly == 0);

    pf_panel_to_logical(PF_ROT_R90, 12, 34, &lx, &ly);
    CHECK(lx == 12 && ly == 34);
    pf_panel_to_logical(PF_ROT_R180, 10, 20, &lx, &ly);
    CHECK(lx == 1279 - 20 && ly == 10);
    pf_panel_to_logical(PF_ROT_R270, 10, 20, &lx, &ly);
    CHECK(lx == 799 - 10 && ly == 1279 - 20);

    pf_lvgl_rot270_pixel(100, 50, 800, &px, &py);
    CHECK(px == 799 - 50 && py == 100);
    pf_lvgl_rot270_point(px, py, 800, &lx, &ly);
    CHECK(lx == 100 && ly == 50);
    pf_lvgl_rot270_pixel(0, 0, 800, &px, &py);
    CHECK(px == 799 && py == 0);
    pf_lvgl_rot270_pixel(1279, 799, 800, &px, &py);
    CHECK(px == 0 && py == 1279);
    pf_panel_to_logical(PF_ROT_R0, 5, 6, &lx, &ly);
    pf_lvgl_rot270_point(5, 6, 800, &px, &py);
    CHECK(lx == px && ly == py);

    /* tap X Y is the current orientation's layout, not a raw panel pixel.
       Landscape rotation 270 stores the inverse. Portrait stores the point. */
    pf_hook_layout_point(100, 50, 0, 1, 800, &px, &py);
    pf_lvgl_rot270_point(px, py, 800, &lx, &ly);
    CHECK(lx == 100 && ly == 50);
    pf_hook_layout_point(100, 50, 1, 0, 800, &px, &py);
    CHECK(px == 100 && py == 50);
    pf_hook_layout_point(120, 340, 0, 0, 800, &px, &py);
    CHECK(px == 120 && py == 340);
    pf_hook_layout_point(10, 20, 1, 1, 800, &px, &py);
    CHECK(px == 10 && py == 20);

    /* lv_display_rotation_t: 0 identity, 1 = 90, 2 = 180, 3 = 270.
       Stored framebuffer is 800x1280. */
    pf_hook_layout_for_lv(120, 340, 0, 800, 1280, &px, &py);
    CHECK(px == 120 && py == 340);
    pf_hook_layout_for_lv(100, 50, 3, 800, 1280, &px, &py);
    CHECK(px == 799 - 50 && py == 100);
    pf_hook_layout_for_lv(10, 20, 1, 800, 1280, &px, &py);
    CHECK(px == 20 && py == 1279 - 10);
    pf_hook_layout_for_lv(10, 20, 2, 800, 1280, &px, &py);
    CHECK(px == 799 - 10 && py == 1279 - 20);

    devs[0].path = "/dev/input/event1";
    devs[0].name = "axp20x-pek";
    devs[1].path = "/dev/input/event2";
    devs[1].name = "silead_ts";
    CHECK(strcmp(pf_input_match_name(devs, 2, "silead_ts"), "/dev/input/event2") == 0);
    CHECK(pf_input_match_name(devs, 2, "missing") == NULL);

    snprintf(path, sizeof path, "%s/ev", dir);
    mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/ev/event0", dir);
    f = fopen(path, "w");
    if (f) fclose(f);
    snprintf(path, sizeof path, "%s/ev/event2", dir);
    f = fopen(path, "w");
    if (f) fclose(f);
    snprintf(path, sizeof path, "%s/ev", dir);
    CHECK(pf_input_scan_dir(path, "silead_ts", fake_name, NULL, path, sizeof path) == 0);
    CHECK(strstr(path, "event2") != NULL);
    CHECK(pf_evdev_read_name("/dev/null", path, sizeof path, NULL) != 0);

    h = pf_hold_new(3000, 150, 40);
    CHECK(h != NULL);
    CHECK(pf_hold_event(h, 0, 1, 10, 10, 1) == PF_HOLD_IDLE);
    CHECK(pf_hold_event(h, 100, 2, 80, 80, 1) == PF_HOLD_ACTIVE);
    CHECK(near_eq(pf_hold_progress(h, 100), 0.15f));
    CHECK(near_eq(pf_hold_progress(h, 100 + 1500), 0.15f + 0.85f * 0.5f));
    CHECK(pf_hold_poll(h, 100 + 3000) == PF_HOLD_DONE);
    CHECK(near_eq(pf_hold_progress(h, 3100), 1.f));

    pf_hold_reset(h);
    CHECK(pf_hold_event(h, 0, 1, 0, 0, 1) == PF_HOLD_IDLE);
    CHECK(pf_hold_event(h, 0, 2, 0, 40, 1) == PF_HOLD_ACTIVE);
    CHECK(pf_hold_event(h, 1000, 2, 0, 40, 0) == PF_HOLD_ACTIVE);
    CHECK(pf_hold_event(h, 1100, 2, 10, 40, 1) == PF_HOLD_ACTIVE);
    CHECK(pf_hold_poll(h, 3000) == PF_HOLD_DONE);

    pf_hold_reset(h);
    pf_hold_event(h, 0, 1, 0, 0, 1);
    pf_hold_event(h, 0, 2, 0, 40, 1);
    CHECK(pf_hold_event(h, 500, 2, 0, 40, 0) == PF_HOLD_ACTIVE);
    CHECK(pf_hold_poll(h, 500 + 151) == PF_HOLD_CANCEL);

    pf_hold_reset(h);
    pf_hold_event(h, 0, 1, 0, 0, 1);
    pf_hold_event(h, 0, 2, 30, 0, 1);
    CHECK(pf_hold_event(h, 10, 1, 0, 41, 1) == PF_HOLD_CANCEL);

    pf_hold_reset(h);
    pf_hold_event(h, 0, 1, 0, 0, 1);
    pf_hold_event(h, 0, 2, 10, 0, 1);
    CHECK(pf_hold_event(h, 5, 3, 20, 0, 1) == PF_HOLD_CANCEL);
    pf_hold_free(h);

    pf_power_init(&pwr);
    CHECK(pf_power_event(&pwr, 0, 1) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 999, 0) == PF_PWR_SHORT);
    CHECK(pf_power_event(&pwr, 2000, 1) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 3000, 0) == PF_PWR_DEAD);
    CHECK(pf_power_event(&pwr, 4000, 1) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 5499, 0) == PF_PWR_DEAD);
    CHECK(pf_power_event(&pwr, 6000, 1) == PF_PWR_NONE);
    CHECK(pf_power_tick(&pwr, 7499) == PF_PWR_NONE);
    CHECK(pf_power_tick(&pwr, 7500) == PF_PWR_LONG);
    CHECK(pf_power_tick(&pwr, 7600) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 8000, 0) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 9000, 1) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 10500, 0) == PF_PWR_LONG);
    CHECK(pf_power_event(&pwr, 11000, 1) == PF_PWR_NONE);
    CHECK(pf_power_event(&pwr, 13200, 0) == PF_PWR_LONG);
}

void test_task2(int *n, int *fail);
void test_task3(int *n, int *fail);
void test_task5(int *n, int *fail);
void test_sun(int *n, int *fail);

static void test_backend(const char *dir) {
    be_wifi_t nets[8];
    be_source_t srcs[8];
    be_prefs_t prefs;
    int n = 0;
    int i;
    int connected = 0;
    char ssid[64];
    int saw_wpa3 = 0;
    be_source_t found;

    CHECK(be_init(dir) == 0);
    CHECK(be_wifi_scan(nets, 8, &n) == BE_OK);
    CHECK(n >= 3);
    for (i = 0; i < n; i++) {
        if (nets[i].disabled && nets[i].sec == BE_SEC_WPA3 &&
            strcmp(nets[i].reason, "Not supported yet") == 0) saw_wpa3 = 1;
    }
    CHECK(saw_wpa3);

    CHECK(be_wifi_connect("Home Wi-Fi", "wrong-password") == BE_WRONG_PASSWORD);
    CHECK(be_wifi_status(&connected, ssid, sizeof ssid) == BE_OK);
    CHECK(connected == 0);
    CHECK(be_wifi_connect("Home Wi-Fi", "home-wifi!") == BE_OK);
    CHECK(be_wifi_status(&connected, ssid, sizeof ssid) == BE_OK);
    CHECK(connected == 1 && strcmp(ssid, "Home Wi-Fi") == 0);

    CHECK(be_source_add_synology("unreachable", "viewer", "example-pass", "example-nas.local") == BE_UNREACHABLE);
    CHECK(be_source_add_synology("selfsigned", "viewer", "example-pass", NULL) == BE_SELFSIGNED);
    CHECK(be_source_add_synology("example-nas", "viewer", "bad-login", NULL) == BE_AUTH);
    CHECK(be_source_add_synology("example-extra", "viewer", "example-pass", "192.0.2.10") == BE_OK);

    CHECK(be_source_remove("example-extra", 1) == BE_OK);
    CHECK(be_sources_list(srcs, 8, &n) == BE_OK);
    memset(&found, 0, sizeof found);
    for (i = 0; i < n; i++) if (strcmp(srcs[i].id, "example-extra") == 0) found = srcs[i];
    CHECK(strcmp(found.id, "example-extra") == 0 && found.keep_photos == 1);

    /* A stored Google kind loads as no source, including a mixed-case kind.
       A file that is only that kind loads as an empty list. */
    {
        FILE *sf;
        char path[512];
        snprintf(path, sizeof path, "%s/sources.txt", dir);
        sf = fopen(path, "w");
        CHECK(sf != NULL);
        if (sf) {
            fputs("kept-nas\tsynology\tkept-nas\tnas.local\t0\n", sf);
            fputs("old-album\tgoogle\tFamily album\t\t0\n", sf);
            fputs("old-album-2\tGoogle\tOther\t\t1\n", sf);
            fclose(sf);
        }
        CHECK(be_sources_list(srcs, 8, &n) == BE_OK);
        CHECK(n == 1);
        CHECK(strcmp(srcs[0].id, "kept-nas") == 0);
        CHECK(strcmp(srcs[0].kind, "synology") == 0);
        sf = fopen(path, "w");
        CHECK(sf != NULL);
        if (sf) {
            fputs("only-album\tgoogle\tFamily album\t\t0\n", sf);
            fclose(sf);
        }
        CHECK(be_sources_list(srcs, 8, &n) == BE_OK);
        CHECK(n == 0);
    }

    CHECK(be_prefs_get(&prefs) == BE_OK);
    prefs.interval_s = 45;
    prefs.shuffle = 0;
    prefs.theme = 2;
    CHECK(be_prefs_set(&prefs) == BE_OK);
    CHECK(be_setup_done() == BE_OK);
    memset(&prefs, 0, sizeof prefs);
    CHECK(be_init(dir) == 0);
    CHECK(be_prefs_get(&prefs) == BE_OK);
    CHECK(prefs.interval_s == 45 && prefs.shuffle == 0 && prefs.theme == 2 && prefs.setup_done == 1);
}

void test_sec(int *n, int *fail);
int test_skip_count(void);
/* Search a file for an exact byte string. Overlap covers a needle split
   across two reads. Missing file is a failure so a screenshot build that
   forgot to run still fails this check. */
static int file_contains(const char *path, const char *needle) {
    FILE *f;
    char buf[4096 + 128];
    size_t keep = 0;
    size_t nlen;
    if (!path || !needle || !needle[0]) return 0;
    nlen = strlen(needle);
    if (nlen > 128) return 0;
    f = fopen(path, "rb");
    if (!f) return -1;
    for (;;) {
        size_t n = fread(buf + keep, 1, 4096, f);
        size_t tot = keep + n;
        size_t i;
        if (tot >= nlen) {
            for (i = 0; i + nlen <= tot; i++) {
                if (memcmp(buf + i, needle, nlen) == 0) {
                    fclose(f);
                    return 1;
                }
            }
        }
        if (n == 0) break;
        keep = nlen - 1;
        if (keep > tot) keep = tot;
        memmove(buf, buf + tot - keep, keep);
    }
    fclose(f);
    return 0;
}

static int count_tmp(const char *dir) {
    DIR *d = opendir(dir);
    struct dirent *de;
    int temps = 0;
    if (!d) return -1;
    while ((de = readdir(d)) != NULL) {
        if (strstr(de->d_name, ".tmp.")) temps++;
    }
    closedir(d);
    return temps;
}

static void test_ready(const char *dir) {
    char path[512];
    char buf[256];
    char again[256];
    struct stat st;
    struct stat st2;
    FILE *fp;
    long pid = 0;
    long long mono = -1;
    char build[128];
    size_t nread;
    int saw;

    snprintf(path, sizeof path, "%s/pf1007-ui.ready", dir);
    pf_ready_set_dir(dir);
    pf_ready_set_servicing(0);
    pf_ready_on_exit();
    CHECK(stat(path, &st) != 0);

    /* --screen sets this. The screenshot binary does not link ready.c. */
    pf_ready_set_dev_only(1);
    pf_ready_set_servicing(1);
    CHECK(pf_ready_on_present(1) == 0);
    CHECK(stat(path, &st) != 0);

    pf_ready_set_dev_only(0);
    CHECK(pf_ready_on_present(0) == 0);
    CHECK(stat(path, &st) != 0);

    /* A present before the main loop is servicing does not publish ready. */
    pf_ready_set_servicing(0);
    CHECK(pf_ready_on_present(1) == 0);
    CHECK(stat(path, &st) != 0);
    pf_ready_set_servicing(1);
    CHECK(pf_ready_on_present(1) == 1);
    CHECK(stat(path, &st) == 0);
    CHECK((st.st_mode & 0777) == 0644);
    CHECK(count_tmp(dir) == 0);
    fp = fopen(path, "r");
    CHECK(fp != NULL);
    nread = 0;
    buf[0] = 0;
    if (fp) {
        nread = fread(buf, 1, sizeof buf - 1, fp);
        buf[nread] = 0;
        fclose(fp);
    }
    build[0] = 0;
    CHECK(sscanf(buf, "pid=%ld\nmono_ms=%lld\nbuild=%127s\n", &pid, &mono, build) == 3);
    CHECK(pid == (long)getpid());
    CHECK(mono >= 0);
    CHECK(strcmp(build, pf_ready_build_sha()) == 0);
    CHECK(strcmp(pf_ready_build_sha(), "") != 0);

    CHECK(pf_ready_on_present(1) == 0);
    CHECK(stat(path, &st2) == 0);
    CHECK(st.st_ino == st2.st_ino);
    CHECK(st.st_size == st2.st_size);
    CHECK(st.st_mtim.tv_sec == st2.st_mtim.tv_sec);
    CHECK(st.st_mtim.tv_nsec == st2.st_mtim.tv_nsec);
    fp = fopen(path, "r");
    CHECK(fp != NULL);
    again[0] = 0;
    if (fp) {
        nread = fread(again, 1, sizeof again - 1, fp);
        again[nread] = 0;
        fclose(fp);
    }
    CHECK(strcmp(buf, again) == 0);

    pf_ready_on_exit();
    CHECK(stat(path, &st) != 0);
    CHECK(count_tmp(dir) == 0);

    /* A failed write must not stick; the next present retries. */
    pf_ready_set_dir("/tmp/pf1007-ready-missing-dir");
    CHECK(pf_ready_on_present(1) == -1);
    CHECK(stat("/tmp/pf1007-ready-missing-dir/pf1007-ui.ready", &st) != 0);
    pf_ready_set_dir(dir);
    CHECK(pf_ready_on_present(1) == 1);
    CHECK(stat(path, &st) == 0);
    pf_ready_on_exit();
    CHECK(stat(path, &st) != 0);

    saw = file_contains("platform/fbdev_main.c", "pf_ready_set_dev_only");
    CHECK(saw == 1);
    saw = file_contains("platform/headless.c", "pf_ready");
    CHECK(saw == 0);
    saw = file_contains("platform/sim_sdl.c", "pf_ready");
    CHECK(saw == 0);
    saw = file_contains("out/bin/pf1007-screens", "pf1007-ui.ready");
    CHECK(saw == 0);
    /* The stall test pumps a heartbeat, so the asan binary links ready.c.
       It writes only under PF_RUN_DIR, and only from that test. */
    saw = file_contains("out/bin/pf1007-asan", "pf1007-ui.ready");
    CHECK(saw == 1);
    saw = file_contains("platform/fbdev_main.c", "pf_ready_set_servicing");
    CHECK(saw == 1);
    saw = file_contains("platform/fbdev_main.c", "pf_app_shutdown");
    CHECK(saw == 1);
    saw = file_contains("platform/fbdev_main.c", "pf_poll_bound_ms");
    CHECK(saw == 1);
    saw = file_contains("platform/fbdev_main.c", "pf_frame_wait");
    CHECK(saw == 1);
    saw = file_contains("platform/frame_wait.c", "pf_poll_bound_ms");
    CHECK(saw == 1);
    saw = file_contains("platform/fbdev_main.c", "pf_startup_status");
    CHECK(saw == 1);
    saw = file_contains("platform/fbdev_main.c", "PF_EXIT_TOUCH");
    CHECK(saw == 1);
    saw = file_contains("ui/app.c", "pf_boot_quick_clear_due");
    CHECK(saw == 1);
    saw = file_contains("ui/app.c", "pf_boot_landing");
    CHECK(saw == 1);
    saw = file_contains("platform/sim_sdl.c", "pf_poll_bound_ms");
    CHECK(saw == 1);
    saw = file_contains("platform/sim_sdl.c", "pf_supervise");
    CHECK(saw == 0);
    saw = file_contains("platform/headless.c", "pf_supervise");
    CHECK(saw == 0);
    saw = file_contains("out/bin/pf1007-screens", "pf1007-ui.heartbeat");
    CHECK(saw == 0);
    saw = file_contains("out/bin/pf1007-screens", "pf1007-ui.healthy");
    CHECK(saw == 0);
    saw = file_contains("out/bin/pf1007-asan", "pf1007-ui.heartbeat");
    CHECK(saw == 1);
}

static int capture_exit(int fault, int config_ok, int display_ok, int touch_ok, int internal_ok,
                        int *code, char *err, size_t err_n) {
    int sp[2];
    pid_t pid;
    ssize_t n = 0;
    int st = 0;
    if (pipe(sp) != 0) return -1;
    pid = fork();
    if (pid < 0) {
        close(sp[0]);
        close(sp[1]);
        return -1;
    }
    if (pid == 0) {
        int c;
        if (dup2(sp[1], STDERR_FILENO) < 0) _exit(127);
        close(sp[0]);
        close(sp[1]);
        pf_fault_set(fault);
        c = pf_startup_status(config_ok, display_ok, touch_ok, internal_ok);
        fprintf(stderr, "%s\n", pf_exit_line(c));
        fflush(stderr);
        _exit(c);
    }
    close(sp[1]);
    if (err && err_n) err[0] = 0;
    while (err && n < (ssize_t)err_n - 1) {
        ssize_t r = read(sp[0], err + n, err_n - 1 - (size_t)n);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        n += r;
    }
    if (err && err_n) err[n] = 0;
    close(sp[0]);
    if (waitpid(pid, &st, 0) < 0) return -1;
    if (!WIFEXITED(st)) return -1;
    if (code) *code = WEXITSTATUS(st);
    return 0;
}

static void expect_exit(int fault, int config_ok, int display_ok, int touch_ok, int internal_ok,
                        int want) {
    int code = -1;
    char err[256];
    char expect[160];
    int rc = capture_exit(fault, config_ok, display_ok, touch_ok, internal_ok, &code, err, sizeof err);
    CHECK(rc == 0);
    if (rc != 0) return;
    snprintf(expect, sizeof expect, "%s\n", pf_exit_line(want));
    CHECK(code == want);
    CHECK(strcmp(err, expect) == 0);
}

static void test_exit_codes(const char *dir) {
    char file[512];
    int fd;
    pf_fault_set(PF_FAULT_NONE);
    pf_config_debug_unreadable(0);
    pf_config_set_dir(dir);
    CHECK(pf_config_readable() == 1);
    pf_config_debug_unreadable(1);
    CHECK(pf_config_readable() == 0);
    pf_config_debug_unreadable(0);
    CHECK(pf_config_readable() == 1);
    snprintf(file, sizeof file, "%s/missing-config-dir", dir);
    pf_config_set_dir(file);
    CHECK(pf_config_readable() == 1);
    snprintf(file, sizeof file, "%s/not-a-dir", dir);
    fd = open(file, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
    CHECK(fd >= 0);
    if (fd >= 0) close(fd);
    pf_config_set_dir(file);
    CHECK(pf_config_readable() == 0);
    pf_config_set_dir(dir);

    CHECK(pf_startup_status(1, 1, 1, 1) == PF_EXIT_OK);
    pf_fault_set(PF_FAULT_DISPLAY);
    CHECK(pf_startup_status(0, 1, 1, 1) == PF_EXIT_CONFIG);
    pf_fault_set(PF_FAULT_NONE);

    expect_exit(PF_FAULT_CONFIG, 1, 1, 1, 1, PF_EXIT_CONFIG);
    expect_exit(PF_FAULT_NONE, 0, 1, 1, 1, PF_EXIT_CONFIG);
    expect_exit(PF_FAULT_DISPLAY, 1, 1, 1, 1, PF_EXIT_DISPLAY);
    expect_exit(PF_FAULT_NONE, 1, 0, 1, 1, PF_EXIT_DISPLAY);
    expect_exit(PF_FAULT_TOUCH, 1, 1, 1, 1, PF_EXIT_TOUCH);
    expect_exit(PF_FAULT_NONE, 1, 1, 0, 1, PF_EXIT_TOUCH);
    expect_exit(PF_FAULT_INTERNAL, 1, 1, 1, 1, PF_EXIT_FATAL);
    expect_exit(PF_FAULT_NONE, 1, 1, 1, 0, PF_EXIT_FATAL);
    pf_fault_set(PF_FAULT_NONE);
    CHECK(strcmp(pf_exit_line(PF_EXIT_CONFIG), "pf1007: config unreadable") == 0);
    CHECK(strcmp(pf_exit_line(PF_EXIT_DISPLAY), "pf1007: /dev/fb0 unavailable") == 0);
    CHECK(strcmp(pf_exit_line(PF_EXIT_TOUCH), "pf1007: touch open failed") == 0);
    CHECK(strcmp(pf_exit_line(PF_EXIT_FATAL), "pf1007: fatal internal error") == 0);
    CHECK(strcmp(pf_exit_line(PF_EXIT_RUNNING), "pf1007: another pf1007-ui is running") == 0);
}

static int read_text(const char *path, char *buf, size_t n) {
    FILE *f;
    size_t k;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    f = fopen(path, "r");
    if (!f) return -1;
    k = fread(buf, 1, n - 1, f);
    buf[k] = 0;
    fclose(f);
    return (int)k;
}

static int exists_file(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static void test_heartbeat(const char *dir) {
    char path[512];
    char buf[128];
    pf_supervise_t *s;
    pf_supervise_test_reset();
    pf_worker_test_wedge(0);
    pf_worker_test_set_live(0, 0);
    pf_ready_set_dir(dir);
    pf_supervise_clear_files();
    snprintf(path, sizeof path, "%s/pf1007-ui.heartbeat", dir);

    CHECK(pf_poll_bound_ms(0) == 0);
    CHECK(pf_poll_bound_ms(1000) == 1000);
    CHECK(pf_poll_bound_ms(1001) == 1000);
    CHECK(pf_poll_bound_ms(0xffffffffu) == 1000);

    s = pf_supervise_new();
    CHECK(s != NULL);
    if (!s) return;
    CHECK(pf_supervise_check(s, 100000) == 0);
    CHECK(pf_supervise_pump(s, 0, 0, 0) == 0);
    CHECK(pf_supervise_beat_count(s) == 1);
    CHECK(pf_supervise_pump(s, 4999, 4999, 0) == 0);
    CHECK(pf_supervise_beat_count(s) == 1);
    CHECK(pf_supervise_pump(s, 5000, 5000, 0) == 0);
    CHECK(pf_supervise_beat_count(s) == 2);
    CHECK(read_text(path, buf, sizeof buf) > 0);
    CHECK(strstr(buf, "beat=2\n") == buf);
    CHECK(strstr(buf, "mono_ms=5000\n") != NULL);
    CHECK(strstr(buf, "boot_ms=5000\n") != NULL);
    CHECK(count_tmp(dir) == 0);
    pf_supervise_test_block(1);
    CHECK(pf_supervise_pump(s, 20000, 20000, 0) == 0);
    CHECK(pf_supervise_beat_count(s) == 2);
    CHECK(read_text(path, buf, sizeof buf) > 0);
    CHECK(strstr(buf, "beat=2\n") == buf);
    pf_supervise_test_block(0);
    CHECK(pf_supervise_check(s, 5000 + 10000) == 0);
    CHECK(pf_supervise_check(s, 5000 + 10001) == PF_EXIT_FATAL);
    CHECK(strstr(pf_supervise_fault_line(s), "main loop heartbeat stale") != NULL);
    pf_supervise_free(s);

    pf_ready_set_dir("/tmp/pf1007-run-missing-xyz");
    s = pf_supervise_new();
    CHECK(s != NULL);
    if (s) {
        CHECK(pf_supervise_pump(s, 0, 0, 1) == 0);
        CHECK(pf_supervise_beat_count(s) == 1);
        CHECK(!exists_file("/tmp/pf1007-run-missing-xyz/pf1007-ui.heartbeat"));
        pf_supervise_free(s);
    }
    pf_ready_set_dir(dir);

    pf_worker_test_wedge(1);
    s = pf_supervise_new();
    CHECK(s != NULL);
    if (s) {
        CHECK(pf_supervise_check(s, 0) == PF_EXIT_FATAL);
        CHECK(strstr(pf_supervise_fault_line(s), "worker lock") != NULL);
        pf_supervise_free(s);
    }
    pf_worker_test_wedge(0);
    pf_worker_test_set_live(0, 1);
    s = pf_supervise_new();
    CHECK(s != NULL);
    if (s) {
        CHECK(pf_supervise_check(s, 10001) == 0);
        pf_supervise_free(s);
    }
    pf_worker_test_set_live(1000, 1);
    s = pf_supervise_new();
    CHECK(s != NULL);
    if (s) {
        CHECK(pf_supervise_check(s, 1000 + 10000) == 0);
        CHECK(pf_supervise_check(s, 1000 + 10001) == PF_EXIT_FATAL);
        CHECK(strstr(pf_supervise_fault_line(s), "worker heartbeat") != NULL);
        pf_supervise_free(s);
    }
    pf_worker_test_set_live(0, 0);
    pf_supervise_test_reset();
}

static void test_healthy(const char *dir) {
    char healthy[512];
    char beat[512];
    pf_supervise_t *s;
    int64_t t;
    int early = 0;
    struct stat st;
    pf_supervise_test_reset();
    pf_worker_test_wedge(0);
    pf_worker_test_set_live(0, 0);
    pf_ready_set_dir(dir);
    pf_supervise_clear_files();
    snprintf(healthy, sizeof healthy, "%s/pf1007-ui.healthy", dir);
    snprintf(beat, sizeof beat, "%s/pf1007-ui.heartbeat", dir);

    s = pf_supervise_new();
    CHECK(s != NULL);
    if (!s) return;
    for (t = 0; t <= 120000; t += 5000) {
        if (pf_supervise_pump(s, t, t, 0)) early = 1;
    }
    CHECK(early == 0);
    CHECK(!exists_file(healthy));
    CHECK(pf_supervise_healthy(s) == 0);
    pf_supervise_free(s);
    pf_supervise_clear_files();

    s = pf_supervise_new();
    CHECK(s != NULL);
    if (!s) return;
    early = 0;
    for (t = 0; t <= 115000; t += 5000) {
        if (pf_supervise_pump(s, t, t, 1)) early = 1;
    }
    CHECK(early == 0);
    CHECK(!exists_file(healthy));
    CHECK(pf_supervise_pump(s, 119999, 119999, 1) == 0);
    CHECK(!exists_file(healthy));
    CHECK(pf_supervise_pump(s, 120000, 120000, 1) == 1);
    CHECK(exists_file(healthy));
    CHECK(pf_supervise_healthy(s) == 1);
    CHECK(stat(healthy, &st) == 0);
    CHECK((st.st_mode & 0777) == 0644);
    {
        char buf[128];
        CHECK(read_text(healthy, buf, sizeof buf) > 0);
        CHECK(strstr(buf, "boot_ms=120000\n") == buf);
        CHECK(strstr(buf, "beat=") != NULL);
    }
    CHECK(exists_file(beat));
    pf_supervise_shutdown(s);
    CHECK(!exists_file(beat));
    CHECK(exists_file(healthy));
    pf_supervise_clear_files();
    CHECK(!exists_file(healthy));
    pf_supervise_free(s);

    s = pf_supervise_new();
    CHECK(s != NULL);
    if (!s) return;
    CHECK(pf_supervise_pump(s, 0, 0, 1) == 0);
    CHECK(pf_supervise_pump(s, 120000, 120000, 1) == 0);
    CHECK(pf_supervise_tripped(s) == 1);
    CHECK(!exists_file(healthy));
    pf_supervise_free(s);

    pf_supervise_clear_files();
    s = pf_supervise_new();
    CHECK(s != NULL);
    if (!s) return;
    CHECK(pf_supervise_pump(s, 0, 0, 1) == 0);
    CHECK(pf_supervise_check(s, 10001) == PF_EXIT_FATAL);
    CHECK(pf_supervise_pump(s, 120000, 120000, 1) == 0);
    CHECK(!exists_file(healthy));
    CHECK(pf_supervise_tripped(s) == 1);
    pf_supervise_free(s);
    pf_supervise_test_reset();
}

static int64_t g_fake_mono;
static volatile sig_atomic_t g_abort_n;
static volatile sig_atomic_t g_abort_code;

static int64_t fake_mono_ms(void) {
    return __atomic_load_n(&g_fake_mono, __ATOMIC_SEQ_CST);
}

static void on_abort(int code) {
    __atomic_store_n(&g_abort_code, code, __ATOMIC_SEQ_CST);
    __atomic_fetch_add(&g_abort_n, 1, __ATOMIC_SEQ_CST);
}

static void test_watchdog(const char *dir) {
    pf_supervise_t *s;
    int i;
    int saved = -1;
    int rd = -1;
    int sp[2];
    char err[256];
    pf_supervise_test_reset();
    pf_worker_test_wedge(0);
    pf_worker_test_set_live(0, 0);
    pf_ready_set_dir(dir);
    pf_supervise_clear_files();
    __atomic_store_n(&g_fake_mono, (int64_t)0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&g_abort_n, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&g_abort_code, 0, __ATOMIC_SEQ_CST);
    s = pf_supervise_new();
    CHECK(s != NULL);
    if (!s) return;
    CHECK(pf_supervise_pump(s, 0, 0, 1) == 0);
    pf_supervise_test_set_mono(fake_mono_ms);
    pf_supervise_test_on_abort(on_abort);
    CHECK(pipe(sp) == 0);
    fflush(stderr);
    saved = dup(STDERR_FILENO);
    CHECK(saved >= 0);
    if (saved >= 0) dup2(sp[1], STDERR_FILENO);
    close(sp[1]);
    rd = sp[0];
    CHECK(pf_supervise_start(s) == 0);
    __atomic_store_n(&g_fake_mono, (int64_t)10001, __ATOMIC_SEQ_CST);
    for (i = 0; i < 20 && __atomic_load_n(&g_abort_n, __ATOMIC_SEQ_CST) == 0; i++) usleep(100000);
    pf_supervise_shutdown(s);
    fflush(stderr);
    if (saved >= 0) {
        dup2(saved, STDERR_FILENO);
        close(saved);
    }
    err[0] = 0;
    if (rd >= 0) {
        ssize_t n = 0;
        while (n < (ssize_t)sizeof err - 1) {
            ssize_t r = read(rd, err + n, sizeof err - 1 - (size_t)n);
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (r == 0) break;
            n += r;
        }
        err[n] = 0;
        close(rd);
    }
    CHECK(__atomic_load_n(&g_abort_n, __ATOMIC_SEQ_CST) == 1);
    CHECK(__atomic_load_n(&g_abort_code, __ATOMIC_SEQ_CST) == PF_EXIT_FATAL);
    CHECK(pf_supervise_watch_joined(s) == 1);
    CHECK(strcmp(err, "pf1007: main loop heartbeat stale\n") == 0);
    pf_supervise_free(s);
    pf_supervise_test_reset();
    pf_worker_test_set_live(0, 0);
    pf_worker_test_wedge(0);
}

static volatile sig_atomic_t g_term_hits;

static void on_sigterm(int sig) {
    (void)sig;
    g_term_hits = 1;
}

static int nop_open(pf_decoder_t *d, const char *path) {
    (void)d;
    (void)path;
    return 0;
}

static int nop_decode(pf_decoder_t *d, uint8_t *xrgb, int stride, int max_w, int max_h,
                      int *out_w, int *out_h) {
    (void)d;
    (void)xrgb;
    (void)stride;
    (void)max_w;
    (void)max_h;
    if (out_w) *out_w = 1;
    if (out_h) *out_h = 1;
    return 0;
}

static void nop_close(pf_decoder_t *d) { (void)d; }

static const pf_decoder_ops_t nop_ops = { "nop", nop_open, nop_decode, nop_close };

static void *kick_term(void *arg) {
    sigset_t set;
    int delay = arg ? *(int *)arg : 30;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    usleep((useconds_t)delay * 1000u);
    kill(getpid(), SIGTERM);
    return NULL;
}

static int64_t wall_mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void test_sigterm_join(const char *dir) {
    struct sigaction sa, oldsa;
    sigset_t block, oldmask;
    pthread_t kick;
    pf_worker_t *w = NULL;
    pf_supervise_t *s = NULL;
    int sp[2] = { -1, -1 };
    int have_mask = 0;
    int have_sa = 0;
    int kick_started = 0;
    int delay = 30;
    int ready = 1;
    int waited = 0;
    int pr = 0;
    int saved_errno = 0;
    int64_t t0 = 0;
    int64_t t1 = 0;

    g_term_hits = 0;
    __atomic_store_n(&g_abort_n, 0, __ATOMIC_SEQ_CST);
    pf_supervise_test_reset();
    pf_worker_test_wedge(0);
    pf_worker_test_set_live(0, 0);
    pf_ready_set_dir(dir);
    pf_supervise_clear_files();

    sigemptyset(&block);
    sigaddset(&block, SIGTERM);
    if (pthread_sigmask(SIG_BLOCK, &block, &oldmask) != 0) ready = 0;
    else have_mask = 1;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigterm;
    sigemptyset(&sa.sa_mask);
    if (ready && sigaction(SIGTERM, &sa, &oldsa) != 0) ready = 0;
    else if (ready) have_sa = 1;

    if (ready) {
        w = pf_worker_create(&nop_ops, 8, 8);
        s = pf_supervise_new();
        if (!w || !s) ready = 0;
    }
    if (ready) {
        pf_supervise_test_on_abort(on_abort);
        if (pf_supervise_start(s) != 0) ready = 0;
        else pf_supervise_pump(s, wall_mono(), 0, 0);
    }
    if (ready && pipe(sp) != 0) ready = 0;
    if (ready && pthread_create(&kick, NULL, kick_term, &delay) != 0) ready = 0;
    else if (ready) kick_started = 1;

    if (ready) {
        struct pollfd pfd;
        struct timespec ts;
        pfd.fd = sp[0];
        pfd.events = POLLIN;
        pfd.revents = 0;
        ts.tv_sec = 2;
        ts.tv_nsec = 0;
        t0 = wall_mono();
        pr = ppoll(&pfd, 1, &ts, &oldmask);
        saved_errno = errno;
        waited = 1;
        pf_supervise_pump(s, wall_mono(), 0, 0);
    }

    if (w) {
        pf_worker_destroy(w);
        w = NULL;
    }
    if (s) {
        pf_supervise_request_stop(s);
        pf_supervise_shutdown(s);
    }
    if (kick_started) pthread_join(kick, NULL);
    if (waited) t1 = wall_mono();
    if (have_sa) sigaction(SIGTERM, &oldsa, NULL);
    if (have_mask) pthread_sigmask(SIG_SETMASK, &oldmask, NULL);
    if (sp[0] >= 0) close(sp[0]);
    if (sp[1] >= 0) close(sp[1]);

    CHECK(ready);
    if (ready) {
        CHECK(g_term_hits == 1);
        CHECK(pr < 0 && saved_errno == EINTR);
        CHECK(t1 - t0 < 1000);
        CHECK(s && pf_supervise_watch_joined(s) == 1);
        CHECK(__atomic_load_n(&g_abort_n, __ATOMIC_SEQ_CST) == 0);
        CHECK(count_tmp(dir) == 0);
    }
    if (s) pf_supervise_free(s);
    pf_worker_test_set_live(0, 0);
    pf_worker_test_wedge(0);
    pf_supervise_test_reset();
}

/* SIGTERM is blocked in the kicker. A delivery that lands before poll is
   consumed by the handler and this try returns 0 so the caller can repeat. */
static int sigterm_during_wait(int timerfd) {
    struct sigaction sa, oldsa;
    sigset_t block, oldmask;
    struct pollfd fds[6];
    pthread_t kick;
    int delay = 80;
    int np = 0;
    int ix_touch, ix_power, ix_timer, ix_wake, ix_watch, ix_wpa;
    int pr;
    int err;
    int started = 0;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigterm;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGTERM, &sa, &oldsa) != 0) return 0;
    sigemptyset(&block);
    sigaddset(&block, SIGTERM);
    if (pthread_sigmask(SIG_BLOCK, &block, &oldmask) != 0) {
        sigaction(SIGTERM, &oldsa, NULL);
        return 0;
    }
    g_term_hits = 0;
    if (pthread_create(&kick, NULL, kick_term, &delay) == 0) started = 1;
    if (started) pthread_sigmask(SIG_SETMASK, &oldmask, NULL);
    pr = pf_frame_wait(-1, -1, timerfd, -1, -1, -1, 5000, fds, 6, &np,
                       &ix_touch, &ix_power, &ix_timer, &ix_wake, &ix_watch, &ix_wpa);
    err = errno;
    pthread_sigmask(SIG_BLOCK, &block, NULL);
    if (started) pthread_join(kick, NULL);
    pthread_sigmask(SIG_SETMASK, &oldmask, NULL);
    sigaction(SIGTERM, &oldsa, NULL);
    return started && pr < 0 && err == EINTR && g_term_hits == 1;
}

static void test_frame_wait(void) {
    int tfd;
    struct itimerspec its;
    struct pollfd fds[6];
    int pipes[5][2];
    int np = 0;
    int ix_touch, ix_power, ix_timer, ix_wake, ix_watch, ix_wpa;
    int i;
    int opened = 0;
    int caught = 0;
    int attempt;
    tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    CHECK(tfd >= 0);
    if (tfd < 0) return;
    pf_arm_timerfd(tfd, 0);
    memset(&its, 0, sizeof its);
    CHECK(timerfd_gettime(tfd, &its) == 0);
    CHECK(its.it_value.tv_sec == 0 && its.it_value.tv_nsec == 0);
    pf_arm_timerfd(tfd, UINT32_MAX);
    CHECK(timerfd_gettime(tfd, &its) == 0);
    CHECK(its.it_value.tv_sec == 0 && its.it_value.tv_nsec == 0);
    pf_arm_timerfd(tfd, 2500);
    CHECK(timerfd_gettime(tfd, &its) == 0);
    {
        int64_t left = (int64_t)its.it_value.tv_sec * 1000000000LL + its.it_value.tv_nsec;
        CHECK(left > 2000000000LL && left <= 2500000000LL);
    }
    pf_arm_timerfd(tfd, 0);
    CHECK(timerfd_gettime(tfd, &its) == 0);
    CHECK(its.it_value.tv_sec == 0 && its.it_value.tv_nsec == 0);

    for (i = 0; i < 5; i++) {
        if (pipe(pipes[i]) != 0) break;
        opened++;
    }
    CHECK(opened == 5);
    if (opened == 5) {
        int pr = pf_frame_wait(pipes[0][0], pipes[1][0], tfd, pipes[2][0], pipes[3][0],
                               pipes[4][0], 0, fds, 6, &np, &ix_touch, &ix_power, &ix_timer,
                               &ix_wake, &ix_watch, &ix_wpa);
        CHECK(pr >= 0);
        CHECK(np == 6);
        CHECK(ix_touch == 0 && ix_power == 1 && ix_timer == 2);
        CHECK(ix_wake == 3 && ix_watch == 4 && ix_wpa == 5);
        pr = pf_frame_wait(-1, pipes[1][0], -1, -1, -1, -1, 0, fds, 6, &np,
                           &ix_touch, &ix_power, &ix_timer, &ix_wake, &ix_watch, &ix_wpa);
        CHECK(pr >= 0);
        CHECK(np == 1);
        CHECK(ix_touch == -1 && ix_power == 0);
        CHECK(ix_timer == -1 && ix_wake == -1 && ix_watch == -1 && ix_wpa == -1);
        {
            /* wpa monitor socket: slot after wpa, skipped when it is the command fd. */
            struct pollfd f7[7];
            int ix_mon = 7, pw[2];
            CHECK(pipe(pw) == 0);
            write(pw[1], "x", 1);
            pr = pf_frame_wait_ex(pipes[0][0], pipes[1][0], tfd, pipes[2][0], pipes[3][0],
                                  pipes[4][0], pw[0], 0, f7, 7, &np, &ix_touch, &ix_power,
                                  &ix_timer, &ix_wake, &ix_watch, &ix_wpa, &ix_mon);
            CHECK(np == 7 && ix_wpa == 5 && ix_mon == 6);
            CHECK(pr >= 1 && (f7[ix_mon].revents & POLLIN));
            pr = pf_frame_wait_ex(-1, -1, -1, -1, -1, pipes[4][0], pipes[4][0], 0, f7, 7, &np,
                                  &ix_touch, &ix_power, &ix_timer, &ix_wake, &ix_watch,
                                  &ix_wpa, &ix_mon);
            CHECK(np == 1 && ix_wpa == 0 && ix_mon == -1);
            pr = pf_frame_wait_ex(-1, -1, -1, -1, -1, -1, -1, 0, f7, 7, &np, &ix_touch,
                                  &ix_power, &ix_timer, &ix_wake, &ix_watch, &ix_wpa, &ix_mon);
            CHECK(np == 0 && ix_mon == -1);
            close(pw[0]);
            close(pw[1]);
        }
        for (attempt = 0; attempt < 4 && !caught; attempt++)
            caught = sigterm_during_wait(tfd);
        CHECK(caught);
    }
    for (i = 0; i < opened; i++) {
        close(pipes[i][0]);
        close(pipes[i][1]);
    }
    close(tfd);
    g_term_hits = 0;
}

/* Leftover scan lists one root. A private TMPDIR (set, not /tmp) is that
   root. Otherwise the root is /tmp. */
static int leak_scan(const char *tmpdir, const char *want, const char *forbid) {
    int pfd[2];
    int n = 0, i, j = 0, st = 0;
    pid_t pid = 0;
    posix_spawn_file_actions_t fa;
    char *argv[3];
    char **envp;
    char *slot = NULL;
    char *lines = NULL;
    char buf[1024];
    size_t len = 0;
    ssize_t rd;
    int saw_w = 0, saw_f = 0;

    if (!environ) return -1;
    while (environ[n]) n++;
    envp = calloc((size_t)n + 2, sizeof *envp);
    if (!envp) return -1;
    for (i = 0; i < n; i++) {
        if (strncmp(environ[i], "TMPDIR=", 7) == 0) continue;
        envp[j++] = environ[i];
    }
    if (tmpdir) {
        size_t L = strlen(tmpdir) + 8;
        slot = malloc(L);
        if (!slot) {
            free(envp);
            return -1;
        }
        memcpy(slot, "TMPDIR=", 7);
        memcpy(slot + 7, tmpdir, strlen(tmpdir) + 1);
        envp[j++] = slot;
    }
    envp[j] = NULL;
    if (pipe(pfd) != 0) {
        free(slot);
        free(envp);
        return -1;
    }
    if (posix_spawn_file_actions_init(&fa) != 0) {
        close(pfd[0]);
        close(pfd[1]);
        free(slot);
        free(envp);
        return -1;
    }
    if (posix_spawn_file_actions_addclose(&fa, pfd[0]) != 0 ||
        posix_spawn_file_actions_adddup2(&fa, pfd[1], STDOUT_FILENO) != 0 ||
        posix_spawn_file_actions_addclose(&fa, pfd[1]) != 0) {
        posix_spawn_file_actions_destroy(&fa);
        close(pfd[0]);
        close(pfd[1]);
        free(slot);
        free(envp);
        return -1;
    }
    argv[0] = "sh";
    argv[1] = "tests/tmp_leak_scan.sh";
    argv[2] = NULL;
    if (posix_spawn(&pid, "/bin/sh", &fa, NULL, argv, envp) != 0) {
        posix_spawn_file_actions_destroy(&fa);
        close(pfd[0]);
        close(pfd[1]);
        free(slot);
        free(envp);
        return -1;
    }
    posix_spawn_file_actions_destroy(&fa);
    close(pfd[1]);
    free(slot);
    free(envp);
    while ((rd = read(pfd[0], buf, sizeof buf)) > 0) {
        char *grown = realloc(lines, len + (size_t)rd + 1);
        if (!grown) {
            free(lines);
            close(pfd[0]);
            waitpid(pid, &st, 0);
            return -1;
        }
        lines = grown;
        memcpy(lines + len, buf, (size_t)rd);
        len += (size_t)rd;
        lines[len] = 0;
    }
    if (rd < 0) {
        free(lines);
        close(pfd[0]);
        waitpid(pid, &st, 0);
        return -1;
    }
    close(pfd[0]);
    if (waitpid(pid, &st, 0) != pid || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        free(lines);
        return -1;
    }
    if (!lines) {
        lines = calloc(1, 1);
        if (!lines) return -1;
    }
    {
        char *p = lines;
        while (p && *p) {
            char *nl = strchr(p, '\n');
            if (nl) *nl = 0;
            if (want && strcmp(p, want) == 0) saw_w = 1;
            if (forbid && strcmp(p, forbid) == 0) saw_f = 1;
            if (!nl) break;
            p = nl + 1;
        }
    }
    free(lines);
    if (want && !saw_w) return -1;
    if (saw_f) return -1;
    return 0;
}

static void test_tmp_leak_scan(void) {
    char priv[384];
    if (pf_tmp_template(priv, sizeof priv, "pf-leak-XXXXXX") != 0) priv[0] = 0;
    char inside[512];
    char foreign[64];
    char *argv[3];
    pid_t pid = 0;
    int st = 0;
    int fd;
    if (!mkdtemp(priv)) {
        CHECK(0);
        return;
    }
    snprintf(inside, sizeof inside, "%s/pf1007-inside", priv);
    snprintf(foreign, sizeof foreign, "/tmp/pf1007-leakout-%d", (int)getpid());
    rmdir(foreign);
    fd = open(inside, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
    CHECK(fd >= 0);
    if (fd >= 0) close(fd);
    argv[0] = "mkdir";
    argv[1] = foreign;
    argv[2] = NULL;
    CHECK(posix_spawn(&pid, "/bin/mkdir", NULL, NULL, argv, environ) == 0);
    if (pid > 0) CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    CHECK(leak_scan(priv, inside, foreign) == 0);
    CHECK(leak_scan("/tmp", foreign, inside) == 0);
    CHECK(leak_scan("", foreign, inside) == 0);
    CHECK(leak_scan(NULL, foreign, inside) == 0);
    unlink(inside);
    rmdir(priv);
    rmdir(foreign);
}

/* A pf1007-* directory created by another process during this run must
   survive. Only the directory this process mkdtemp'd is removed. */
static void test_tmp_sweep_foreign(void) {
    int mark = pf_tmp_sweep_mark();
    char own[384];
    char foreign[64];
    char *argv[3];
    pid_t pid = 0;
    int st = 0;
    snprintf(own, sizeof own, "%s/pf1007-sweep-XXXXXX", pf_tmp_root());
    snprintf(foreign, sizeof foreign, "/tmp/pf1007-foreign-%d", (int)getpid());
    rmdir(foreign);
    CHECK(mkdtemp(own) != NULL);
    argv[0] = "mkdir";
    argv[1] = foreign;
    argv[2] = NULL;
    CHECK(posix_spawn(&pid, "/bin/mkdir", NULL, NULL, argv, environ) == 0);
    CHECK(waitpid(pid, &st, 0) == pid);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    CHECK(access(foreign, F_OK) == 0);
    pf_tmp_sweep_since(mark);
    CHECK(access(own, F_OK) != 0);
    CHECK(access(foreign, F_OK) == 0);
    rmdir(foreign);
}

#ifdef PF_TEST
static int list_has(const char *list, const char *tok) {
    size_t n = strlen(tok);
    const char *p = list;
    while (p && *p) {
        const char *comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        if (len == n && memcmp(p, tok, n) == 0) return 1;
        if (!comma) break;
        p = comma + 1;
    }
    return 0;
}

static int pieces_ok(const char *list) {
    const char *p = list;
    if (!list || !list[0]) return 0;
    while (*p) {
        const char *comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        int known = (len == 6 && memcmp(p, "update", 6) == 0) ||
                    (len == 3 && memcmp(p, "svc", 3) == 0) ||
                    (len == 5 && memcmp(p, "apply", 5) == 0) ||
                    (len == 8 && memcmp(p, "redirect", 8) == 0) ||
                    (len == 2 && memcmp(p, "ui", 2) == 0) ||
                    (len == 4 && memcmp(p, "hook", 4) == 0) ||
                    (len == 5 && memcmp(p, "task4", 5) == 0);
        if (!known) return 0;
        if (!comma) break;
        p = comma + 1;
    }
    return 1;
}

static void print_tally(void) {
    if (test_skip_count() > 0)
        printf("%d tests, %d failures, %d skipped\n", g_n, g_fail, test_skip_count());
    else
        printf("%d tests, %d failures\n", g_n, g_fail);
}

/* PF_TEST_ONLY selects suites. Unset runs the full main.
   The exact value "update" runs test_update, test_update_svc, test_apply,
   and the GET allowlist cases. A comma list runs the named pieces
   (update, svc, apply, redirect, ui, hook, task4). "update" inside a list is only
   test_update. "ui" is test_update_ui and is not part of the update
   bundle. "hook" is test_dev_hook. "task4" is test_task4 (light and backlight
   live there). An unknown token fails closed. */
static int pf_run_test_only(void) {
    const char *only = getenv("PF_TEST_ONLY");
    int bundle;
    if (!pieces_ok(only)) {
        fprintf(stderr, "PF_TEST_ONLY unknown: %s\n", only ? only : "");
        return 1;
    }
    bundle = strcmp(only, "update") == 0;
    if (bundle || list_has(only, "update")) test_update(&g_n, &g_fail);
    if (bundle || list_has(only, "svc")) test_update_svc(&g_n, &g_fail);
    if (bundle || list_has(only, "apply")) test_apply(&g_n, &g_fail);
    if (bundle || list_has(only, "redirect")) test_net_get_allowlist(&g_n, &g_fail);
    if (list_has(only, "ui")) test_update_ui(&g_n, &g_fail);
    if (list_has(only, "hook")) test_dev_hook(&g_n, &g_fail);
    if (list_has(only, "task4")) test_task4(&g_n, &g_fail);
    print_tally();
    return g_fail ? 1 : 0;
}
#endif

int main(void) {
    const char *marker_dir = getenv("PF_REAPPLY_MARKER_DIR");
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-test-XXXXXX") != 0) dir[0] = 0;
    char sub[256];
    if (marker_dir && marker_dir[0]) {
        umask(022);
        return test_wpa_write_reapply_marker(marker_dir) == 0 ? 0 : 1;
    }
#ifdef PF_TEST
    {
        const char *only = getenv("PF_TEST_ONLY");
        if (only && only[0]) return pf_run_test_only();
    }
#endif
    test_tmp_sweep_foreign();
    test_tmp_leak_scan();
    if (!mkdtemp(dir)) {
        perror("mkdtemp");
        return 1;
    }
    umask(022);
    snprintf(sub, sizeof sub, "%s/cfg", dir);
    mkdir(sub, 0755);
    test_config(sub);
    test_config_temp_nofollow();
    test_input(dir);
    snprintf(sub, sizeof sub, "%s/be", dir);
    mkdir(sub, 0755);
    test_backend(sub);
    test_task2(&g_n, &g_fail);
    test_task3(&g_n, &g_fail);
    test_follow(&g_n, &g_fail);
    test_task4(&g_n, &g_fail);
    test_task5(&g_n, &g_fail);
    test_sun(&g_n, &g_fail);
    test_net(&g_n, &g_fail);
    test_update(&g_n, &g_fail);
    test_update_svc(&g_n, &g_fail);
    test_update_ui(&g_n, &g_fail);
    test_apply(&g_n, &g_fail);
    test_sec(&g_n, &g_fail);
    snprintf(sub, sizeof sub, "%s/ready", dir);
    mkdir(sub, 0755);
    test_ready(sub);
    snprintf(sub, sizeof sub, "%s/sup", dir);
    mkdir(sub, 0755);
    test_exit_codes(sub);
    test_heartbeat(sub);
    test_healthy(sub);
    test_watchdog(sub);
    test_sigterm_join(sub);
    test_single(&g_n, &g_fail);
    test_frame_wait();
    test_wpa(&g_n, &g_fail);
    test_fake_wpa(&g_n, &g_fail);
    test_dev_hook(&g_n, &g_fail);
    test_flow_parse(&g_n, &g_fail);
    snprintf(sub, sizeof sub, "%s/srcui", dir);
    mkdir(sub, 0755);
    test_source(&g_n, &g_fail, sub);
    test_status(&g_n, &g_fail);
    test_accel(&g_n, &g_fail);
    test_source_photos(&g_n, &g_fail);
    if (test_skip_count() > 0)
        printf("%d tests, %d failures, %d skipped\n", g_n, g_fail, test_skip_count());
    else
        printf("%d tests, %d failures\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
