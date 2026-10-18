#include "lvgl.h"
#include "fb_present.h"
#include "render.h"
#include "shot.h"
#include "boot.h"
#include "input.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
        pf_present_area(disp, area, px, g_fb, g_fb_w, g_fb_h, g_fb_stride);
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
    if (pf_present_area(g_disp, &a, src, panel, 800, 1280, 3200) != 0 ||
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
    if (pf_present_area(g_disp, &a, src, panel, 800, 1280, 3200) != 0 ||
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

static int outside_unchanged(const uint8_t *before, const box_t *b, int nb) {
    int x, y, i;
    for (y = 0; y < g_fb_h; y++) {
        const uint8_t *ar = before + (size_t)y * (size_t)g_fb_stride;
        const uint8_t *br = g_fb + (size_t)y * (size_t)g_fb_stride;
        for (x = 0; x < g_fb_w; x++) {
            const uint8_t *ap = ar + (size_t)x * 4u;
            const uint8_t *bp = br + (size_t)x * 4u;
            if (ap[0] == bp[0] && ap[1] == bp[1] && ap[2] == bp[2]) continue;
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
    "05-sources",
    "05s-settings-photo-sources",
    "20l-loading",
    "20l-bar",
    "02-wifi-list-scanning",
    "02-wifi-list-looking",
    "B1-ui-starting",
    "B2-still-starting",
};

static int dot_steps(const char *id, int portrait, const box_t *boxes, int nb, int check_bytes) {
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
            fprintf(stderr, "present %s p%d step %d flushes %d\n", id, portrait, step, g_n);
            free(snap);
            return -1;
        }
        for (i = 0; i < g_n; i++) {
            if (area_in_icon(&g_areas[i], boxes, nb)) continue;
            fprintf(stderr, "present %s p%d step %d area %d,%d %dx%d outside icon\n",
                    id, portrait, step, (int)g_areas[i].x1, (int)g_areas[i].y1,
                    (int)(g_areas[i].x2 - g_areas[i].x1 + 1),
                    (int)(g_areas[i].y2 - g_areas[i].y1 + 1));
            free(snap);
            return -1;
        }
        if (snap && !outside_unchanged(snap, boxes, nb)) {
            fprintf(stderr, "present %s p%d step %d changed pixels outside the icon\n",
                    id, portrait, step);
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
        if (portrait && rotated) return 0;
        fprintf(stderr, "present missing %s portrait %d\n", id, portrait);
        return -1;
    }
    nb = collect_dots(L, boxes, 8);
    if (nb < 1) {
        fprintf(stderr, "present %s p%d has no dots\n", id, portrait);
        return -1;
    }
    if (!rotated) {
        if (open_disp(L->w, L->h, LV_DISPLAY_ROTATION_0, 1) != 0) return -1;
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
    return dot_steps(id, portrait, boxes, nb, !rotated);
}

static int hold_panel(void) {
    const pf_layout_t *L = pf_layout_get("01-welcome", 0);
    pf_render_opts_t opt;
    int hx, hy, bx, by, n, i;
    hx = pf_hold_panel_x(1280);
    hy = pf_hold_panel_y(600, 800);
    bx = hx + 32;
    by = hy + 110;
    if (!L || open_disp(1280, 800, LV_DISPLAY_ROTATION_0, 0) != 0) return -1;
    pf_shot_opts(&opt, 1);
    opt.hold_live = 1;
    opt.hold_x = hx;
    opt.hold_y = hy;
    opt.hold_fill_px = 80;
    n = begin_render(L, &opt);
    if (n != 1 || !is_full(&g_areas[0])) {
        fprintf(stderr, "present hold panel first flush %d\n", n);
        return -1;
    }
    g_n = 0;
    g_overflow = 0;
    pf_render_hold_fill(88);
    if (g_overflow || g_n < 1) {
        fprintf(stderr, "present hold panel tick flushes %d\n", g_n);
        return -1;
    }
    for (i = 0; i < g_n; i++) {
        int w = (int)(g_areas[i].x2 - g_areas[i].x1 + 1);
        int h = (int)(g_areas[i].y2 - g_areas[i].y1 + 1);
        if (g_areas[i].x1 >= bx - 2 && g_areas[i].y1 >= by - 2 &&
            g_areas[i].x2 <= bx + 536 + 1 && g_areas[i].y2 <= by + 10 + 1 &&
            w <= 12 && h <= 14)
            continue;
        fprintf(stderr, "present hold strip %d,%d %dx%d bar %d,%d\n",
                (int)g_areas[i].x1, (int)g_areas[i].y1, w, h, bx, by);
        return -1;
    }
    return 0;
}

static int reset_perm(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    (void)ud;
    if (name && strcmp(name, "rec.reset") == 0) return 200;
    return -1;
}

static int hold_button(void) {
    const pf_layout_t *L = pf_layout_get("11-recovery-confirm", 0);
    const pf_el_t *btn = NULL;
    pf_render_opts_t opt;
    int i, fw, n;
    if (!L) return -1;
    for (i = 0; i < L->n; i++) {
        const char *name = pf_str(L->els[i].name);
        if (name && strcmp(name, "rec.reset") == 0) btn = &L->els[i];
    }
    if (!btn || open_disp(L->w, L->h, LV_DISPLAY_ROTATION_0, 0) != 0) return -1;
    fw = (btn->w * 200 + 500) / 1000;
    pf_shot_opts(&opt, 1);
    opt.hold_permille = reset_perm;
    n = begin_render(L, &opt);
    if (n != 1 || !is_full(&g_areas[0])) {
        fprintf(stderr, "present reset button first flush %d\n", n);
        return -1;
    }
    g_n = 0;
    g_overflow = 0;
    pf_render_btn_fill(fw + 8);
    if (g_overflow || g_n < 1) {
        fprintf(stderr, "present reset tick flushes %d\n", g_n);
        return -1;
    }
    for (i = 0; i < g_n; i++) {
        int w = (int)(g_areas[i].x2 - g_areas[i].x1 + 1);
        int h = (int)(g_areas[i].y2 - g_areas[i].y1 + 1);
        if (g_areas[i].x1 >= btn->x - 2 && g_areas[i].y1 >= btn->y - 2 &&
            g_areas[i].x2 <= btn->x + btn->w + 1 && g_areas[i].y2 <= btn->y + btn->h + 1 &&
            w <= 12 && h <= btn->h + 4)
            continue;
        fprintf(stderr, "present reset strip %d,%d %dx%d btn %d,%d %dx%d\n",
                (int)g_areas[i].x1, (int)g_areas[i].y1, w, h,
                btn->x, btn->y, btn->w, btn->h);
        return -1;
    }
    return 0;
}

int pf_test_present(void) {
    int i, p;
    lv_tick_set_cb(tick_cb);
    g_tick = 10000;
    if (open_disp(800, 1280, LV_DISPLAY_ROTATION_270, 1) != 0) goto fail;
    if (corners() != 0) goto fail;
    if (b0_present() != 0) goto fail;
    if (dots_screen("04-wifi-connecting", 0, 1) != 0) goto fail;
    if (screen_change() != 0) goto fail;
    if (hold_panel() != 0) goto fail;
    if (hold_button() != 0) goto fail;
    for (p = 0; p < 2; p++) {
        for (i = 0; i < (int)(sizeof k_dots / sizeof k_dots[0]); i++) {
            if (dots_screen(k_dots[i], p, 0) != 0) goto fail;
        }
    }
    close_disp();
    printf("present ok\n");
    return 0;
fail:
    close_disp();
    return 1;
}
