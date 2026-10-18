#define _POSIX_C_SOURCE 200809L
#include "lvgl.h"
#include "pngwrite.h"
#include "render.h"
#include "shot.h"
#include "app.h"
#include "screen_names.h"
#include "type.h"
#include "boot.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static uint8_t *g_px;
static int g_stride;
static lv_display_t *g_disp;
static int g_w, g_h;

static uint32_t tick_cb(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000));
}

static uint32_t match_tick(void) { return 1; }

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

static void drop_old(lv_obj_t *old) {
    if (old && old != lv_screen_active()) lv_obj_delete(old);
}

static int render_theme(int night) {
    int pass, i;
    const char *root = night ? "out/screens" : "out/screens-day";
    pf_render_opts_t opt;
    char dir[256];
    pf_shot_opts(&opt, night);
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
            drop_old(old);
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
            drop_old(old);
            snprintf(path, sizeof path, "%s/%dx%d/kit.png", root, w, h);
            if (shoot(path, w, h) != 0) return 1;
        }
        if (night) {
            const pf_layout_t *base = pf_layout_get("03-wifi-password", pass);
            int review;
            if (!base) return 1;
            for (review = 1; review <= 2; review++) {
                char path[320];
                lv_obj_t *old;
                pf_render_opts_t case_opt;
                if (ensure(base->w, base->h) != 0) return 1;
                old = lv_screen_active();
                pf_shot_opts(&case_opt, 1);
                case_opt.review_case = review;
                if (review == 2) case_opt.shift_filled = 1;
                pf_render_layout(base, &case_opt);
                drop_old(old);
                snprintf(path, sizeof path, "%s/%dx%d/03-wifi-password-%s.png",
                         root, base->w, base->h, review == 1 ? "upper" : "caps");
                if (shoot(path, base->w, base->h) != 0) return 1;
            }
        }
    }
    return 0;
}

static void grab(uint8_t *dst) {
    int y;
    for (y = 0; y < 800; y++)
        memcpy(dst + (size_t)y * 1280u * 4u, g_px + (size_t)y * (size_t)g_stride, 1280u * 4u);
}

static int rows_differ(const uint8_t *a, const uint8_t *b, const char *name) {
    int y, x;
    for (y = 0; y < 800; y++) {
        const uint8_t *ra = a + (size_t)y * 1280u * 4u;
        const uint8_t *rb = b + (size_t)y * 1280u * 4u;
        if (memcmp(ra, rb, 1280u * 4u) == 0) continue;
        for (x = 0; x < 1280 * 4; x++) {
            if (ra[x] == rb[x]) continue;
            fprintf(stderr, "mismatch %s pixel %d,%d byte %d shot %u screen %u\n",
                    name, x / 4, y, x % 4, ra[x], rb[x]);
            return 1;
        }
    }
    return 0;
}

static int match_alias(const char *alias, int review, uint8_t *shot, uint8_t *live) {
    const pf_layout_t *L = pf_layout_get("03-wifi-password", 0);
    pf_render_opts_t opt;
    lv_obj_t *old;
    if (!L) return 1;
    memset(g_px, 0, (size_t)g_stride * 800u);
    old = lv_screen_active();
    pf_shot_opts(&opt, 1);
    opt.review_case = review;
    if (review == 2) opt.shift_filled = 1;
    pf_render_layout(L, &opt);
    drop_old(old);
    grab(shot);
    memset(g_px, 0, (size_t)g_stride * 800u);
    old = lv_screen_active();
    pf_app_jump(alias);
    pf_app_render();
    drop_old(old);
    grab(live);
    return rows_differ(shot, live, alias);
}

/* Every landscape --screen framebuffer against the screenshot renderer. */
static int match_screens(void) {
    char dir[] = "/tmp/pf1007-match-XXXXXX";
    uint8_t *shot;
    uint8_t *live;
    int i, n;
    if (!mkdtemp(dir)) {
        perror("mkdtemp");
        return 1;
    }
    if (ensure(1280, 800) != 0 || g_stride < 1280 * 4) return 1;
    if (pf_type_self_test() != 0) return 1;
    shot = (uint8_t *)malloc(1280u * 800u * 4u);
    live = (uint8_t *)malloc(1280u * 800u * 4u);
    if (!shot || !live) return 1;
    pf_app_init(dir, NULL);
    n = pf_screen_count();
    for (i = 0; i < n; i++) {
        const char *name = pf_screen_name(i);
        const pf_layout_t *L = pf_layout_get(name, 0);
        pf_render_opts_t opt;
        lv_obj_t *old;
        if (!L || L->w != 1280 || L->h != 800) {
            fprintf(stderr, "match missing landscape %s\n", name);
            return 1;
        }
        memset(g_px, 0, (size_t)g_stride * 800u);
        old = lv_screen_active();
        pf_shot_opts(&opt, 1);
        pf_render_layout(L, &opt);
        drop_old(old);
        grab(shot);
        memset(g_px, 0, (size_t)g_stride * 800u);
        old = lv_screen_active();
        pf_app_jump(name);
        pf_app_render();
        drop_old(old);
        grab(live);
        if (rows_differ(shot, live, name)) return 1;
    }
    if (match_alias("03-wifi-password-upper", 1, shot, live) != 0) return 1;
    if (match_alias("03-wifi-password-caps", 2, shot, live) != 0) return 1;
    /* Portrait B0 and landscape B0 rotated 270 must match the panel raster in RGB.
       LVGL stores 0xFF in the unused XRGB byte; the splash and pf_b0_paint store 0. */
    {
        uint8_t *ref = (uint8_t *)malloc(800u * 1280u * 4u);
        const pf_layout_t *b0p = pf_layout_get("B0-boot-image", 1);
        const pf_layout_t *b0l = pf_layout_get("B0-boot-image", 0);
        pf_render_opts_t opt;
        lv_obj_t *old;
        int x, y;
        if (!ref || !b0p || !b0l || pf_b0_paint(ref, 3200) != 0) return 1;
        if (ensure(800, 1280) != 0) return 1;
        old = lv_screen_active();
        pf_shot_opts(&opt, 1);
        pf_render_layout(b0p, &opt);
        drop_old(old);
        for (y = 0; y < 1280; y++) {
            const uint8_t *a = g_px + (size_t)y * (size_t)g_stride;
            const uint8_t *b = ref + (size_t)y * 3200u;
            for (x = 0; x < 800; x++) {
                const uint8_t *pa = a + (size_t)x * 4u;
                const uint8_t *pb = b + (size_t)x * 4u;
                if (pa[0] == pb[0] && pa[1] == pb[1] && pa[2] == pb[2]) continue;
                fprintf(stderr, "B0 portrait RGB mismatch at %d,%d\n", x, y);
                free(ref);
                return 1;
            }
        }
        if (ensure(1280, 800) != 0) {
            free(ref);
            return 1;
        }
        old = lv_screen_active();
        pf_render_layout(b0l, &opt);
        drop_old(old);
        /* Same map as lv_draw rotate270: panel (799 - ly, lx). */
        for (y = 0; y < 800; y++) {
            const uint8_t *row = g_px + (size_t)y * (size_t)g_stride;
            for (x = 0; x < 1280; x++) {
                int px = 799 - y;
                int py = x;
                const uint8_t *pa = row + (size_t)x * 4u;
                const uint8_t *pb = ref + ((size_t)py * 800u + (size_t)px) * 4u;
                if (pa[0] == pb[0] && pa[1] == pb[1] && pa[2] == pb[2]) continue;
                fprintf(stderr, "B0 landscape RGB mismatch at logical %d,%d\n", x, y);
                free(ref);
                return 1;
            }
        }
        free(ref);
    }
    printf("match %d\n", n);
    free(shot);
    free(live);
    return 0;
}

int main(int argc, char **argv) {
    lv_init();
    if (pf_shot_prepare() != 0) return 1;
    if (argc > 1 && strcmp(argv[1], "--match") == 0) {
        lv_tick_set_cb(match_tick);
        return match_screens();
    }
    lv_tick_set_cb(tick_cb);
    if (render_theme(1) != 0) return 1;
    if (render_theme(0) != 0) return 1;
    return 0;
}
