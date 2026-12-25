#define _POSIX_C_SOURCE 200809L
#include "backend.h"
#include "boot.h"
#include "config.h"
#include "decoder.h"
#include "exif.h"
#include "light.h"
#include "prescale.h"
#include "catalog.h"
#include "show.h"
#include "worker.h"
#include "wifi_sched.h"
#include "backlight.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#include "tmp_sweep.h"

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
    CHECK(strcmp(pf_boot_landing(1, 1, 1), "11-recovery-confirm") == 0);
    CHECK(strcmp(pf_boot_landing(1, 0, 0), "11-recovery-confirm") == 0);
    pf_boot_quick_clear();
    CHECK(pf_boot_quick_begin(0, 90000) == 0);
    CHECK(pf_config_write("ui/upgrade_available", "1\n", 2, 0) == 0);
    CHECK(pf_boot_upgrade_available() == 1);
    CHECK(pf_boot_quick_begin(1, 91000) == 0);
    CHECK(pf_config_read("ui/quick_restarts", buf, sizeof buf, NULL) == 0);
    CHECK(strstr(buf, "count=1") != NULL);
    CHECK(strcmp(pf_boot_landing(0, 1, 1), "20-slideshow") == 0);
    CHECK(strcmp(pf_boot_landing(0, 1, 0), "20e-no-photos-yet") == 0);
    CHECK(strcmp(pf_boot_landing(0, 0, 1), "01-welcome") == 0);
    CHECK(pf_boot_quick_clear_due(1, 0, 29999) == 0);
    CHECK(pf_boot_quick_clear_due(1, 0, 30000) == 1);
    CHECK(pf_boot_quick_clear_due(0, 0, 60000) == 0);
    CHECK(pf_boot_quick_clear_due(1, 1, 60000) == 0);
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

    /* 140 ms is inside the 150 ms drop window. The 10 s hold still completes. */
    pf_splash_begin(s, 0);
    pf_splash_fingers(s, 0, 1, 10, 10, 1);
    pf_splash_fingers(s, 0, 2, 400, 400, 1);
    pf_splash_tick(s, 0, 0, 0);
    CHECK(pf_splash_hold_live(s) == 1);
    pf_splash_fingers(s, 1000, 2, 400, 400, 0);
    pf_splash_tick(s, 1140, 1140, 0);
    CHECK(pf_splash_hold_live(s) == 1);
    pf_splash_fingers(s, 1140, 2, 400, 400, 1);
    pf_splash_tick(s, 10000, 10000, 0);
    CHECK(pf_splash_phase(s) == PF_SPLASH_RECOVERY);

    /* 160 ms is past the window, so the hold is cancelled and does not recover. */
    pf_splash_begin(s, 0);
    pf_splash_fingers(s, 0, 1, 10, 10, 1);
    pf_splash_fingers(s, 0, 2, 400, 400, 1);
    pf_splash_tick(s, 0, 0, 0);
    pf_splash_fingers(s, 1000, 2, 400, 400, 0);
    pf_splash_tick(s, 1160, 1160, 0);
    CHECK(pf_splash_hold_live(s) == 0);
    CHECK(pf_splash_phase(s) != PF_SPLASH_RECOVERY);

    /* A third finger cancels while the first two are still down. */
    pf_splash_begin(s, 0);
    pf_splash_fingers(s, 0, 1, 10, 10, 1);
    pf_splash_fingers(s, 0, 2, 400, 400, 1);
    pf_splash_tick(s, 0, 0, 0);
    CHECK(pf_splash_hold_live(s) == 1);
    pf_splash_fingers(s, 500, 3, 700, 700, 1);
    pf_splash_tick(s, 500, 500, 0);
    CHECK(pf_splash_hold_live(s) == 0);
    CHECK(pf_splash_phase(s) != PF_SPLASH_RECOVERY);

    /* begin() clears the flag. Load finished still stays on B1. */
    pf_splash_begin(s, 0);
    pf_splash_set_boothold(s, 1);
    pf_splash_tick(s, 0, 0, 1);
    CHECK(pf_splash_phase(s) != PF_SPLASH_DONE);
    pf_splash_tick(s, 1000, 1000, 1);
    CHECK(pf_splash_phase(s) == PF_SPLASH_B1);
    pf_splash_tick(s, 20000, 20000, 1);
    CHECK(pf_splash_phase(s) == PF_SPLASH_B1);
    pf_splash_set_boothold(s, 0);
    pf_splash_tick(s, 20000, 20000, 1);
    CHECK(pf_splash_phase(s) == PF_SPLASH_DONE);

    /* A two-finger recovery hold still leaves while the flag is set. */
    pf_splash_begin(s, 0);
    pf_splash_set_boothold(s, 1);
    pf_splash_fingers(s, 0, 1, 10, 10, 1);
    pf_splash_fingers(s, 0, 2, 400, 400, 1);
    pf_splash_tick(s, 10000, 10000, 1);
    CHECK(pf_splash_phase(s) == PF_SPLASH_RECOVERY);
    pf_splash_free(s);
}

/* Day Auto on a 10-step backlight. Instant map: no median, EMA, or deadband.
   Level is what pf_backlight_set_percent writes for max 10. */
static int day_backlight_level(pf_light_t *l, pf_backlight_t *b, int raw, int *pct_out) {
    int pct;
    pf_light_set_night(l, 0);
    pf_light_set_raw(l, raw);
    pct = pf_light_percent(l);
    if (pct_out) *pct_out = pct;
    if (pf_backlight_set_percent(b, pct) != 0) return -1;
    return pf_backlight_get_level(b);
}

static void test_light_full_range(void) {
    pf_light_t *l = pf_light_fake();
    pf_backlight_t *b = pf_backlight_fake(10);
    pf_light_t *s;
    int raw, prev_pct, prev_level, pct, level, ok;
    CHECK(l != NULL && b != NULL);
    if (!l || !b) return;
    pct = -1;
    CHECK(day_backlight_level(l, b, 0, &pct) == 1);
    CHECK(pct == 10);
    pct = -1;
    CHECK(day_backlight_level(l, b, 57, &pct) == 10);
    CHECK(pct == 100);
    pct = -1;
    CHECK(day_backlight_level(l, b, 63, &pct) == 10);
    CHECK(pct == 100);
    prev_pct = -1;
    prev_level = 0;
    ok = 1;
    for (raw = 0; raw <= 63; raw++) {
        pct = -1;
        level = day_backlight_level(l, b, raw, &pct);
        if (pct < prev_pct || level < prev_level || level < 1 || level > 10) ok = 0;
        prev_pct = pct;
        prev_level = level;
    }
    CHECK(ok == 1);
    pf_light_free(l);

    /* The UI publishes pf_light_sample, not the instant percent. A steady
       raw on a fresh filter matches that instant map. */
    s = pf_light_fake();
    CHECK(s != NULL);
    if (!s) {
        pf_backlight_free(b);
        return;
    }
    pf_light_set_night(s, 0);
    pf_light_set_raw(s, 0);
    CHECK(pf_light_sample(s, 0) == pf_light_percent(s));
    CHECK(pf_backlight_set_percent(b, pf_light_output(s)) == 0);
    CHECK(pf_backlight_get_level(b) == 1);
    pf_light_free(s);
    s = pf_light_fake();
    CHECK(s != NULL);
    if (!s) {
        pf_backlight_free(b);
        return;
    }
    pf_light_set_night(s, 0);
    pf_light_set_raw(s, 57);
    CHECK(pf_light_sample(s, 0) == 100);
    CHECK(pf_backlight_set_percent(b, pf_light_output(s)) == 0);
    CHECK(pf_backlight_get_level(b) == 10);
    pf_light_free(s);
    pf_backlight_free(b);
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
    CHECK(pf_light_percent(l) == 51);
    pf_light_set_raw(l, 60);
    CHECK(pf_light_percent(l) == 100);
    pf_light_set_raw(l, 43);
    CHECK(pf_light_percent(l) == 77);
    pf_light_set_night(l, 1);
    pf_light_set_raw(l, 60);
    CHECK(pf_light_percent(l) == 35);
    CHECK(pf_backlight_set_percent(b, 35) == 0);
    CHECK(pf_backlight_get_level(b) == 3);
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

static int file_has(const char *path, const char *needle) {
    FILE *f;
    char buf[4096];
    size_t nlen, keep = 0;
    if (!path || !needle) return 0;
    nlen = strlen(needle);
    if (nlen == 0 || nlen >= sizeof buf - 1) return 0;
    f = fopen(path, "r");
    if (!f) return 0;
    for (;;) {
        size_t n = fread(buf + keep, 1, sizeof buf - 1 - keep, f);
        buf[keep + n] = 0;
        if (strstr(buf, needle)) {
            fclose(f);
            return 1;
        }
        if (n == 0) break;
        if (keep + n > nlen) {
            memmove(buf, buf + keep + n - nlen, nlen);
            keep = nlen;
        } else {
            keep += n;
        }
    }
    fclose(f);
    return 0;
}

static int write_at(const char *dir, const char *leaf, const char *text) {
    char p[512];
    FILE *f;
    int w = snprintf(p, sizeof p, "%s/%s", dir, leaf);
    if (w < 0 || (size_t)w >= sizeof p) return -1;
    f = fopen(p, "w");
    if (!f) return -1;
    if (text && text[0] && fputs(text, f) == EOF) {
        fclose(f);
        return -1;
    }
    return fclose(f) == 0 ? 0 : -1;
}

static int make_iio(const char *root) {
    char p[512];
    int w;
    w = snprintf(p, sizeof p, "%s/bus", root);
    if (w < 0 || (size_t)w >= sizeof p || mkdir(p, 0700) != 0) return -1;
    w = snprintf(p, sizeof p, "%s/bus/iio", root);
    if (w < 0 || (size_t)w >= sizeof p || mkdir(p, 0700) != 0) return -1;
    w = snprintf(p, sizeof p, "%s/bus/iio/devices", root);
    if (w < 0 || (size_t)w >= sizeof p || mkdir(p, 0700) != 0) return -1;
    return 0;
}

static int dev_dir(char *dst, size_t n, const char *root, const char *dev) {
    int w = snprintf(dst, n, "%s/bus/iio/devices/%s", root, dev);
    if (w < 0 || (size_t)w >= n) return -1;
    if (mkdir(dst, 0700) != 0) return -1;
    return 0;
}

static int add_dev(const char *root, const char *dev, const char *name, const char *raw) {
    char dir[512];
    if (dev_dir(dir, sizeof dir, root, dev) != 0) return -1;
    if (name && write_at(dir, "name", name) != 0) return -1;
    if (raw && write_at(dir, "in_voltage0_raw", raw) != 0) return -1;
    return 0;
}

static int read_root(const char *root) {
    pf_light_t *l = pf_light_sysfs(root);
    int v;
    if (!l) return -2;
    v = pf_light_read(l);
    pf_light_free(l);
    return v;
}

static int subroot(char *dst, size_t n, const char *base, const char *name) {
    int w = snprintf(dst, n, "%s/%s", base, name);
    if (w < 0 || (size_t)w >= n || mkdir(dst, 0700) != 0) return -1;
    return 0;
}

static void test_light_curve_points(void) {
    pf_light_t *l = pf_light_fake();
    int raw, prev, ok;
    CHECK(l != NULL);
    if (!l) return;
    pf_light_set_night(l, 0);
    pf_light_set_raw(l, 5);
    CHECK(pf_light_percent(l) == 17);
    pf_light_set_raw(l, 42);
    CHECK(pf_light_percent(l) == 76);
    pf_light_set_raw(l, 51);
    CHECK(pf_light_percent(l) == 90);
    pf_light_set_raw(l, 63);
    CHECK(pf_light_percent(l) == 100);
    pf_light_set_raw(l, 26);
    CHECK(pf_light_percent(l) == 51);
    pf_light_set_raw(l, 43);
    CHECK(pf_light_percent(l) == 77);
    pf_light_set_raw(l, -1);
    CHECK(pf_light_percent(l) == 80);
    prev = 0;
    ok = 1;
    for (raw = 0; raw <= 63; raw++) {
        int p;
        pf_light_set_raw(l, raw);
        p = pf_light_percent(l);
        if (p < prev || p < 10 || p > 100) ok = 0;
        prev = p;
    }
    CHECK(ok == 1);
    pf_light_set_night(l, 1);
    pf_light_set_raw(l, 5);
    CHECK(pf_light_percent(l) == 17);
    pf_light_set_raw(l, 42);
    CHECK(pf_light_percent(l) == 35);
    pf_light_set_raw(l, 63);
    CHECK(pf_light_percent(l) == 35);
    pf_light_set_raw(l, -1);
    CHECK(pf_light_percent(l) == 35);
    pf_light_free(l);
}

static void test_light_sysfs_name(void) {
    char base[384];
    if (pf_tmp_template(base, sizeof base, "pf1007-light-XXXXXX") != 0) base[0] = 0;
    char root[256];
    char dir[512];
    char path[512];
    char real[512];
    char big[401];
    pf_light_t *l;
    int i;
    static const char *bad[] = {
        "64", "64\n", "99\n", "-1\n", "abc", "42abc\n", " 42\n", "63\n\n",
        "7.0\n", "0x10\n", "063\n", "", "\n", "+7\n", "100\n"
    };
    static const char *good_txt[] = { "42\n", "0\n", "63", "7", "07\n", "5\n" };
    static const int good_val[] = { 42, 0, 63, 7, 7, 5 };
    if (!mkdtemp(base)) {
        CHECK(0);
        return;
    }
    memset(big, 'a', 400);
    big[400] = 0;
    CHECK(pf_light_sysfs(big) == NULL);

    CHECK(subroot(root, sizeof root, base, "two") == 0);
    CHECK(make_iio(root) == 0);
    CHECK(add_dev(root, "iio:device0", "not-pf1007-lradc-light\n", "9\n") == 0);
    CHECK(add_dev(root, "iio:device1", "pf1007-lradc-light\n\n", "8\n") == 0);
    CHECK(add_dev(root, "iio:device2", "pf1007-lradc-light2\n", "11\n") == 0);
    CHECK(add_dev(root, "iio:device3", "PF1007-lradc-light\n", "7\n") == 0);
    CHECK(add_dev(root, "iio:device4", "pf1007-lradc-light\n", "42\n") == 0);
    CHECK(read_root(root) == 42);

    CHECK(subroot(root, sizeof root, base, "only2") == 0);
    CHECK(make_iio(root) == 0);
    CHECK(add_dev(root, "iio:device", "pf1007-lradc-light\n", "9\n") == 0);
    CHECK(add_dev(root, "iio:device00000", "pf1007-lradc-light\n", "3\n") == 0);
    CHECK(add_dev(root, "iio:device2", "pf1007-lradc-light", "51\n") == 0);
    CHECK(read_root(root) == 51);

    CHECK(subroot(root, sizeof root, base, "miss") == 0);
    CHECK(read_root(root) == -1);
    CHECK(make_iio(root) == 0);
    CHECK(read_root(root) == -1);
    CHECK(add_dev(root, "iio:device0", "pf1007-lradc-light\n", NULL) == 0);
    CHECK(read_root(root) == -1);

    CHECK(subroot(root, sizeof root, base, "junk") == 0);
    CHECK(make_iio(root) == 0);
    CHECK(add_dev(root, "iio:device0", "pf1007-lradc-light\n", "42\n") == 0);
    l = pf_light_sysfs(root);
    CHECK(l != NULL);
    if (!l) return;
    CHECK(pf_light_read(l) == 42);
    {
        int w = snprintf(dir, sizeof dir, "%s/bus/iio/devices/iio:device0", root);
        CHECK(w >= 0 && (size_t)w < sizeof dir);
        for (i = 0; i < (int)(sizeof bad / sizeof bad[0]); i++) {
            CHECK(write_at(dir, "in_voltage0_raw", bad[i]) == 0);
            CHECK(pf_light_read(l) == -1);
        }
        for (i = 0; i < (int)(sizeof good_txt / sizeof good_txt[0]); i++) {
            CHECK(write_at(dir, "in_voltage0_raw", good_txt[i]) == 0);
            CHECK(pf_light_read(l) == good_val[i]);
        }
    }
    pf_light_free(l);

    CHECK(subroot(root, sizeof root, base, "symlink") == 0);
    CHECK(make_iio(root) == 0);
    CHECK(add_dev(root, "iio:device0", NULL, NULL) == 0);
    {
        int w = snprintf(dir, sizeof dir, "%s/bus/iio/devices/iio:device0", root);
        int wr = snprintf(real, sizeof real, "%s/bus/iio/devices/name-real", root);
        int wl = snprintf(path, sizeof path, "%s/name", dir);
        CHECK(w >= 0 && (size_t)w < sizeof dir);
        CHECK(wr >= 0 && (size_t)wr < sizeof real);
        CHECK(wl >= 0 && (size_t)wl < sizeof path);
        CHECK(write_at(dir, "in_voltage0_raw", "42\n") == 0);
        CHECK(write_at(root, "bus/iio/devices/name-real", "pf1007-lradc-light\n") == 0);
        CHECK(symlink(real, path) == 0);
        CHECK(read_root(root) == -1);
    }

    CHECK(subroot(root, sizeof root, base, "rawlink") == 0);
    CHECK(make_iio(root) == 0);
    CHECK(add_dev(root, "iio:device0", "pf1007-lradc-light\n", NULL) == 0);
    {
        int w = snprintf(dir, sizeof dir, "%s/bus/iio/devices/iio:device0", root);
        int wr = snprintf(real, sizeof real, "%s/bus/iio/devices/raw-real", root);
        int wl = snprintf(path, sizeof path, "%s/in_voltage0_raw", dir);
        CHECK(w >= 0 && (size_t)w < sizeof dir);
        CHECK(wr >= 0 && (size_t)wr < sizeof real);
        CHECK(wl >= 0 && (size_t)wl < sizeof path);
        CHECK(write_at(root, "bus/iio/devices/raw-real", "42\n") == 0);
        CHECK(symlink(real, path) == 0);
        CHECK(read_root(root) == -1);
    }

    CHECK(subroot(root, sizeof root, base, "devlink") == 0);
    CHECK(make_iio(root) == 0);
    {
        int wr = snprintf(real, sizeof real, "%s/real", root);
        int wl = snprintf(path, sizeof path, "%s/bus/iio/devices/iio:device0", root);
        CHECK(wr >= 0 && (size_t)wr < sizeof real);
        CHECK(wl >= 0 && (size_t)wl < sizeof path);
        CHECK(mkdir(real, 0700) == 0);
        CHECK(write_at(real, "name", "pf1007-lradc-light\n") == 0);
        CHECK(write_at(real, "in_voltage0_raw", "51\n") == 0);
        CHECK(symlink(real, path) == 0);
        CHECK(read_root(root) == 51);
    }

    CHECK(subroot(root, sizeof root, base, "hold") == 0);
    CHECK(make_iio(root) == 0);
    CHECK(add_dev(root, "iio:device1", "pf1007-lradc-light\n", "42\n") == 0);
    l = pf_light_sysfs(root);
    CHECK(l != NULL);
    if (!l) return;
    pf_light_set_night(l, 0);
    for (i = 0; i < 5; i++)
        CHECK(pf_light_sample(l, (int64_t)i * 1000) == 76);
    CHECK(pf_light_raw(l) == 42);
    {
        int w = snprintf(dir, sizeof dir, "%s/bus/iio/devices/iio:device1", root);
        CHECK(w >= 0 && (size_t)w < sizeof dir);
        CHECK(write_at(dir, "in_voltage0_raw", "99\n") == 0);
    }
    CHECK(pf_light_sample(l, 5000) == 76);
    CHECK(pf_light_raw(l) == -1);
    pf_light_free(l);

    CHECK(file_has("platform/light.c", "pf1007-lradc-light"));
    CHECK(file_has("platform/light.c", "O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK"));
    CHECK(!file_has("platform/light.c", "O_WRONLY"));
    CHECK(!file_has("platform/light.c", "iio:device0"));
    CHECK(file_has("docs/HOOKS.md", "10 + raw * 90 / 57"));
    CHECK(file_has("platform/light.h", "10 + raw * 90 / 57"));
}

static void test_light_median_spike(void) {
    pf_light_t *l = pf_light_fake();
    pf_light_t *g;
    int i;
    CHECK(l != NULL);
    if (!l) return;
    pf_light_set_night(l, 0);
    for (i = 0; i < 5; i++) {
        pf_light_set_raw(l, 42);
        CHECK(pf_light_sample(l, (int64_t)i * 1000) == 76);
    }
    pf_light_set_raw(l, 63);
    CHECK(pf_light_sample(l, 5000) == 76);
    CHECK(pf_light_raw(l) == 63);
    pf_light_free(l);

    /* 63 inside the 1 s gate must not move the output. The next tick does.
       A step from 42 to 5 would stay 76 either way, so it cannot catch a gate bug. */
    g = pf_light_fake();
    CHECK(g != NULL);
    if (!g) return;
    pf_light_set_night(g, 0);
    pf_light_set_raw(g, 42);
    CHECK(pf_light_sample(g, 0) == 76);
    pf_light_set_raw(g, 63);
    CHECK(pf_light_sample(g, 999) == 76);
    CHECK(pf_light_sample(g, 1000) == 84);
    pf_light_free(g);
}

static void test_light_deadband(void) {
    pf_light_t *l = pf_light_fake();
    int i;
    CHECK(l != NULL);
    if (!l) return;
    pf_light_set_night(l, 0);
    for (i = 0; i < 5; i++) {
        pf_light_set_raw(l, 42);
        CHECK(pf_light_sample(l, (int64_t)i * 1000) == 76);
    }
    pf_light_set_night(l, 1);
    CHECK(pf_light_output(l) == 35);
    pf_light_set_night(l, 0);
    CHECK(pf_light_output(l) == 76);
    for (i = 0; i < 12; i++) {
        pf_light_set_raw(l, 43);
        CHECK(pf_light_sample(l, (int64_t)(5 + i) * 1000) == 76);
    }
    for (i = 0; i < 11; i++) {
        pf_light_set_raw(l, 63);
        pf_light_sample(l, (int64_t)(17 + i) * 1000);
    }
    pf_light_set_raw(l, 63);
    CHECK(pf_light_sample(l, 28000) == 100);
    pf_light_free(l);
}

static void test_light_fail_hold(void) {
    pf_light_t *l = pf_light_fake();
    int i;
    CHECK(l != NULL);
    if (!l) return;
    pf_light_set_night(l, 0);
    for (i = 0; i < 5; i++) {
        pf_light_set_raw(l, 42);
        CHECK(pf_light_sample(l, (int64_t)i * 1000) == 76);
    }
    for (i = 0; i < 4; i++) {
        pf_light_set_raw(l, -1);
        CHECK(pf_light_sample(l, (int64_t)(5 + i) * 1000) == 76);
        CHECK(pf_light_raw(l) == -1);
    }
    pf_light_set_raw(l, -1);
    CHECK(pf_light_sample(l, 9000) == 80);
    pf_light_set_night(l, 1);
    CHECK(pf_light_output(l) == 35);
    pf_light_set_night(l, 0);
    CHECK(pf_light_output(l) == 80);
    pf_light_set_raw(l, 5);
    CHECK(pf_light_sample(l, 10000) == 17);
    pf_light_free(l);
}

static void test_light_auto_levels(void) {
    CHECK(pf_light_level_percent(0, 70) == 70);
    CHECK(pf_light_level_percent(1, 70) == 40);
    CHECK(pf_light_level_percent(1, 35) == 40);
    CHECK(pf_light_level_percent(2, 35) == 70);
    CHECK(pf_light_level_percent(3, 50) == 90);
    CHECK(pf_light_level_percent(4, 60) == 60);
    CHECK(pf_light_level_percent(-1, 60) == 60);
    CHECK(file_has("ui/app.c", "#ifdef PF_TARGET_FRAME\n    g_light = pf_light_sysfs(NULL);"));
    CHECK(file_has("ui/app.c", "#else\n    g_light = pf_light_fake();\n#endif"));
    CHECK(file_has("ui/app.c", "pf_light_sample"));
    CHECK(file_has("ui/app.c", "pf_light_level_percent"));
    CHECK(file_has("ui/app.c",
                   "if (g_light_live && (g_light_due <= 0 || t >= g_light_due))\n"
                   "        light_refresh_at(t);"));
    CHECK(file_has("ui/app.c", "g_light_due = now + 1000"));
    /* A light deadline under 1000 ms keeps pf_app_test_quiet false. */
    CHECK(!file_has("ui/app.c",
                    "if (g_light_live && g_light_due > 0)\n"
                    "        w = sooner_ms(w, g_light_due, t);"));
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
    CHECK(strcmp(pf_wifi_sched_status(s), "Looking for Wi-Fi") == 0);
    CHECK(pf_wifi_sched_looking(s) == 1);
    CHECK(pf_wifi_sched_scan_enabled(s) == 0);
    CHECK(pf_wifi_sched_type_name_enabled(s) == 1);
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
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-defaults-XXXXXX") != 0) root[0] = 0;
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

static void test_letterbox_place(void) {
    int x = -1, y = -1, fw = -1, fh = -1;
    CHECK(pf_letterbox_place(1280, 800, 600, 800, &x, &y, &fw, &fh) == 0);
    CHECK(x == 340 && y == 0 && fw == 600 && fh == 800);
    CHECK(pf_letterbox_place(800, 1280, 800, 1066, &x, &y, &fw, &fh) == 0);
    CHECK(x == 0 && y == 107 && fw == 800 && fh == 1066);
    CHECK(pf_letterbox_place(1280, 800, 2000, 1000, &x, &y, &fw, &fh) == 0);
    CHECK(x == 0 && y == 80 && fw == 1280 && fh == 640);
    CHECK(pf_letterbox_place(800, 1280, 600, 800, &x, &y, &fw, &fh) == 0);
    CHECK(x == 100 && y == 240 && fw == 600 && fh == 800);
}

static void test_slide_cycle(void) {
    pf_slide_t *s;
    char line[64];
    int64_t t = 547000;

    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 30);
    CHECK(pf_slide_tick(s, t) == 1);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_next_ms(s, t) == 30000);
    CHECK(pf_slide_next_ms(s, t + 1000) == 29000);
    CHECK(pf_slide_tick(s, t + 29999) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_tick(s, t + 30000) == 1);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_tick(s, t + 60000) == 1);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_prefetch_next(s) == 0);
    CHECK(pf_slide_prefetch_auto(s) == 0);
    CHECK(pf_slide_go(s, t + 60000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_tick(s, t + 89999) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_tick(s, t + 90000) == 1);
    CHECK(pf_slide_shown(s) == 1);
    pf_slide_free(s);

    /* A takeover is a new slide. Prefs are applied before the first tick. */
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 30);
    t = 729000;
    CHECK(pf_slide_tick(s, t) == 1);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_next_ms(s, t) == 30000);
    CHECK(pf_slide_next_ms(s, t + 1000) == 29000);
    CHECK(pf_slide_tick(s, t + 29999) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_tick(s, t + 30000) == 1);
    CHECK(pf_slide_shown(s) == 1);
    pf_slide_free(s);

    s = pf_slide_new(2);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 1);
    pf_slide_set_interval(s, 30);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_PHOTO);
    pf_slide_set_meta(s, 1, "coral-vine.jpg", "pf1007-defaults");
    pf_slide_set_when(s, 1, "2026:10:14 11:40:47");
    CHECK(pf_slide_go(s, 2000, -1) == PF_TAP_PREV);
    CHECK(pf_slide_go(s, 3000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 3000) == PF_VIEW_CAPTION);
    CHECK(pf_slide_caption_line(s, 1, 0, line, sizeof line) == 0);
    CHECK(strcmp(line, "pf1007-defaults") == 0);
    CHECK(pf_slide_caption_line(s, 1, 1, line, sizeof line) == 0);
    CHECK(strcmp(line, "October 2026") == 0);
    CHECK(pf_slide_tick(s, 10999) == 0);
    CHECK(pf_slide_view(s, 10999) == PF_VIEW_CAPTION);
    CHECK(pf_slide_tick(s, 11000) == 1);
    CHECK(pf_slide_view(s, 11000) == PF_VIEW_PHOTO);
    CHECK(pf_slide_next_ms(s, 11000) == 22000);
    pf_slide_free(s);

    s = pf_slide_new(3);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_next_ms(s, 1000) == 300);
    CHECK(pf_slide_next_ms(s, 1300) == 4701);
    CHECK(pf_slide_next_ms(s, 6000) == 1);
    CHECK(pf_slide_next_ms(s, 6001) == 0);
    CHECK(pf_slide_tick(s, 6000) == 0);
    CHECK(pf_slide_pending(s) == 1);
    pf_slide_free(s);
}

static uint32_t fnv_bytes(const uint8_t *p, int n) {
    uint32_t h = 2166136261u;
    int i;
    for (i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static uint32_t shown_sum(pf_show_t *sh) {
    const uint8_t *px;
    int w, h, st;
    if (pf_show_frame(sh, &px, &w, &h, &st) != 0 || !px || h < 1 || st < 1) return 0;
    return fnv_bytes(px, h * st);
}

static long vm_kb(const char *key) {
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    long kb = -1;
    size_t n;
    if (!f || !key) return -1;
    n = strlen(key);
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, key, n) == 0 && sscanf(line + n, " %ld", &kb) == 1) break;
    }
    fclose(f);
    return kb;
}

static long vmrss_kb(void) { return vm_kb("VmRSS:"); }

/* The worker eventfd stays readable until drained, so a wait without a drain
   returns at once and the scratch check races the decode. */
static int pump_frame(pf_show_t *sh, int64_t now) {
    int i;
    for (i = 0; i < 50; i++) {
        pf_show_pump(sh, now);
        if (shown_sum(sh) != 0) return 0;
        pf_show_drain(sh);
        pf_show_wait(sh, 200);
    }
    return -1;
}

static int wait_sum_change(pf_show_t *sh, int64_t now, uint32_t prev, uint32_t *out) {
    int i;
    for (i = 0; i < 50; i++) {
        uint32_t s;
        pf_show_pump(sh, now);
        s = shown_sum(sh);
        if (s != 0 && s != prev) {
            if (out) *out = s;
            return 0;
        }
        pf_show_drain(sh);
        pf_show_wait(sh, 200);
    }
    return -1;
}

static uint32_t hash_dir(const char *dir) {
    pf_show_t *one;
    uint32_t h = 0;
    one = pf_show_open(dir, NULL);
    if (!one) return 0;
    pf_slide_set_captions(pf_show_slide(one), 0);
    pf_slide_set_interval(pf_show_slide(one), 60);
    if (pump_frame(one, 8000) == 0) h = shown_sum(one);
    pf_show_close(one);
    return h;
}

static int await_hash(pf_show_t *sh, int64_t now, uint32_t want) {
    int i;
    for (i = 0; i < 50; i++) {
        pf_show_pump(sh, now);
        if (shown_sum(sh) == want) return 0;
        pf_show_drain(sh);
        pf_show_wait(sh, 200);
    }
    return -1;
}

static int settle_decode(pf_show_t *sh, int64_t now) {
    int i;
    for (i = 0; i < 40; i++) {
        pf_show_pump(sh, now);
        pf_show_drain(sh);
        if (pf_show_scratch_held(sh)) {
            pf_show_wait(sh, 200);
            continue;
        }
        /* A request may be queued but not yet in decode. */
        if (pf_show_wait(sh, 40) <= 0) {
            pf_show_pump(sh, now);
            if (!pf_show_scratch_held(sh)) return 0;
            continue;
        }
        pf_show_drain(sh);
    }
    pf_show_pump(sh, now);
    return pf_show_scratch_held(sh) ? -1 : 0;
}

static void test_show_cycle_and_rss(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-cycle-XXXXXX") != 0) dir[0] = 0;
    pf_show_t *sh;
    pf_slide_t *slide;
    int64_t t = 547000;
    uint32_t sum0 = 0, sum1 = 0, sum2 = 0;
    long before, during, after, peak, hwm, hwm_before;
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    CHECK(pf_prescale_file("out/test-photos/small.jpg", dir, "aaa", "album") == 0);
    CHECK(pf_prescale_file("out/test-photos/hd.jpg", dir, "bbb", "album") == 0);
    CHECK(pf_prescale_file("out/test-photos/wide.jpg", dir, "ccc", "album") == 0);
    before = vmrss_kb();
    hwm_before = vm_kb("VmHWM:");
    peak = before;
    sh = pf_show_open(dir, NULL);
    CHECK(sh != NULL);
    if (!sh) return;
    slide = pf_show_slide(sh);
    pf_slide_set_instant(slide, 1);
    pf_slide_set_captions(slide, 0);
    pf_slide_set_interval(slide, 30);
    CHECK(pump_frame(sh, t) == 0);
    CHECK(pf_show_index(sh) == 0);
    CHECK(pf_show_next_ms(sh, t) == 30000);
    sum0 = shown_sum(sh);
    CHECK(sum0 != 0);
    CHECK(settle_decode(sh, t) == 0);
    {
        long r = vmrss_kb();
        if (r > peak) peak = r;
    }
    pf_show_pump(sh, t + 30000);
    CHECK(pf_show_index(sh) == 1);
    CHECK(wait_sum_change(sh, t + 30000, sum0, &sum1) == 0);
    pf_show_pump(sh, t + 60000);
    CHECK(pf_show_index(sh) == 2);
    CHECK(wait_sum_change(sh, t + 60000, sum1, &sum2) == 0);
    CHECK(sum2 != sum0);
    pf_show_pump(sh, t + 90000);
    CHECK(pf_show_index(sh) == 0);
    CHECK(wait_sum_change(sh, t + 90000, sum2, &sum0) == 0);
    CHECK(settle_decode(sh, t + 90000) == 0);
    during = vmrss_kb();
    if (during > peak) peak = during;
    hwm = vm_kb("VmHWM:");
    CHECK(pf_show_scratch_held(sh) == 0);
    CHECK(pf_show_pixel_bytes(sh) == (size_t)PF_PHOTO_CACHE_BUDGET);
    CHECK(pf_show_pixel_bytes(sh) <= (size_t)PF_PHOTO_PIXEL_MAX);
    pf_show_close(sh);
    after = vmrss_kb();
    printf("pf1007: slideshow VmRSS before %ld kB, steady %ld kB, peak %ld kB, hwm %ld kB (hwm before %ld kB), after close %ld kB\n",
           before, during, peak, hwm, hwm_before, after);
    CHECK(before > 0 && during > 0 && after > 0 && peak > 0 && hwm > 0);

    /* Takeover: new directory, interval applied before the clock runs. */
    {
        char dir2[384];
        if (pf_tmp_template(dir2, sizeof dir2, "pf1007-take-XXXXXX") != 0) dir2[0] = 0;
        if (!mkdtemp(dir2)) {
            CHECK(0);
            return;
        }
        CHECK(pf_prescale_file("out/test-photos/small.jpg", dir2, "one", "album") == 0);
        CHECK(pf_prescale_file("out/test-photos/hd.jpg", dir2, "two", "album") == 0);
        sh = pf_show_open(dir2, NULL);
        CHECK(sh != NULL);
        if (!sh) return;
        slide = pf_show_slide(sh);
        pf_slide_set_instant(slide, 1);
        pf_slide_set_captions(slide, 0);
        pf_slide_set_interval(slide, 30);
        t = 729000;
        CHECK(pump_frame(sh, t) == 0);
        CHECK(pf_show_index(sh) == 0);
        CHECK(pf_show_next_ms(sh, t) == 30000);
        CHECK(pf_show_next_ms(sh, t + 1000) == 29000);
        pf_show_pump(sh, t + 30000);
        CHECK(pf_show_index(sh) == 1);
        pf_show_close(sh);
    }
}

static void mark_samples(pf_slide_t *s, int n) {
    int i;
    for (i = 0; i < n; i++) pf_slide_set_sample(s, i, 1);
}

static int copy_file(const char *src, const char *dst) {
    FILE *in, *out;
    char buf[4096];
    size_t n;
    unlink(dst);
    in = fopen(src, "rb");
    if (!in) return -1;
    out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return -1;
    }
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            fclose(in);
            fclose(out);
            return -1;
        }
    }
    fclose(in);
    return fclose(out) == 0 ? 0 : -1;
}

static int write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    if (fputs(text, f) < 0) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

/* Offer only catalog-ready photos. A half pair must not enter the slide. */
static int add_ready(pf_slide_t *s, const char *dir) {
    pf_cat_photo_t items[4];
    int n = 0, i, added = 0;
    if (pf_catalog_load(dir, items, 4, &n) != 0) return -1;
    for (i = 0; i < n; i++) {
        int before = pf_slide_count(s);
        int id = pf_slide_add(s, items[i].file, items[i].album,
                              items[i].land, items[i].port, 0);
        if (id >= 0 && pf_slide_count(s) > before) added++;
    }
    return added;
}

static void test_sample_chip(void) {
    pf_slide_t *s;
    s = pf_slide_new(2);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 1);
    mark_samples(s, 2);
    pf_slide_set_meta(s, 0, "coral-vine.jpg", "pf1007-defaults");
    pf_slide_set_when(s, 0, "2024:07:04 12:00:00");
    pf_slide_set_meta(s, 1, "other.jpg", "pf1007-defaults");
    CHECK(pf_slide_tick(s, 200000) == 1);
    CHECK(pf_slide_view(s, 200000) == PF_VIEW_SAMPLE);
    CHECK(strcmp(pf_slide_screen(s, 200000), "20x-sample-photos") == 0);
    pf_slide_set_paused(s, 1);
    CHECK(pf_slide_view(s, 200000) == PF_VIEW_SAMPLE);
    pf_slide_set_paused(s, 0);
    pf_slide_set_link(s, 1, 0, 200000);
    CHECK(pf_slide_view(s, 200000) == PF_VIEW_SYNC);
    CHECK(strcmp(pf_slide_screen(s, 200000), "20s-sync-problem") == 0);
    pf_slide_set_link(s, 0, 1, 80000);
    CHECK(pf_slide_view(s, 200000) == PF_VIEW_WIFI);
    CHECK(strcmp(pf_slide_screen(s, 200000), "20w-no-wifi") == 0);
    pf_slide_set_link(s, 1, 1, 200000);
    CHECK(pf_slide_view(s, 200000) == PF_VIEW_SAMPLE);
    CHECK(pf_slide_zone_tap(s, 200500, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_view(s, 200500) == PF_VIEW_BAR);
    CHECK(strcmp(pf_slide_screen(s, 200500), "20t-tap-controls") == 0);
    CHECK(pf_slide_tick(s, 210000) == 1);
    CHECK(pf_slide_view(s, 210000) == PF_VIEW_PHOTO);
    CHECK(strcmp(pf_slide_screen(s, 210000), "20-slideshow") == 0);
    pf_slide_set_paused(s, 1);
    pf_slide_pause_show(s, 210000);
    CHECK(pf_slide_view(s, 210000) == PF_VIEW_PAUSED);
    CHECK(strcmp(pf_slide_screen(s, 210000), "20p-paused") == 0);
    pf_slide_free(s);

    s = pf_slide_new(2);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 2);
    mark_samples(s, 2);
    pf_slide_set_meta(s, 0, "a.jpg", "Album");
    pf_slide_set_meta(s, 1, "b.jpg", "Album");
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_SAMPLE);
    CHECK(pf_slide_go(s, 2000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_is_sample(s, 1) == 1);
    /* A photo change keeps the chip that started at 1000. It does not cut it
       and it does not restart it at 2000. */
    CHECK(pf_slide_view(s, 2000) == PF_VIEW_SAMPLE);
    CHECK(pf_slide_view(s, 10999) == PF_VIEW_SAMPLE);
    CHECK(strcmp(pf_slide_screen(s, 10999), "20x-sample-photos") == 0);
    CHECK(pf_slide_tick(s, 11000) == 1);
    CHECK(pf_slide_view(s, 11000) == PF_VIEW_PHOTO);
    /* Resume inside the hour, after the window, does not start another chip. */
    pf_slide_resume(s, 12000);
    CHECK(pf_slide_view(s, 12000) == PF_VIEW_PHOTO);
    CHECK(strcmp(pf_slide_screen(s, 12000), "20-slideshow") == 0);
    pf_slide_resume(s, 1000 + 59LL * 60 * 1000);
    CHECK(pf_slide_view(s, 1000 + 59LL * 60 * 1000) == PF_VIEW_PHOTO);
    CHECK(strcmp(pf_slide_screen(s, 1000 + 59LL * 60 * 1000), "20-slideshow") == 0);
    pf_slide_resume(s, 1000 + 60LL * 60 * 1000);
    CHECK(pf_slide_view(s, 1000 + 60LL * 60 * 1000) == PF_VIEW_SAMPLE);
    CHECK(strcmp(pf_slide_screen(s, 1000 + 60LL * 60 * 1000), "20x-sample-photos") == 0);
    CHECK(pf_slide_tick(s, 1000 + 60LL * 60 * 1000 + 10000) == 1);
    CHECK(pf_slide_view(s, 1000 + 60LL * 60 * 1000 + 10000) == PF_VIEW_PHOTO);
    pf_slide_free(s);

    /* The 10 s window starts when the frame is presented, not at the tick
       that armed it. A second note does not extend it again. */
    s = pf_slide_new(1);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    mark_samples(s, 1);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_SAMPLE);
    pf_slide_note_presented(s, 2500);
    CHECK(pf_slide_view(s, 12499) == PF_VIEW_SAMPLE);
    CHECK(strcmp(pf_slide_screen(s, 12499), "20x-sample-photos") == 0);
    CHECK(pf_slide_view(s, 12500) == PF_VIEW_PHOTO);
    CHECK(strcmp(pf_slide_screen(s, 12500), "20-slideshow") == 0);
    pf_slide_note_presented(s, 3000);
    CHECK(pf_slide_view(s, 12500) == PF_VIEW_PHOTO);
    CHECK(pf_slide_tick(s, 12500) == 1);
    CHECK(pf_slide_view(s, 12500) == PF_VIEW_PHOTO);
    pf_slide_free(s);

    s = pf_slide_new(0);
    CHECK(pf_slide_view(s, 0) == PF_VIEW_EMPTY);
    CHECK(strcmp(pf_slide_screen(s, 0), "20e-no-photos-yet") == 0);
    pf_slide_free(s);
}

static void test_sample_leave(void) {
    pf_slide_t *s;
    int user;
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 60);
    mark_samples(s, 3);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_go(s, 2000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_prefetch_prev(s) == 0);
    CHECK(pf_slide_is_sample(s, pf_slide_prefetch_prev(s)) == 1);
    user = pf_slide_add(s, "mine.jpg", "Family", "/tmp/mine.land.jpg", "/tmp/mine.port.jpg", 0);
    CHECK(user == 3);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_count(s) == 4);
    CHECK(pf_slide_user_count(s) == 1);
    CHECK(pf_slide_prefetch_next(s) == 3);
    CHECK(pf_slide_prefetch_auto(s) == 3);
    CHECK(pf_slide_add(s, "mine.jpg", "Family", "/tmp/mine.land.jpg", "/tmp/mine.port.jpg", 0) == 3);
    CHECK(pf_slide_count(s) == 4);
    CHECK(pf_slide_go(s, 3000, -1) == PF_TAP_NEXT);
    CHECK(pf_slide_count(s) == 1);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_is_sample(s, 0) == 0);
    CHECK(pf_slide_any_sample(s) == 0);
    CHECK(pf_slide_back(s) == 0);
    CHECK(pf_slide_go(s, 4000, 1) == PF_TAP_IGNORED);
    CHECK(pf_slide_go(s, 4000, -1) == PF_TAP_IGNORED);
    CHECK(pf_slide_view(s, 4000) == PF_VIEW_PHOTO);
    pf_slide_free(s);

    s = pf_slide_new(3);
    pf_slide_set_instant(s, 0);
    pf_slide_set_captions(s, 0);
    mark_samples(s, 3);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_shown(s) == 0);
    user = pf_slide_add(s, "mine.jpg", "Family", "/tmp/mine2.land.jpg", "/tmp/mine2.port.jpg", 0);
    CHECK(user == 3);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_prefetch_next(s) == 3);
    CHECK(pf_slide_go(s, 2000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_pending(s) == 3);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_decode_done(s, 2100, 1, NULL, 40);
    CHECK(pf_slide_count(s) == 1);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_is_sample(s, 0) == 0);
    CHECK(pf_slide_back(s) == 0);
    pf_slide_free(s);

    /* Land alone keeps the samples. Port plus a clean json leaves on the next change. */
    {
        char root[384];
        if (pf_tmp_template(root, sizeof root, "pf1007-half-XXXXXX") != 0) root[0] = 0;
        char side[256], userdir[256];
        char sland[320], sport[320], sjson[320];
        char uland[320], uport[320], ujson[320];
        pf_cat_photo_t got;
        int cn = -1;
        if (!mkdtemp(root)) {
            CHECK(0);
        } else {
            snprintf(side, sizeof side, "%s/side", root);
            snprintf(userdir, sizeof userdir, "%s/user", root);
            snprintf(sland, sizeof sland, "%s/later.land.jpg", side);
            snprintf(sport, sizeof sport, "%s/later.port.jpg", side);
            snprintf(sjson, sizeof sjson, "%s/later.json", side);
            snprintf(uland, sizeof uland, "%s/later.land.jpg", userdir);
            snprintf(uport, sizeof uport, "%s/later.port.jpg", userdir);
            snprintf(ujson, sizeof ujson, "%s/later.json", userdir);
            CHECK(mkdir(side, 0755) == 0);
            CHECK(mkdir(userdir, 0755) == 0);
            CHECK(pf_prescale_file("out/test-photos/small.jpg", side, "later", "Family") == 0);
            CHECK(link(sland, uland) == 0);
            s = pf_slide_new(2);
            pf_slide_set_instant(s, 0);
            mark_samples(s, 2);
            CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
            CHECK(pf_slide_pending(s) == 1);
            CHECK(pf_dir_has_photos(userdir) == 0);
            CHECK(add_ready(s, userdir) == 0);
            CHECK(pf_slide_pending(s) == 1);
            CHECK(pf_slide_count(s) == 2);
            CHECK(pf_slide_any_sample(s) == 1);
            CHECK(copy_file(sjson, ujson) == 0);
            CHECK(pf_dir_has_photos(userdir) == 0);
            CHECK(add_ready(s, userdir) == 0);
            CHECK(pf_slide_pending(s) == 1);
            CHECK(link(sport, uport) == 0);
            CHECK(write_text(ujson, "{\"file\":\"later.jpg\",\"error\":\"jpeg\"}\n") == 0);
            CHECK(pf_catalog_load(userdir, &got, 1, &cn) == 0);
            CHECK(cn == 0);
            CHECK(add_ready(s, userdir) == 0);
            CHECK(pf_slide_pending(s) == 1);
            CHECK(copy_file(sjson, ujson) == 0);
            CHECK(pf_catalog_load(userdir, &got, 1, &cn) == 0);
            CHECK(cn == 1);
            CHECK(got.land[0] != 0);
            CHECK(got.port[0] != 0);
            CHECK(add_ready(s, userdir) == 1);
            CHECK(pf_slide_pending(s) == 2);
            CHECK(pf_slide_shown(s) == 0);
            CHECK(pf_slide_is_sample(s, 0) == 1);
            pf_slide_decode_done(s, 1500, 1, NULL, 20);
            CHECK(pf_slide_count(s) == 1);
            CHECK(pf_slide_is_sample(s, 0) == 0);
            CHECK(pf_slide_any_sample(s) == 0);
            pf_slide_free(s);
            s = NULL;
        }
    }

    /* A landscape path alone is not a photo change. Samples keep rotating. */
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_interval(s, 60);
    pf_slide_set_captions(s, 0);
    mark_samples(s, 3);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_add(s, "half.jpg", "Family", "/tmp/half.land.jpg", NULL, 0) == 3);
    CHECK(pf_slide_user_count(s) == 1);
    CHECK(pf_slide_next_ms(s, 1500) != 0);
    CHECK(pf_slide_tick(s, 1500) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_is_sample(s, 0) == 1);
    CHECK(pf_slide_tick(s, 11000) == 1);
    CHECK(pf_slide_is_sample(s, pf_slide_shown(s)) == 1);
    CHECK(pf_slide_count(s) == 4);
    CHECK(pf_slide_tick(s, 61000) == 1);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_is_sample(s, 1) == 1);
    CHECK(pf_slide_tick(s, 121000) == 1);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_is_sample(s, 2) == 1);
    CHECK(pf_slide_tick(s, 181000) == 1);
    CHECK(pf_slide_is_sample(s, pf_slide_shown(s)) == 1);
    CHECK(pf_slide_any_sample(s) == 1);
    CHECK(pf_slide_count(s) == 4);
    pf_slide_free(s);

    /* Both renditions are not a photo change. The 10 s chip may wake sooner
       than the interval; after it ends, next_ms is the interval remainder
       and is never 0. The interval tick is the change. */
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_interval(s, 60);
    pf_slide_set_captions(s, 0);
    mark_samples(s, 3);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_is_sample(s, 0) == 1);
    CHECK(pf_slide_add(s, "u.jpg", "Family", "/tmp/u.land.jpg", "/tmp/u.port.jpg", 0) == 3);
    CHECK(pf_slide_next_ms(s, 1500) != 0);
    CHECK(pf_slide_tick(s, 1500) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_is_sample(s, 0) == 1);
    CHECK(pf_slide_any_sample(s) == 1);
    CHECK(pf_slide_count(s) == 4);
    CHECK(pf_slide_tick(s, 11000) == 1);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_is_sample(s, 0) == 1);
    CHECK(pf_slide_next_ms(s, 11000) != 0);
    CHECK(pf_slide_next_ms(s, 11000) >= 50000);
    CHECK(pf_slide_next_ms(s, 12000) + 1000 == pf_slide_next_ms(s, 11000));
    CHECK(pf_slide_tick(s, 60000) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_is_sample(s, 0) == 1);
    CHECK(pf_slide_next_ms(s, 60000) >= 1000);
    CHECK(pf_slide_tick(s, 61000) == 1);
    CHECK(pf_slide_count(s) == 1);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_is_sample(s, 0) == 0);
    CHECK(pf_slide_any_sample(s) == 0);
    CHECK(pf_slide_next_ms(s, 61000) == 60000);
    CHECK(pf_slide_add(s, "v.jpg", "Family", "/tmp/v.land.jpg", "/tmp/v.port.jpg", 0) == 1);
    CHECK(pf_slide_tick(s, 121000) == 1);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_is_sample(s, 1) == 0);
    CHECK(pf_slide_tick(s, 181000) == 1);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_is_sample(s, 0) == 0);
    pf_slide_free(s);

    /* Right third, left third, and a swipe, all before the interval. */
    {
        int z;
        int xs[2] = {1100, 10};
        for (z = 0; z < 2; z++) {
            s = pf_slide_new(3);
            pf_slide_set_instant(s, 1);
            pf_slide_set_interval(s, 60);
            pf_slide_set_captions(s, 0);
            mark_samples(s, 3);
            CHECK(pf_slide_tick(s, 1000) == 1);
            CHECK(pf_slide_tick(s, 11000) == 1);
            CHECK(pf_slide_add(s, "u.jpg", "Family", "/tmp/u.land.jpg", "/tmp/u.port.jpg", 0) == 3);
            CHECK(pf_slide_is_sample(s, pf_slide_shown(s)) == 1);
            CHECK(pf_slide_next_ms(s, 20000) != 0);
            CHECK(pf_slide_next_ms(s, 20000) >= 41000);
            CHECK(pf_slide_zone_tap(s, 20000, xs[z], 10) == PF_TAP_NEXT);
            CHECK(pf_slide_count(s) == 1);
            CHECK(pf_slide_is_sample(s, pf_slide_shown(s)) == 0);
            CHECK(pf_slide_any_sample(s) == 0);
            CHECK(pf_slide_next_ms(s, 20000) == 60000);
            pf_slide_free(s);
        }
        for (z = 0; z < 2; z++) {
            int dir = z == 0 ? 1 : -1;
            s = pf_slide_new(3);
            pf_slide_set_instant(s, 1);
            pf_slide_set_interval(s, 60);
            pf_slide_set_captions(s, 0);
            mark_samples(s, 3);
            CHECK(pf_slide_tick(s, 1000) == 1);
            CHECK(pf_slide_tick(s, 11000) == 1);
            CHECK(pf_slide_add(s, "u.jpg", "Family", "/tmp/u.land.jpg", "/tmp/u.port.jpg", 0) == 3);
            CHECK(pf_slide_is_sample(s, pf_slide_shown(s)) == 1);
            CHECK(pf_slide_go(s, 20000, dir) == PF_TAP_NEXT);
            CHECK(pf_slide_count(s) == 1);
            CHECK(pf_slide_is_sample(s, pf_slide_shown(s)) == 0);
            CHECK(pf_slide_any_sample(s) == 0);
            pf_slide_free(s);
        }
    }

    /* Captions on: five intervals after the tap stay on user photos. */
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_interval(s, 60);
    pf_slide_set_captions(s, 1);
    mark_samples(s, 3);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_tick(s, 11000) == 1);
    CHECK(pf_slide_add(s, "u.jpg", "Family", "/tmp/uc.land.jpg", "/tmp/uc.port.jpg", 0) == 3);
    CHECK(pf_slide_add(s, "v.jpg", "Family", "/tmp/vc.land.jpg", "/tmp/vc.port.jpg", 0) == 4);
    CHECK(pf_slide_zone_tap(s, 20000, 1100, 10) == PF_TAP_NEXT);
    CHECK(pf_slide_is_sample(s, pf_slide_shown(s)) == 0);
    CHECK(strcmp(pf_slide_screen(s, 20000), "20c-caption") == 0);
    {
        int i;
        int64_t when = 20000;
        int shown = pf_slide_shown(s);
        for (i = 0; i < 5; i++) {
            when += 60000;
            CHECK(pf_slide_tick(s, when) == 1);
            CHECK(pf_slide_any_sample(s) == 0);
            CHECK(pf_slide_is_sample(s, pf_slide_shown(s)) == 0);
            CHECK(pf_slide_shown(s) != shown);
            shown = pf_slide_shown(s);
            CHECK(strcmp(pf_slide_screen(s, when), "20c-caption") == 0);
            CHECK(pf_slide_tick(s, when + 8000) == 1);
            CHECK(strcmp(pf_slide_screen(s, when + 8000), "20-slideshow") == 0);
            CHECK(pf_slide_is_sample(s, pf_slide_shown(s)) == 0);
        }
    }
    pf_slide_free(s);
}

static void test_usage_counts(void) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-usage-XXXXXX") != 0) root[0] = 0;
    char user[256], defs[256], other[256];
    char saved[64], space[64];
    int n = -1, sn = -1;
    uint64_t bytes = 1, sample_b = 0, saved_b = 0, free_b = 0, total_b = 0;
    struct statvfs sv;
    struct stat su, sd;
    if (!mkdtemp(root)) {
        CHECK(0);
        return;
    }
    snprintf(user, sizeof user, "%s/user", root);
    snprintf(defs, sizeof defs, "%s/defs", root);
    snprintf(other, sizeof other, "%s/other", root);
    CHECK(mkdir(user, 0755) == 0);
    CHECK(mkdir(defs, 0755) == 0);
    CHECK(mkdir(other, 0755) == 0);
    CHECK(pf_prescale_file("out/test-photos/small.jpg", user, "real", "album") == 0);
    CHECK(pf_prescale_file("out/test-photos/small.jpg", defs, "sample", "defaults") == 0);
    CHECK(pf_dir_usage(user, &n, &bytes) == 0);
    CHECK(n == 1);
    CHECK(bytes > 0);
    CHECK(pf_dir_usage(defs, &sn, &sample_b) == 0);
    CHECK(sn == 1);
    CHECK(sample_b > 0);
    CHECK(pf_usage_free(1000, 5000, 400) == 1400);
    CHECK(pf_usage_free(1000, 1200, 400) == 1200);
    CHECK(pf_about_format(1284, 3200000000ull, 5100000000ull, 7300000000ull,
                          saved, sizeof saved, space, sizeof space) == 0);
    CHECK(strcmp(saved, "1,284 (3.2 GB)") == 0);
    CHECK(strcmp(space, "5.1 GB free of 7.3 GB") == 0);
    CHECK(pf_saved_usage(user, defs, &n, &saved_b, &free_b, &total_b) == 0);
    CHECK(n == 1);
    CHECK(saved_b == bytes);
    CHECK(statvfs(user, &sv) == 0);
    CHECK(stat(user, &su) == 0 && stat(defs, &sd) == 0 && su.st_dev == sd.st_dev);
    CHECK(free_b == pf_usage_free((uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize,
                                  (uint64_t)sv.f_blocks * (uint64_t)sv.f_frsize, sample_b));
    CHECK(total_b == (uint64_t)sv.f_blocks * (uint64_t)sv.f_frsize);
}

static void test_wifi_looking(const char *dir) {
    pf_wifi_sched_t *s;
    be_wifi_script_ap_t list[2];
    int starts;
    pf_config_set_dir(dir);
    CHECK(be_init(dir) == 0);
    list[0] = ap("Alpha", -50, 1, 1);
    list[1] = ap("Beta", -60, 1, 1);

    s = pf_wifi_sched_new();
    be_wifi_script_set(NULL, 0, 1000, 1);
    pf_wifi_sched_set_screen(s, 0, PF_WIFI_01, 0);
    pf_wifi_sched_set_screen(s, 0, PF_WIFI_02, 0);
    CHECK(pf_wifi_sched_looking(s) == 1);
    CHECK(strcmp(pf_wifi_sched_status(s), "Looking for Wi-Fi") == 0);
    CHECK(pf_wifi_sched_scan_enabled(s) == 0);
    CHECK(pf_wifi_sched_type_name_enabled(s) == 1);
    CHECK(strcmp(pf_wifi_sched_list_screen(s), "02-wifi-list-looking") == 0);
    starts = be_wifi_scan_starts();
    pf_wifi_sched_scan_again(s, 0);
    CHECK(be_wifi_scan_starts() == starts);
    pf_wifi_sched_tick(s, 1000);
    CHECK(pf_wifi_sched_looking(s) == 1);
    CHECK(pf_wifi_sched_allow_02e(s) == 0);
    CHECK(pf_wifi_sched_scanning(s) == 1);
    starts = be_wifi_scan_starts();
    pf_wifi_sched_scan_again(s, 1000);
    CHECK(be_wifi_scan_starts() == starts);
    pf_wifi_sched_tick(s, 2000);
    CHECK(pf_wifi_sched_allow_02e(s) == 1);
    CHECK(pf_wifi_sched_looking(s) == 0);
    CHECK(pf_wifi_sched_scan_enabled(s) == 1);
    CHECK(strcmp(pf_wifi_sched_list_screen(s), "02e-wifi-none") == 0);
    pf_wifi_sched_free(s);

    s = pf_wifi_sched_new();
    be_wifi_script_set(list, 2, 1000, 1);
    pf_wifi_sched_set_screen(s, 0, PF_WIFI_01, 0);
    pf_wifi_sched_tick(s, 1000);
    CHECK(pf_wifi_sched_looking(s) == 0);
    CHECK(pf_wifi_sched_show_list(s) == 1);
    pf_wifi_sched_set_screen(s, 1000, PF_WIFI_OTHER, 0);
    pf_wifi_sched_set_screen(s, 1000 + 120000, PF_WIFI_02, 0);
    CHECK(pf_wifi_sched_looking(s) == 1);
    CHECK(strcmp(pf_wifi_sched_status(s), "Looking for Wi-Fi") == 0);
    CHECK(strcmp(pf_wifi_sched_list_screen(s), "02-wifi-list-looking") == 0);
    pf_wifi_sched_tick(s, 1000 + 121000);
    CHECK(pf_wifi_sched_looking(s) == 0);
    CHECK(pf_wifi_sched_status(s) == NULL);
    CHECK(pf_wifi_sched_scan_enabled(s) == 1);
    CHECK(strcmp(pf_wifi_sched_list_screen(s), "02-wifi-list") == 0);
    CHECK(pf_wifi_sched_show_list(s) == 1);
    pf_wifi_sched_free(s);

    s = pf_wifi_sched_new();
    be_wifi_script_set(list, 2, 1000, 1);
    pf_wifi_sched_set_screen(s, 0, PF_WIFI_02, 0);
    pf_wifi_sched_tick(s, 1000);
    CHECK(pf_wifi_sched_still_looking(s) == 0);
    CHECK(pf_wifi_sched_scan_enabled(s) == 1);
    pf_wifi_sched_set_screen(s, 1000, PF_WIFI_OTHER, 0);
    pf_wifi_sched_set_screen(s, 5000, PF_WIFI_02, 0);
    CHECK(pf_wifi_sched_still_looking(s) == 1);
    CHECK(pf_wifi_sched_looking(s) == 0);
    CHECK(pf_wifi_sched_scan_enabled(s) == 1);
    CHECK(strcmp(pf_wifi_sched_list_screen(s), "02-wifi-list-scanning") == 0);
    pf_wifi_sched_free(s);

    s = pf_wifi_sched_new();
    be_wifi_script_set_error(1);
    pf_wifi_sched_set_screen(s, 0, PF_WIFI_02, 0);
    pf_wifi_sched_tick(s, 1000);
    CHECK(pf_wifi_sched_radio_error(s) == 1);
    CHECK(pf_wifi_sched_looking(s) == 0);
    CHECK(pf_wifi_sched_status(s) == NULL);
    CHECK(pf_wifi_sched_allow_02e(s) == 0);
    pf_wifi_sched_free(s);
    be_wifi_script_set_error(0);
}

/* Running defaults. A finished user pair does not change the photo. The
   interval tick does, and a separate show's right-third tap does. Five
   further intervals with captions on stay on user photos. */
static void test_show_takeover(void) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-s4-XXXXXX") != 0) root[0] = 0;
    char defs[256], user[256], side1[256], side2[256];
    char l1[320], p1[320], j1[320], l2[320], p2[320], j2[320];
    char ul1[320], up1[320], uj1[320], ul2[320], up2[320], uj2[320];
    pf_show_t *sh;
    pf_slide_t *slide;
    uint32_t user1, user2, h0 = 0, h1 = 0, h2 = 0, got;
    int64_t t, step;
    int i;
    if (!mkdtemp(root)) {
        CHECK(0);
        return;
    }
    snprintf(defs, sizeof defs, "%s/defs", root);
    snprintf(user, sizeof user, "%s/user", root);
    snprintf(side1, sizeof side1, "%s/n1", root);
    snprintf(side2, sizeof side2, "%s/n2", root);
    CHECK(mkdir(defs, 0755) == 0);
    CHECK(mkdir(user, 0755) == 0);
    CHECK(mkdir(side1, 0755) == 0);
    CHECK(mkdir(side2, 0755) == 0);
    CHECK(pf_prescale_file("out/test-photos/small.jpg", defs, "barrel", "pf1007-defaults") == 0);
    CHECK(pf_prescale_file("out/test-photos/hd.jpg", defs, "coral", "pf1007-defaults") == 0);
    CHECK(pf_prescale_file("out/test-photos/wide.jpg", defs, "yellow", "pf1007-defaults") == 0);
    CHECK(pf_prescale_file("out/test-photos/tall.jpg", side1, "n1", "Family") == 0);
    CHECK(pf_prescale_file("out/test-photos/Lake/one.jpg", side2, "n2", "Family") == 0);
    user1 = hash_dir(side1);
    user2 = hash_dir(side2);
    CHECK(user1 != 0 && user2 != 0 && user1 != user2);
    snprintf(l1, sizeof l1, "%s/n1.land.jpg", side1);
    snprintf(p1, sizeof p1, "%s/n1.port.jpg", side1);
    snprintf(j1, sizeof j1, "%s/n1.json", side1);
    snprintf(l2, sizeof l2, "%s/n2.land.jpg", side2);
    snprintf(p2, sizeof p2, "%s/n2.port.jpg", side2);
    snprintf(j2, sizeof j2, "%s/n2.json", side2);
    snprintf(ul1, sizeof ul1, "%s/n1.land.jpg", user);
    snprintf(up1, sizeof up1, "%s/n1.port.jpg", user);
    snprintf(uj1, sizeof uj1, "%s/n1.json", user);
    snprintf(ul2, sizeof ul2, "%s/n2.land.jpg", user);
    snprintf(up2, sizeof up2, "%s/n2.port.jpg", user);
    snprintf(uj2, sizeof uj2, "%s/n2.json", user);

    sh = pf_show_open(defs, NULL);
    CHECK(sh != NULL);
    if (!sh) return;
    slide = pf_show_slide(sh);
    pf_show_set_samples(sh, 1);
    pf_slide_set_interval(slide, 30);
    pf_slide_set_captions(slide, 1);
    pf_show_pump(sh, 1000);
    CHECK(shown_sum(sh) == 0);
    {
        int k;
        h0 = 0;
        for (k = 0; k < 50 && h0 == 0; k++) {
            pf_show_pump(sh, 4000);
            h0 = shown_sum(sh);
            if (h0 == 0) {
                pf_show_drain(sh);
                pf_show_wait(sh, 200);
            }
        }
    }
    CHECK(h0 != 0);
    CHECK(strcmp(pf_show_screen(sh, 4000), "20x-sample-photos") == 0);
    CHECK(strcmp(pf_show_screen(sh, 4000 + 9999), "20x-sample-photos") == 0);
    CHECK(strcmp(pf_show_screen(sh, 4000 + 10000), "20-slideshow") == 0);
    CHECK(user1 != h0 && user2 != h0);
    CHECK(settle_decode(sh, 4000) == 0);
    CHECK(wait_sum_change(sh, 31000, h0, &h1) == 0);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 1);
    CHECK(strcmp(pf_show_screen(sh, 31000), "20-slideshow") == 0);
    CHECK(h1 != h0 && h1 != user1 && h1 != user2);
    CHECK(settle_decode(sh, 31000) == 0);
    CHECK(wait_sum_change(sh, 61000, h1, &h2) == 0);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 1);
    CHECK(strcmp(pf_show_screen(sh, 61000), "20-slideshow") == 0);
    CHECK(h2 != h0 && h2 != h1 && h2 != user1 && h2 != user2);
    CHECK(settle_decode(sh, 61000) == 0);

    CHECK(link(l1, ul1) == 0);
    CHECK(pf_dir_has_photos(user) == 0);
    CHECK(pf_show_offer(sh, user) == 0);
    pf_show_pump(sh, 62000);
    CHECK(shown_sum(sh) == h2);
    CHECK(pf_slide_any_sample(slide) == 1);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 1);

    CHECK(link(p1, up1) == 0);
    CHECK(link(j1, uj1) == 0);
    CHECK(pf_show_offer(sh, user) == 1);
    t = 63000;
    pf_show_pump(sh, t);
    CHECK(settle_decode(sh, t) == 0);
    CHECK(shown_sum(sh) == h2);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 1);
    CHECK(pf_slide_any_sample(slide) == 1);
    CHECK(pf_show_next_ms(sh, t) != 0);
    CHECK(pf_show_next_ms(sh, t) >= 28000);
    CHECK(pf_show_next_ms(sh, t + 1000) + 1000 == pf_show_next_ms(sh, t));
    pf_show_pump(sh, 90000);
    CHECK(shown_sum(sh) == h2);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 1);
    CHECK(await_hash(sh, 91000, user1) == 0);
    CHECK(shown_sum(sh) == user1);
    CHECK(user1 != h0 && user1 != h1 && user1 != h2);
    CHECK(pf_slide_any_sample(slide) == 0);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 0);
    CHECK(pf_slide_count(slide) == 1);
    CHECK(strcmp(pf_show_screen(sh, 91000), "20c-caption") == 0);
    CHECK(pf_slide_auto_due(slide, 91000) == 0);
    CHECK(pf_slide_auto_due(slide, 91000 + 29999) == 0);
    CHECK(pf_slide_auto_due(slide, 91000 + 30000) == 1);
    pf_show_close(sh);

    /* Same samples. A right-third tap before the interval shows the user photo. */
    sh = pf_show_open(defs, NULL);
    CHECK(sh != NULL);
    if (!sh) return;
    slide = pf_show_slide(sh);
    pf_show_set_samples(sh, 1);
    pf_slide_set_interval(slide, 30);
    pf_slide_set_captions(slide, 1);
    pf_show_pump(sh, 1000);
    CHECK(pump_frame(sh, 4000) == 0);
    h0 = shown_sum(sh);
    CHECK(h0 != 0 && h0 != user1 && h0 != user2);
    CHECK(strcmp(pf_show_screen(sh, 4000), "20x-sample-photos") == 0);
    pf_show_pump(sh, 15000);
    CHECK(shown_sum(sh) == h0);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 1);
    CHECK(pf_show_next_ms(sh, 15000) != 0);
    CHECK(pf_show_next_ms(sh, 15000) >= 16000);
    /* n1 is already the ready pair left by the interval show. */
    CHECK(pf_show_offer(sh, user) == 1);
    t = 16000;
    pf_show_pump(sh, t);
    CHECK(settle_decode(sh, t) == 0);
    CHECK(shown_sum(sh) == h0);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 1);
    CHECK(pf_slide_any_sample(slide) == 1);
    CHECK(pf_show_next_ms(sh, t) != 0);
    CHECK(pf_show_next_ms(sh, t) >= 15000);
    CHECK(pf_show_next_ms(sh, t + 1000) + 1000 == pf_show_next_ms(sh, t));
    CHECK(pf_show_tap(sh, t, 1100, 10) == PF_TAP_NEXT);
    CHECK(await_hash(sh, t, user1) == 0);
    CHECK(shown_sum(sh) == user1);
    CHECK(pf_slide_any_sample(slide) == 0);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 0);
    CHECK(strcmp(pf_show_screen(sh, t), "20c-caption") == 0);

    CHECK(link(l2, ul2) == 0);
    CHECK(link(p2, up2) == 0);
    CHECK(link(j2, uj2) == 0);
    CHECK(pf_show_offer(sh, user) == 1);
    CHECK(pf_slide_count(slide) == 2);
    CHECK(settle_decode(sh, t) == 0);
    CHECK(shown_sum(sh) == user1);
    for (i = 0; i < 5; i++) {
        uint32_t want = (i % 2 == 0) ? user2 : user1;
        int want_i = (i % 2 == 0) ? 1 : 0;
        step = t + (int64_t)(i + 1) * 30000;
        CHECK(await_hash(sh, step, want) == 0);
        got = shown_sum(sh);
        if (got != want)
            fprintf(stderr, "interval %d hash %08x want %08x sample %08x\n",
                    i, got, want, h0);
        CHECK(got == want);
        CHECK(got != h0);
        CHECK(pf_slide_shown(slide) == want_i);
        CHECK(pf_slide_any_sample(slide) == 0);
        CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 0);
        CHECK(strcmp(pf_show_screen(sh, step), "20c-caption") == 0);
        pf_show_pump(sh, step + 8000);
        CHECK(shown_sum(sh) == want);
        CHECK(strcmp(pf_show_screen(sh, step + 8000), "20-slideshow") == 0);
        CHECK(pf_slide_any_sample(slide) == 0);
        CHECK(settle_decode(sh, step + 8000) == 0);
        CHECK(shown_sum(sh) == want);
    }
    pf_show_close(sh);
}

static void unlink_stem(const char *dir, const char *stem) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s.land.jpg", dir, stem);
    unlink(path);
    snprintf(path, sizeof path, "%s/%s.port.jpg", dir, stem);
    unlink(path);
    snprintf(path, sizeof path, "%s/%s.json", dir, stem);
    unlink(path);
}

static const char *shown_land(pf_show_t *sh) {
    pf_slide_t *s = pf_show_slide(sh);
    if (!s) return "";
    return pf_slide_path(s, pf_slide_shown(s), 0);
}

/* Pumps at a fixed clock. A removed file must not be decoded again, and the
   wait must not stay at 0. */
static void pump_burst(pf_show_t *sh, int64_t now, unsigned *extra, int *zero_run) {
    int i, run = 0, worst = 0;
    unsigned base = pf_show_decode_requests(sh);
    for (i = 0; i < 12; i++) {
        uint32_t w;
        pf_show_pump(sh, now);
        pf_show_drain(sh);
        pf_show_wait(sh, 20);
        w = pf_show_next_ms(sh, now);
        if (w == 0) {
            run++;
            if (run > worst) worst = run;
        } else {
            run = 0;
        }
    }
    if (extra) *extra = pf_show_decode_requests(sh) - base;
    if (zero_run) *zero_run = worst;
}

static void test_remove_photos(void) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-rm-XXXXXX") != 0) root[0] = 0;
    char user[256], defs[256], one[256];
    pf_show_t *sh;
    pf_slide_t *slide;
    int64_t t = 640000;
    uint32_t sum_a, sum_b;
    unsigned base, extra, after;
    int zeros;
    const char *path;
    if (!mkdtemp(root)) {
        CHECK(0);
        return;
    }
    snprintf(user, sizeof user, "%s/user", root);
    snprintf(defs, sizeof defs, "%s/defs", root);
    snprintf(one, sizeof one, "%s/one", root);
    CHECK(mkdir(user, 0755) == 0);
    CHECK(mkdir(defs, 0755) == 0);
    CHECK(mkdir(one, 0755) == 0);

    /* A missing prefetch is one decode, then silence. */
    CHECK(pf_prescale_file("out/test-photos/small.jpg", one, "only", "Family") == 0);
    sh = pf_show_open(one, NULL);
    CHECK(sh != NULL);
    if (!sh) return;
    slide = pf_show_slide(sh);
    pf_slide_set_interval(slide, 30);
    pf_slide_set_captions(slide, 0);
    CHECK(pump_frame(sh, t) == 0);
    CHECK(settle_decode(sh, t) == 0);
    base = pf_show_decode_requests(sh);
    CHECK(pf_slide_add(slide, "gone", "Family",
                       "/tmp/pf1007-no-such-photo.land.jpg",
                       "/tmp/pf1007-no-such-photo.port.jpg", 0) >= 0);
    {
        int i, saw = 0;
        for (i = 0; i < 40 && !saw; i++) {
            pf_show_pump(sh, t);
            pf_show_drain(sh);
            pf_show_wait(sh, 50);
            if (pf_show_decode_requests(sh) > base && !pf_show_scratch_held(sh)) saw = 1;
        }
        CHECK(saw == 1);
        pf_show_pump(sh, t);
    }
    CHECK(pf_show_decode_requests(sh) == base + 1);
    pump_burst(sh, t, &extra, &zeros);
    CHECK(extra == 0);
    CHECK(zeros <= 1);
    CHECK(pf_show_next_ms(sh, t) != 0);
    pf_show_close(sh);

    /* Two photos. Remove the one on screen: the next change is the other. */
    CHECK(pf_prescale_file("out/test-photos/small.jpg", user, "aaa", "Family") == 0);
    CHECK(pf_prescale_file("out/test-photos/hd.jpg", user, "bbb", "Family") == 0);
    sh = pf_show_open(user, NULL);
    CHECK(sh != NULL);
    if (!sh) return;
    slide = pf_show_slide(sh);
    pf_slide_set_interval(slide, 30);
    pf_slide_set_captions(slide, 0);
    CHECK(pump_frame(sh, t) == 0);
    CHECK(settle_decode(sh, t) == 0);
    path = shown_land(sh);
    CHECK(strstr(path, "/aaa.") != NULL);
    sum_a = shown_sum(sh);
    CHECK(sum_a != 0);
    base = pf_show_decode_requests(sh);
    unlink_stem(user, "aaa");
    CHECK(pf_show_sync(sh, user) > 0);
    CHECK(strstr(shown_land(sh), "/aaa.") != NULL);
    CHECK(shown_sum(sh) == sum_a);
    CHECK(pf_slide_retired(slide, pf_slide_shown(slide)) == 1);
    CHECK(pf_show_next_ms(sh, t) >= 1000);
    pump_burst(sh, t, &extra, &zeros);
    CHECK(extra == 0);
    CHECK(zeros <= 1);
    CHECK(shown_sum(sh) == sum_a);
    pf_show_pump(sh, t + 30000);
    {
        int i;
        for (i = 0; i < 40 && strstr(shown_land(sh), "/bbb.") == NULL; i++) {
            pf_show_pump(sh, t + 30000);
            pf_show_drain(sh);
            pf_show_wait(sh, 50);
        }
    }
    path = shown_land(sh);
    CHECK(strstr(path, "/bbb.") != NULL);
    CHECK(strstr(path, "/aaa.") == NULL);
    sum_b = shown_sum(sh);
    CHECK(sum_b != 0 && sum_b != sum_a);
    after = pf_show_decode_requests(sh);
    CHECK(after - base <= 1);
    pump_burst(sh, t + 30000, &extra, &zeros);
    CHECK(extra == 0);
    CHECK(zeros <= 1);
    CHECK(pf_show_decode_requests(sh) == after);
    CHECK(strstr(shown_land(sh), "/aaa.") == NULL);

    /* Remove the last one. It stays until the next change, then is not playable
       and is not decoded again. Samples themselves are the app's next change. */
    unlink_stem(user, "bbb");
    CHECK(pf_show_sync(sh, user) > 0);
    CHECK(strstr(shown_land(sh), "/bbb.") != NULL);
    CHECK(shown_sum(sh) == sum_b);
    CHECK(pf_slide_retired(slide, pf_slide_shown(slide)) == 1);
    pump_burst(sh, t + 30000, &extra, &zeros);
    CHECK(extra == 0);
    CHECK(zeros <= 1);
    CHECK(shown_sum(sh) == sum_b);
    pf_show_pump(sh, t + 60000);
    pump_burst(sh, t + 60000, &extra, &zeros);
    CHECK(extra == 0);
    CHECK(zeros <= 1);
    CHECK(strstr(shown_land(sh), "/aaa.") == NULL);
    CHECK(strstr(shown_land(sh), "/bbb.") != NULL);
    CHECK(pf_slide_retired(slide, pf_slide_shown(slide)) == 1);
    CHECK(pf_show_next_ms(sh, t + 60000) != 0);
    pf_show_close(sh);

    /* Offered while samples are up, then deleted before they are shown. */
    CHECK(pf_prescale_file("out/test-photos/wide.jpg", defs, "barrel", "pf1007-defaults") == 0);
    CHECK(pf_prescale_file("out/test-photos/tall.jpg", user, "ccc", "Family") == 0);
    sh = pf_show_open(defs, NULL);
    CHECK(sh != NULL);
    if (!sh) return;
    slide = pf_show_slide(sh);
    pf_show_set_samples(sh, 1);
    pf_slide_set_interval(slide, 30);
    pf_slide_set_captions(slide, 0);
    CHECK(pump_frame(sh, t) == 0);
    CHECK(settle_decode(sh, t) == 0);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 1);
    CHECK(pf_show_offer(sh, user) == 1);
    CHECK(pf_slide_user_count(slide) == 1);
    CHECK(settle_decode(sh, t) == 0);
    base = pf_show_decode_requests(sh);
    sum_a = shown_sum(sh);
    unlink_stem(user, "ccc");
    CHECK(pf_show_sync(sh, user) > 0);
    CHECK(pf_slide_user_count(slide) == 0);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 1);
    CHECK(shown_sum(sh) == sum_a);
    pump_burst(sh, t, &extra, &zeros);
    CHECK(extra == 0);
    CHECK(zeros <= 1);
    pf_show_pump(sh, t + 30000);
    CHECK(settle_decode(sh, t + 30000) == 0);
    CHECK(pf_slide_is_sample(slide, pf_slide_shown(slide)) == 1);
    CHECK(pf_slide_user_count(slide) == 0);
    CHECK(strstr(shown_land(sh), "/ccc.") == NULL);
    pump_burst(sh, t + 30000, &extra, &zeros);
    CHECK(extra == 0);
    CHECK(zeros <= 1);
    pf_show_close(sh);
}

/* The 10 s chip starts when the frame is presented, not when it is copied. */
static void test_chip_presented(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-chip-XXXXXX") != 0) dir[0] = 0;
    pf_show_t *sh;
    int64_t T = 4000;
    int64_t lag = 2500;
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    CHECK(pf_prescale_file("out/test-photos/small.jpg", dir, "sample", "pf1007-defaults") == 0);
    sh = pf_show_open(dir, NULL);
    CHECK(sh != NULL);
    if (!sh) return;
    pf_show_set_samples(sh, 1);
    pf_show_defer_present(sh, 1);
    pf_slide_set_interval(pf_show_slide(sh), 60);
    pf_slide_set_captions(pf_show_slide(sh), 0);
    CHECK(pump_frame(sh, T) == 0);
    CHECK(strcmp(pf_show_screen(sh, T), "20x-sample-photos") == 0);
    CHECK(strcmp(pf_show_screen(sh, T + 9999), "20x-sample-photos") == 0);
    pf_show_presented(sh, T + lag);
    CHECK(strcmp(pf_show_screen(sh, T + lag + 9999), "20x-sample-photos") == 0);
    CHECK(strcmp(pf_show_screen(sh, T + lag + 10000), "20-slideshow") == 0);
    pf_show_presented(sh, T + lag + 500);
    CHECK(strcmp(pf_show_screen(sh, T + lag + 10000), "20-slideshow") == 0);
    pf_show_close(sh);
}

static int g_decode_sleep_ms;

static int slow_open(pf_decoder_t *d, const char *path) {
    return pf_decoder_jpeg_ops.open(d, path);
}

static int slow_decode(pf_decoder_t *d, uint8_t *xrgb, int stride,
                       int max_w, int max_h, int *out_w, int *out_h) {
    if (g_decode_sleep_ms > 0) {
        struct timespec ts;
        ts.tv_sec = g_decode_sleep_ms / 1000;
        ts.tv_nsec = (long)(g_decode_sleep_ms % 1000) * 1000000L;
        nanosleep(&ts, NULL);
    }
    return pf_decoder_jpeg_ops.decode(d, xrgb, stride, max_w, max_h, out_w, out_h);
}

static void slow_close(pf_decoder_t *d) { pf_decoder_jpeg_ops.close(d); }

static const pf_decoder_ops_t slow_ops = { "slow", slow_open, slow_decode, slow_close };

/* At a 5 s interval the next photo is decoded before the change is due.
   The prefetch starts in the tap, before the next pump. */
static void test_prefetch_5s(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-pref5-XXXXXX") != 0) dir[0] = 0;
    pf_show_t *sh;
    pf_slide_t *slide;
    struct timespec a, b;
    int64_t t = 100000;
    unsigned before;
    long long ms;
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    /* Four photos: the new next after a tap is not the previous prefetch.
       Three would already have that frame cached as the wrap-around prev. */
    CHECK(pf_prescale_file("out/test-photos/small.jpg", dir, "a", "album") == 0);
    CHECK(pf_prescale_file("out/test-photos/wide.jpg", dir, "b", "album") == 0);
    CHECK(pf_prescale_file("out/test-photos/hd.jpg", dir, "c", "album") == 0);
    CHECK(pf_prescale_file("out/test-photos/tall.jpg", dir, "d", "album") == 0);
    g_decode_sleep_ms = 60;
    sh = pf_show_open(dir, &slow_ops);
    CHECK(sh != NULL);
    if (!sh) {
        g_decode_sleep_ms = 0;
        return;
    }
    slide = pf_show_slide(sh);
    pf_slide_set_captions(slide, 0);
    pf_slide_set_interval(slide, 5);
    CHECK(settle_decode(sh, t) == 0);
    CHECK(pf_show_index(sh) == 0);
    CHECK(pf_slide_cache_next(slide) >= 0);
    before = pf_show_decode_requests(sh);
    clock_gettime(CLOCK_MONOTONIC, &a);
    CHECK(pf_show_tap(sh, t, 1000, 10) == PF_TAP_NEXT);
    CHECK(pf_show_index(sh) == 1);
    /* note_cache runs on a later pump. The request itself is already in. */
    CHECK(pf_slide_cache_next(slide) < 0);
    CHECK(pf_show_decode_requests(sh) > before);
    CHECK(settle_decode(sh, t) == 0);
    clock_gettime(CLOCK_MONOTONIC, &b);
    ms = (b.tv_sec - a.tv_sec) * 1000LL + (b.tv_nsec - a.tv_nsec) / 1000000LL;
    printf("prefetch 5s: tap-to-ready %lld ms (decode sleep 60 ms)\n", ms);
    CHECK(ms >= 0 && ms < 4000);
    CHECK(pf_slide_cache_next(slide) >= 0);
    g_decode_sleep_ms = 0;
    pf_show_close(sh);
}

/* The tap requests only the photo it is moving to. The neighbour prefetch
   starts at arm_prefetch, which the app calls after the present. At a 5 s
   interval that neighbour is decoded before the change is due. */
static void test_prefetch_after_present(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-prefa-XXXXXX") != 0) dir[0] = 0;
    pf_show_t *sh;
    pf_slide_t *slide;
    struct timespec a, b;
    int64_t t = 200000;
    unsigned before;
    long long ms;
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    CHECK(pf_prescale_file("out/test-photos/small.jpg", dir, "a", "album") == 0);
    CHECK(pf_prescale_file("out/test-photos/wide.jpg", dir, "b", "album") == 0);
    CHECK(pf_prescale_file("out/test-photos/hd.jpg", dir, "c", "album") == 0);
    CHECK(pf_prescale_file("out/test-photos/tall.jpg", dir, "d", "album") == 0);
    g_decode_sleep_ms = 60;
    sh = pf_show_open(dir, &slow_ops);
    CHECK(sh != NULL);
    if (!sh) {
        g_decode_sleep_ms = 0;
        return;
    }
    slide = pf_show_slide(sh);
    pf_slide_set_captions(slide, 0);
    pf_slide_set_interval(slide, 5);
    pf_show_defer_present(sh, 1);
    CHECK(settle_decode(sh, t) == 0);
    CHECK(pf_show_index(sh) == 0);
    CHECK(pf_slide_cache_next(slide) < 0);
    before = pf_show_decode_requests(sh);
    CHECK(before >= 1);
    CHECK(pf_show_tap(sh, t, 1000, 10) == PF_TAP_NEXT);
    /* Not cached: the step is in flight, and only that file was requested. */
    CHECK(pf_show_decode_requests(sh) == before + 1);
    CHECK(pf_slide_cache_next(slide) < 0);
    CHECK(settle_decode(sh, t) == 0);
    CHECK(pf_show_index(sh) == 1);
    CHECK(pf_show_decode_requests(sh) == before + 1);
    CHECK(pf_slide_cache_next(slide) < 0);
    clock_gettime(CLOCK_MONOTONIC, &a);
    pf_show_arm_prefetch(sh, t);
    CHECK(pf_show_decode_requests(sh) > before + 1);
    CHECK(settle_decode(sh, t) == 0);
    clock_gettime(CLOCK_MONOTONIC, &b);
    ms = (b.tv_sec - a.tv_sec) * 1000LL + (b.tv_nsec - a.tv_nsec) / 1000000LL;
    printf("prefetch after present: arm-to-ready %lld ms (decode sleep 60 ms)\n", ms);
    CHECK(ms >= 0 && ms < 5000);
    CHECK(pf_slide_cache_next(slide) >= 0);
    /* The fake clock did not reach the 5 s deadline. */
    CHECK(pf_show_index(sh) == 1);
    g_decode_sleep_ms = 0;
    pf_show_close(sh);
}

static int read_file_bytes(const char *path, uint8_t **out, size_t *n_out) {
    FILE *f;
    long sz;
    uint8_t *buf;
    size_t n;
    if (!path || !out) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    sz = ftell(f);
    if (sz < 0 || sz > 64L * 1024L * 1024L) { fclose(f); return -1; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }
    buf = (uint8_t *)malloc((size_t)sz ? (size_t)sz : 1);
    if (!buf) { fclose(f); return -1; }
    n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz) { free(buf); return -1; }
    *out = buf;
    if (n_out) *n_out = n;
    return 0;
}

static void check_rendition_exif(const uint8_t *orig, size_t on, const char *rend_path,
                                 const char *plain_path) {
    uint8_t *rend = NULL;
    uint8_t *ga = NULL;
    uint8_t *gb = NULL;
    uint8_t *pa = NULL;
    uint8_t *pb = NULL;
    size_t rn = 0;
    size_t gan = 0;
    size_t gbn = 0;
    size_t so = 0;
    size_t sr = 0;
    char dto[64];
    char dtr[64];
    int oo = 0;
    int orr = 0;
    int lat_o, lat_r, lon_o, lon_r;
    int ho, hr, ox = 0, oy = 0, rx = 0, ry = 0;
    int aw = 0, ah = 0, bw = 0, bh = 0, jw = 0, jh = 0;
    CHECK(read_file_bytes(rend_path, &rend, &rn) == 0);
    if (!rend) return;
    ga = (uint8_t *)malloc(65536);
    gb = (uint8_t *)malloc(65536);
    CHECK(ga != NULL && gb != NULL);
    if (ga && gb) {
        CHECK(pf_exif_gps_blob(orig, on, ga, 65536, &gan) == 0);
        CHECK(pf_exif_gps_blob(rend, rn, gb, 65536, &gbn) == 0);
        CHECK(gan == gbn && gan > 0 && memcmp(ga, gb, gan) == 0);
    }
    lat_o = pf_exif_gps_has(orig, on, 0x0002);
    lat_r = pf_exif_gps_has(rend, rn, 0x0002);
    lon_o = pf_exif_gps_has(orig, on, 0x0004);
    lon_r = pf_exif_gps_has(rend, rn, 0x0004);
    CHECK(lat_o == lat_r && lon_o == lon_r);
    CHECK(lat_o == 0 || lat_o == 1);
    CHECK(lon_o == 0 || lon_o == 1);
    dto[0] = dtr[0] = 0;
    CHECK(pf_exif_read(orig, on, &oo, dto, sizeof dto) == 0);
    CHECK(pf_exif_read(rend, rn, &orr, dtr, sizeof dtr) == 0);
    CHECK(orr == 1);
    CHECK(dto[0] != 0 && strcmp(dto, dtr) == 0);
    ho = pf_exif_pixel_size(orig, on, &ox, &oy);
    hr = pf_exif_pixel_size(rend, rn, &rx, &ry);
    CHECK(ho == 0 && hr == 0);
    CHECK(pf_jpeg_size(rend_path, &jw, &jh) == 0);
    CHECK(rx == jw && ry == jh);
    CHECK(pf_exif_app1_size(orig, on, &so) == 0);
    CHECK(pf_exif_app1_size(rend, rn, &sr) == 0);
    CHECK(sr > 0 && sr < so);
    CHECK(pf_jpeg_decode_rgb(rend_path, 8, &pa, &aw, &ah) == 0);
    CHECK(pf_jpeg_decode_rgb(plain_path, 8, &pb, &bw, &bh) == 0);
    CHECK(pa && pb && aw == bw && ah == bh && aw > 0 && ah > 0);
    if (pa && pb && aw == bw && ah == bh && aw > 0 && ah > 0)
        CHECK(memcmp(pa, pb, (size_t)aw * (size_t)ah * 3) == 0);
    free(pa);
    free(pb);
    free(ga);
    free(gb);
    free(rend);
}

static void test_default_catalog(void) {
    pf_cat_photo_t items[8];
    int n = -1, i;
    enum { NDEF = 7 };
    static const char *stems[] = {
        "barrel-cactus", "coral-vine", "green-valley", "lake-reeds",
        "mountain-clouds", "oliver-knoll", "yellow-flower"
    };
    struct stat st;
    CHECK(pf_catalog_load("assets/defaults", items, 8, &n) == 0);
    CHECK(n == NDEF);
    if (n != NDEF) return;
    for (i = 0; i < NDEF; i++) {
        char land[512], port[512], js[512];
        CHECK(strstr(items[i].file, stems[i]) != NULL);
        snprintf(land, sizeof land, "assets/defaults/%s.land.jpg", stems[i]);
        snprintf(port, sizeof port, "assets/defaults/%s.port.jpg", stems[i]);
        snprintf(js, sizeof js, "assets/defaults/%s.json", stems[i]);
        CHECK(stat(land, &st) == 0 && st.st_size > 0);
        CHECK(stat(port, &st) == 0 && st.st_size > 0);
        CHECK(stat(js, &st) == 0 && st.st_size > 0);
        CHECK(strstr(items[i].land, ".land.jpg") != NULL);
        CHECK(strstr(items[i].port, ".port.jpg") != NULL);
        CHECK(strcmp(items[i].album, "pf1007-defaults") == 0);
    }
    /* Sample photos and album captions use the same rule for every default.
       The sample flag suppresses the caption. With that flag off, caption
       mode shows the same album line on all seven. */
    {
        pf_slide_t *s = pf_slide_new(0);
        int sample;
        CHECK(s != NULL);
        if (!s) return;
        for (sample = 1; sample >= 0; sample--) {
            pf_slide_free(s);
            s = pf_slide_new(0);
            for (i = 0; i < NDEF; i++) {
                char line[64];
                CHECK(pf_slide_add(s, items[i].file, items[i].album,
                                   items[i].land, items[i].port, sample) == i);
                CHECK(pf_slide_is_sample(s, i) == sample);
                CHECK(pf_slide_caption_line(s, i, 0, line, sizeof line) == 0);
                CHECK(strcmp(line, "pf1007-defaults") == 0);
            }
            pf_slide_set_instant(s, 1);
            pf_slide_set_captions(s, 2);
            if (sample) CHECK(pf_slide_tick(s, 1000) == 1);
            for (i = 0; i < NDEF; i++) {
                const char *screen = pf_slide_screen(s, 1500);
                if (sample) {
                    CHECK(pf_slide_view(s, 1500) != PF_VIEW_CAPTION);
                    CHECK(screen && strcmp(screen, "20x-sample-photos") == 0);
                } else {
                    CHECK(pf_slide_view(s, 1500) == PF_VIEW_CAPTION);
                    CHECK(screen && strcmp(screen, "20c-caption") == 0);
                }
                if (i + 1 < NDEF) CHECK(pf_slide_go(s, 2000 + i, 1) == PF_TAP_NEXT);
            }
        }
        pf_slide_free(s);
    }
}

static void test_default_exif(void) {
    enum { NDEF = 7 };
    static const char *stems[] = {
        "barrel-cactus", "coral-vine", "green-valley", "lake-reeds",
        "mountain-clouds", "oliver-knoll", "yellow-flower"
    };
    const char *home = getenv("HOME");
    char srcdir[512];
    char tmp[384];
    if (pf_tmp_template(tmp, sizeof tmp, "pf1007-nox-XXXXXX") != 0) tmp[0] = 0;
    int i;
    int saw_no_lat = 0;
    CHECK(home != NULL && home[0] != 0);
    if (!home || !home[0]) return;
    snprintf(srcdir, sizeof srcdir, "%s/pf1007/defaults-src/pf1007-defaults-v2", home);
    CHECK(mkdtemp(tmp) != NULL);
    pf_prescale_set_keep_exif(0);
    pf_prescale_set_quality(90);
    for (i = 0; i < NDEF; i++) {
        char orig_path[512], land[512], port[512], plain_land[512], plain_port[512];
        uint8_t *orig = NULL;
        size_t on = 0;
        int lat;
        /* oliver-knoll was renamed from the original desert-butte.jpg (tools/make_defaults.sh). */
        snprintf(orig_path, sizeof orig_path, "%s/%s.jpg", srcdir,
                 strcmp(stems[i], "oliver-knoll") == 0 ? "desert-butte" : stems[i]);
        snprintf(land, sizeof land, "assets/defaults/%s.land.jpg", stems[i]);
        snprintf(port, sizeof port, "assets/defaults/%s.port.jpg", stems[i]);
        snprintf(plain_land, sizeof plain_land, "%s/%s.land.jpg", tmp, stems[i]);
        snprintf(plain_port, sizeof plain_port, "%s/%s.port.jpg", tmp, stems[i]);
        CHECK(read_file_bytes(orig_path, &orig, &on) == 0);
        if (!orig) continue;
        CHECK(pf_prescale_file(orig_path, tmp, stems[i], "pf1007-defaults") == 0);
        check_rendition_exif(orig, on, land, plain_land);
        check_rendition_exif(orig, on, port, plain_port);
        lat = pf_exif_gps_has(orig, on, 0x0002);
        if (lat == 0) saw_no_lat = 1;
        free(orig);
    }
    /* oliver-knoll (original desert-butte.jpg) keeps a GPS IFD and does not gain a latitude tag. */
    CHECK(saw_no_lat == 1);
    pf_prescale_set_keep_exif(0);
    pf_prescale_set_quality(90);
}

void test_task4(int *n, int *fail) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-task4-XXXXXX") != 0) dir[0] = 0;
    g_n = n;
    g_fail = fail;
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    test_b0();
    test_quick(dir);
    test_splash();
    test_light_full_range();
    test_light_and_backlight();
    test_light_curve_points();
    test_light_sysfs_name();
    test_light_median_spike();
    test_light_deadband();
    test_light_fail_hold();
    test_light_auto_levels();
    test_wifi(dir);
    test_wifi_looking(dir);
    test_defaults();
    test_sample_chip();
    test_sample_leave();
    test_show_takeover();
    test_remove_photos();
    test_chip_presented();
    test_prefetch_5s();
    test_prefetch_after_present();
    test_default_catalog();
    test_default_exif();
    test_usage_counts();
    test_letterbox_place();
    test_slide_cycle();
    test_show_cycle_and_rss();
}
