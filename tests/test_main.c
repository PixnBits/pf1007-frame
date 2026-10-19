#define _GNU_SOURCE
#include "backend.h"
#include "config.h"
#include "input.h"
#include "ready.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_n;
static int g_fail;

void test_follow(int *n, int *fail);
void test_task4(int *n, int *fail);
void test_net(int *n, int *fail);
void test_wpa(int *n, int *fail);
void test_source(int *n, int *fail, const char *dir);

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
}

void test_task2(int *n, int *fail);
void test_task3(int *n, int *fail);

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
    pf_ready_on_exit();
    CHECK(stat(path, &st) != 0);

    /* --screen sets this. The screenshot binary does not link ready.c. */
    pf_ready_set_dev_only(1);
    CHECK(pf_ready_on_present(1) == 0);
    CHECK(stat(path, &st) != 0);

    pf_ready_set_dev_only(0);
    CHECK(pf_ready_on_present(0) == 0);
    CHECK(stat(path, &st) != 0);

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
    saw = file_contains("out/bin/pf1007-asan", "pf1007-ui.ready");
    CHECK(saw == 0);
}

int main(void) {
    char dir[] = "/tmp/pf1007-test-XXXXXX";
    char sub[256];
    if (!mkdtemp(dir)) {
        perror("mkdtemp");
        return 1;
    }
    umask(022);
    snprintf(sub, sizeof sub, "%s/cfg", dir);
    mkdir(sub, 0755);
    test_config(sub);
    test_input(dir);
    snprintf(sub, sizeof sub, "%s/be", dir);
    mkdir(sub, 0755);
    test_backend(sub);
    test_task2(&g_n, &g_fail);
    test_task3(&g_n, &g_fail);
    test_follow(&g_n, &g_fail);
    test_task4(&g_n, &g_fail);
    test_net(&g_n, &g_fail);
    test_sec(&g_n, &g_fail);
    snprintf(sub, sizeof sub, "%s/ready", dir);
    mkdir(sub, 0755);
    test_ready(sub);
    test_wpa(&g_n, &g_fail);
    snprintf(sub, sizeof sub, "%s/srcui", dir);
    mkdir(sub, 0755);
    test_source(&g_n, &g_fail, sub);
    printf("%d tests, %d failures\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
