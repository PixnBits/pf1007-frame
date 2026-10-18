#define _POSIX_C_SOURCE 200809L
#include "backend.h"
#include "boot.h"
#include "config.h"
#include "light.h"
#include "prescale.h"
#include "show.h"
#include "wifi_sched.h"
#include "backlight.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int *g_n;
static int *g_fail;

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static void md5_sum(const uint8_t *msg, size_t len, uint8_t out[16]) {
    static const uint32_t s[] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
    };
    static const uint32_t K[] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
    };
    uint32_t a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
    size_t new_len = len + 1;
    uint8_t *buf;
    size_t off;
    while (new_len % 64 != 56) new_len++;
    buf = (uint8_t *)calloc(new_len + 8, 1);
    if (!buf) { memset(out, 0, 16); return; }
    memcpy(buf, msg, len);
    buf[len] = 0x80;
    {
        uint64_t bits = (uint64_t)len * 8u;
        memcpy(buf + new_len, &bits, 8);
    }
    for (off = 0; off < new_len; off += 64) {
        uint32_t M[16];
        uint32_t A = a0, B = b0, C = c0, D = d0;
        int i;
        memcpy(M, buf + off, 64);
        for (i = 0; i < 64; i++) {
            uint32_t F, g, tmp;
            if (i < 16) { F = (B & C) | ((~B) & D); g = (uint32_t)i; }
            else if (i < 32) { F = (D & B) | ((~D) & C); g = (5u * (uint32_t)i + 1u) % 16u; }
            else if (i < 48) { F = B ^ C ^ D; g = (3u * (uint32_t)i + 5u) % 16u; }
            else { F = C ^ (B | (~D)); g = (7u * (uint32_t)i) % 16u; }
            tmp = D;
            D = C;
            C = B;
            B = B + ((A + F + K[i] + M[g]) << s[i] | (A + F + K[i] + M[g]) >> (32 - s[i]));
            A = tmp;
        }
        a0 += A; b0 += B; c0 += C; d0 += D;
    }
    free(buf);
    memcpy(out, &a0, 4);
    memcpy(out + 4, &b0, 4);
    memcpy(out + 8, &c0, 4);
    memcpy(out + 12, &d0, 4);
}

static void test_b0(void) {
    uint8_t *buf = (uint8_t *)malloc(800u * 1280u * 4u);
    uint8_t dig[16];
    char hex[33];
    int i;
    CHECK(buf != NULL);
    if (!buf) return;
    CHECK(pf_b0_paint(buf, 3200) == 0);
    md5_sum(buf, 800u * 1280u * 4u, dig);
    for (i = 0; i < 16; i++) sprintf(hex + i * 2, "%02x", dig[i]);
    hex[32] = 0;
    CHECK(strcmp(hex, "941694afb1b56b4e711f6b7cf54b02b3") == 0);
    free(buf);
}

static void test_quick(const char *dir) {
    int count = 0;
    int64_t ms = 0;
    char buf[128];
    pf_config_set_dir(dir);
    CHECK(pf_quick_step(0, 0, -1, 1000, &count, &ms) == 0);
    CHECK(count == 1 && ms == 1000);
    CHECK(pf_quick_step(0, 1, 1000, 31000, &count, &ms) == 0);
    CHECK(count == 2);
    CHECK(pf_quick_step(0, 2, 31000, 61000, &count, &ms) == 1);
    CHECK(count == 3);
    CHECK(pf_quick_step(0, 2, 0, 30001, &count, &ms) == 0);
    CHECK(count == 1);
    CHECK(pf_quick_step(1, 2, 1000, 2000, &count, &ms) == 0);
    CHECK(count == 2 && ms == 1000);
    CHECK(pf_boot_upgrade_available() == 0);
    CHECK(pf_boot_quick_begin(0, 5000) == 0);
    CHECK(pf_config_read("ui/quick_restarts", buf, sizeof buf, NULL) == 0);
    CHECK(strstr(buf, "count=1") != NULL);
    CHECK(pf_boot_quick_begin(0, 10000) == 0);
    CHECK(pf_boot_quick_begin(0, 20000) == 1);
    pf_boot_quick_clear();
    CHECK(pf_boot_quick_begin(0, 90000) == 0);
    CHECK(pf_config_write("ui/upgrade_available", "1\n", 2, 0) == 0);
    CHECK(pf_boot_upgrade_available() == 1);
    CHECK(pf_boot_quick_begin(1, 91000) == 0);
    CHECK(pf_config_read("ui/quick_restarts", buf, sizeof buf, NULL) == 0);
    CHECK(strstr(buf, "count=1") != NULL);
}

static void test_splash(void) {
    pf_splash_t *s = pf_splash_new();
    CHECK(s != NULL);
    if (!s) return;
    pf_splash_begin(s, 0);
    pf_splash_tick(s, 0, 0, 1);
    CHECK(pf_splash_phase(s) == PF_SPLASH_DONE);

    pf_splash_begin(s, 0);
    pf_splash_tick(s, 999, 999, 0);
    CHECK(pf_splash_phase(s) == PF_SPLASH_B0);
    CHECK(strcmp(pf_splash_screen(s), "B0-boot-image") == 0);
    pf_splash_tick(s, 1000, 1000, 0);
    CHECK(pf_splash_phase(s) == PF_SPLASH_B1);
    CHECK(strcmp(pf_splash_screen(s), "B1-ui-starting") == 0);
    pf_splash_tick(s, 1000, 18000, 0);
    CHECK(pf_splash_phase(s) == PF_SPLASH_B2);
    CHECK(strcmp(pf_splash_screen(s), "B2-still-starting") == 0);
    pf_splash_tick(s, 2000, 19000, 1);
    CHECK(pf_splash_phase(s) == PF_SPLASH_DONE);

    pf_splash_begin(s, 0);
    pf_splash_fingers(s, 0, 1, 10, 10, 1);
    pf_splash_fingers(s, 0, 2, 400, 400, 1);
    pf_splash_tick(s, 0, 0, 1);
    CHECK(pf_splash_phase(s) == PF_SPLASH_B0);
    CHECK(pf_splash_hold_live(s) == 1);
    pf_splash_tick(s, 9999, 9999, 1);
    CHECK(pf_splash_phase(s) != PF_SPLASH_DONE);
    CHECK(pf_splash_phase(s) != PF_SPLASH_RECOVERY);
    pf_splash_tick(s, 10000, 10000, 1);
    CHECK(pf_splash_phase(s) == PF_SPLASH_RECOVERY);

    pf_splash_begin(s, 0);
    pf_splash_tick(s, 0, 0, 0);
    pf_splash_fingers(s, 6000, 1, 8, 8, 1);
    pf_splash_fingers(s, 6000, 2, 80, 80, 1);
    pf_splash_tick(s, 6000, 6000, 1);
    CHECK(pf_splash_hold_live(s) == 1);
    CHECK(pf_splash_phase(s) != PF_SPLASH_DONE);
    pf_splash_tick(s, 15000, 15000, 1);
    CHECK(pf_splash_phase(s) == PF_SPLASH_DONE);
    pf_splash_free(s);
}

static void test_light_and_backlight(void) {
    pf_light_t *l = pf_light_fake();
    pf_backlight_t *b = pf_backlight_fake(10);
    CHECK(l != NULL && b != NULL);
    if (!l || !b) return;
    CHECK(pf_light_percent(l) == 35);
    pf_light_set_night(l, 0);
    CHECK(pf_light_percent(l) == 80);
    pf_light_set_raw(l, 26);
    CHECK(pf_light_percent(l) == 50);
    pf_light_set_raw(l, 60);
    CHECK(pf_light_percent(l) == 100);
    pf_light_set_raw(l, 43);
    CHECK(pf_light_percent(l) == 75);
    pf_light_set_night(l, 1);
    pf_light_set_raw(l, 60);
    CHECK(pf_light_percent(l) == 35);
    CHECK(pf_backlight_set_percent(b, 40) == 0);
    CHECK(pf_backlight_get_level(b) == 4);
    pf_backlight_set_cap_percent(b, 40);
    CHECK(pf_backlight_set_percent(b, 70) == 0);
    CHECK(pf_backlight_get_level(b) == 4);
    CHECK(pf_backlight_set_level(b, 9) == 0);
    CHECK(pf_backlight_get_level(b) == 4);
    pf_backlight_set_cap_percent(b, 100);
    CHECK(pf_backlight_set_percent(b, 70) == 0);
    CHECK(pf_backlight_get_level(b) == 7);
    pf_light_free(l);
    pf_backlight_free(b);
}

static be_wifi_script_ap_t ap(const char *ssid, int dbm, int passive, int active) {
    be_wifi_script_ap_t a;
    memset(&a, 0, sizeof a);
    snprintf(a.ssid, sizeof a.ssid, "%s", ssid);
    a.sec = BE_SEC_WPA2;
    a.dbm = dbm;
    a.seen_passive = passive;
    a.seen_active = active;
    return a;
}

static void test_wifi(const char *dir) {
    pf_wifi_sched_t *s;
    pf_wifi_row_t rows[8];
    be_wifi_script_ap_t list[4];
    int n;
    int starts;
    pf_config_set_dir(dir);
    CHECK(be_init(dir) == 0);
    CHECK(pf_wifi_level(-55) == 3);
    CHECK(pf_wifi_level(-67) == 2);
    CHECK(pf_wifi_level(-75) == 1);
    CHECK(pf_wifi_level(-76) == 0);

    s = pf_wifi_sched_new();
    CHECK(s != NULL);
    if (!s) return;
    list[0] = ap("Alpha", -70, 1, 1);
    list[1] = ap("Beta", -40, 1, 1);
    list[2] = ap("Hidden", -30, 1, 1);
    list[2].hidden = 1;
    list[3] = ap("Alpha", -80, 1, 1);
    be_wifi_script_set(list, 4, 1000, 1);
    pf_wifi_sched_set_screen(s, 0, PF_WIFI_01, 0);
    CHECK(be_wifi_scan_starts() == 1);
    pf_wifi_sched_set_screen(s, 0, PF_WIFI_02, 0);
    CHECK(be_wifi_scan_starts() == 1);
    pf_wifi_sched_tick(s, 0);
    CHECK(pf_wifi_sched_scanning(s) == 1);
    CHECK(pf_wifi_sched_allow_02e(s) == 0);
    CHECK(strcmp(pf_wifi_sched_status(s), "Looking for Wi-Fi…") == 0);
    pf_wifi_sched_tick(s, 1000);
    CHECK(pf_wifi_sched_scanning(s) == 0);
    CHECK(be_wifi_random_mac_used() == 0);
    n = pf_wifi_sched_rows(s, rows, 8);
    CHECK(n == 2);
    CHECK(strcmp(rows[0].ssid, "Alpha") == 0);
    CHECK(rows[0].dbm == -70);
    CHECK(strcmp(rows[1].ssid, "Beta") == 0);
    CHECK(pf_wifi_sched_show_list(s) == 1);
    CHECK(pf_wifi_sched_still_looking(s) == 0);
    pf_wifi_sched_page_change(s, 1000);
    n = pf_wifi_sched_rows(s, rows, 8);
    CHECK(n == 2);
    CHECK(strcmp(rows[0].ssid, "Beta") == 0);
    CHECK(strcmp(rows[1].ssid, "Alpha") == 0);

    pf_wifi_sched_set_screen(s, 1000, PF_WIFI_OTHER, 0);
    list[0] = ap("Beta", -45, 1, 1);
    list[1] = ap("Gamma", -60, 1, 1);
    be_wifi_script_set(list, 2, 1000, 1);
    starts = be_wifi_scan_starts();
    pf_wifi_sched_set_screen(s, 19000, PF_WIFI_02, 0);
    CHECK(be_wifi_scan_starts() == starts + 1);
    n = pf_wifi_sched_rows(s, rows, 8);
    CHECK(n == 2);
    CHECK(strcmp(rows[0].ssid, "Beta") == 0);
    CHECK(strcmp(rows[1].ssid, "Alpha") == 0);
    pf_wifi_sched_tick(s, 20000);
    n = pf_wifi_sched_rows(s, rows, 8);
    CHECK(n == 3);
    CHECK(strcmp(rows[0].ssid, "Beta") == 0);
    CHECK(rows[0].dbm == -45);
    CHECK(strcmp(rows[1].ssid, "Alpha") == 0);
    CHECK(strcmp(rows[2].ssid, "Gamma") == 0);
    pf_wifi_sched_set_screen(s, 20000, PF_WIFI_OTHER, 0);
    pf_wifi_sched_tick(s, 31000);
    n = pf_wifi_sched_rows(s, rows, 8);
    CHECK(n == 3);
    CHECK(rows[1].stale == 1);
    CHECK(rows[0].stale == 0);
    pf_wifi_sched_tick(s, 61000);
    n = pf_wifi_sched_rows(s, rows, 8);
    CHECK(n == 3);
    pf_wifi_sched_set_finger(s, 61000, 1);
    pf_wifi_sched_page_change(s, 61000);
    n = pf_wifi_sched_rows(s, rows, 8);
    CHECK(n == 3);
    pf_wifi_sched_set_finger(s, 61000, 0);
    n = pf_wifi_sched_rows(s, rows, 8);
    CHECK(n == 2);

    pf_wifi_sched_set_screen(s, 62000, PF_WIFI_02, 0);
    CHECK(pf_wifi_sched_still_looking(s) == 1);
    CHECK(strcmp(pf_wifi_sched_status(s), "Still looking for networks") == 0);
    pf_wifi_sched_tick(s, 63000);
    CHECK(pf_wifi_sched_still_looking(s) == 0);

    pf_wifi_sched_scan_again(s, 63000);
    CHECK(pf_wifi_sched_still_looking(s) == 1);
    pf_wifi_sched_tick(s, 64000);
    CHECK(be_wifi_random_mac_used() == 1);
    CHECK(pf_wifi_sched_still_looking(s) == 0);

    be_wifi_script_set(list, 2, 1000, 0);
    pf_wifi_sched_scan_again(s, 80000);
    pf_wifi_sched_tick(s, 81000);
    CHECK(be_wifi_random_mac_used() == 0);

    be_wifi_script_set(NULL, 0, 1000, 1);
    pf_wifi_sched_free(s);
    s = pf_wifi_sched_new();
    pf_wifi_sched_set_screen(s, 0, PF_WIFI_01, 0);
    pf_wifi_sched_tick(s, 1000);
    CHECK(pf_wifi_sched_allow_02e(s) == 0);
    CHECK(pf_wifi_sched_scanning(s) == 1);
    pf_wifi_sched_tick(s, 2000);
    CHECK(pf_wifi_sched_allow_02e(s) == 1);
    CHECK(be_wifi_random_mac_used() == 1);

    be_wifi_script_set_error(1);
    pf_wifi_sched_set_screen(s, 3000, PF_WIFI_OTHER, 0);
    pf_wifi_sched_set_screen(s, 3000, PF_WIFI_02, 0);
    pf_wifi_sched_tick(s, 4000);
    CHECK(pf_wifi_sched_radio_error(s) == 1);
    CHECK(pf_wifi_sched_allow_02e(s) == 0);

    pf_wifi_sched_connect_ok(s);
    starts = be_wifi_scan_starts();
    pf_wifi_sched_set_screen(s, 5000, PF_WIFI_01, 0);
    pf_wifi_sched_tick(s, 20000);
    CHECK(be_wifi_scan_starts() == starts);
    pf_wifi_sched_set_screen(s, 21000, PF_WIFI_36, 0);
    CHECK(be_wifi_scan_starts() == starts + 1);
    pf_wifi_sched_set_screen(s, 21000, PF_WIFI_36, 1);
    starts = be_wifi_scan_starts();
    pf_wifi_sched_tick(s, 40000);
    CHECK(be_wifi_scan_starts() == starts);
    pf_wifi_sched_free(s);
}

static void test_defaults(void) {
    char root[] = "/tmp/pf1007-defaults-XXXXXX";
    char user[256], defs[256], src[256];
    int origin = -1;
    if (!mkdtemp(root)) {
        CHECK(0);
        return;
    }
    snprintf(user, sizeof user, "%s/user", root);
    snprintf(defs, sizeof defs, "%s/defs", root);
    snprintf(src, sizeof src, "%s/src", root);
    CHECK(mkdir(user, 0755) == 0);
    CHECK(mkdir(defs, 0755) == 0);
    CHECK(mkdir(src, 0755) == 0);
    CHECK(pf_show_pick(1, user, defs, &origin) == 2);
    CHECK(origin == 0);
    CHECK(pf_show_pick(0, user, defs, &origin) == 0);
    CHECK(pf_prescale_file("out/test-photos/small.jpg", defs, "sample", "defaults") == 0);
    CHECK(pf_dir_has_photos(defs) == 1);
    CHECK(pf_show_pick(1, user, defs, &origin) == 1);
    CHECK(origin == 2);
    CHECK(pf_prescale_file("out/test-photos/small.jpg", user, "real", "album") == 0);
    CHECK(pf_dir_has_photos(user) == 1);
    CHECK(pf_show_pick(1, user, defs, &origin) == 1);
    CHECK(origin == 1);
    CHECK(strcmp(pf_defaults_dir(), "/usr/share/pf1007/defaults") == 0);
    (void)src;
}

void test_task4(int *n, int *fail) {
    char dir[] = "/tmp/pf1007-task4-XXXXXX";
    g_n = n;
    g_fail = fail;
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    test_b0();
    test_quick(dir);
    test_splash();
    test_light_and_backlight();
    test_wifi(dir);
    test_defaults();
}
