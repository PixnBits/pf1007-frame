#define _POSIX_C_SOURCE 200809L
#include "backlight.h"
#include "decoder.h"
#include "exif.h"
#include "input.h"
#include "mt.h"
#include "prescale.h"
#include "panel.h"
#include "interval_steps.h"
#include "clock_fmt.h"
#include "slide.h"
#include "trace.h"
#include "worker.h"

#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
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

static char *slurp(const char *path) {
    FILE *f;
    long n;
    char *b;
    f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    b = (char *)malloc((size_t)n + 1);
    if (!b) { fclose(f); return NULL; }
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); fclose(f); return NULL; }
    b[n] = 0;
    fclose(f);
    return b;
}

static int write_file(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    if (fwrite(data, 1, n, f) != n) { fclose(f); return -1; }
    if (fclose(f) != 0) return -1;
    return 0;
}

static int read_int_file(const char *path) {
    FILE *f = fopen(path, "r");
    int v = -1;
    if (!f) return -1;
    if (fscanf(f, "%d", &v) != 1) v = -1;
    fclose(f);
    return v;
}

static void splice_exif(const char *path, int orient, const char *dt) {
    char *jpg = slurp(path);
    uint8_t app[160];
    size_t app_n = 0;
    size_t n;
    uint8_t *out;
    long jn;
    FILE *f;
    if (!jpg) return;
    f = fopen(path, "rb");
    if (!f) { free(jpg); return; }
    fseek(f, 0, SEEK_END);
    jn = ftell(f);
    fclose(f);
    n = (size_t)jn;
    if (n < 2 || pf_exif_app1(orient, dt, app, sizeof app, &app_n) != 0) {
        free(jpg);
        return;
    }
    out = (uint8_t *)malloc(n + app_n);
    if (!out) { free(jpg); return; }
    out[0] = 0xff;
    out[1] = 0xd8;
    memcpy(out + 2, app, app_n);
    memcpy(out + 2 + app_n, (uint8_t *)jpg + 2, n - 2);
    write_file(path, out, n + app_n);
    free(out);
    free(jpg);
}

static void test_zones(void) {
    int lx, ly;
    pf_zone_t z;

    CHECK(pf_zone_at(1280, -1, 0, 0) == PF_ZONE_PREV);
    CHECK(pf_zone_at(1280, -1, 425, 10) == PF_ZONE_PREV);
    CHECK(pf_zone_at(1280, -1, 426, 10) == PF_ZONE_CENTRE);
    CHECK(pf_zone_at(1280, -1, 852, 10) == PF_ZONE_CENTRE);
    CHECK(pf_zone_at(1280, -1, 853, 10) == PF_ZONE_NEXT);
    CHECK(pf_zone_at(1280, -1, 1279, 799) == PF_ZONE_NEXT);
    CHECK(pf_zone_at(800, -1, 0, 0) == PF_ZONE_PREV);
    CHECK(pf_zone_at(800, -1, 265, 10) == PF_ZONE_PREV);
    CHECK(pf_zone_at(800, -1, 266, 10) == PF_ZONE_CENTRE);
    CHECK(pf_zone_at(800, -1, 532, 10) == PF_ZONE_CENTRE);
    CHECK(pf_zone_at(800, -1, 533, 10) == PF_ZONE_NEXT);
    CHECK(pf_zone_at(1280, 558, 100, 557) == PF_ZONE_PREV);
    CHECK(pf_zone_at(1280, 558, 100, 558) == PF_ZONE_NONE);
    CHECK(pf_zone_at(800, 910, 100, 909) == PF_ZONE_PREV);
    CHECK(pf_zone_at(800, 910, 100, 910) == PF_ZONE_NONE);

    pf_panel_to_logical(PF_ROT_R0, 400, 10, &lx, &ly);
    z = pf_zone_for_rot(PF_ROT_R0, 0, lx, ly);
    CHECK(lx < 426 && z == PF_ZONE_PREV);
    pf_panel_to_logical(PF_ROT_R0, 400, 1200, &lx, &ly);
    z = pf_zone_for_rot(PF_ROT_R0, 0, lx, ly);
    CHECK(lx >= 853 && z == PF_ZONE_NEXT);
    pf_panel_to_logical(PF_ROT_R0, 400, 640, &lx, &ly);
    CHECK(pf_zone_for_rot(PF_ROT_R0, 0, lx, ly) == PF_ZONE_CENTRE);
    pf_panel_to_logical(PF_ROT_R0, 241, 640, &lx, &ly);
    CHECK(ly == 558 && pf_zone_for_rot(PF_ROT_R0, 1, lx, ly) == PF_ZONE_NONE);
    pf_panel_to_logical(PF_ROT_R0, 242, 640, &lx, &ly);
    CHECK(ly == 557 && pf_zone_for_rot(PF_ROT_R0, 1, lx, ly) == PF_ZONE_CENTRE);

    pf_panel_to_logical(PF_ROT_R180, 100, 1200, &lx, &ly);
    CHECK(pf_zone_for_rot(PF_ROT_R180, 0, lx, ly) == PF_ZONE_PREV);
    pf_panel_to_logical(PF_ROT_R180, 100, 20, &lx, &ly);
    CHECK(pf_zone_for_rot(PF_ROT_R180, 0, lx, ly) == PF_ZONE_NEXT);

    pf_panel_to_logical(PF_ROT_R90, 10, 100, &lx, &ly);
    CHECK(lx == 10 && ly == 100);
    CHECK(pf_zone_for_rot(PF_ROT_R90, 0, lx, ly) == PF_ZONE_PREV);
    pf_panel_to_logical(PF_ROT_R90, 700, 100, &lx, &ly);
    CHECK(pf_zone_for_rot(PF_ROT_R90, 0, lx, ly) == PF_ZONE_NEXT);
    pf_panel_to_logical(PF_ROT_R90, 400, 910, &lx, &ly);
    CHECK(pf_zone_for_rot(PF_ROT_R90, 1, lx, ly) == PF_ZONE_NONE);
    pf_panel_to_logical(PF_ROT_R90, 400, 909, &lx, &ly);
    CHECK(pf_zone_for_rot(PF_ROT_R90, 1, lx, ly) == PF_ZONE_CENTRE);

    pf_panel_to_logical(PF_ROT_R270, 750, 100, &lx, &ly);
    CHECK(pf_zone_for_rot(PF_ROT_R270, 0, lx, ly) == PF_ZONE_PREV);
    pf_panel_to_logical(PF_ROT_R270, 20, 100, &lx, &ly);
    CHECK(pf_zone_for_rot(PF_ROT_R270, 0, lx, ly) == PF_ZONE_NEXT);
}

static void test_slide_policy(void) {
    pf_slide_t *s;
    int i;
    int64_t until;

    s = pf_slide_new(5);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_zone_tap(s, 1000, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_bar_until(s) == 9000);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_BAR);
    CHECK(pf_slide_screen(s, 1000) && strcmp(pf_slide_screen(s, 1000), "20t-tap-controls") == 0);
    CHECK(pf_slide_zone_tap(s, 2000, 1000, 10) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_bar_until(s) == 10000);
    CHECK(pf_slide_zone_tap(s, 3000, 10, 10) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_bar_until(s) == 11000);
    CHECK(pf_slide_zone_tap(s, 4000, 640, 10) == PF_TAP_BAR_HIDE);
    CHECK(pf_slide_bar_up(s, 4000) == 0);
    CHECK(pf_slide_zone_tap(s, 5000, 640, 10) == PF_TAP_BAR_SHOW);
    until = pf_slide_bar_until(s);
    CHECK(pf_slide_bar_up(s, until - 1) == 1);
    CHECK(pf_slide_tick(s, until) == 1);
    CHECK(pf_slide_bar_up(s, until) == 0);

    pf_slide_free(s);
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    /* Previous on the first photo wraps to the last and restarts the bar.
       Next on the last wraps to the first. A single photo still does not. */
    CHECK(pf_slide_zone_tap(s, 1000, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_zone_tap(s, 2000, 10, 10) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_bar_until(s) == 10000);
    CHECK(pf_slide_last_zone_ms(s) == 2000);
    CHECK(pf_slide_tick(s, 10000) == 1);
    CHECK(pf_slide_bar_up(s, 10000) == 0);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_go(s, 10100, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_go(s, 10200, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_go(s, 10300, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_zone_tap(s, 11000, 640, 400) == PF_TAP_BAR_SHOW);
    until = pf_slide_bar_until(s);
    CHECK(until == 19000);
    CHECK(pf_slide_zone_tap(s, 11500, 1100, 10) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_bar_until(s) == 19500);

    pf_slide_free(s);
    s = pf_slide_new(4);
    pf_slide_set_instant(s, 1);
    CHECK(pf_slide_zone_tap(s, 1000, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_zone_tap(s, 1399, 640, 10) == PF_TAP_DROPPED);
    CHECK(pf_slide_last_zone_ms(s) == 1000);
    CHECK(pf_slide_bar_up(s, 1399) == 1);
    CHECK(pf_slide_zone_tap(s, 1400, 640, 10) == PF_TAP_BAR_HIDE);
    CHECK(pf_slide_last_zone_ms(s) == 1400);

    pf_slide_free(s);
    s = pf_slide_new(4);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 0, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_pending(s) == 1);
    CHECK(pf_slide_zone_tap(s, 100, 1000, 10) == PF_TAP_NEXT);
    CHECK(pf_slide_last_zone_ms(s) == 100);
    CHECK(pf_slide_queued(s) == 1);
    CHECK(pf_slide_go(s, 150, -1) == PF_TAP_PREV);
    CHECK(pf_slide_queued(s) == -1);
    CHECK(pf_slide_pending(s) == 1);
    CHECK(pf_slide_button(s, 200, 0) == PF_TAP_PAUSE);
    CHECK(pf_slide_paused(s) == 1);
    CHECK(pf_slide_pending(s) == 1);
    CHECK(pf_slide_loading(s, 299) == 0);
    CHECK(pf_slide_view(s, 299) == PF_VIEW_PAUSED);
    CHECK(pf_slide_loading(s, 300) == 1);
    CHECK(pf_slide_view(s, 300) == PF_VIEW_LOADING);
    CHECK(strcmp(pf_slide_screen(s, 300), "20l-loading") == 0);
    pf_slide_decode_done(s, 400, 1, NULL, 20);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_queued(s) == 0);
    CHECK(pf_slide_pending(s) == 0);
    CHECK(pf_slide_loading(s, 400) == 0);
    CHECK(pf_slide_view(s, 400) == PF_VIEW_PAUSED);

    pf_slide_free(s);
    s = pf_slide_new(60);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_prefetch_prev(s) == 59);
    CHECK(pf_slide_prefetch_next(s) == 1);
    for (i = 0; i < 55; i++) CHECK(pf_slide_go(s, 1000 + i, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_index(s) == 55);
    CHECK(pf_slide_back(s) == 0);
    CHECK(pf_slide_shown(s) == 55);
    for (i = 0; i < 50; i++) CHECK(pf_slide_go(s, 2000 + i, -1) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 5);
    CHECK(pf_slide_index(s) == 55);
    CHECK(pf_slide_back(s) == 50);
    /* History cap dropped 0..4. The next Previous wraps to the last photo
       and lands as a forward step, so a later Previous walks history. */
    CHECK(pf_slide_go(s, 3000, -1) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 59);
    CHECK(pf_slide_index(s) == 59);
    CHECK(pf_slide_back(s) == 0);
    pf_slide_note_cache(s, 1, 99);
    pf_slide_note_cache(s, -1, 98);
    CHECK(pf_slide_cache_next(s) == 99);
    CHECK(pf_slide_cache_prev(s) == 98);
    pf_slide_set_portrait(s, 1);
    CHECK(pf_slide_recode(s) == 1);
    CHECK(pf_slide_cache_next(s) == -1);
    CHECK(pf_slide_cache_prev(s) == -1);

    pf_slide_free(s);
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    CHECK(pf_slide_go(s, 0, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_go(s, 1, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_prefetch_next(s) == 0);
    CHECK(pf_slide_go(s, 2, -1) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 1);

    pf_slide_free(s);
    s = pf_slide_new(10);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 0, 1) == PF_TAP_NEXT);
    pf_slide_decode_done(s, 10, 0, "bad", 10);
    pf_slide_decode_done(s, 20, 0, "bad", 10);
    pf_slide_decode_done(s, 30, 0, "bad", 10);
    CHECK(pf_slide_bad(s, 1) == 1 && pf_slide_bad(s, 2) == 1 && pf_slide_bad(s, 3) == 1);
    CHECK(pf_slide_log_count(s) == 3);
    CHECK(pf_slide_log_at(s, 0) && strcmp(pf_slide_log_at(s, 0)->file, "photo-1") == 0);
    CHECK(strcmp(pf_slide_log_at(s, 0)->error, "bad") == 0);
    CHECK(pf_slide_log_at(s, 0)->ms == 10);
    pf_slide_decode_done(s, 40, 1, NULL, 8);
    CHECK(pf_slide_index(s) == 4);
    CHECK(pf_slide_shown(s) == 4);
    CHECK(pf_slide_back(s) == 0);
    CHECK(pf_slide_view(s, 40) == PF_VIEW_FAIL);
    CHECK(strcmp(pf_slide_screen(s, 40), "20s-sync-problem") == 0);
    CHECK(pf_slide_view(s, 50000) == PF_VIEW_PHOTO);
    CHECK(pf_slide_go(s, 3600100, 1) == PF_TAP_NEXT);
    pf_slide_decode_done(s, 3600100, 0, "bad", 4);
    pf_slide_decode_done(s, 3600110, 0, "bad", 4);
    pf_slide_decode_done(s, 3600120, 0, "bad", 4);
    pf_slide_decode_done(s, 3600200, 1, NULL, 4);
    CHECK(pf_slide_shown(s) == 8);
    CHECK(pf_slide_view(s, 3600200) == PF_VIEW_FAIL);
    CHECK(pf_slide_bad(s, 5) && pf_slide_bad(s, 6) && pf_slide_bad(s, 7));

    pf_slide_free(s);
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 1);
    pf_slide_set_interval(s, 60);
    pf_slide_set_meta(s, 1, "coral-vine.jpg", "pf1007-defaults");
    pf_slide_set_when(s, 1, "2026:10:14 11:40:47");
    CHECK(pf_caption_ms(60, 1) == 8000);
    CHECK(pf_caption_ms(10, 1) == 8000);
    CHECK(pf_caption_ms(30, 1) == 8000);
    CHECK(pf_caption_ms(5, 1) == 3000);
    CHECK(pf_caption_ms(1, 1) == 0);
    CHECK(pf_caption_ms(60, 0) == 0);
    CHECK(pf_caption_ms(60, 2) == -1);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_CAPTION);
    CHECK(strcmp(pf_slide_screen(s, 1000), "20c-caption") == 0);
    CHECK(pf_slide_view(s, 8999) == PF_VIEW_CAPTION);
    CHECK(pf_slide_view(s, 9000) == PF_VIEW_PHOTO);
    pf_slide_set_captions(s, 2);
    CHECK(pf_slide_view(s, 9000) == PF_VIEW_CAPTION);
    {
        pf_slide_t *h = pf_slide_new(3);
        CHECK(h != NULL);
        if (h) {
            pf_slide_set_instant(h, 1);
            pf_slide_set_captions(h, 2);
            pf_slide_set_meta(h, 1, "a.jpg", "synology");
            CHECK(pf_slide_go(h, 1000, 1) == PF_TAP_NEXT);
            CHECK(pf_slide_view(h, 1000) != PF_VIEW_CAPTION);
            pf_slide_set_when(h, 1, "2024-03-15 12:00:00");
            CHECK(pf_slide_view(h, 1000) == PF_VIEW_CAPTION);
            pf_slide_free(h);
        }
    }

    pf_slide_free(s);
    s = pf_slide_new(3);
    pf_slide_set_captions(s, 0);
    pf_slide_set_link(s, 0, 1, 0);
    CHECK(pf_slide_view(s, 119999) == PF_VIEW_WIFI);
    CHECK(pf_slide_view(s, 120000) == PF_VIEW_WIFI);
    CHECK(strcmp(pf_slide_screen(s, 120000), "20w-no-wifi") == 0);
    pf_slide_set_link(s, 1, 0, 130000);
    CHECK(pf_slide_view(s, 130000) == PF_VIEW_SYNC);
    pf_slide_zone_tap(s, 130000, 640, 10);
    CHECK(pf_slide_view(s, 130000) == PF_VIEW_BAR);

    pf_slide_free(s);
    s = pf_slide_new(0);
    CHECK(pf_slide_view(s, 0) == PF_VIEW_EMPTY);
    CHECK(strcmp(pf_slide_screen(s, 0), "20e-no-photos-yet") == 0);

    pf_slide_free(s);
    s = pf_slide_new(4);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_tick(s, 10999) == 0);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_tick(s, 11000) == 1);
    CHECK(pf_slide_shown(s) == 2);
    pf_slide_set_paused(s, 1);
    pf_slide_pause_show(s, 21000);
    CHECK(pf_slide_tick(s, 21000) == 0);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_view(s, 21000) == PF_VIEW_PAUSED);
    pf_slide_free(s);
}

static void test_gesture_hold(void) {
    pf_gesture_t g;
    pf_hold_t *h;

    pf_gesture_init(&g);
    CHECK(pf_gesture_pointer(&g, 0, 10, 20, 1, 1) == PF_GEST_NONE);
    CHECK(pf_gesture_pointer(&g, 499, 10, 20, 0, 1) == PF_GEST_TAP);
    pf_gesture_init(&g);
    CHECK(pf_gesture_pointer(&g, 0, 10, 20, 1, 1) == PF_GEST_NONE);
    CHECK(pf_gesture_pointer(&g, 500, 10, 20, 0, 1) == PF_GEST_NONE);
    pf_gesture_init(&g);
    pf_gesture_pointer(&g, 0, 0, 0, 1, 1);
    CHECK(pf_gesture_pointer(&g, 100, 23, 0, 0, 1) == PF_GEST_TAP);
    pf_gesture_init(&g);
    pf_gesture_pointer(&g, 0, 0, 0, 1, 1);
    CHECK(pf_gesture_pointer(&g, 100, 24, 0, 0, 1) == PF_GEST_NONE);
    pf_gesture_init(&g);
    pf_gesture_pointer(&g, 0, 0, 0, 1, 1);
    CHECK(pf_gesture_pointer(&g, 100, 20, 20, 0, 1) == PF_GEST_NONE);
    pf_gesture_init(&g);
    pf_gesture_pointer(&g, 0, 300, 40, 1, 1);
    CHECK(pf_gesture_pointer(&g, 200, 100, 40, 0, 1) == PF_GEST_SWIPE_NEXT);
    pf_gesture_init(&g);
    pf_gesture_pointer(&g, 0, 10, 40, 1, 1);
    CHECK(pf_gesture_pointer(&g, 200, 210, 40, 0, 1) == PF_GEST_SWIPE_PREV);
    pf_gesture_init(&g);
    pf_gesture_pointer(&g, 0, 0, 0, 1, 1);
    pf_gesture_pointer(&g, 50, 10, 0, 1, 2);
    CHECK(pf_gesture_pointer(&g, 100, 10, 0, 0, 1) == PF_GEST_CANCEL);
    pf_gesture_init(&g);
    pf_gesture_pointer(&g, 0, 0, 0, 1, 1);
    CHECK(pf_gesture_pointer(&g, 100, 120, 61, 0, 1) == PF_GEST_NONE);
    pf_gesture_init(&g);
    pf_gesture_pointer(&g, 0, 0, 0, 1, 1);
    CHECK(pf_gesture_pointer(&g, 800, 120, 60, 0, 1) == PF_GEST_SWIPE_PREV);
    pf_gesture_init(&g);
    pf_gesture_pointer(&g, 0, 100, 100, 1, 1);
    CHECK(pf_gesture_pointer(&g, 100, 0, 0, 0, 1) == PF_GEST_NONE);

    h = pf_hold_new(3000, 150, 40);
    CHECK(pf_hold_event(h, 0, 1, 100, 100, 1) == PF_HOLD_IDLE);
    CHECK(pf_hold_event(h, 10, 2, 180, 100, 1) == PF_HOLD_ACTIVE);
    CHECK(pf_hold_event(h, 1000, 2, 180, 100, 0) == PF_HOLD_ACTIVE);
    CHECK(pf_hold_event(h, 1100, 9, 190, 110, 1) == PF_HOLD_ACTIVE);
    CHECK(pf_hold_poll(h, 3010) == PF_HOLD_DONE);
    pf_hold_free(h);

    h = pf_hold_new(3000, 150, 40);
    pf_hold_event(h, 0, 1, 100, 100, 1);
    pf_hold_event(h, 10, 2, 180, 100, 1);
    pf_hold_event(h, 1000, 2, 180, 100, 0);
    CHECK(pf_hold_event(h, 1100, 9, 400, 400, 1) == PF_HOLD_CANCEL);
    pf_hold_free(h);
}

static struct input_event ev_abs(unsigned code, int value) {
    struct input_event e;
    memset(&e, 0, sizeof e);
    e.type = EV_ABS;
    e.code = (unsigned short)code;
    e.value = value;
    return e;
}

static struct input_event ev_syn(void) {
    struct input_event e;
    memset(&e, 0, sizeof e);
    e.type = EV_SYN;
    e.code = SYN_REPORT;
    return e;
}

static void feed_hold(pf_hold_t *h, int64_t t, const pf_mt_edge_t *e, int n) {
    int i;
    for (i = 0; i < n; i++)
        pf_hold_event(h, t, e[i].id, e[i].x, e[i].y, e[i].down);
}

static void test_mt(void) {
    pf_mt_state_t s, prev;
    pf_mt_edge_t edges[8];
    struct input_event ev[16];
    pf_gesture_t g;
    pf_hold_t *h;
    int n;

    CHECK(EV_SYN == 0);
    CHECK(EV_ABS == 3);
    CHECK(SYN_REPORT == 0);
    CHECK(ABS_MT_SLOT == 0x2f);
    CHECK(ABS_MT_POSITION_X == 0x35);
    CHECK(ABS_MT_POSITION_Y == 0x36);
    CHECK(ABS_MT_TRACKING_ID == 0x39);

    pf_mt_init(&s);
    pf_mt_init(&prev);
    ev[0] = ev_abs(ABS_MT_SLOT, 0);
    ev[1] = ev_abs(ABS_MT_TRACKING_ID, 7);
    ev[2] = ev_abs(ABS_MT_POSITION_X, 100);
    ev[3] = ev_abs(ABS_MT_POSITION_Y, 200);
    ev[4] = ev_syn();
    CHECK(pf_mt_feed(&s, ev, 5) == 1);
    CHECK(s.n_down == 1 && s.primary == 0 && s.slot[0].id == 7);
    n = pf_mt_edges(&prev, &s, edges, 8);
    CHECK(n == 1 && edges[0].down == 1 && edges[0].id == 7 && edges[0].x == 100);
    pf_gesture_init(&g);
    pf_gesture_pointer(&g, 0, edges[0].x, edges[0].y, 1, s.n_down);
    prev = s;
    ev[0] = ev_abs(ABS_MT_TRACKING_ID, -1);
    ev[1] = ev_syn();
    CHECK(pf_mt_feed(&s, ev, 2) == 1);
    CHECK(s.n_down == 0 && s.primary == -1);
    n = pf_mt_edges(&prev, &s, edges, 8);
    CHECK(n == 1 && edges[0].down == 0 && edges[0].id == 7);
    CHECK(pf_gesture_pointer(&g, 120, edges[0].x, edges[0].y, 0, 0) == PF_GEST_TAP);

    pf_mt_init(&s);
    pf_mt_init(&prev);
    pf_gesture_init(&g);
    ev[0] = ev_abs(ABS_MT_SLOT, 0);
    ev[1] = ev_abs(ABS_MT_TRACKING_ID, 1);
    ev[2] = ev_abs(ABS_MT_POSITION_X, 300);
    ev[3] = ev_abs(ABS_MT_POSITION_Y, 40);
    ev[4] = ev_syn();
    pf_mt_feed(&s, ev, 5);
    n = pf_mt_edges(&prev, &s, edges, 8);
    pf_gesture_pointer(&g, 0, s.slot[0].x, s.slot[0].y, 1, 1);
    prev = s;
    ev[0] = ev_abs(ABS_MT_POSITION_X, 100);
    ev[1] = ev_syn();
    pf_mt_feed(&s, ev, 2);
    n = pf_mt_edges(&prev, &s, edges, 8);
    CHECK(n == 1 && edges[0].down == 1 && edges[0].x == 100);
    pf_gesture_pointer(&g, 100, edges[0].x, edges[0].y, 1, 1);
    prev = s;
    ev[0] = ev_abs(ABS_MT_TRACKING_ID, -1);
    ev[1] = ev_syn();
    pf_mt_feed(&s, ev, 2);
    n = pf_mt_edges(&prev, &s, edges, 8);
    CHECK(n == 1 && edges[0].down == 0);
    CHECK(pf_gesture_pointer(&g, 180, edges[0].x, edges[0].y, 0, 0) == PF_GEST_SWIPE_NEXT);

    pf_mt_init(&s);
    pf_mt_init(&prev);
    h = pf_hold_new(3000, 150, 40);
    ev[0] = ev_abs(ABS_MT_SLOT, 0);
    ev[1] = ev_abs(ABS_MT_TRACKING_ID, 1);
    ev[2] = ev_abs(ABS_MT_POSITION_X, 100);
    ev[3] = ev_abs(ABS_MT_POSITION_Y, 100);
    ev[4] = ev_abs(ABS_MT_SLOT, 1);
    ev[5] = ev_abs(ABS_MT_TRACKING_ID, 2);
    ev[6] = ev_abs(ABS_MT_POSITION_X, 180);
    ev[7] = ev_abs(ABS_MT_POSITION_Y, 100);
    ev[8] = ev_syn();
    CHECK(pf_mt_feed(&s, ev, 9) == 1);
    CHECK(s.n_down == 2 && s.primary == 0);
    n = pf_mt_edges(&prev, &s, edges, 8);
    CHECK(n == 2);
    feed_hold(h, 0, edges, n);
    CHECK(pf_hold_poll(h, 0) == PF_HOLD_ACTIVE);
    prev = s;
    ev[0] = ev_abs(ABS_MT_SLOT, 1);
    ev[1] = ev_abs(ABS_MT_TRACKING_ID, -1);
    ev[2] = ev_syn();
    pf_mt_feed(&s, ev, 3);
    CHECK(s.n_down == 1);
    n = pf_mt_edges(&prev, &s, edges, 8);
    CHECK(n == 1 && edges[0].down == 0 && edges[0].id == 2);
    feed_hold(h, 1000, edges, n);
    CHECK(pf_hold_poll(h, 1100) == PF_HOLD_ACTIVE);
    prev = s;
    ev[0] = ev_abs(ABS_MT_SLOT, 1);
    ev[1] = ev_abs(ABS_MT_TRACKING_ID, 9);
    ev[2] = ev_abs(ABS_MT_POSITION_X, 190);
    ev[3] = ev_abs(ABS_MT_POSITION_Y, 110);
    ev[4] = ev_syn();
    pf_mt_feed(&s, ev, 5);
    n = pf_mt_edges(&prev, &s, edges, 8);
    CHECK(n == 1 && edges[0].down == 1 && edges[0].id == 9);
    feed_hold(h, 1100, edges, n);
    CHECK(pf_hold_poll(h, 3000) == PF_HOLD_DONE);
    pf_hold_free(h);

    pf_mt_init(&s);
    pf_mt_init(&prev);
    ev[0] = ev_abs(ABS_MT_SLOT, 0);
    ev[1] = ev_abs(ABS_MT_TRACKING_ID, 4);
    ev[2] = ev_abs(ABS_MT_POSITION_X, 10);
    ev[3] = ev_abs(ABS_MT_POSITION_Y, 10);
    ev[4] = ev_syn();
    pf_mt_feed(&s, ev, 5);
    prev = s;
    ev[0] = ev_abs(ABS_MT_TRACKING_ID, -1);
    ev[1] = ev_syn();
    ev[2] = ev_abs(ABS_MT_TRACKING_ID, 8);
    ev[3] = ev_abs(ABS_MT_POSITION_X, 12);
    ev[4] = ev_abs(ABS_MT_POSITION_Y, 14);
    ev[5] = ev_syn();
    CHECK(pf_mt_feed(&s, ev, 6) == 2);
    n = pf_mt_edges(&prev, &s, edges, 8);
    CHECK(n == 2 && edges[0].down == 0 && edges[0].id == 4);
    CHECK(edges[1].down == 1 && edges[1].id == 8 && edges[1].x == 12);

    pf_mt_init(&s);
    for (n = 0; n < 4; n++) {
        ev[0] = ev_abs(ABS_MT_SLOT, n);
        ev[1] = ev_abs(ABS_MT_TRACKING_ID, 10 + n);
        ev[2] = ev_abs(ABS_MT_POSITION_X, 20 * n);
        ev[3] = ev_abs(ABS_MT_POSITION_Y, 30);
        ev[4] = ev_syn();
        pf_mt_feed(&s, ev, 5);
    }
    CHECK(s.n_down == 4 && s.primary == 0);
    ev[0] = ev_abs(ABS_MT_SLOT, 0);
    ev[1] = ev_abs(ABS_MT_TRACKING_ID, -1);
    ev[2] = ev_syn();
    pf_mt_feed(&s, ev, 3);
    CHECK(s.n_down == 3 && s.primary == 1);
}

static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static int wait_take(pf_worker_t *w, int slot, pf_worker_frame_t *fr) {
    int i;
    for (i = 0; i < 400; i++) {
        if (pf_worker_take(w, slot, fr)) return 1;
        sleep_ms(5);
    }
    return 0;
}

static int fake_open(pf_decoder_t *d, const char *path) {
    if (!d || !path || strstr(path, "missing")) return -1;
    d->impl = (void *)path;
    return 0;
}

static int fake_decode(pf_decoder_t *d, uint8_t *xrgb, int stride,
                       int max_w, int max_h, int *out_w, int *out_h) {
    int w = max_h > max_w ? 8 : 12;
    int h = max_h > max_w ? 12 : 8;
    (void)d;
    (void)stride;
    if (w > max_w) w = max_w;
    if (h > max_h) h = max_h;
    memset(xrgb, 0, (size_t)stride * (size_t)h);
    xrgb[0] = 9;
    xrgb[1] = 8;
    xrgb[2] = 7;
    xrgb[3] = 255;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return 0;
}

static void fake_close(pf_decoder_t *d) {
    if (d) d->impl = NULL;
}

static const pf_decoder_ops_t fake_ops = { "fake", fake_open, fake_decode, fake_close };

static int aff_hook(int pid, size_t sz, const void *mask) {
    (void)pid;
    (void)sz;
    (void)mask;
    return 0;
}

static void wait_pin(pf_worker_t *w) {
    int i;
    for (i = 0; i < 200; i++) {
        if (pf_worker_test_pin_done(w)) return;
        sleep_ms(5);
    }
}

/* ncpu 1 does not call. ncpu 4 excludes the UI cpu and keeps the other three.
   The hook stands in for sched_setaffinity. The UI thread is not pinned. */
static void test_affinity(void) {
    pf_worker_t *w;
    pf_worker_test_set_affinity(1, 0, aff_hook);
    w = pf_worker_create(&fake_ops, 32, 32);
    CHECK(w != NULL);
    if (w) {
        wait_pin(w);
        CHECK(pf_worker_test_pin_done(w) == 1);
        CHECK(pf_worker_test_affinity_calls() == 0);
        pf_worker_destroy(w);
    }
    pf_worker_test_set_affinity(4, 2, aff_hook);
    w = pf_worker_create(&fake_ops, 32, 32);
    CHECK(w != NULL);
    if (w) {
        wait_pin(w);
        CHECK(pf_worker_test_affinity_calls() == 1);
        CHECK(pf_worker_test_affinity_has(2) == 0);
        CHECK(pf_worker_test_affinity_has(0) == 1);
        CHECK(pf_worker_test_affinity_has(1) == 1);
        CHECK(pf_worker_test_affinity_has(3) == 1);
        CHECK(pf_worker_test_affinity_nset() == 3);
        pf_worker_destroy(w);
    }
    pf_worker_test_set_affinity(0, -1, NULL);
}

static void test_worker(const char *dir) {
    pf_worker_t *w;
    pf_worker_frame_t a, b;
    pf_decoder_t dec;
    uint8_t *big;
    uint8_t *rgb;
    char path[512];
    int x, y;

    CHECK(PF_PHOTO_FRAME_BYTES == 1280 * 800 * 4);
    CHECK(PF_PHOTO_FRAME_BYTES == 4096000);
    CHECK(PF_PHOTO_CACHE_BUDGET == 24576000);
    CHECK(PF_PHOTO_CACHE_BUDGET <= PF_PHOTO_PIXEL_MAX);
    /* Steady cache plus the one transient frame a landscape place may hold. */
    CHECK(PF_PHOTO_CACHE_BUDGET + PF_PHOTO_FRAME_BYTES <= PF_PHOTO_PIXEL_MAX);
    CHECK(PF_PHOTO_PIXEL_MAX == 32000000);
    CHECK(PF_PHOTO_SLOTS == 3 && PF_PHOTO_ORIS == 1 && PF_PHOTO_PLANES == 2);
    CHECK(PF_PHOTO_CACHE_BUDGET ==
          PF_PHOTO_SLOTS * PF_PHOTO_ORIS * PF_PHOTO_PLANES * PF_PHOTO_FRAME_BYTES);
    /* One plane 4096000. One slot, two planes: 8192000.
       Three slots, current orientation only: 24576000.
       The shown logical buffer and panel are that current slot.
       A separate copy would be 32768000 and fails the 32000000 bound. */
    printf("cache plane %d slot %d budget %d max %d\n",
           PF_PHOTO_FRAME_BYTES, PF_PHOTO_FRAME_BYTES * PF_PHOTO_PLANES,
           PF_PHOTO_CACHE_BUDGET, PF_PHOTO_PIXEL_MAX);
    test_affinity();
    big = (uint8_t *)malloc(PF_PHOTO_FRAME_BYTES);
    CHECK(big != NULL);
    free(big);

    CHECK(strcmp(pf_decoder_pipe_ops.name, "pipe") == 0);
    memset(&dec, 0, sizeof dec);
    CHECK(pf_decoder_open(&dec, &pf_decoder_pipe_ops, "no-heic") != 0);

    w = pf_worker_create(&fake_ops, 1280, 800);
    CHECK(w != NULL);
    CHECK(w && pf_worker_allocated(w) == PF_PHOTO_CACHE_BUDGET);
    CHECK(w && pf_worker_allocated(w) <= PF_PHOTO_CACHE_BUDGET);
    pf_worker_request(w, 1, "next.jpg", 0);
    pf_worker_request(w, 2, "prev.jpg", 0);
    CHECK(wait_take(w, 1, &a) == 1);
    CHECK(wait_take(w, 2, &b) == 1);
    CHECK(a.ok == 1 && a.w == 12 && a.h == 8 && a.px && a.px[2] == 7);
    CHECK(a.panel != NULL && a.panel_w == 800 && a.panel_h == 1280);
    CHECK(pf_worker_nice(w) == 10);
    CHECK(b.ok == 1 && b.w == 12 && b.h == 8 && b.panel != NULL);
    CHECK(pf_worker_scratch_held(w) == 0);
    CHECK(pf_worker_allocated(w) == PF_PHOTO_CACHE_BUDGET);
    pf_worker_request(w, 1, "next.jpg", 1);
    CHECK(wait_take(w, 1, &a) == 1);
    CHECK(a.ok == 1 && a.w == 8 && a.h == 12);
    /* The other orientation is not a second plane. It was replaced. */
    CHECK(pf_worker_cached(w, 1, 0, "next.jpg", &b) == 0);
    CHECK(pf_worker_cached(w, 1, 1, "next.jpg", &a) == 1);
    CHECK(pf_worker_allocated(w) == (size_t)PF_PHOTO_CACHE_BUDGET);
    CHECK(pf_worker_allocated(w) <= (size_t)PF_PHOTO_PIXEL_MAX);
    pf_worker_request(w, 0, "missing.jpg", 0);
    CHECK(wait_take(w, 0, &a) == 1);
    CHECK(a.ok == 0);
    pf_worker_destroy(w);

    rgb = (uint8_t *)malloc(16 * 16 * 3);
    CHECK(rgb != NULL);
    for (y = 0; y < 16; y++) {
        for (x = 0; x < 16; x++) {
            rgb[(y * 16 + x) * 3 + 0] = 255;
            rgb[(y * 16 + x) * 3 + 1] = 0;
            rgb[(y * 16 + x) * 3 + 2] = 0;
        }
    }
    snprintf(path, sizeof path, "%s/red.jpg", dir);
    CHECK(pf_jpeg_encode_rgb(path, rgb, 16, 16, 90) == 0);
    free(rgb);
    w = pf_worker_create(&pf_decoder_jpeg_ops, 64, 64);
    CHECK(w != NULL);
    pf_worker_request(w, 0, path, 0);
    {
        int fd = pf_worker_notify_fd(w);
        struct pollfd pfd;
        CHECK(fd >= 0);
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        CHECK(poll(&pfd, 1, 2000) == 1);
        CHECK(pfd.revents & POLLIN);
        pf_worker_drain(w);
        pfd.revents = 0;
        CHECK(poll(&pfd, 1, 0) == 0);
    }
    CHECK(wait_take(w, 0, &a) == 1);
    CHECK(a.ok == 1 && a.w == 16 && a.h == 16 && a.px != NULL);
    CHECK(a.px[0] < 40 && a.px[2] > 200 && a.px[3] == 255);
    pf_worker_destroy(w);
}

static void test_prescale(const char *dir) {
    int fw = 0, fh = 0, m;
    char src[768], out[768], js[768], land[768];
    uint8_t *rgb;
    uint8_t *got = NULL;
    int w = 0, h = 0, x, y;
    char *text;
    int wrote = 0, failed = 0;
    char dt[64];

    m = pf_prescale_dct_m(4000, 3000, 1, 1280, 800, &fw, &fh);
    CHECK(m == 3 && fw == 1066 && fh == 800);
    m = pf_prescale_dct_m(4000, 3000, 1, 800, 1280, &fw, &fh);
    CHECK(m == 2 && fw == 800 && fh == 600);
    m = pf_prescale_dct_m(8, 4, 6, 1280, 800, &fw, &fh);
    CHECK(m == 8 && fw == 4 && fh == 8);
    CHECK(pf_contain_fit(100, 50, 1280, 800, &fw, &fh) == 0);
    CHECK(fw == 100 && fh == 50);
    CHECK(pf_exif_month_year("2024:07:04 12:00:00", dt, sizeof dt) == 0);
    CHECK(strcmp(dt, "July 2024") == 0);
    CHECK(pf_exif_month_year("2024-03-15 12:00:00", dt, sizeof dt) == 0);
    CHECK(strcmp(dt, "March 2024") == 0);

    rgb = (uint8_t *)calloc(32 * 16 * 3, 1);
    CHECK(rgb != NULL);
    for (y = 0; y < 8; y++) {
        for (x = 0; x < 8; x++) {
            rgb[(y * 32 + x) * 3 + 0] = 255;
            rgb[(y * 32 + x) * 3 + 1] = 0;
            rgb[(y * 32 + x) * 3 + 2] = 0;
        }
    }
    for (y = 0; y < 16; y++) {
        for (x = 0; x < 32; x++) {
            if (x < 8 && y < 8) continue;
            rgb[(y * 32 + x) * 3 + 2] = 255;
        }
    }
    snprintf(src, sizeof src, "%s/corner.jpg", dir);
    snprintf(out, sizeof out, "%s/rend", dir);
    CHECK(pf_jpeg_encode_rgb(src, rgb, 32, 16, 95) == 0);
    free(rgb);
    splice_exif(src, 6, "2024:07:04 12:00:00");
    CHECK(pf_prescale_file(src, out, "corner", "Synology") == 0);
    snprintf(js, sizeof js, "%s/corner.json", out);
    text = slurp(js);
    CHECK(text != NULL);
    if (text) {
        CHECK(strstr(text, "\"datetime_original\":\"2024:07:04 12:00:00\"") != NULL);
        CHECK(strstr(text, "\"orientation\":6") != NULL);
        CHECK(strstr(text, "\"album\":\"Synology\"") != NULL);
        CHECK(strstr(text, "\"dct_num\":8") != NULL);
        free(text);
    }
    snprintf(land, sizeof land, "%s/corner.land.jpg", out);
    CHECK(pf_jpeg_decode_rgb(land, 8, &got, &w, &h) == 0);
    CHECK(w == 16 && h == 32);
    if (got && w == 16 && h == 32) {
        const uint8_t *red = got + ((size_t)4 * 16 + 12) * 3;
        const uint8_t *blue = got + ((size_t)20 * 16 + 0) * 3;
        CHECK(red[0] > 180 && red[2] < 80);
        CHECK(blue[2] > 180 && blue[0] < 80);
    }
    free(got);
    CHECK(pf_prescale_jpeg_quality() == 90);
    {
        FILE *jf = fopen(land, "rb");
        uint8_t *jbuf = NULL;
        long jn = 0;
        int o = 0;
        char when[32];
        CHECK(jf != NULL);
        if (jf) {
            if (fseek(jf, 0, SEEK_END) == 0) jn = ftell(jf);
            if (jn > 0 && fseek(jf, 0, SEEK_SET) == 0) {
                jbuf = (uint8_t *)malloc((size_t)jn);
                if (jbuf) CHECK(fread(jbuf, 1, (size_t)jn, jf) == (size_t)jn);
            }
            fclose(jf);
        }
        CHECK(jbuf != NULL);
        CHECK(pf_exif_read(jbuf, (size_t)jn, &o, when, sizeof when) == -1);
        free(jbuf);
    }

    CHECK(pf_prescale_dir("out/test-photos", out, NULL, NULL, &wrote, &failed) == 0);
    CHECK(wrote >= 4);
    CHECK(failed >= 1);
    snprintf(js, sizeof js, "%s/wide.json", out);
    text = slurp(js);
    CHECK(text != NULL);
    if (text) {
        CHECK(strstr(text, "\"datetime_original\":\"2024:07:04 12:00:00\"") != NULL);
        CHECK(strstr(text, "\"orientation\":1") != NULL);
        CHECK(strstr(text, "\"landscape\":{\"w\":1066,\"h\":800,\"dct_num\":3,\"dct_den\":8}") != NULL);
        CHECK(strstr(text, "\"portrait\":{\"w\":800,\"h\":600,\"dct_num\":2,\"dct_den\":8}") != NULL);
        free(text);
    }
    snprintf(js, sizeof js, "%s/tall.json", out);
    text = slurp(js);
    CHECK(text && strstr(text, "\"orientation\":6") != NULL);
    free(text);
    snprintf(js, sizeof js, "%s/hd.json", out);
    text = slurp(js);
    CHECK(text && strstr(text, "\"orientation\":3") != NULL);
    free(text);
    snprintf(js, sizeof js, "%s/small.json", out);
    text = slurp(js);
    CHECK(text && strstr(text, "\"orientation\":8") != NULL);
    free(text);
    snprintf(js, sizeof js, "%s/one.json", out);
    text = slurp(js);
    CHECK(text && strstr(text, "\"album\":\"Lake\"") != NULL);
    free(text);
    snprintf(js, sizeof js, "%s/corrupt.json", out);
    text = slurp(js);
    CHECK(text && strstr(text, "\"error\":\"jpeg\"") != NULL);
    free(text);

    {
        uint8_t buf[256];
        size_t n = 0;
        char when[32];
        int o = 0;
        FILE *f = fopen(src, "rb");
        CHECK(f != NULL);
        if (f) {
            n = fread(buf, 1, sizeof buf, f);
            fclose(f);
        }
        CHECK(pf_exif_read(buf, n, &o, when, sizeof when) == 0);
        CHECK(o == 6);
        CHECK(strcmp(when, "2024:07:04 12:00:00") == 0);
    }
}

static void test_backlight(const char *dir) {
    char base[512];
    char path[640];
    pf_backlight_t *b;
    snprintf(base, sizeof base, "%s/bl", dir);
    mkdir(base, 0755);
    snprintf(path, sizeof path, "%s/max_brightness", base);
    write_file(path, "10\n", 3);
    snprintf(path, sizeof path, "%s/brightness", base);
    write_file(path, "10\n", 3);
    snprintf(path, sizeof path, "%s/bl_power", base);
    write_file(path, "0\n", 2);

    b = pf_backlight_sysfs(base);
    CHECK(b != NULL);
    CHECK(pf_backlight_max(b) == 10);
    CHECK(pf_backlight_get_level(b) == 10);
    CHECK(pf_backlight_set_level(b, 4) == 0);
    snprintf(path, sizeof path, "%s/brightness", base);
    CHECK(read_int_file(path) == 4);
    CHECK(pf_backlight_blank(b) == 0);
    CHECK(read_int_file(path) == 4);
    snprintf(path, sizeof path, "%s/bl_power", base);
    CHECK(read_int_file(path) == 4);
    CHECK(pf_backlight_power(b) == 4);
    write_file(path, "4\n", 2);
    snprintf(path, sizeof path, "%s/brightness", base);
    write_file(path, "7\n", 2);
    CHECK(pf_backlight_get_level(b) == 7);
    CHECK(pf_backlight_unblank(b) == 0);
    snprintf(path, sizeof path, "%s/bl_power", base);
    CHECK(read_int_file(path) == 0);
    pf_backlight_free(b);

    b = pf_backlight_fake(10);
    CHECK(b != NULL);
    CHECK(pf_backlight_max(b) == 10);
    CHECK(pf_backlight_get_level(b) == 10);
    CHECK(pf_backlight_set_level(b, 3) == 0);
    CHECK(pf_backlight_get_level(b) == 3);
    CHECK(pf_backlight_blank(b) == 0);
    CHECK(pf_backlight_power(b) == 4);
    CHECK(pf_backlight_get_level(b) == 3);
    CHECK(pf_backlight_unblank(b) == 0);
    CHECK(pf_backlight_power(b) == 0);
    pf_backlight_free(b);
}

/* Centre tap racing a due tick. The bar is the only action. The deferred
   change waits until the bar hides, then one full interval. */
static void centre_race(int portrait, int offset) {
    pf_slide_t *s;
    int64_t due, tap_at, hide;
    int cx = portrait ? 400 : 640;
    s = pf_slide_new(4);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    pf_slide_set_portrait(s, portrait);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_shown(s) == 0);
    due = 11000;
    if (offset >= 0) {
        pf_slide_finger(s, due - 50, 1);
        CHECK(pf_slide_tick(s, due) == 0);
        CHECK(pf_slide_shown(s) == 0);
        CHECK(pf_slide_bar_up(s, due) == 0);
        CHECK(pf_slide_next_ms(s, due) != 0);
        tap_at = due + offset;
    } else {
        tap_at = due + offset;
        pf_slide_finger(s, tap_at, 1);
    }
    CHECK(pf_slide_zone_tap(s, tap_at, cx, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_finger(s, tap_at, 0);
    CHECK(pf_slide_tick(s, tap_at) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_bar_up(s, tap_at) == 1);
    if (offset < 0) {
        CHECK(pf_slide_tick(s, due) == 0);
        CHECK(pf_slide_shown(s) == 0);
        CHECK(pf_slide_bar_up(s, due) == 1);
        CHECK(pf_slide_next_ms(s, due) != 0);
    }
    hide = tap_at + 1000;
    CHECK(pf_slide_zone_tap(s, hide, cx, 10) == PF_TAP_BAR_HIDE);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_bar_up(s, hide) == 0);
    CHECK(pf_slide_next_ms(s, hide) == 10000);
    CHECK(pf_slide_tick(s, hide + 9999) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_tick(s, hide + 10000) == 1);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_tick(s, hide + 10000) == 0);
    CHECK(pf_slide_shown(s) == 1);
    pf_slide_free(s);
}

static void test_device7(void) {
    pf_slide_t *s;
    int order[4];
    int portrait, oi;
    static const int offsets[] = {-140, -40, 0, 50};

    /* Previous, then three forward intervals. Auto does not stop. */
    s = pf_slide_new(4);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_go(s, 2000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_go(s, 3000, -1) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_next_ms(s, 3000) == 10000);
    CHECK(pf_slide_tick(s, 12999) == 0);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_tick(s, 13000) == 1);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_tick(s, 23000) == 1);
    CHECK(pf_slide_shown(s) == 3);
    CHECK(pf_slide_tick(s, 33000) == 1);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_tick(s, 33000) == 0);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_free(s);

    /* Next and Previous each restart the full interval. The step after
       Previous is forward. */
    s = pf_slide_new(4);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_go(s, 5000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_next_ms(s, 5000) == 10000);
    CHECK(pf_slide_tick(s, 14999) == 0);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_tick(s, 15000) == 1);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_go(s, 16000, -1) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_next_ms(s, 16000) == 10000);
    CHECK(pf_slide_tick(s, 25999) == 0);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_tick(s, 26000) == 1);
    CHECK(pf_slide_shown(s) == 2);
    pf_slide_free(s);

    s = pf_slide_new(4);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_prefetch_prev(s) == 3);
    CHECK(pf_slide_go(s, 1000, -1) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 3);
    CHECK(pf_slide_index(s) == 3);
    CHECK(pf_slide_back(s) == 0);
    CHECK(pf_slide_prefetch_next(s) == 0);
    CHECK(pf_slide_go(s, 2000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_free(s);

    s = pf_slide_new(1);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_IGNORED);
    CHECK(pf_slide_go(s, 1000, -1) == PF_TAP_IGNORED);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_free(s);

    /* Shuffle order 2,0,3,1. End of the order is 1, not catalog 3. */
    order[0] = 2;
    order[1] = 0;
    order[2] = 3;
    order[3] = 1;
    s = pf_slide_new(4);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_shuffle(s, 1);
    pf_slide_set_order(s, order, 4);
    CHECK(pf_slide_go(s, 1000, -1) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_go(s, 2000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 2);
    pf_slide_free(s);

    s = pf_slide_new(4);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_shuffle(s, 1);
    pf_slide_set_order(s, order, 4);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 3);
    CHECK(pf_slide_go(s, 2000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_go(s, 3000, -1) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 3);
    CHECK(pf_slide_go(s, 4000, -1) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_go(s, 5000, -1) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_go(s, 6000, -1) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_free(s);

    /* Every hide restarts the full interval, including a centre tap before the deadline. */
    s = pf_slide_new(4);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_zone_tap(s, 2000, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_zone_tap(s, 3000, 640, 10) == PF_TAP_BAR_HIDE);
    CHECK(pf_slide_next_ms(s, 3000) == 10000);
    CHECK(pf_slide_tick(s, 12999) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_tick(s, 13000) == 1);
    CHECK(pf_slide_shown(s) == 1);
    pf_slide_free(s);

    /* No auto-advance while 20t is up. The hide (here, the 8 s timeout) restarts the interval. */
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_zone_tap(s, 5000, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_bar_up(s, 11000) == 1);
    CHECK(pf_slide_tick(s, 11000) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_next_ms(s, 11000) == 2000);
    CHECK(pf_slide_tick(s, 13000) == 1);
    CHECK(pf_slide_bar_up(s, 13000) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_next_ms(s, 13000) == 10000);
    CHECK(pf_slide_tick(s, 22999) == 0);
    CHECK(pf_slide_tick(s, 23000) == 1);
    CHECK(pf_slide_shown(s) == 1);
    pf_slide_free(s);

    /* No auto change while a finger is down. After the lift, one change. */
    s = pf_slide_new(4);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    CHECK(pf_slide_tick(s, 1000) == 1);
    pf_slide_finger(s, 10900, 1);
    CHECK(pf_slide_tick(s, 11000) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_bar_up(s, 11000) == 0);
    CHECK(pf_slide_next_ms(s, 11000) != 0);
    pf_slide_finger(s, 11600, 0);
    CHECK(pf_slide_tick(s, 11600) == 1);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_bar_up(s, 11600) == 0);
    CHECK(pf_slide_tick(s, 11600) == 0);
    CHECK(pf_slide_shown(s) == 1);
    pf_slide_free(s);

    /* A centre tap is not dropped because an auto decode is pending.
       The auto is cancelled and a held step is cleared. A manual decode
       still lands, with the bar open over the new photo. */
    s = pf_slide_new(3);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_tick(s, 11000) == 1);
    CHECK(pf_slide_pending(s) == 1);
    CHECK(pf_slide_zone_tap(s, 11000, 1100, 10) == PF_TAP_NEXT);
    CHECK(pf_slide_queued(s) == 1);
    CHECK(pf_slide_pending(s) == 1);
    CHECK(pf_slide_zone_tap(s, 11400, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_queued(s) == 0);
    CHECK(pf_slide_pending(s) < 0);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_decode_done(s, 12000, 1, NULL, 20);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_bar_up(s, 12000) == 1);
    CHECK(pf_slide_tick(s, 12000) == 0);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_free(s);

    s = pf_slide_new(3);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_pending(s) == 1);
    CHECK(pf_slide_go(s, 1050, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_queued(s) == 1);
    CHECK(pf_slide_zone_tap(s, 1100, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_queued(s) == 0);
    CHECK(pf_slide_pending(s) == 1);
    pf_slide_decode_done(s, 1200, 1, NULL, 20);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_pending(s) < 0);
    CHECK(pf_slide_bar_up(s, 1200) == 1);
    CHECK(pf_slide_tick(s, 1200) == 0);
    CHECK(pf_slide_shown(s) == 1);
    pf_slide_free(s);

    for (portrait = 0; portrait < 2; portrait++) {
        for (oi = 0; oi < 4; oi++) centre_race(portrait, offsets[oi]);
    }
}

struct abs_fix {
    int fail_slots;
    int no_mt_abs;
    int slot;
    int x[PF_MT_SLOTS];
    int y[PF_MT_SLOTS];
    int id[PF_MT_SLOTS];
    int mtx, mty, mtid;
    int abs_x, abs_y;
};

static struct abs_fix g_fix;

static int fix_ioctl(int fd, unsigned long req, void *arg) {
    struct input_absinfo *info;
    int32_t *v;
    int32_t probe[1 + PF_MT_SLOTS];
    int i;
    (void)fd;
    if (req == EVIOCGABS(ABS_MT_SLOT)) {
        info = arg;
        memset(info, 0, sizeof *info);
        info->value = g_fix.slot;
        return 0;
    }
    if (req == EVIOCGMTSLOTS(sizeof probe)) {
        if (g_fix.fail_slots) return -1;
        v = arg;
        for (i = 0; i < PF_MT_SLOTS; i++) {
            if (v[0] == ABS_MT_POSITION_X) v[1 + i] = g_fix.x[i];
            else if (v[0] == ABS_MT_POSITION_Y) v[1 + i] = g_fix.y[i];
            else if (v[0] == ABS_MT_TRACKING_ID) v[1 + i] = g_fix.id[i];
            else return -1;
        }
        return 0;
    }
    if (req == EVIOCGABS(ABS_MT_POSITION_X) || req == EVIOCGABS(ABS_MT_POSITION_Y) ||
        req == EVIOCGABS(ABS_MT_TRACKING_ID)) {
        if (g_fix.no_mt_abs && req != EVIOCGABS(ABS_MT_TRACKING_ID)) return -1;
        info = arg;
        memset(info, 0, sizeof *info);
        if (req == EVIOCGABS(ABS_MT_POSITION_X)) info->value = g_fix.mtx;
        else if (req == EVIOCGABS(ABS_MT_POSITION_Y)) info->value = g_fix.mty;
        else info->value = g_fix.mtid;
        return 0;
    }
    if (req == EVIOCGABS(ABS_X) || req == EVIOCGABS(ABS_Y)) {
        info = arg;
        memset(info, 0, sizeof *info);
        info->value = (req == EVIOCGABS(ABS_X)) ? g_fix.abs_x : g_fix.abs_y;
        return 0;
    }
    return -1;
}

static void y_only(pf_mt_state_t *s, int id, int y) {
    struct input_event ev[8];
    ev[0] = ev_abs(ABS_MT_SLOT, 0);
    ev[1] = ev_abs(ABS_MT_TRACKING_ID, id);
    ev[2] = ev_abs(ABS_MT_POSITION_Y, y);
    ev[3] = ev_syn();
    CHECK(pf_mt_feed(s, ev, 4) == 1);
}

/* fd is unused. The shim stands in for ioctl on the touch fd. */
static void test_mt_seed(void) {
    pf_mt_state_t cur, prev;
    pf_mt_edge_t edges[8];
    int i, n;

    memset(&g_fix, 0, sizeof g_fix);
    for (i = 0; i < PF_MT_SLOTS; i++) g_fix.id[i] = -1;
    pf_mt_init(&cur);
    y_only(&cur, 4, 480);
    CHECK(cur.slot[0].x == 0);
    CHECK(cur.slot[0].y == 480);
    CHECK(cur.slot[0].active == 1);

    g_fix.x[0] = 320;
    g_fix.y[0] = 200;
    g_fix.id[0] = -1;
    pf_mt_init(&cur);
    pf_mt_init(&prev);
    pf_mt_seed(&cur, 3, fix_ioctl);
    pf_mt_seed(&prev, 3, fix_ioctl);
    CHECK(cur.slot[0].x == 320);
    CHECK(cur.slot[0].y == 200);
    CHECK(cur.slot[0].active == 0);
    CHECK(cur.n_down == 0);
    CHECK(pf_mt_edges(&prev, &cur, edges, 8) == 0);
    y_only(&cur, 7, 480);
    CHECK(cur.slot[0].x == 320);
    CHECK(cur.slot[0].y == 480);
    CHECK(cur.slot[0].active == 1);
    n = pf_mt_edges(&prev, &cur, edges, 8);
    CHECK(n == 1 && edges[0].down == 1 && edges[0].x == 320 && edges[0].y == 480);

    g_fix.id[0] = 9;
    pf_mt_init(&cur);
    pf_mt_init(&prev);
    pf_mt_seed(&cur, 3, fix_ioctl);
    pf_mt_seed(&prev, 3, fix_ioctl);
    CHECK(cur.slot[0].active == 1);
    CHECK(cur.n_down == 1);
    CHECK(pf_mt_edges(&prev, &cur, edges, 8) == 0);
    y_only(&cur, 9, 250);
    n = pf_mt_edges(&prev, &cur, edges, 8);
    CHECK(n == 1 && edges[0].down == 1 && edges[0].x == 320 && edges[0].y == 250);

    memset(&g_fix, 0, sizeof g_fix);
    g_fix.fail_slots = 1;
    g_fix.mtx = 320;
    g_fix.mty = 180;
    g_fix.mtid = -1;
    pf_mt_init(&cur);
    pf_mt_seed(&cur, 3, fix_ioctl);
    CHECK(cur.slot[0].x == 320);
    CHECK(cur.slot[0].y == 180);
    CHECK(cur.slot[0].active == 0);

    g_fix.no_mt_abs = 1;
    g_fix.abs_x = 111;
    g_fix.abs_y = 222;
    g_fix.mtid = -1;
    pf_mt_init(&cur);
    pf_mt_seed(&cur, 3, fix_ioctl);
    CHECK(cur.slot[0].x == 111);
    CHECK(cur.slot[0].y == 222);
    CHECK(cur.slot[0].active == 0);
}

static void test_bar_finger(void) {
    pf_slide_t *s;
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 30);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_zone_tap(s, 2000, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_bar_until(s) == 10000);
    pf_slide_finger(s, 9900, 1);
    CHECK(pf_slide_bar_until(s) == 17900);
    CHECK(pf_slide_bar_up(s, 18000) == 1);
    CHECK(pf_slide_view(s, 18000) == PF_VIEW_BAR);
    CHECK(pf_slide_tick(s, 18000) == 0);
    CHECK(pf_slide_zone_tap(s, 18100, 1000, 10) == PF_TAP_NEXT);
    pf_slide_finger(s, 18100, 0);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_bar_up(s, 18100) == 1);
    CHECK(pf_slide_bar_until(s) == 26100);

    pf_slide_free(s);
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 30);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_zone_tap(s, 31000, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_tick(s, 31000) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_bar_up(s, 31000) == 1);

    pf_slide_free(s);
    s = pf_slide_new(2);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_zone_tap(s, 1000, 640, 10) == PF_TAP_BAR_SHOW);
    pf_slide_finger(s, 1200, 1);
    CHECK(pf_slide_zone_tap(s, 1200, 640, 10) == PF_TAP_DROPPED);
    pf_slide_finger(s, 1200, 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_bar_up(s, 9000) == 1);
    CHECK(pf_slide_tick(s, 9200) == 1);
    CHECK(pf_slide_bar_up(s, 9200) == 0);
    CHECK(pf_slide_zone_tap(s, 9300, 640, 10) == PF_TAP_BAR_SHOW);
    pf_slide_free(s);
}

static void clock_hook(struct timespec *ts) {
    ts->tv_sec = 10;
    ts->tv_nsec = 500000000;
}

static void drop_line(const char *line) { (void)line; }

static int stamp_us(const char *line, long long *us) {
    long long ms = 0;
    int frac = 0;
    if (sscanf(line, "pftrace %lld.%d", &ms, &frac) != 2) return -1;
    if (frac < 0 || frac > 999) return -1;
    *us = ms * 1000LL + (long long)frac;
    return 0;
}

/* Fork before any init so the child still reads PF_TRACE. */
static void test_trace_flag(void) {
    int fds[2];
    pid_t pid;
    char line1[256], line2[256];
    long long a = 0, b = 0;
    int status = 0;
    FILE *fp;
    if (pipe(fds) != 0) {
        CHECK(0);
        return;
    }
    pid = fork();
    CHECK(pid >= 0);
    if (pid < 0) return;
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDERR_FILENO);
        setenv("PF_TRACE", "1", 1);
        pf_trace_init();
        unsetenv("PF_TRACE");
        pf_trace_init();
        pf_trace_touch(1, 0, 1, 2, 3, 4);
        pf_trace_touch(0, 0, 1, 2, 3, 4);
        fflush(stderr);
        _exit(0);
    }
    close(fds[1]);
    fp = fdopen(fds[0], "r");
    CHECK(fp != NULL);
    line1[0] = line2[0] = 0;
    if (fp) {
        if (!fgets(line1, sizeof line1, fp)) line1[0] = 0;
        if (!fgets(line2, sizeof line2, fp)) line2[0] = 0;
        fclose(fp);
    }
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(strstr(line1, "touch_down") != NULL);
    CHECK(strstr(line1, "slot=0 raw_x=1 raw_y=2 x=3 y=4") != NULL);
    CHECK(strstr(line2, "touch_up") != NULL);
    CHECK(strstr(line2, "slot=0 raw_x=1 raw_y=2 x=3 y=4") != NULL);
    CHECK(stamp_us(line1, &a) == 0 && stamp_us(line2, &b) == 0);
    CHECK(b >= a);
    unsetenv("PF_TRACE");
    pf_trace_init();
    CHECK(pf_trace_on == 0);
    pf_trace_test_set_line(drop_line);
    pf_trace_test_set_clock(clock_hook);
    pf_trace_test_set(1);
    pf_trace_test_reset_counts();
    pf_trace_touch(1, 0, 1, 2, 3, 4);
    CHECK(pf_trace_test_clock_calls() == 1);
    pf_trace_test_set(0);
    pf_trace_test_reset_counts();
    PF_TRACE(pf_trace_touch(1, 0, 9, 9, 9, 9));
    CHECK(pf_trace_test_clock_calls() == 0);
    pf_trace_test_set_clock(NULL);
    pf_trace_test_set_line(NULL);
    pf_trace_test_set(0);
}

static void test_interval_steps(void) {
    CHECK(pf_interval_count() == 12);
    CHECK(pf_interval_at(0) == 5);
    CHECK(pf_interval_at(1) == 10);
    CHECK(pf_interval_at(2) == 30);
    CHECK(pf_interval_at(3) == 60);
    CHECK(pf_interval_at(4) == 300);
    CHECK(pf_interval_at(5) == 900);
    CHECK(pf_interval_at(6) == 1800);
    CHECK(pf_interval_at(7) == 3600);
    CHECK(pf_interval_at(8) == 10800);
    CHECK(pf_interval_at(9) == 21600);
    CHECK(pf_interval_at(10) == 43200);
    CHECK(pf_interval_at(11) == 86400);
    CHECK(strcmp(pf_interval_label(0), "5 s") == 0);
    CHECK(strcmp(pf_interval_label(3), "1 minute") == 0);
    CHECK(strcmp(pf_interval_label(11), "1 day") == 0);
    CHECK(pf_interval_index(60) == 3);
    CHECK(pf_interval_at_end(60, -1) == 0);
    CHECK(pf_interval_at_end(60, 1) == 0);
    CHECK(pf_interval_at_end(5, -1) == 1);
    CHECK(pf_interval_at_end(5, 1) == 0);
    CHECK(pf_interval_at_end(86400, 1) == 1);
    CHECK(pf_interval_at_end(86400, -1) == 0);
    /* 45 is equally far from 30 and 60. The earlier step wins. */
    CHECK(pf_interval_index(45) == 2);
}

static void test_clock_fmt(void) {
    char b[32];
    CHECK(strcmp(pf_clock_fmt(0, 0, 0, b, sizeof b), "12:00 AM") == 0);
    CHECK(strcmp(pf_clock_fmt(0, 0, 1, b, sizeof b), "00:00") == 0);
    CHECK(strcmp(pf_clock_fmt(12, 0, 0, b, sizeof b), "12:00 PM") == 0);
    CHECK(strcmp(pf_clock_fmt(12, 0, 1, b, sizeof b), "12:00") == 0);
    CHECK(strcmp(pf_clock_fmt(19, 14, 0, b, sizeof b), "7:14 PM") == 0);
    CHECK(strcmp(pf_clock_fmt(19, 14, 1, b, sizeof b), "19:14") == 0);
    CHECK(strcmp(pf_clock_fmt(7, 0, 0, b, sizeof b), "7:00 AM") == 0);
    CHECK(strcmp(pf_clock_fmt(7, 0, 1, b, sizeof b), "07:00") == 0);
    CHECK(strcmp(pf_clock_fmt_mins(0, 0, b, sizeof b), "12:00 AM") == 0);
    CHECK(strcmp(pf_clock_fmt_mins(0, 1, b, sizeof b), "00:00") == 0);
    CHECK(strcmp(pf_clock_fmt_mins(19 * 60 + 14, 0, b, sizeof b), "7:14 PM") == 0);
    CHECK(strcmp(pf_clock_fmt_mins(7 * 60, 1, b, sizeof b), "07:00") == 0);
}

static void test_chip_windows(void) {
    pf_slide_t *s;
    /* Briefly at 5 s is 3 s. */
    s = pf_slide_new(2);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 1);
    pf_slide_set_interval(s, 5);
    pf_slide_set_meta(s, 1, "coral-vine.jpg", "pf1007-defaults");
    pf_slide_set_when(s, 1, "2026:10:14 11:40:47");
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_CAPTION);
    CHECK(pf_slide_view(s, 3999) == PF_VIEW_CAPTION);
    CHECK(pf_slide_view(s, 4000) == PF_VIEW_PHOTO);
    pf_slide_free(s);

    /* An in-progress 20s chip keeps its deadline across a later success. */
    s = pf_slide_new(8);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 0, 1) == PF_TAP_NEXT);
    pf_slide_decode_done(s, 10, 0, "bad", 10);
    pf_slide_decode_done(s, 20, 0, "bad", 10);
    pf_slide_decode_done(s, 30, 0, "bad", 10);
    pf_slide_decode_done(s, 40, 1, NULL, 8);
    CHECK(pf_slide_view(s, 40) == PF_VIEW_FAIL);
    pf_slide_set_instant(s, 1);
    CHECK(pf_slide_go(s, 5000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) != 4);
    CHECK(pf_slide_view(s, 5000) == PF_VIEW_FAIL);
    CHECK(pf_slide_view(s, 10039) == PF_VIEW_FAIL);
    CHECK(pf_slide_view(s, 10040) == PF_VIEW_PHOTO);
    pf_slide_free(s);

    /* 20w stays up for the whole outage. A photo change does not hide it. */
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_link(s, 0, 1, 0);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 119999) == PF_VIEW_WIFI);
    CHECK(pf_slide_view(s, 120000) == PF_VIEW_WIFI);
    CHECK(pf_slide_view(s, 129999) == PF_VIEW_WIFI);
    CHECK(pf_slide_view(s, 130000) == PF_VIEW_WIFI);
    pf_slide_free(s);

    /* 20s stays while sync is bad, including across a photo change. */
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_link(s, 1, 0, 1000);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_SYNC);
    CHECK(pf_slide_go(s, 2000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 2000) == PF_VIEW_SYNC);
    CHECK(pf_slide_view(s, 10999) == PF_VIEW_SYNC);
    CHECK(pf_slide_view(s, 11000) == PF_VIEW_SYNC);
    pf_slide_set_link(s, 1, 0, 20000);
    CHECK(pf_slide_view(s, 20000) == PF_VIEW_SYNC);
    pf_slide_set_link(s, 1, 1, 20000);
    CHECK(pf_slide_view(s, 20000) == PF_VIEW_PHOTO);
    pf_slide_free(s);

    /* 20p is a 10 s chip. The flag keeps auto-advance off after the chip hides.
       A photo change does not extend it. A wake re-arms it. Resume clears it. */
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_paused(s, 1);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_PHOTO);
    pf_slide_pause_show(s, 1000);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_PAUSED);
    CHECK(strcmp(pf_slide_screen(s, 1000), "20p-paused") == 0);
    CHECK(pf_slide_go(s, 2000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 2000) == PF_VIEW_PAUSED);
    CHECK(pf_slide_view(s, 10999) == PF_VIEW_PAUSED);
    CHECK(pf_slide_tick(s, 11000) == 1);
    CHECK(pf_slide_view(s, 11000) == PF_VIEW_PHOTO);
    CHECK(pf_slide_paused(s) == 1);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_tick(s, 20000) == 0);
    pf_slide_pause_wake(s, 20000);
    CHECK(pf_slide_view(s, 20000) == PF_VIEW_PAUSED);
    CHECK(pf_slide_view(s, 29999) == PF_VIEW_PAUSED);
    CHECK(pf_slide_tick(s, 30000) == 1);
    CHECK(pf_slide_view(s, 30000) == PF_VIEW_PHOTO);
    pf_slide_set_paused(s, 0);
    pf_slide_pause_wake(s, 30000);
    CHECK(pf_slide_view(s, 30000) == PF_VIEW_PHOTO);
    pf_slide_free(s);
}

static void test_one_step_queue(void) {
    pf_slide_t *s;

    /* The held step starts at the decode, with no extra wait. A repeat
       in the same direction adds nothing, so the land is one step, not two. */
    s = pf_slide_new(4);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 0, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_pending(s) == 1);
    CHECK(pf_slide_queued(s) == 0);
    CHECK(pf_slide_go(s, 10, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_queued(s) == 1);
    CHECK(pf_slide_go(s, 20, 1) == PF_TAP_DROPPED);
    CHECK(pf_slide_queued(s) == 1);
    CHECK(pf_slide_pending(s) == 1);
    pf_slide_decode_done(s, 30, 1, NULL, 20);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_pending(s) == 2);
    CHECK(pf_slide_queued(s) == 0);
    pf_slide_free(s);

    /* Instant: that held step commits in the same decode. */
    s = pf_slide_new(4);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 0, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_go(s, 10, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_go(s, 20, 1) == PF_TAP_DROPPED);
    pf_slide_set_instant(s, 1);
    pf_slide_decode_done(s, 30, 1, NULL, 20);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_pending(s) < 0);
    CHECK(pf_slide_queued(s) == 0);
    pf_slide_free(s);

    /* The other direction replaces the held step. Land, then previous. */
    s = pf_slide_new(4);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 0, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_go(s, 10, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_queued(s) == 1);
    CHECK(pf_slide_go(s, 20, -1) == PF_TAP_PREV);
    CHECK(pf_slide_queued(s) == -1);
    CHECK(pf_slide_pending(s) == 1);
    pf_slide_set_instant(s, 1);
    pf_slide_decode_done(s, 30, 1, NULL, 20);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_pending(s) < 0);
    CHECK(pf_slide_queued(s) == 0);
    pf_slide_free(s);

    /* Centre clears the queue. The manual decode still lands under the bar. */
    s = pf_slide_new(3);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_go(s, 1050, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_queued(s) == 1);
    CHECK(pf_slide_zone_tap(s, 1100, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_queued(s) == 0);
    CHECK(pf_slide_pending(s) == 1);
    pf_slide_decode_done(s, 1200, 1, NULL, 20);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_pending(s) < 0);
    CHECK(pf_slide_bar_up(s, 1200) == 1);
    CHECK(pf_slide_tick(s, 1200) == 0);
    CHECK(pf_slide_shown(s) == 1);
    pf_slide_free(s);

    /* Centre cancels only the automatic decode, and clears the held step. */
    s = pf_slide_new(3);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_tick(s, 11000) == 1);
    CHECK(pf_slide_pending(s) == 1);
    CHECK(pf_slide_go(s, 11100, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_queued(s) == 1);
    CHECK(pf_slide_zone_tap(s, 11500, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_pending(s) < 0);
    CHECK(pf_slide_queued(s) == 0);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_decode_done(s, 12000, 1, NULL, 20);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_tick(s, 12000) == 0);
    CHECK(pf_slide_queued(s) == 0);
    pf_slide_free(s);

    /* The interval does not enqueue behind a decode that is already in flight. */
    s = pf_slide_new(4);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_go(s, 10500, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_pending(s) == 1);
    CHECK(pf_slide_tick(s, 11000) == 0);
    CHECK(pf_slide_queued(s) == 0);
    CHECK(pf_slide_pending(s) == 1);
    pf_slide_free(s);

    /* A different side inside 400 ms is a real step. Reverse replaces. */
    s = pf_slide_new(4);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 0, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_zone_tap(s, 100, 1000, 10) == PF_TAP_NEXT);
    CHECK(pf_slide_queued(s) == 1);
    CHECK(pf_slide_last_zone_ms(s) == 100);
    CHECK(pf_slide_zone_tap(s, 499, 10, 10) == PF_TAP_PREV);
    CHECK(pf_slide_queued(s) == -1);
    CHECK(pf_slide_last_zone_ms(s) == 499);
    pf_slide_free(s);

    /* next-next inside 400 ms is two steps. */
    s = pf_slide_new(4);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_zone_tap(s, 1000, 1000, 10) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 1);
    CHECK(pf_slide_zone_tap(s, 1200, 1000, 10) == PF_TAP_NEXT);
    CHECK(pf_slide_shown(s) == 2);
    pf_slide_free(s);

    /* A duplicate report inside 80 ms is one step and does not move the window. */
    s = pf_slide_new(4);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_zone_tap(s, 1000, 1000, 10) == PF_TAP_NEXT);
    CHECK(pf_slide_pending(s) == 1);
    CHECK(pf_slide_zone_tap(s, 1040, 1000, 10) == PF_TAP_DROPPED);
    CHECK(pf_slide_queued(s) == 0);
    CHECK(pf_slide_last_zone_ms(s) == 1000);
    CHECK(pf_slide_zone_tap(s, 1080, 1000, 10) == PF_TAP_NEXT);
    CHECK(pf_slide_queued(s) == 1);
    pf_slide_free(s);

    /* Centre double-tap inside 400 ms toggles the bar once. */
    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_zone_tap(s, 5000, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_zone_tap(s, 5200, 640, 10) == PF_TAP_DROPPED);
    CHECK(pf_slide_bar_up(s, 5200) == 1);
    pf_slide_free(s);
}

/* Press held across the due tick. Previous is the discriminator:
   tap-only wraps to the last photo, tick-only steps forward, and
   tick-then-tap lands back on the start. App order is finger-down,
   tick while down, tap while contact is still 1, finger-up, tick. */
static void test_tap_replaces_due(void) {
    pf_slide_t *s;

    s = pf_slide_new(3);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_finger(s, 10900, 1);
    CHECK(pf_slide_tick(s, 11000) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_zone_tap(s, 11100, 10, 10) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 2);
    pf_slide_finger(s, 11100, 0);
    CHECK(pf_slide_tick(s, 11100) == 0);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_next_ms(s, 11100) == 10000);
    CHECK(pf_slide_tick(s, 21099) == 0);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_tick(s, 21100) == 1);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_free(s);

    /* Miss: the decode lands later. One photo change, and the next
       automatic change is one full interval after finger-up. */
    s = pf_slide_new(3);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 10);
    CHECK(pf_slide_tick(s, 1000) == 1);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_finger(s, 10900, 1);
    CHECK(pf_slide_tick(s, 11000) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_zone_tap(s, 11100, 10, 10) == PF_TAP_PREV);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_pending(s) == 2);
    pf_slide_finger(s, 11100, 0);
    CHECK(pf_slide_tick(s, 11100) == 0);
    CHECK(pf_slide_shown(s) == 0);
    CHECK(pf_slide_pending(s) == 2);
    pf_slide_decode_done(s, 13000, 1, NULL, 20);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_pending(s) < 0);
    CHECK(pf_slide_next_ms(s, 13000) == 8100);
    pf_slide_set_instant(s, 1);
    CHECK(pf_slide_tick(s, 21099) == 0);
    CHECK(pf_slide_shown(s) == 2);
    CHECK(pf_slide_tick(s, 21100) == 1);
    CHECK(pf_slide_shown(s) == 0);
    pf_slide_free(s);
}

static void test_overlay_windows(const char *dir) {
    char path[512];
    uint8_t *px = NULL;
    uint8_t *buf = NULL;
    size_t n = 0;
    int w = 0, h = 0, st = 0;
    int i;
    pf_slide_t *s;
    FILE *f;
    FILE *src;
    unsigned char junk[64];

    snprintf(path, sizeof path, "%s/soi-random.jpg", dir);
    f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        unsigned char soi[2] = {0xff, 0xd8};
        for (i = 0; i < 64; i++) junk[i] = (unsigned char)(i * 17 + 3);
        fwrite(soi, 1, 2, f);
        fwrite(junk, 1, sizeof junk, f);
        fclose(f);
        px = NULL;
        CHECK(pf_jpeg_decode_xrgb(path, 64, 64, &px, &w, &h, &st) != 0);
        free(px);
    }

    /* An unknown JFIF revision is a libjpeg warning. Decode fails it.
       A trailing byte is not read after EOI, so it does not warn. */
    src = fopen("out/test-photos/small.jpg", "rb");
    CHECK(src != NULL);
    if (src) {
        size_t k;
        int patched = 0;
        fseek(src, 0, SEEK_END);
        n = (size_t)ftell(src);
        fseek(src, 0, SEEK_SET);
        buf = (uint8_t *)malloc(n);
        CHECK(buf != NULL);
        if (buf && fread(buf, 1, n, src) == n) {
            for (k = 0; k + 6 < n; k++) {
                if (buf[k] == 'J' && buf[k + 1] == 'F' && buf[k + 2] == 'I' &&
                    buf[k + 3] == 'F' && buf[k + 4] == 0) {
                    buf[k + 5] = 2;
                    patched = 1;
                    break;
                }
            }
            CHECK(patched);
            px = NULL;
            CHECK(pf_jpeg_decode_xrgb_mem(buf, n, 64, 64, &px, &w, &h, &st) != 0);
            free(px);
            px = NULL;
            CHECK(pf_jpeg_size("out/test-photos/small.jpg", &w, &h) == 0);
        }
        free(buf);
        fclose(src);
    }

    /* Three failures inside an hour arm the chip. The next landed photo shows it. */
    s = pf_slide_new(5);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_go(s, 0, 1) == PF_TAP_NEXT);
    pf_slide_decode_done(s, 10, 0, "jpeg", 1);
    pf_slide_decode_done(s, 20, 0, "jpeg", 1);
    pf_slide_decode_done(s, 30, 0, "jpeg", 1);
    pf_slide_decode_done(s, 40, 1, NULL, 1);
    CHECK(pf_slide_view(s, 40) == PF_VIEW_FAIL);
    CHECK(strcmp(pf_slide_screen(s, 40), "20s-sync-problem") == 0);
    pf_slide_free(s);

    /* Pause from the bar: the chip starts when the bar hides, for 10 s. */
    s = pf_slide_new(2);
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_zone_tap(s, 0, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_button(s, 0, 0) == PF_TAP_PAUSE);
    CHECK(pf_slide_view(s, 0) == PF_VIEW_BAR);
    CHECK(pf_slide_view(s, 7999) == PF_VIEW_BAR);
    CHECK(pf_slide_tick(s, 8000) == 1);
    CHECK(pf_slide_view(s, 8000) == PF_VIEW_PAUSED);
    CHECK(pf_slide_view(s, 17999) == PF_VIEW_PAUSED);
    CHECK(pf_slide_tick(s, 18000) == 1);
    CHECK(pf_slide_view(s, 18000) == PF_VIEW_PHOTO);
    pf_slide_free(s);

    /* Bar up and a decode pending at least 300 ms is 20l-bar. */
    s = pf_slide_new(3);
    pf_slide_set_captions(s, 0);
    CHECK(pf_slide_zone_tap(s, 1000, 640, 10) == PF_TAP_BAR_SHOW);
    CHECK(pf_slide_go(s, 1100, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 1399) == PF_VIEW_BAR);
    CHECK(strcmp(pf_slide_screen(s, 1399), "20t-tap-controls") == 0);
    CHECK(pf_slide_loading(s, 1400) == 1);
    CHECK(pf_slide_view(s, 1400) == PF_VIEW_BAR);
    CHECK(strcmp(pf_slide_screen(s, 1400), "20l-bar") == 0);
    pf_slide_free(s);
}

static int wrap_app1(int orient, const char *dt, uint8_t *jpeg, size_t cap, size_t *n) {
    uint8_t app[160];
    size_t app_n = 0;
    if (pf_exif_app1(orient, dt, app, sizeof app, &app_n) != 0) return -1;
    if (app_n + 4 > cap) return -1;
    jpeg[0] = 0xff;
    jpeg[1] = 0xd8;
    memcpy(jpeg + 2, app, app_n);
    jpeg[2 + app_n] = 0xff;
    jpeg[3 + app_n] = 0xd9;
    *n = app_n + 4;
    return 0;
}

static void test_exif_orient(void) {
    int o;
    uint8_t jpeg[256];
    size_t n = 0;
    char when[32];
    int orient = 0;
    static const uint8_t bare[] = {
        0xff, 0xd8, 0xff, 0xe1, 0x00, 0x16,
        'E', 'x', 'i', 'f', 0, 0,
        'I', 'I', 42, 0, 8, 0, 0, 0,
        0, 0, 0, 0, 0, 0,
        0xff, 0xd9
    };
    static const uint8_t garbage[] = { 1, 2, 3, 4 };
    for (o = 1; o <= 8; o++) {
        CHECK(wrap_app1(o, "2024:07:04 12:00:00", jpeg, sizeof jpeg, &n) == 0);
        CHECK(pf_exif_read(jpeg, n, &orient, when, sizeof when) == 0);
        CHECK(orient == o);
    }
    CHECK(wrap_app1(0, "2024:07:04 12:00:00", jpeg, sizeof jpeg, &n) == 0);
    CHECK(pf_exif_read(jpeg, n, &orient, when, sizeof when) == 0);
    CHECK(orient == 1);
    CHECK(wrap_app1(9, "2024:07:04 12:00:00", jpeg, sizeof jpeg, &n) == 0);
    CHECK(pf_exif_read(jpeg, n, &orient, when, sizeof when) == 0);
    CHECK(orient == 1);
    CHECK(pf_exif_read(bare, sizeof bare, &orient, when, sizeof when) == 0);
    CHECK(orient == 1);
    CHECK(pf_exif_read(garbage, sizeof garbage, &orient, when, sizeof when) == -1);
}

static void test_jpeg_panel_pixel(const char *dir) {
    char path[512];
    uint8_t *rgb;
    uint8_t *xrgb = NULL;
    uint8_t *panel = NULL;
    int w = 0, h = 0, stride = 0;
    int i;
    const uint8_t *px;
    const uint8_t *outside;
    snprintf(path, sizeof path, "%s/solid.jpg", dir);
    rgb = (uint8_t *)malloc(100u * 50u * 3u);
    CHECK(rgb != NULL);
    if (!rgb) return;
    for (i = 0; i < 100 * 50; i++) {
        rgb[i * 3] = 255;
        rgb[i * 3 + 1] = 0;
        rgb[i * 3 + 2] = 0;
    }
    CHECK(pf_jpeg_encode_rgb(path, rgb, 100, 50, 95) == 0);
    CHECK(pf_jpeg_decode_xrgb(path, 1280, 800, &xrgb, &w, &h, &stride) == 0);
    CHECK(w == 100 && h == 50 && stride >= 400);
    panel = (uint8_t *)calloc(1280u, 800u * 4u);
    CHECK(panel != NULL);
    if (xrgb && panel && w == 100 && h == 50) {
        CHECK(pf_panel_place(xrgb, w, h, stride, 0, panel, 800 * 4) == 1);
        /* 100x50 centred in 1280x800 starts at logical (590, 375).
           The 270 map stores that pixel at panel (424, 590). */
        px = panel + (size_t)590 * (size_t)(800 * 4) + (size_t)424 * 4u;
        CHECK(px[2] >= 225 && px[0] <= 30 && px[1] <= 30 && px[3] == 0xff);
        outside = panel + (size_t)589 * (size_t)(800 * 4) + (size_t)424 * 4u;
        CHECK(outside[0] == 0 && outside[1] == 0 && outside[2] == 0 && outside[3] == 0);
        CHECK(panel[0] == 0 && panel[1] == 0 && panel[2] == 0 && panel[3] == 0);
    }
    free(rgb);
    free(xrgb);
    free(panel);
}

void test_task2(int *n, int *fail) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-task2-XXXXXX") != 0) dir[0] = 0;
    g_n = n;
    g_fail = fail;
    if (!mkdtemp(dir)) {
        perror("mkdtemp");
        (*fail)++;
        return;
    }
    test_trace_flag();
    test_interval_steps();
    test_clock_fmt();
    test_chip_windows();
    test_zones();
    test_slide_policy();
    test_one_step_queue();
    test_tap_replaces_due();
    test_overlay_windows(dir);
    test_device7();
    test_mt_seed();
    test_bar_finger();
    test_gesture_hold();
    test_mt();
    test_prescale(dir);
    test_exif_orient();
    test_jpeg_panel_pixel(dir);
    test_worker(dir);
    test_backlight(dir);
}
