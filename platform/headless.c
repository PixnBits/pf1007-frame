#define _POSIX_C_SOURCE 200809L
#include "lvgl.h"
#include "pngwrite.h"
#include "render.h"
#include "decoder.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static uint8_t *g_px;
static int g_stride;
static lv_display_t *g_disp;
static int g_w, g_h;

static uint8_t *g_photo[3][2];
static int g_pw[3][2], g_ph[3][2], g_ps[3][2];

static void load_one(int which, int portrait, const char *path, int max_w, int max_h) {
    uint8_t *px = NULL;
    int w = 0, h = 0, st = 0;
    if (pf_jpeg_decode_xrgb(path, max_w, max_h, &px, &w, &h, &st) != 0) return;
    g_photo[which][portrait] = px;
    g_pw[which][portrait] = w;
    g_ph[which][portrait] = h;
    g_ps[which][portrait] = st;
}

static void load_photos(void) {
    const char *letter = "ABC";
    int i;
    for (i = 0; i < 3; i++) {
        char path[256];
        snprintf(path, sizeof path, "out/screen-photos/%c.land.jpg", letter[i]);
        load_one(i, 0, path, 1280, 800);
        snprintf(path, sizeof path, "out/screen-photos/%c.port.jpg", letter[i]);
        load_one(i, 1, path, 800, 1280);
    }
}

static int photo_cb(const pf_el_t *el, int portrait, pf_photo_frame_t *out, void *ud) {
    int i;
    (void)ud;
    if (!el || !out) return -1;
    i = (int)el->placeholder - 1;
    if (i < 0 || i > 2 || !g_photo[i][portrait ? 1 : 0]) return -1;
    portrait = portrait ? 1 : 0;
    out->px = g_photo[i][portrait];
    out->w = g_pw[i][portrait];
    out->h = g_ph[i][portrait];
    out->stride = g_ps[i][portrait];
    return 0;
}

static uint32_t tick_cb(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000));
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    (void)area;
    (void)px_map;
    lv_display_flush_ready(disp);
}

static void mkdir_p(const char *path) {
    char tmp[512];
    size_t i, n;
    snprintf(tmp, sizeof tmp, "%s", path);
    n = strlen(tmp);
    for (i = 1; i < n; i++) {
        if (tmp[i] != '/') continue;
        tmp[i] = 0;
        mkdir(tmp, 0755);
        tmp[i] = '/';
    }
    mkdir(tmp, 0755);
}

static int ensure(int w, int h) {
    size_t sz;
    if (g_disp && g_w == w && g_h == h) return 0;
    if (g_disp) {
        lv_display_delete(g_disp);
        free(g_px);
        g_disp = NULL;
        g_px = NULL;
    }
    g_disp = lv_display_create(w, h);
    if (!g_disp) return -1;
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_XRGB8888);
    g_stride = (int)lv_draw_buf_width_to_stride((uint32_t)w, LV_COLOR_FORMAT_XRGB8888);
    sz = (size_t)g_stride * (size_t)h;
    if (posix_memalign((void **)&g_px, 64, sz) != 0) return -1;
    memset(g_px, 0, sz);
    lv_display_set_buffers(g_disp, g_px, NULL, (uint32_t)sz, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(g_disp, flush_cb);
    g_w = w;
    g_h = h;
    return 0;
}

static int shoot(const char *path, int w, int h) {
    if (pf_png_write_xrgb(path, g_px, w, h, g_stride) != 0) {
        fprintf(stderr, "png failed %s\n", path);
        return -1;
    }
    printf("wrote %s\n", path);
    return 0;
}

static int render_theme(int night) {
    int pass, i;
    const char *root = night ? "out/screens" : "out/screens-day";
    pf_render_opts_t opt;
    char dir[256];
    memset(&opt, 0, sizeof opt);
    opt.night = night;
    opt.photo_for = photo_cb;
    opt.draw_touch = 1;
    snprintf(dir, sizeof dir, "%s/1280x800", root);
    mkdir_p(dir);
    snprintf(dir, sizeof dir, "%s/800x1280", root);
    mkdir_p(dir);
    for (pass = 0; pass < 2; pass++) {
        for (i = 0; i < pf_layout_count(); i++) {
            const pf_layout_t *L = pf_layout_at(i);
            char path[320];
            lv_obj_t *old;
            if (!L || (int)L->portrait != pass) continue;
            if (ensure(L->w, L->h) != 0) return 1;
            old = lv_screen_active();
            pf_render_layout(L, &opt);
            if (old && old != lv_screen_active()) lv_obj_delete(old);
            snprintf(path, sizeof path, "%s/%dx%d/%s.png", root, L->w, L->h, pf_str(L->id));
            if (shoot(path, L->w, L->h) != 0) return 1;
        }
        {
            int w = pass ? 800 : 1280;
            int h = pass ? 1280 : 800;
            char path[320];
            lv_obj_t *old;
            if (ensure(w, h) != 0) return 1;
            old = lv_screen_active();
            pf_render_kit(w, h);
            if (old && old != lv_screen_active()) lv_obj_delete(old);
            snprintf(path, sizeof path, "%s/%dx%d/kit.png", root, w, h);
            if (shoot(path, w, h) != 0) return 1;
        }
    }
    return 0;
}

int main(void) {
    lv_init();
    lv_tick_set_cb(tick_cb);
    load_photos();
    if (render_theme(1) != 0) return 1;
    if (render_theme(0) != 0) return 1;
    return 0;
}
