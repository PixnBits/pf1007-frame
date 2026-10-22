#define _POSIX_C_SOURCE 200809L
#include "boot.h"

#include "config.h"
#include "input.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_px(uint8_t *p, uint8_t b, uint8_t g, uint8_t r) {
    p[0] = b;
    p[1] = g;
    p[2] = r;
    p[3] = 0;
}

static void fill_bg(uint8_t *dst, int stride) {
    int y, x;
    for (y = 0; y < 1280; y++) {
        uint8_t *row = dst + (size_t)y * (size_t)stride;
        for (x = 0; x < 800; x++) put_px(row + (size_t)x * 4u, 33, 27, 22);
    }
}

static void bar(uint8_t *dst, int stride, int x, int y, int w, int h,
                uint8_t b, uint8_t g, uint8_t r) {
    int yy, xx;
    for (yy = 0; yy < h; yy++) {
        uint8_t *row = dst + (size_t)(y + yy) * (size_t)stride + (size_t)x * 4u;
        for (xx = 0; xx < w; xx++) put_px(row + (size_t)xx * 4u, b, g, r);
    }
}

int pf_b0_paint(uint8_t *dst, int stride) {
    if (!dst || stride < 800 * 4) return -1;
    fill_bg(dst, stride);
    /* Outer 192x192 stroke 12 at panel (304, 544), #96A3AF. */
    bar(dst, stride, 304, 544, 192, 12, 175, 163, 150);
    bar(dst, stride, 304, 724, 192, 12, 175, 163, 150);
    bar(dst, stride, 304, 556, 12, 168, 175, 163, 150);
    bar(dst, stride, 484, 556, 12, 168, 175, 163, 150);
    /* Inner 104x104 stroke 8, inset 44, #8EC3E8. */
    bar(dst, stride, 348, 588, 104, 8, 232, 195, 142);
    bar(dst, stride, 348, 684, 104, 8, 232, 195, 142);
    bar(dst, stride, 348, 596, 8, 88, 232, 195, 142);
    bar(dst, stride, 444, 596, 8, 88, 232, 195, 142);
    return 0;
}

int pf_quick_step(int upgrade_available, int prev_count, int64_t prev_ms,
                  int64_t now_ms, int *out_count, int64_t *out_ms) {
    int count;
    if (upgrade_available) {
        if (out_count) *out_count = prev_count;
        if (out_ms) *out_ms = prev_ms;
        return 0;
    }
    if (prev_ms < 0 || now_ms < prev_ms || now_ms - prev_ms > 30000)
        count = 1;
    else
        count = prev_count + 1;
    if (count < 1) count = 1;
    if (out_count) *out_count = count;
    if (out_ms) *out_ms = now_ms;
    return count >= 3;
}

static void parse_quick(int *count, int64_t *ms) {
    char buf[160];
    char *line;
    char *save = NULL;
    *count = 0;
    *ms = -1;
    if (pf_config_read("ui/quick_restarts", buf, sizeof buf, NULL) != 0) return;
    line = strtok_r(buf, "\n", &save);
    while (line) {
        if (strncmp(line, "count=", 6) == 0) *count = atoi(line + 6);
        else if (strncmp(line, "splash_ms=", 10) == 0) *ms = (int64_t)atoll(line + 10);
        line = strtok_r(NULL, "\n", &save);
    }
}

static void write_quick(int count, int64_t ms) {
    char buf[80];
    int n = snprintf(buf, sizeof buf, "count=%d\nsplash_ms=%lld\n", count, (long long)ms);
    if (n > 0) pf_config_write("ui/quick_restarts", buf, (size_t)n, 0);
}

int pf_boot_upgrade_available(void) {
    char buf[32];
    if (pf_config_read("ui/upgrade_available", buf, sizeof buf, NULL) != 0) return 0;
    return atoi(buf) != 0;
}

int pf_boot_quick_begin(int upgrade_available, int64_t now_ms) {
    int prev = 0;
    int out_c = 0;
    int64_t prev_ms = -1;
    int64_t out_ms = -1;
    int rec;
    parse_quick(&prev, &prev_ms);
    rec = pf_quick_step(upgrade_available, prev, prev_ms, now_ms, &out_c, &out_ms);
    if (!upgrade_available) write_quick(out_c, out_ms);
    return rec;
}

void pf_boot_quick_clear(void) { write_quick(0, -1); }

int pf_boot_quick_clear_due(int armed, int already_cleared, int64_t boot_ms) {
    return armed && !already_cleared && boot_ms >= 30000;
}

const char *pf_boot_landing(int recovery, int setup_done, int have_photos) {
    if (recovery) return "11-recovery-confirm";
    if (setup_done && have_photos) return "20-slideshow";
    if (setup_done) return "20e-no-photos-yet";
    return "01-welcome";
}

struct pf_splash {
    int64_t t0;
    int began;
    int load_done;
    int boothold;
    pf_splash_phase_t phase;
    pf_hold_t *hold;
};

pf_splash_t *pf_splash_new(void) {
    pf_splash_t *s = (pf_splash_t *)calloc(1, sizeof *s);
    if (!s) return NULL;
    /* Huge move threshold: the hold is anywhere, so travel does not cancel.
       A third contact still cancels inside the hold helper. */
    s->hold = pf_hold_new(10000, 150, 100000);
    s->phase = PF_SPLASH_B0;
    return s;
}

void pf_splash_free(pf_splash_t *s) {
    if (!s) return;
    pf_hold_free(s->hold);
    free(s);
}

void pf_splash_begin(pf_splash_t *s, int64_t t_mono) {
    if (!s) return;
    s->t0 = t_mono;
    s->began = 1;
    s->load_done = 0;
    s->boothold = 0;
    s->phase = PF_SPLASH_B0;
    if (s->hold) pf_hold_reset(s->hold);
}

void pf_splash_set_boothold(pf_splash_t *s, int on) {
    if (!s) return;
    s->boothold = on ? 1 : 0;
}

void pf_splash_fingers(pf_splash_t *s, int64_t t_mono, int id, int x, int y, int down) {
    if (!s || !s->began || !s->hold) return;
    if (s->phase == PF_SPLASH_DONE || s->phase == PF_SPLASH_RECOVERY) return;
    pf_hold_event(s->hold, t_mono, id, x, y, down);
}

static pf_splash_phase_t face(const pf_splash_t *s, int64_t t_mono, int64_t t_boot) {
    if (t_boot >= 18000) return PF_SPLASH_B2;
    if (t_mono >= s->t0 + 1000) return PF_SPLASH_B1;
    return PF_SPLASH_B0;
}

void pf_splash_tick(pf_splash_t *s, int64_t t_mono, int64_t t_boot, int load_done) {
    if (!s || !s->began) return;
    if (s->phase == PF_SPLASH_DONE || s->phase == PF_SPLASH_RECOVERY) return;
    if (load_done) s->load_done = 1;
    if (s->hold) {
        if (pf_hold_poll(s->hold, t_mono) == PF_HOLD_DONE) {
            s->phase = PF_SPLASH_RECOVERY;
            return;
        }
        if (pf_hold_is_active(s->hold) && t_mono - s->t0 >= 15000)
            pf_hold_reset(s->hold);
    }
    if (s->hold && pf_hold_is_active(s->hold)) {
        s->phase = face(s, t_mono, t_boot);
        return;
    }
    /* Past the logo second, stay on B1 even when boot time would show B2. */
    if (s->boothold) {
        s->phase = face(s, t_mono, t_boot);
        if (t_mono >= s->t0 + 1000) s->phase = PF_SPLASH_B1;
        return;
    }
    if (s->load_done) {
        s->phase = PF_SPLASH_DONE;
        return;
    }
    s->phase = face(s, t_mono, t_boot);
}

pf_splash_phase_t pf_splash_phase(const pf_splash_t *s) {
    return s ? s->phase : PF_SPLASH_B0;
}

const char *pf_splash_screen(const pf_splash_t *s) {
    if (!s) return "B0-boot-image";
    if (s->phase == PF_SPLASH_B1) return "B1-ui-starting";
    if (s->phase == PF_SPLASH_B2) return "B2-still-starting";
    if (s->phase == PF_SPLASH_B0) return "B0-boot-image";
    return NULL;
}

static uint32_t splash_sooner(uint32_t wait, int64_t when, int64_t now) {
    uint32_t d;
    if (when <= now) return 0;
    if (when - now > (int64_t)UINT32_MAX) return wait;
    d = (uint32_t)(when - now);
    if (wait == UINT32_MAX || d < wait) return d;
    return wait;
}

uint32_t pf_splash_next_ms(const pf_splash_t *s, int64_t t_mono, int64_t t_boot) {
    uint32_t w = UINT32_MAX;
    if (!s || !s->began) return w;
    if (s->phase == PF_SPLASH_DONE || s->phase == PF_SPLASH_RECOVERY) return w;
    if (s->hold && pf_hold_is_active(s->hold)) {
        w = splash_sooner(w, s->t0 + 15000, t_mono);
        w = splash_sooner(w, pf_hold_t0(s->hold) + 10000, t_mono);
        if (w > 50) w = 50;
        return w;
    }
    if (s->boothold) {
        if (t_mono < s->t0 + 1000) w = splash_sooner(w, s->t0 + 1000, t_mono);
        return w;
    }
    if (!s->load_done) {
        w = splash_sooner(w, s->t0 + 1000, t_mono);
        w = splash_sooner(w, 18000, t_boot);
    }
    return w;
}

int pf_splash_hold_live(const pf_splash_t *s) {
    return s && s->hold && pf_hold_is_active(s->hold);
}

void pf_splash_hold_geom(const pf_splash_t *s, int64_t now, int screen_w, int screen_h,
                         int *x, int *y, int *fill) {
    int cx = 0, cy = 0;
    int64_t t0;
    int64_t elapsed;
    if (x) *x = 0;
    if (y) *y = 0;
    if (fill) *fill = 0;
    if (!pf_splash_hold_live(s)) return;
    pf_hold_centroid(s->hold, &cx, &cy);
    if (x) *x = pf_hold_panel_x(screen_w);
    if (y) *y = pf_hold_panel_y(cy, screen_h);
    t0 = pf_hold_t0(s->hold);
    elapsed = now - t0;
    if (elapsed < 0) elapsed = 0;
    if (fill) *fill = pf_hold_fill_px(536, elapsed, 10000);
}
