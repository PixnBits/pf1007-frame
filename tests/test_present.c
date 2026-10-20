#include "lvgl.h"
#include "fb_present.h"
#include "render.h"
#include "rotate270.h"
#include "shot.h"
#include "boot.h"
#include "input.h"
#include "show.h"
#include "panel.h"
#include "slide.h"
#include "room_chip.h"
#include "fonts.h"
#include "type.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static lv_display_t *g_disp;
static uint8_t *g_buf;
static uint8_t *g_fb;
static int g_fb_w, g_fb_h, g_fb_stride;
static uint32_t g_tick = 10000;
static lv_area_t g_areas[64];
static int g_n;
static int g_overflow;

static uint32_t tick_cb(void) { return g_tick; }

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
    if (area && g_n < 64) g_areas[g_n++] = *area;
    else g_overflow = 1;
    if (g_fb && area && px)
        pf_present_logical(disp, area, px, g_fb, g_fb_w, g_fb_h, g_fb_stride);
    lv_display_flush_ready(disp);
}

static void close_disp(void) {
    if (g_disp) {
        pf_render_blank(16, 16);
        lv_display_delete(g_disp);
        g_disp = NULL;
    }
    free(g_buf);
    g_buf = NULL;
    free(g_fb);
    g_fb = NULL;
}

static int open_disp(int phys_w, int phys_h, lv_display_rotation_t rot, int with_fb) {
    uint32_t stride;
    uint32_t sz;
    close_disp();
    g_disp = lv_display_create(phys_w, phys_h);
    if (!g_disp) return -1;
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_XRGB8888);
    stride = lv_draw_buf_width_to_stride((uint32_t)phys_w, LV_COLOR_FORMAT_XRGB8888);
    sz = stride * (uint32_t)phys_h;
    if (posix_memalign((void **)&g_buf, 64, sz) != 0) return -1;
    memset(g_buf, 0, sz);
    lv_display_set_buffers(g_disp, g_buf, NULL, sz, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(g_disp, flush_cb);
    if (rot != LV_DISPLAY_ROTATION_0) lv_display_set_rotation(g_disp, rot);
    if (with_fb) {
        if (rot == LV_DISPLAY_ROTATION_0) {
            g_fb_w = (int)lv_display_get_horizontal_resolution(g_disp);
            g_fb_h = (int)lv_display_get_vertical_resolution(g_disp);
        } else {
            g_fb_w = phys_w;
            g_fb_h = phys_h;
        }
        g_fb_stride = g_fb_w * 4;
        g_fb = (uint8_t *)calloc((size_t)g_fb_h, (size_t)g_fb_stride);
        if (!g_fb) return -1;
    }
    g_n = 0;
    g_overflow = 0;
    lv_refr_now(NULL);
    g_n = 0;
    g_overflow = 0;
    return 0;
}

static int log_w(void) { return (int)lv_display_get_horizontal_resolution(g_disp); }
static int log_h(void) { return (int)lv_display_get_vertical_resolution(g_disp); }

static int is_full(const lv_area_t *a) {
    return a->x1 == 0 && a->y1 == 0 && a->x2 == log_w() - 1 && a->y2 == log_h() - 1;
}

static int begin_render(const pf_layout_t *L, const pf_render_opts_t *opt) {
    lv_obj_t *old;
    lv_area_t saved[64];
    int n, i;
    if (!L || !g_disp) return -1;
    old = lv_screen_active();
    g_n = 0;
    g_overflow = 0;
    pf_render_layout(L, opt);
    if (g_overflow) return -1;
    n = g_n;
    for (i = 0; i < n; i++) saved[i] = g_areas[i];
    if (old && old != lv_screen_active()) lv_obj_delete(old);
    g_n = 0;
    g_overflow = 0;
    lv_refr_now(NULL);
    g_n = n;
    g_overflow = 0;
    for (i = 0; i < n; i++) g_areas[i] = saved[i];
    return n;
}

static int rgb_at(const uint8_t *fb, int stride, int x, int y, int b, int g, int r) {
    const uint8_t *p = fb + (size_t)y * (size_t)stride + (size_t)x * 4u;
    return p[0] == (uint8_t)b && p[1] == (uint8_t)g && p[2] == (uint8_t)r;
}

static void put_px(uint8_t *src, uint32_t stride, int x, int y, int b, int g, int r) {
    uint8_t *p = src + (size_t)y * stride + (size_t)x * 4u;
    p[0] = (uint8_t)b;
    p[1] = (uint8_t)g;
    p[2] = (uint8_t)r;
    p[3] = 0xff;
}

static int corners(void) {
    uint8_t *panel;
    uint8_t *src;
    uint32_t stride;
    lv_area_t a;
    panel = (uint8_t *)calloc(800u * 1280u, 4u);
    stride = lv_draw_buf_width_to_stride(32, LV_COLOR_FORMAT_XRGB8888);
    src = (uint8_t *)calloc((size_t)stride, 32u);
    if (!panel || !src) {
        free(panel);
        free(src);
        return -1;
    }
    src[0] = 0x11;
    src[1] = 0x22;
    src[2] = 0x33;
    src[3] = 0x44;
    a.x1 = 10;
    a.y1 = 20;
    a.x2 = 10;
    a.y2 = 20;
    if (pf_present_logical(g_disp, &a, src, panel, 800, 1280, 3200) != 0 ||
        !rgb_at(panel, 3200, 779, 10, 0x11, 0x22, 0x33)) {
        fprintf(stderr, "present rot270 1x1 missed panel 779,10\n");
        free(panel);
        free(src);
        return -1;
    }
    memset(panel, 0, 800u * 1280u * 4u);
    memset(src, 0, (size_t)stride * 32u);
    put_px(src, stride, 0, 0, 1, 0, 0);
    put_px(src, stride, 31, 0, 2, 0, 0);
    put_px(src, stride, 0, 31, 3, 0, 0);
    put_px(src, stride, 31, 31, 4, 0, 0);
    a.x1 = 100;
    a.y1 = 200;
    a.x2 = 131;
    a.y2 = 231;
    if (pf_present_logical(g_disp, &a, src, panel, 800, 1280, 3200) != 0 ||
        !rgb_at(panel, 3200, 599, 100, 1, 0, 0) ||
        !rgb_at(panel, 3200, 599, 131, 2, 0, 0) ||
        !rgb_at(panel, 3200, 568, 100, 3, 0, 0) ||
        !rgb_at(panel, 3200, 568, 131, 4, 0, 0)) {
        fprintf(stderr, "present rot270 32x32 corners missed\n");
        free(panel);
        free(src);
        return -1;
    }
    free(panel);
    free(src);
    return 0;
}

static int partial_rot_pixel(void) {
    uint8_t *src;
    uint32_t stride;
    lv_area_t a;
    if (!g_disp || !g_fb) return -1;
    stride = lv_draw_buf_width_to_stride(2, LV_COLOR_FORMAT_XRGB8888);
    src = (uint8_t *)calloc((size_t)stride, 2u);
    if (!src) return -1;
    put_px(src, stride, 0, 0, 1, 2, 3);
    put_px(src, stride, 1, 1, 4, 5, 6);
    memset(g_fb, 0x5a, (size_t)g_fb_h * (size_t)g_fb_stride);
    a.x1 = 10;
    a.y1 = 20;
    a.x2 = 11;
    a.y2 = 21;
    if (pf_present_logical(g_disp, &a, src, g_fb, g_fb_w, g_fb_h, g_fb_stride) != 0 ||
        !rgb_at(g_fb, g_fb_stride, 779, 10, 1, 2, 3) ||
        !rgb_at(g_fb, g_fb_stride, 778, 11, 4, 5, 6) ||
        g_fb[0] != 0x5a) {
        fprintf(stderr, "partial rot 2x2 missed\n");
        free(src);
        return -1;
    }
    free(src);
    printf("partial rot ok\n");
    return 0;
}

static int b0_present(void) {
    const pf_layout_t *L = pf_layout_get("B0-boot-image", 0);
    pf_render_opts_t opt;
    uint8_t *ref;
    int x, y, n;
    ref = (uint8_t *)malloc(800u * 1280u * 4u);
    if (!ref || !L || !g_fb || pf_b0_paint(ref, 3200) != 0) {
        free(ref);
        return -1;
    }
    memset(g_fb, 0, (size_t)g_fb_h * (size_t)g_fb_stride);
    pf_shot_opts(&opt, 1);
    n = begin_render(L, &opt);
    if (n != 1 || !is_full(&g_areas[0])) {
        fprintf(stderr, "present B0 rot270 flushes %d\n", n);
        free(ref);
        return -1;
    }
    for (y = 0; y < 1280; y++) {
        for (x = 0; x < 800; x++) {
            const uint8_t *a = g_fb + (size_t)y * (size_t)g_fb_stride + (size_t)x * 4u;
            const uint8_t *b = ref + ((size_t)y * 800u + (size_t)x) * 4u;
            if (a[0] == b[0] && a[1] == b[1] && a[2] == b[2]) continue;
            fprintf(stderr, "present B0 rot270 RGB mismatch at panel %d,%d\n", x, y);
            free(ref);
            return -1;
        }
    }
    free(ref);
    return 0;
}

static int screen_change(void) {
    const pf_layout_t *a = pf_layout_get("01-welcome", 0);
    const pf_layout_t *b = pf_layout_get("02-wifi-list", 0);
    pf_render_opts_t opt;
    int n;
    if (open_disp(1280, 800, LV_DISPLAY_ROTATION_0, 0) != 0) return -1;
    pf_shot_opts(&opt, 1);
    n = begin_render(a, &opt);
    if (n != 1 || !is_full(&g_areas[0])) {
        fprintf(stderr, "present 01 flushes %d\n", n);
        return -1;
    }
    n = begin_render(b, &opt);
    if (n != 1 || !is_full(&g_areas[0])) {
        fprintf(stderr, "present 01->02 flushes %d (%d,%d)-(%d,%d)\n", n,
                n > 0 ? (int)g_areas[0].x1 : -1, n > 0 ? (int)g_areas[0].y1 : -1,
                n > 0 ? (int)g_areas[0].x2 : -1, n > 0 ? (int)g_areas[0].y2 : -1);
        return -1;
    }
    return 0;
}

typedef struct {
    int x, y, w, h;
} box_t;

static int collect_dots(const pf_layout_t *L, box_t *b, int cap) {
    int i, n = 0;
    for (i = 0; i < L->n; i++) {
        const pf_el_t *e = &L->els[i];
        if (e->kind != PF_EL_ICON || e->icon != PF_ICON_DOTS) continue;
        if (n >= cap) return -1;
        b[n].x = e->x;
        b[n].y = e->y;
        b[n].w = e->w;
        b[n].h = e->h;
        n++;
    }
    return n;
}

static int area_in_icon(const lv_area_t *a, const box_t *b, int n) {
    int w = (int)(a->x2 - a->x1 + 1);
    int h = (int)(a->y2 - a->y1 + 1);
    int i;
    if (w < 1 || h < 1 || w > 36 || h > 36) return 0;
    for (i = 0; i < n; i++) {
        int x1 = b[i].x - 2;
        int y1 = b[i].y - 2;
        int x2 = b[i].x + b[i].w + 1;
        int y2 = b[i].y + b[i].h + 1;
        if (a->x1 >= x1 && a->y1 >= y1 && a->x2 <= x2 && a->y2 <= y2) return 1;
    }
    return 0;
}

static int rgb_diff(const uint8_t *a, const uint8_t *b) {
    return a[0] != b[0] || a[1] != b[1] || a[2] != b[2];
}

static int outside_unchanged(const uint8_t *before, const box_t *b, int nb) {
    int x, y, i;
    for (y = 0; y < g_fb_h; y++) {
        const uint8_t *ar = before + (size_t)y * (size_t)g_fb_stride;
        const uint8_t *br = g_fb + (size_t)y * (size_t)g_fb_stride;
        for (x = 0; x < g_fb_w; x++) {
            const uint8_t *ap = ar + (size_t)x * 4u;
            const uint8_t *bp = br + (size_t)x * 4u;
            if (!rgb_diff(ap, bp)) continue;
            for (i = 0; i < nb; i++) {
                if (x >= b[i].x - 2 && x <= b[i].x + b[i].w + 1 &&
                    y >= b[i].y - 2 && y <= b[i].y + b[i].h + 1)
                    break;
            }
            if (i == nb) return 0;
        }
    }
    return 1;
}

static const char *k_dots[] = {
    "04-wifi-connecting",
    "20l-loading",
    "20l-bar",
    "02-wifi-list-scanning",
    "02-wifi-list-looking",
    "B1-ui-starting",
    "B2-still-starting",
};

static int dot_steps(const char *id, int portrait, int rotated, const box_t *boxes, int nb,
                      int check_bytes) {
    int step, i;
    uint8_t *snap = NULL;
    size_t bytes = 0;
    if (check_bytes && g_fb) {
        bytes = (size_t)g_fb_h * (size_t)g_fb_stride;
        snap = (uint8_t *)malloc(bytes);
        if (!snap) return -1;
    }
    for (step = 0; step < 6; step++) {
        if (snap) memcpy(snap, g_fb, bytes);
        g_tick += 500;
        g_n = 0;
        g_overflow = 0;
        lv_timer_handler();
        lv_refr_now(NULL);
        if (g_overflow || g_n < 1) {
            fprintf(stderr, "present %s p%d r%d step %d flushes %d\n",
                    id, portrait, rotated, step, g_n);
            free(snap);
            return -1;
        }
        for (i = 0; i < g_n; i++) {
            if (area_in_icon(&g_areas[i], boxes, nb)) continue;
            fprintf(stderr, "present %s p%d r%d step %d area %d,%d %dx%d outside icon\n",
                    id, portrait, rotated, step, (int)g_areas[i].x1, (int)g_areas[i].y1,
                    (int)(g_areas[i].x2 - g_areas[i].x1 + 1),
                    (int)(g_areas[i].y2 - g_areas[i].y1 + 1));
            free(snap);
            return -1;
        }
        if (snap && !outside_unchanged(snap, boxes, nb)) {
            fprintf(stderr, "present %s p%d r%d step %d changed pixels outside the icon\n",
                    id, portrait, rotated, step);
            free(snap);
            return -1;
        }
    }
    free(snap);
    return 0;
}

static int dots_screen(const char *id, int portrait, int rotated) {
    const pf_layout_t *L = pf_layout_get(id, portrait);
    pf_render_opts_t opt;
    box_t boxes[8];
    int nb, n;
    if (!L) {
        fprintf(stderr, "present missing %s portrait %d\n", id, portrait);
        return -1;
    }
    nb = collect_dots(L, boxes, 8);
    if (nb < 1) {
        fprintf(stderr, "present %s p%d has no dots\n", id, portrait);
        return -1;
    }
    if (rotated) {
        if (!g_disp || log_w() != L->w || log_h() != L->h) {
            fprintf(stderr, "present %s p%d rotated display is %dx%d\n",
                    id, portrait, g_disp ? log_w() : 0, g_disp ? log_h() : 0);
            return -1;
        }
    } else if (open_disp(L->w, L->h, LV_DISPLAY_ROTATION_0, 1) != 0) {
        return -1;
    }
    pf_shot_opts(&opt, 1);
    opt.dots_live = 1;
    n = begin_render(L, &opt);
    if (n != 1 || !is_full(&g_areas[0])) {
        fprintf(stderr, "present %s p%d screen flush %d\n", id, portrait, n);
        if (n > 0)
            fprintf(stderr, "  first %d,%d-%d,%d\n", (int)g_areas[0].x1, (int)g_areas[0].y1,
                    (int)g_areas[0].x2, (int)g_areas[0].y2);
        return -1;
    }
    return dot_steps(id, portrait, rotated, boxes, nb, !rotated);
}

static const pf_el_t *find_el(const pf_layout_t *L, const char *name) {
    int i;
    if (!L || !name) return NULL;
    for (i = 0; i < L->n; i++) {
        const char *s = pf_str(L->els[i].name);
        if (s && strcmp(s, name) == 0) return &L->els[i];
    }
    return NULL;
}

/* Landscape logical 1280x800 is a 800x1280 panel at ROTATION_270.
   Portrait logical 800x1280 is a 1280x800 panel at ROTATION_270. */
static int open_logical(const pf_layout_t *L, int rotated, int with_fb) {
    if (!L) return -1;
    if (!rotated) return open_disp(L->w, L->h, LV_DISPLAY_ROTATION_0, with_fb);
    return open_disp(L->h, L->w, LV_DISPLAY_ROTATION_270, with_fb);
}

static int strip_inside(const lv_area_t *a, int x, int y, int w, int h, int max_w, int max_h) {
    int aw = (int)(a->x2 - a->x1 + 1);
    int ah = (int)(a->y2 - a->y1 + 1);
    if (aw < 1 || ah < 1 || aw > max_w || ah > max_h) return 0;
    if (a->x1 < x - 2 || a->y1 < y - 2) return 0;
    if (a->x2 > x + w + 1 || a->y2 > y + h + 1) return 0;
    return 1;
}

/* 01 has no hold.bar. Screen 10's live panel is placed so its bar matches hold.bar.
   The tick grows the 10 px bar by 8 px. The flush is at most 12x14 inside that bar. */
static int hold_panel(const char *id, int portrait, int rotated) {
    const pf_layout_t *L = pf_layout_get(id, portrait);
    const pf_el_t *bar;
    pf_render_opts_t opt;
    int hx, hy, bx, by, bw, bh, n, i;
    if (!L) {
        fprintf(stderr, "present hold panel missing %s p%d\n", id, portrait);
        return -1;
    }
    bar = find_el(L, "hold.bar");
    if (bar) {
        bx = bar->x;
        by = bar->y;
        bw = bar->w;
        bh = bar->h;
        hx = bx - 32;
        hy = by - 110;
    } else {
        int cy = L->h >= 1000 ? 900 : 600;
        hx = pf_hold_panel_x(L->w);
        hy = pf_hold_panel_y(cy, L->h);
        bx = hx + 32;
        by = hy + 110;
        bw = 536;
        bh = 10;
    }
    if (open_logical(L, rotated, 0) != 0) return -1;
    pf_shot_opts(&opt, 1);
    opt.hold_live = 1;
    opt.hold_x = hx;
    opt.hold_y = hy;
    opt.hold_fill_px = 80;
    n = begin_render(L, &opt);
    if (n != 1 || !is_full(&g_areas[0])) {
        fprintf(stderr, "present %s p%d r%d hold panel first flush %d\n",
                id, portrait, rotated, n);
        return -1;
    }
    g_n = 0;
    g_overflow = 0;
    pf_render_hold_fill(88);
    if (g_overflow || g_n < 1) {
        fprintf(stderr, "present %s p%d r%d hold panel tick flushes %d\n",
                id, portrait, rotated, g_n);
        return -1;
    }
    for (i = 0; i < g_n; i++) {
        if (strip_inside(&g_areas[i], bx, by, bw, bh, 12, 14)) continue;
        fprintf(stderr, "present %s p%d r%d hold strip %d,%d %dx%d bar %d,%d %dx%d\n",
                id, portrait, rotated,
                (int)g_areas[i].x1, (int)g_areas[i].y1,
                (int)(g_areas[i].x2 - g_areas[i].x1 + 1),
                (int)(g_areas[i].y2 - g_areas[i].y1 + 1),
                bx, by, bw, bh);
        return -1;
    }
    return 0;
}

static int named_perm(const pf_el_t *el, void *ud) {
    const char *want = ud;
    const char *name = pf_str(el->name);
    if (want && name && strcmp(name, want) == 0) return 200;
    return -1;
}

/* The button is the track. A tick flushes only the new columns, plus at most
   2 px on each side, inside the button, at the button's height or less.
   01 and 10 keep the 10 px bar and the 12x14 bound. */
static int btn_strip_ok(const lv_area_t *a, int x, int y, int w, int h, int max_w) {
    int aw = (int)(a->x2 - a->x1 + 1);
    int ah = (int)(a->y2 - a->y1 + 1);
    if (aw < 1 || ah < 1 || aw > max_w || ah > h) return 0;
    if (a->x1 < x || a->y1 < y) return 0;
    if (a->x2 > x + w - 1 || a->y2 > y + h - 1) return 0;
    if (a->x1 == x && a->y1 == y && a->x2 == x + w - 1 && a->y2 == y + h - 1) return 0;
    return 1;
}

static int fb_outside_areas(const uint8_t *before, const lv_area_t *logical, int n) {
    lv_area_t pan[64];
    int i, x, y;
    if (n > 64) n = 64;
    for (i = 0; i < n; i++) {
        pan[i] = logical[i];
        lv_display_rotate_area(g_disp, &pan[i]);
        if (pan[i].x1 < 0) pan[i].x1 = 0;
        if (pan[i].y1 < 0) pan[i].y1 = 0;
        if (pan[i].x2 >= g_fb_w) pan[i].x2 = g_fb_w - 1;
        if (pan[i].y2 >= g_fb_h) pan[i].y2 = g_fb_h - 1;
    }
    for (y = 0; y < g_fb_h; y++) {
        const uint8_t *ar = before + (size_t)y * (size_t)g_fb_stride;
        const uint8_t *br = g_fb + (size_t)y * (size_t)g_fb_stride;
        int row_hit = 0;
        for (i = 0; i < n; i++) {
            if (y >= pan[i].y1 && y <= pan[i].y2) row_hit = 1;
        }
        if (!row_hit) {
            if (memcmp(ar, br, (size_t)g_fb_w * 4u) != 0) return 0;
            continue;
        }
        for (x = 0; x < g_fb_w; x++) {
            const uint8_t *ap = ar + (size_t)x * 4u;
            const uint8_t *bp = br + (size_t)x * 4u;
            if (!rgb_diff(ap, bp)) continue;
            for (i = 0; i < n; i++) {
                if (x >= pan[i].x1 && x <= pan[i].x2 && y >= pan[i].y1 && y <= pan[i].y2)
                    break;
            }
            if (i == n) return 0;
        }
    }
    return 1;
}

static int hold_button(const char *id, const char *btn_name, int portrait, int rotated) {
    const pf_layout_t *L = pf_layout_get(id, portrait);
    const pf_el_t *btn;
    pf_render_opts_t opt;
    uint8_t *snap = NULL;
    size_t bytes;
    int i, fw, n, cur, tick, max_w, max_h;
    if (!L) {
        fprintf(stderr, "present hold button missing %s p%d\n", id, portrait);
        return -1;
    }
    btn = find_el(L, btn_name);
    if (!btn || btn->w < 8 || btn->h < 1 || open_logical(L, rotated, 1) != 0) return -1;
    bytes = (size_t)g_fb_h * (size_t)g_fb_stride;
    snap = (uint8_t *)malloc(bytes);
    if (!snap) return -1;
    fw = (btn->w * 200 + 500) / 1000;
    if (fw < 1) fw = 1;
    if (fw > btn->w) fw = btn->w;
    pf_shot_opts(&opt, 1);
    opt.hold_permille = named_perm;
    opt.click_ud = (void *)btn_name;
    n = begin_render(L, &opt);
    if (n != 1 || !is_full(&g_areas[0])) {
        fprintf(stderr, "present %s p%d r%d %s first flush %d\n",
                id, portrait, rotated, btn_name, n);
        free(snap);
        return -1;
    }
    cur = fw;
    max_w = 0;
    max_h = 0;
    for (tick = 0; cur < btn->w && tick < 200; tick++) {
        int delta = (tick == 2) ? 1 : (tick == 5) ? 24 : 8;
        int next, limit;
        if (delta > btn->w - cur) delta = btn->w - cur;
        if (delta < 1) break;
        /* A jump that wide could legally cover the button. Real ticks do not. */
        if (delta + 4 >= btn->w) break;
        next = cur + delta;
        limit = delta + 4;
        memcpy(snap, g_fb, bytes);
        g_n = 0;
        g_overflow = 0;
        pf_render_btn_fill(next);
        if (g_overflow || g_n < 1) {
            fprintf(stderr, "present %s p%d r%d %s tick %d flushes %d delta %d\n",
                    id, portrait, rotated, btn_name, tick, g_n, delta);
            free(snap);
            return -1;
        }
        for (i = 0; i < g_n; i++) {
            int aw = (int)(g_areas[i].x2 - g_areas[i].x1 + 1);
            int ah = (int)(g_areas[i].y2 - g_areas[i].y1 + 1);
            if (aw > max_w) max_w = aw;
            if (ah > max_h) max_h = ah;
            if (btn_strip_ok(&g_areas[i], btn->x, btn->y, btn->w, btn->h, limit))
                continue;
            fprintf(stderr, "present %s p%d r%d %s tick %d strip %d,%d %dx%d btn %d,%d %dx%d delta %d\n",
                    id, portrait, rotated, btn_name, tick,
                    (int)g_areas[i].x1, (int)g_areas[i].y1, aw, ah,
                    btn->x, btn->y, btn->w, btn->h, delta);
            free(snap);
            return -1;
        }
        if (!fb_outside_areas(snap, g_areas, g_n)) {
            fprintf(stderr, "present %s p%d r%d %s tick %d changed pixels outside the flush\n",
                    id, portrait, rotated, btn_name, tick);
            free(snap);
            return -1;
        }
        cur = next;
    }
    free(snap);
    if (tick < 1 || max_w < 1 || max_h < 1) {
        fprintf(stderr, "present %s p%d r%d %s walked no ticks\n",
                id, portrait, rotated, btn_name);
        return -1;
    }
    printf("present hold %s p%d r%d max %dx%d btn %dx%d ticks %d\n",
           id, portrait, rotated, max_w, max_h, btn->w, btn->h, tick);
    return 0;
}

static int flush_inside(int x, int y, int w, int h) {
    int i;
    if (g_overflow || g_n < 1) return 0;
    for (i = 0; i < g_n; i++) {
        const lv_area_t *a = &g_areas[i];
        if (is_full(a)) return 0;
        if (a->x1 < x - 2 || a->y1 < y - 2) return 0;
        if (a->x2 > x + w + 1 || a->y2 > y + h + 1) return 0;
    }
    return 1;
}

static int fb_hit_changed(const uint8_t *before, int x, int y, int w, int h) {
    lv_area_t a;
    int ix, iy;
    a.x1 = x;
    a.y1 = y;
    a.x2 = x + w - 1;
    a.y2 = y + h - 1;
    lv_display_rotate_area(g_disp, &a);
    if (a.x1 < 0) a.x1 = 0;
    if (a.y1 < 0) a.y1 = 0;
    if (a.x2 >= g_fb_w) a.x2 = g_fb_w - 1;
    if (a.y2 >= g_fb_h) a.y2 = g_fb_h - 1;
    for (iy = a.y1; iy <= a.y2; iy++) {
        for (ix = a.x1; ix <= a.x2; ix++) {
            const uint8_t *ap = before + (size_t)iy * (size_t)g_fb_stride + (size_t)ix * 4u;
            const uint8_t *bp = g_fb + (size_t)iy * (size_t)g_fb_stride + (size_t)ix * 4u;
            if (rgb_diff(ap, bp)) return 1;
        }
    }
    return 0;
}

static int pause_one(int play, int x, int y, int w, int h, uint8_t *snap, size_t bytes) {
    memcpy(snap, g_fb, bytes);
    g_n = 0;
    g_overflow = 0;
    pf_render_pause_play(play);
    if (!flush_inside(x, y, w, h)) {
        fprintf(stderr, "present pause play=%d flushes %d overflow %d\n", play, g_n, g_overflow);
        if (g_n > 0)
            fprintf(stderr, "  area %d,%d-%d,%d hit %d,%d %dx%d\n",
                    (int)g_areas[0].x1, (int)g_areas[0].y1,
                    (int)g_areas[0].x2, (int)g_areas[0].y2, x, y, w, h);
        return -1;
    }
    if (!fb_outside_areas(snap, g_areas, g_n)) {
        fprintf(stderr, "present pause play=%d changed pixels outside the flush\n", play);
        return -1;
    }
    if (!fb_hit_changed(snap, x, y, w, h)) {
        fprintf(stderr, "present pause play=%d changed no pixels in the control\n", play);
        return -1;
    }
    return 0;
}

/* Pause and play, while 20t is up. Only the 120x112 control rect flushes. */
static int pause_icon(int portrait, int rotated) {
    const pf_layout_t *L = pf_layout_get("20t-tap-controls", portrait);
    const pf_el_t *hit;
    pf_render_opts_t opt;
    uint8_t *snap;
    size_t bytes;
    int n;
    if (!L) return -1;
    hit = find_el(L, "tap.pause");
    if (!hit || hit->w < 8 || hit->h < 8) return -1;
    if (open_logical(L, rotated, 1) != 0) return -1;
    pf_shot_opts(&opt, 1);
    n = begin_render(L, &opt);
    if (n != 1 || !is_full(&g_areas[0])) {
        fprintf(stderr, "present 20t p%d r%d first flush %d\n", portrait, rotated, n);
        return -1;
    }
    bytes = (size_t)g_fb_h * (size_t)g_fb_stride;
    snap = (uint8_t *)malloc(bytes);
    if (!snap) return -1;
    g_n = 0;
    g_overflow = 0;
    if (pause_one(1, hit->x, hit->y, hit->w, hit->h, snap, bytes) != 0 ||
        pause_one(0, hit->x, hit->y, hit->w, hit->h, snap, bytes) != 0) {
        free(snap);
        return -1;
    }
    free(snap);
    printf("present pause p%d r%d %dx%d\n", portrait, rotated, hit->w, hit->h);
    return 0;
}

static volatile uint32_t g_rot_sink;

static void naive270(const uint32_t *src, uint32_t *dst, int sw, int sh, int ss, int ds) {
    int y, x;
    for (y = 0; y < sh; y++) {
        for (x = 0; x < sw; x++)
            dst[x * ds + (sh - y - 1)] = src[y * ss + x];
    }
}

static int bench_rotate(int sw, int sh, const char *tag) {
    size_t n = (size_t)sw * (size_t)sh;
    uint32_t *src, *naive, *tiled, *copy;
    int i;
    unsigned calls;
    double naive_ms = 1e9, tiled_ms = 1e9, copy_ms = 1e9;
    src = (uint32_t *)malloc(n * 4);
    naive = (uint32_t *)malloc(n * 4);
    tiled = (uint32_t *)malloc(n * 4);
    copy = (uint32_t *)malloc(n * 4);
    if (!src || !naive || !tiled || !copy) {
        free(src);
        free(naive);
        free(tiled);
        free(copy);
        return -1;
    }
    for (i = 0; i < (int)n; i++) src[i] = (uint32_t)i * 2654435761u;
    naive270(src, naive, sw, sh, sw, sh);
    calls = pf_rotate270_calls();
    if (pf_rotate270_argb8888(src, tiled, sw, sh, sw * 4, sh * 4) != 1) {
        fprintf(stderr, "rotate hook rejected %s\n", tag);
        free(src);
        free(naive);
        free(tiled);
        free(copy);
        return -1;
    }
    if (pf_rotate270_calls() != calls + 1 || memcmp(naive, tiled, n * 4) != 0) {
        fprintf(stderr, "rotate hook pixels differ %s\n", tag);
        free(src);
        free(naive);
        free(tiled);
        free(copy);
        return -1;
    }
    memset(tiled, 0, n * 4);
    calls = pf_rotate270_calls();
    lv_draw_rotate(src, tiled, sw, sh, sw * 4, sh * 4, LV_DISPLAY_ROTATION_270,
                   LV_COLOR_FORMAT_XRGB8888);
    if (pf_rotate270_calls() != calls + 1 || memcmp(naive, tiled, n * 4) != 0) {
        fprintf(stderr, "lv_draw_rotate did not use the hook %s calls %u->%u\n",
                tag, calls, pf_rotate270_calls());
        free(src);
        free(naive);
        free(tiled);
        free(copy);
        return -1;
    }
    for (i = 0; i < 5; i++) {
        struct timespec a, b;
        double ms;
        clock_gettime(CLOCK_MONOTONIC, &a);
        naive270(src, naive, sw, sh, sw, sh);
        clock_gettime(CLOCK_MONOTONIC, &b);
        ms = (b.tv_sec - a.tv_sec) * 1000.0 + (b.tv_nsec - a.tv_nsec) / 1e6;
        if (ms < naive_ms) naive_ms = ms;
        clock_gettime(CLOCK_MONOTONIC, &a);
        pf_rotate270_argb8888(src, tiled, sw, sh, sw * 4, sh * 4);
        clock_gettime(CLOCK_MONOTONIC, &b);
        ms = (b.tv_sec - a.tv_sec) * 1000.0 + (b.tv_nsec - a.tv_nsec) / 1e6;
        if (ms < tiled_ms) tiled_ms = ms;
        clock_gettime(CLOCK_MONOTONIC, &a);
        memcpy(copy, src, n * 4);
        clock_gettime(CLOCK_MONOTONIC, &b);
        ms = (b.tv_sec - a.tv_sec) * 1000.0 + (b.tv_nsec - a.tv_nsec) / 1e6;
        if (ms < copy_ms) copy_ms = ms;
    }
    /* Keep the copy live so the compiler cannot delete memcpy. */
    g_rot_sink ^= copy[0] ^ copy[n - 1] ^ tiled[n / 2] ^ naive[n / 3];
    printf("rotate bench %s %dx%d naive_ms=%.3f tiled_ms=%.3f memcpy_ms=%.3f\n",
           tag, sw, sh, naive_ms, tiled_ms, copy_ms);
    free(src);
    free(naive);
    free(tiled);
    free(copy);
    return 0;
}

/* The copy path writes panel coordinates as given. It does not call rotate. */
static int present_is_copy(void) {
    uint8_t *fb;
    uint8_t *src;
    uint32_t stride;
    lv_area_t a;
    unsigned rot0, pres0;
    fb = (uint8_t *)calloc(800u * 1280u, 4u);
    stride = lv_draw_buf_width_to_stride(1, LV_COLOR_FORMAT_XRGB8888);
    src = (uint8_t *)calloc((size_t)stride, 1u);
    if (!fb || !src || !g_disp) {
        free(fb);
        free(src);
        return -1;
    }
    src[0] = 0x10;
    src[1] = 0x20;
    src[2] = 0x30;
    src[3] = 0xff;
    a.x1 = 10;
    a.y1 = 20;
    a.x2 = 10;
    a.y2 = 20;
    rot0 = pf_rotate270_calls();
    pres0 = pf_present_rotate_calls();
    if (pf_present_area(g_disp, &a, src, fb, 800, 1280, 3200) != 0 ||
        !rgb_at(fb, 3200, 10, 20, 0x10, 0x20, 0x30) ||
        pf_rotate270_calls() != rot0 || pf_present_rotate_calls() != pres0) {
        fprintf(stderr, "present copy moved or rotated the pixel\n");
        free(fb);
        free(src);
        return -1;
    }
    free(fb);
    free(src);
    return 0;
}

static int show_quiet(pf_show_t *sh, int64_t now) {
    int i;
    for (i = 0; i < 80; i++) {
        pf_show_pump(sh, now);
        pf_show_drain(sh);
        if (pf_show_scratch_held(sh)) {
            pf_show_wait(sh, 100);
            continue;
        }
        pf_show_pump(sh, now);
        if (!pf_show_scratch_held(sh)) return 0;
        pf_show_wait(sh, 100);
    }
    return -1;
}

static int show_cached(pf_show_t *sh, int64_t now) {
    int i;
    for (i = 0; i < 80; i++) {
        pf_slide_t *s = pf_show_slide(sh);
        if (show_quiet(sh, now) != 0) return -1;
        if (s && pf_slide_cache_next(s) >= 0 && pf_slide_cache_prev(s) >= 0 &&
            pf_show_panel(sh, NULL, NULL, NULL, NULL) == 0)
            return 0;
        pf_show_arm_prefetch(sh, now);
        pf_show_wait(sh, 100);
    }
    return -1;
}

/* An orientation change drops the shown frame and decodes again. Scratch can
   be idle both before the worker starts and after it publishes, so "quiet"
   is not "panel ready". The place/rotate for that decode is allowed. */
static int show_panel(pf_show_t *sh, int64_t now) {
    int i;
    for (i = 0; i < 80; i++) {
        pf_show_pump(sh, now);
        pf_show_drain(sh);
        if (pf_show_panel(sh, NULL, NULL, NULL, NULL) == 0) return 0;
        pf_show_wait(sh, 100);
    }
    return -1;
}

static int present_panel(pf_show_t *sh) {
    const uint8_t *panel = NULL;
    int w = 0, h = 0, st = 0;
    unsigned rot0, place0, pres0;
    lv_area_t a;
    if (!g_disp || !g_fb) return -1;
    if (pf_show_panel(sh, &panel, &w, &h, &st) != 0 || !panel) return -1;
    rot0 = pf_rotate270_calls();
    place0 = pf_panel_place_calls();
    pres0 = pf_present_rotate_calls();
    a.x1 = 0;
    a.y1 = 0;
    a.x2 = w - 1;
    a.y2 = h - 1;
    if (pf_present_area(g_disp, &a, panel, g_fb, g_fb_w, g_fb_h, g_fb_stride) != 0) return -1;
    if (pf_rotate270_calls() != rot0 || pf_panel_place_calls() != place0 ||
        pf_present_rotate_calls() != pres0) {
        fprintf(stderr, "photo present rotated\n");
        return -1;
    }
    if (memcmp(g_fb, panel, 64) != 0) {
        fprintf(stderr, "photo present was not a copy of the panel buffer\n");
        return -1;
    }
    return 0;
}

/* Prefetched next, previous, and auto-advance present with zero rotate calls. */
static int photo_present_norotate(void) {
    pf_show_t *sh;
    pf_slide_t *s;
    int64_t now = 500000;
    int portrait, kind;
    if (open_disp(800, 1280, LV_DISPLAY_ROTATION_270, 1) != 0) return -1;
    sh = pf_show_open("assets/defaults", NULL);
    if (!sh) {
        fprintf(stderr, "photo present: no defaults\n");
        return -1;
    }
    s = pf_show_slide(sh);
    pf_slide_set_captions(s, 0);
    pf_slide_set_interval(s, 60);
    pf_show_defer_present(sh, 1);
    if (show_quiet(sh, now) != 0) {
        fprintf(stderr, "photo present: first frame\n");
        pf_show_close(sh);
        return -1;
    }
    pf_show_arm_prefetch(sh, now);
    if (show_cached(sh, now) != 0) {
        fprintf(stderr, "photo present: landscape cache\n");
        pf_show_close(sh);
        return -1;
    }
    for (portrait = 0; portrait < 2; portrait++) {
        if (portrait) {
            pf_show_set_portrait(sh, 1);
            pf_show_defer_present(sh, 1);
            if (show_panel(sh, now) != 0) {
                fprintf(stderr, "photo present: portrait frame\n");
                pf_show_close(sh);
                return -1;
            }
            pf_show_arm_prefetch(sh, now);
            if (show_cached(sh, now) != 0) {
                fprintf(stderr, "photo present: portrait cache\n");
                pf_show_close(sh);
                return -1;
            }
        }
        for (kind = 0; kind < 3; kind++) {
            unsigned rot0 = pf_rotate270_calls();
            unsigned place0 = pf_panel_place_calls();
            int nx = portrait ? 700 : 1000;
            pf_show_defer_present(sh, 1);
            if (kind == 0) {
                if (pf_show_tap(sh, now, nx, 10) != PF_TAP_NEXT) {
                    fprintf(stderr, "photo present: next portrait %d\n", portrait);
                    pf_show_close(sh);
                    return -1;
                }
            } else if (kind == 1) {
                if (pf_show_tap(sh, now, 10, 10) != PF_TAP_PREV) {
                    fprintf(stderr, "photo present: prev portrait %d\n", portrait);
                    pf_show_close(sh);
                    return -1;
                }
            } else {
                now += 60000;
                pf_show_pump(sh, now);
            }
            if (pf_rotate270_calls() != rot0 || pf_panel_place_calls() != place0 ||
                present_panel(sh) != 0) {
                fprintf(stderr, "photo present: rotate on kind %d portrait %d calls %u->%u place %u->%u\n",
                        kind, portrait, rot0, pf_rotate270_calls(), place0, pf_panel_place_calls());
                pf_show_close(sh);
                return -1;
            }
            pf_show_arm_prefetch(sh, now);
            if (show_cached(sh, now) != 0) {
                fprintf(stderr, "photo present: refill kind %d portrait %d\n", kind, portrait);
                pf_show_close(sh);
                return -1;
            }
            now += 1000;
        }
    }
    pf_show_close(sh);
    return 0;
}

static const pf_el_t *overlay_panel(const pf_layout_t *L) {
    int i;
    if (!L) return NULL;
    for (i = 0; i < L->n; i++) {
        if (L->els[i].kind == PF_EL_PANEL && (L->els[i].flags & PF_F_OVERLAY))
            return &L->els[i];
    }
    return NULL;
}

/* 20 then a room chip, then back. The flush is the layout panel plus the
   8 px ring. The panel numbers are the v6.8 spec rects. */
static int room_one(const char *id, int portrait, int rotated,
                    int ex, int ey, int ew, int eh) {
    const pf_layout_t *base = pf_layout_get("20-slideshow", portrait);
    const pf_layout_t *chip = pf_layout_get(id, portrait);
    const pf_el_t *panel;
    const pf_el_t *photo;
    pf_render_opts_t opt;
    uint8_t *snap;
    size_t bytes;
    int n, sx, sy, sw, sh;
    if (!base || !chip) return -1;
    panel = overlay_panel(chip);
    photo = find_el(base, "photo");
    if (!panel || !photo) return -1;
    if (panel->x != ex || panel->y != ey || panel->w != ew || panel->h != eh) {
        fprintf(stderr, "present chip %s p%d panel %d,%d %dx%d want %d,%d %dx%d\n",
                id, portrait, panel->x, panel->y, panel->w, panel->h, ex, ey, ew, eh);
        return -1;
    }
    if (open_logical(chip, rotated, 1) != 0) return -1;
    pf_shot_opts(&opt, 1);
    n = begin_render(base, &opt);
    if (n != 1 || !is_full(&g_areas[0])) {
        fprintf(stderr, "present chip %s p%d r%d base flush %d\n", id, portrait, rotated, n);
        return -1;
    }
    bytes = (size_t)g_fb_h * (size_t)g_fb_stride;
    snap = (uint8_t *)malloc(bytes);
    if (!snap) return -1;
    sx = panel->x - 8;
    sy = panel->y - 8;
    sw = panel->w + 16;
    sh = panel->h + 16;
    memcpy(snap, g_fb, bytes);
    g_n = 0;
    g_overflow = 0;
    if (!pf_render_room_chip(chip, NULL, photo->w, photo->h)) {
        fprintf(stderr, "present chip %s p%d r%d partial refused photo %dx%d\n",
                id, portrait, rotated, photo->w, photo->h);
        free(snap);
        return -1;
    }
    if (!flush_inside(sx, sy, sw, sh)) {
        fprintf(stderr, "present chip %s p%d r%d flushes %d overflow %d save %d,%d %dx%d\n",
                id, portrait, rotated, g_n, g_overflow, sx, sy, sw, sh);
        {
            int ai;
            for (ai = 0; ai < g_n && ai < 8; ai++)
                fprintf(stderr, "  area %d,%d-%d,%d\n",
                        (int)g_areas[ai].x1, (int)g_areas[ai].y1,
                        (int)g_areas[ai].x2, (int)g_areas[ai].y2);
        }
        free(snap);
        return -1;
    }
    if (!fb_outside_areas(snap, g_areas, g_n)) {
        fprintf(stderr, "present chip %s p%d r%d pixels outside the flush\n",
                id, portrait, rotated);
        free(snap);
        return -1;
    }
    g_n = 0;
    g_overflow = 0;
    if (!pf_render_room_chip(chip, NULL, photo->w, photo->h) || g_n != 0) {
        fprintf(stderr, "present chip %s p%d r%d same layout flushed %d\n",
                id, portrait, rotated, g_n);
        free(snap);
        return -1;
    }
    memcpy(snap, g_fb, bytes);
    g_n = 0;
    g_overflow = 0;
    if (!pf_render_room_chip(base, NULL, photo->w, photo->h)) {
        fprintf(stderr, "present chip %s p%d r%d hide refused\n", id, portrait, rotated);
        free(snap);
        return -1;
    }
    if (!flush_inside(sx, sy, sw, sh) || !fb_outside_areas(snap, g_areas, g_n)) {
        fprintf(stderr, "present chip %s p%d r%d hide flushes %d save %d,%d %dx%d\n",
                id, portrait, rotated, g_n, sx, sy, sw, sh);
        free(snap);
        return -1;
    }
    free(snap);
    printf("present chip %s p%d r%d %dx%d save %dx%d\n",
           id, portrait, rotated, panel->w, panel->h, sw, sh);
    return 0;
}

static int room_chips(int portrait, int rotated) {
    static const struct {
        const char *id;
        int lx, ly, lw, lh;
        int px, py, pw, ph;
    } chips[] = {
        {"20p-paused", 32, 652, 451, 116, 32, 1132, 451, 116},
        {"20c-caption", 32, 629, 946, 139, 32, 1005, 528, 243},
        {"20s-sync-problem", 32, 632, 1021, 136, 32, 1008, 619, 240},
        {"20w-no-wifi", 32, 652, 494, 116, 32, 1132, 494, 116},
        {"20x-sample-photos", 32, 634, 680, 134, 32, 1114, 680, 134},
    };
    int i;
    for (i = 0; i < (int)(sizeof chips / sizeof chips[0]); i++) {
        int x = portrait ? chips[i].px : chips[i].lx;
        int y = portrait ? chips[i].py : chips[i].ly;
        int w = portrait ? chips[i].pw : chips[i].lw;
        int h = portrait ? chips[i].ph : chips[i].lh;
        if (room_one(chips[i].id, portrait, rotated, x, y, w, h) != 0) return -1;
    }
    return 0;
}

static int room_fit_numbers(void) {
    pf_room_line_t line;
    pf_room_geom_t g;
    int album;
    memset(&line, 0, sizeof line);
    line.n = 2;
    line.seg[0].text = "Lake Tahoe";
    line.seg[0].style = PF_STYLE_ROOM;
    line.seg[1].text = "July 2024";
    line.seg[1].style = PF_STYLE_ROOM_2;
    if (pf_room_chip_fit(32, 768, 1216, 0, 1, &line, 1, &g) != 0) return -1;
    if (g.x != 32 || g.y != 629 || g.w != 946 || g.h != 139 ||
        g.nseg[0] != 2 || g.seg_x[0][0] != 64 || g.seg_x[0][1] != 568 ||
        g.baseline[0] != 722) {
        fprintf(stderr, "lake chip %d,%d %dx%d segs %d x %d %d base %d\n",
                g.x, g.y, g.w, g.h, g.nseg[0], g.seg_x[0][0], g.seg_x[0][1],
                g.baseline[0]);
        return -1;
    }
    album = pf_type_width_px(pf_font_for_style(PF_STYLE_ROOM), "Lake Tahoe");
    if (g.seg_x[0][0] + album > g.seg_x[0][1]) {
        fprintf(stderr, "lake segments overlap\n");
        return -1;
    }
    line.seg[0].text = "pf1007-defaults";
    line.seg[1].text = "October 2026";
    if (pf_room_chip_fit(32, 768, 1216, 0, 1, &line, 1, &g) != 0) return -1;
    if (g.w > 1216 || g.nseg[0] != 1 || strcmp(g.text[0][0], "pf1007-defaults") != 0) {
        fprintf(stderr, "defaults chip w %d segs %d text %s\n",
                g.w, g.nseg[0], g.text[0][0]);
        return -1;
    }
    memset(&line, 0, sizeof line);
    line.n = 1;
    line.seg[0].text = "Can't show some photos";
    line.seg[0].style = PF_STYLE_ROOM;
    if (pf_room_chip_fit(32, 768, 1216, 1, 0, &line, 1, &g) != 0) return -1;
    if (g.w != 1157) {
        fprintf(stderr, "fail chip w %d\n", g.w);
        return -1;
    }
    printf("room chip fit ok\n");
    return 0;
}

int pf_test_present(void) {
    int i, p, rot;
    static const char *btns[][2] = {
        {"11-recovery-confirm", "rec.reset"},
        {"07h-remove-holding", "dlg.remove"},
        {"12-power-menu", "pm.off"},
    };
    if (room_fit_numbers() != 0) return 1;
    lv_tick_set_cb(tick_cb);
    g_tick = 10000;
    if (bench_rotate(1280, 800, "full") != 0) goto fail;
    if (bench_rotate(427, 800, "zone") != 0) goto fail;
    if (open_disp(800, 1280, LV_DISPLAY_ROTATION_270, 1) != 0) goto fail;
    if (corners() != 0) goto fail;
    if (partial_rot_pixel() != 0) goto fail;
    if (present_is_copy() != 0) goto fail;
    if (b0_present() != 0) goto fail;
    if (photo_present_norotate() != 0) goto fail;
    if (screen_change() != 0) goto fail;
    for (rot = 0; rot < 2; rot++) {
        for (p = 0; p < 2; p++) {
            const pf_layout_t *L;
            int b;
            if (rot) {
                L = pf_layout_get(k_dots[0], p);
                if (!L || open_logical(L, 1, 1) != 0) goto fail;
            }
            for (i = 0; i < (int)(sizeof k_dots / sizeof k_dots[0]); i++) {
                if (dots_screen(k_dots[i], p, rot) != 0) goto fail;
            }
            if (hold_panel("01-welcome", p, rot) != 0) goto fail;
            if (hold_panel("10-settings-hold", p, rot) != 0) goto fail;
            for (b = 0; b < 3; b++) {
                if (hold_button(btns[b][0], btns[b][1], p, rot) != 0) goto fail;
            }
            if (pause_icon(p, rot) != 0) goto fail;
            if (room_chips(p, rot) != 0) goto fail;
        }
    }
    close_disp();
    printf("present ok\n");
    return 0;
fail:
    close_disp();
    return 1;
}
