#define _POSIX_C_SOURCE 200809L
#include "lvgl.h"
#include "pngwrite.h"
#include "render.h"
#include "shot.h"
#include "app.h"
#include "screen_names.h"
#include "type.h"
#include "boot.h"
#include "prescale.h"
#include "status.h"
#include "catalog.h"
#include "theme.h"
#include "fonts.h"
#include "kbd.h"
#include "input.h"
#include "trace.h"

#include "src/misc/lv_timer_private.h"

#include <dirent.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "tests/tmp_sweep.h"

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
    (void)px_map;
    /* Screenshot canvases are not rotated. Duration is this callback only. */
    if (__builtin_expect(pf_trace_on, 0)) {
        int64_t t0 = pf_trace_now_ns();
        int x = 0, y = 0, w = 0, h = 0;
        if (area) {
            x = area->x1;
            y = area->y1;
            w = area->x2 - area->x1 + 1;
            h = area->y2 - area->y1 + 1;
        }
        pf_trace_flush(pf_trace_now_ns() - t0, x, y, w, h, 0);
    }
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

static const pf_el_t *el_named(const pf_layout_t *L, const char *name) {
    int i;
    if (!L || !name) return NULL;
    for (i = 0; i < L->n; i++) {
        const char *s = pf_str(L->els[i].name);
        if (s && strcmp(s, name) == 0) return &L->els[i];
    }
    return NULL;
}

static int rgb_is(int x, int y, uint32_t rgb) {
    const uint8_t *p;
    if (x < 0 || y < 0 || x >= g_w || y >= g_h) return 0;
    p = g_px + (size_t)y * (size_t)g_stride + (size_t)x * 4u;
    return p[0] == (uint8_t)(rgb & 0xFFu) &&
           p[1] == (uint8_t)((rgb >> 8) & 0xFFu) &&
           p[2] == (uint8_t)((rgb >> 16) & 0xFFu);
}

static int count_rgb(int x, int y, int w, int h, uint32_t rgb) {
    int i, j, n = 0;
    for (j = 0; j < h; j++) {
        for (i = 0; i < w; i++) {
            if (rgb_is(x + i, y + j, rgb)) n++;
        }
    }
    return n;
}

static int paint_layout(const pf_layout_t *L, const pf_render_opts_t *opt) {
    lv_obj_t *old;
    if (!L) return 1;
    if (ensure(L->w, L->h) != 0) return 1;
    old = lv_screen_active();
    pf_render_layout(L, opt);
    drop_old(old);
    return 0;
}

/* The "4" label is drawn before the preview. None of its colour may remain. */
static int check_bubble(int portrait, int night) {
    const pf_layout_t *L = pf_layout_get("03-wifi-password", portrait);
    const pf_el_t *prev;
    pf_render_opts_t opt;
    int n;
    if (!L) return 1;
    prev = el_named(L, "key.preview");
    if (!prev) {
        fprintf(stderr, "03 missing key.preview portrait %d\n", portrait);
        return 1;
    }
    pf_shot_opts(&opt, night);
    if (paint_layout(L, &opt) != 0) return 1;
    n = count_rgb(prev->x, prev->y, prev->w, prev->h, pf_theme_color(PF_C_TEXT));
    if (n != 0) {
        fprintf(stderr, "03 bubble has %d text px portrait %d night %d\n", n, portrait, night);
        return 1;
    }
    if (!rgb_is(prev->x + 20, prev->y + 20, pf_theme_color(PF_C_ACCENT))) {
        fprintf(stderr, "03 bubble is not accent portrait %d night %d\n", portrait, night);
        return 1;
    }
    return 0;
}

static char g_pw63[64];

static const char *pw63_text(const pf_el_t *el, const char *layout, void *ud) {
    const char *nm = pf_str(el->name);
    (void)layout;
    (void)ud;
    if (nm && strcmp(nm, "field.value") == 0) return g_pw63;
    return NULL;
}

static int check_ellipsis(void) {
    const pf_layout_t *L = pf_layout_get("03-wifi-password", 0);
    const pf_el_t *ul;
    const pf_el_t *field;
    const lv_font_t *font;
    pf_render_opts_t opt;
    int ew, top, n, wide;
    if (!L) return 1;
    ul = el_named(L, "field.underline");
    field = el_named(L, "field.value");
    if (!ul || !field) return 1;
    font = pf_font_for_style(field->style);
    if (!font) return 1;
    memset(g_pw63, 'W', 63);
    g_pw63[63] = 0;
    wide = pf_type_width_px(font, g_pw63);
    if (wide <= ul->w - 8) {
        fprintf(stderr, "63 W is %d px, underline %d\n", wide, ul->w);
        return 1;
    }
    ew = pf_type_width_px(font, "…");
    if (ew < 1) return 1;
    pf_shot_opts(&opt, 1);
    opt.caret_live = 1;
    opt.text_for = pw63_text;
    if (paint_layout(L, &opt) != 0) return 1;
    top = field->at_y - ((int)font->line_height - (int)font->base_line);
    n = count_rgb(ul->x, top, ew, (int)font->line_height, pf_theme_color(PF_C_TEXT_3));
    if (n < 1) {
        fprintf(stderr, "no text-3 ellipsis in [%d, %d)\n", ul->x, ul->x + ew);
        return 1;
    }
    return 0;
}

/* Band above the panel title. Caption or B2 sub text here means the panel
   did not cover what was drawn earlier. */
static int check_hold_band(const char *id, int portrait, const char *title) {
    const pf_layout_t *L = pf_layout_get(id, portrait);
    const lv_font_t *font;
    pf_render_opts_t opt;
    int hx, hy, asc, title_top, band_h, n;
    if (!L) return 1;
    font = pf_font_for_style(PF_STYLE_TITLE_S);
    if (!font) return 1;
    hx = pf_hold_panel_x(L->w);
    hy = L->h - 24 - 152;
    pf_shot_opts(&opt, 1);
    opt.hold_live = 1;
    opt.hold_x = hx;
    opt.hold_y = hy;
    opt.hold_fill_px = 200;
    opt.hold_title = title;
    if (paint_layout(L, &opt) != 0) return 1;
    asc = (int)font->line_height - (int)font->base_line;
    title_top = hy + 72 - asc;
    band_h = title_top - (hy + 12) - 2;
    if (band_h < 4) {
        fprintf(stderr, "%s hold title overlaps the check band\n", id);
        return 1;
    }
    n = count_rgb(hx + 12, hy + 12, 600 - 24, band_h, pf_theme_color(PF_C_TEXT));
    n += count_rgb(hx + 12, hy + 12, 600 - 24, band_h, pf_theme_color(PF_C_TEXT_2));
    if (n != 0) {
        fprintf(stderr, "%s portrait %d hold band has %d text px\n", id, portrait, n);
        return 1;
    }
    return 0;
}

static int check_pipe(int portrait) {
    const pf_layout_t *L = pf_layout_get("03-wifi-password-symbols", portrait);
    const pf_el_t *pipe;
    const pf_el_t *space;
    pf_render_opts_t opt;
    int px, py, pw, ph;
    if (!L) return 1;
    pipe = el_named(L, "key.|");
    space = el_named(L, "key.space");
    if (!pipe || !space) return 1;
    pf_kbd_preview_rect(pipe->x, pipe->y, pipe->w, &px, &py, &pw, &ph);
    if (pw != pipe->w + 32 || ph != 120 || px != pipe->x - 16 || py != pipe->y - 4 - 120) {
        fprintf(stderr, "pipe preview %d,%d %dx%d cell %d\n", px, py, pw, ph, pipe->w);
        return 1;
    }
    pf_shot_opts(&opt, 1);
    opt.live_keys = 1;
    opt.preview = "|";
    opt.preview_x = px;
    opt.preview_y = py;
    opt.preview_w = pw;
    opt.preview_h = ph;
    opt.press_x = pipe->x;
    opt.press_y = pipe->y;
    opt.press_w = pipe->w;
    opt.press_h = pipe->h;
    if (paint_layout(L, &opt) != 0) return 1;
    if (!rgb_is(pipe->x + 8, pipe->y + pipe->h / 2, pf_theme_color(PF_C_SURFACE_2))) {
        fprintf(stderr, "pipe cell not pressed portrait %d\n", portrait);
        return 1;
    }
    if (!rgb_is(space->x + 8, space->y + space->h / 2, pf_theme_color(PF_C_BG))) {
        fprintf(stderr, "space cell not resting portrait %d\n", portrait);
        return 1;
    }
    if (!rgb_is(px + 8, py + 8, pf_theme_color(PF_C_ACCENT))) {
        fprintf(stderr, "pipe preview not accent portrait %d\n", portrait);
        return 1;
    }
    if (rgb_is(px - 4, py + ph / 2, pf_theme_color(PF_C_ACCENT)) ||
        rgb_is(px + pw + 4, py + ph / 2, pf_theme_color(PF_C_ACCENT))) {
        fprintf(stderr, "pipe preview is wider than the cell portrait %d\n", portrait);
        return 1;
    }
    return 0;
}

static int zorder_checks(void) {
    int portrait, night;
    for (night = 1; night >= 0; night--) {
        for (portrait = 0; portrait < 2; portrait++) {
            if (check_bubble(portrait, night) != 0) return 1;
        }
    }
    if (check_ellipsis() != 0) return 1;
    for (portrait = 0; portrait < 2; portrait++) {
        if (check_hold_band("20c-caption", portrait, NULL) != 0) return 1;
        if (check_hold_band("B2-still-starting", portrait, "Keep holding for recovery") != 0)
            return 1;
        if (check_pipe(portrait) != 0) return 1;
    }
    if (ensure(1280, 800) != 0) return 1;
    return 0;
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
            {
                const pf_layout_t *cap = pf_layout_get("20c-caption", pass);
                const pf_layout_t *b2 = pf_layout_get("B2-still-starting", pass);
                const pf_layout_t *sym = pf_layout_get("03-wifi-password-symbols", pass);
                const pf_el_t *pipe;
                pf_render_opts_t o;
                char path[320];
                int w = pass ? 800 : 1280;
                int h = pass ? 1280 : 800;
                if (!cap || !b2 || !sym) return 1;
                pipe = el_named(sym, "key.|");
                if (!pipe) return 1;
                pf_shot_opts(&o, 1);
                o.hold_live = 1;
                o.hold_x = pf_hold_panel_x(w);
                o.hold_y = h - 24 - 152;
                o.hold_fill_px = 200;
                snprintf(path, sizeof path, "%s/%dx%d/20c-caption-hold-bottom.png", root, w, h);
                if (paint_layout(cap, &o) != 0 || shoot(path, w, h) != 0) return 1;
                o.hold_title = "Keep holding for recovery";
                snprintf(path, sizeof path, "%s/%dx%d/B2-recovery-hold-bottom.png", root, w, h);
                if (paint_layout(b2, &o) != 0 || shoot(path, w, h) != 0) return 1;
                pf_shot_opts(&o, 1);
                o.live_keys = 1;
                o.preview = "|";
                o.press_x = pipe->x;
                o.press_y = pipe->y;
                o.press_w = pipe->w;
                o.press_h = pipe->h;
                pf_kbd_preview_rect(pipe->x, pipe->y, pipe->w,
                                    &o.preview_x, &o.preview_y, &o.preview_w, &o.preview_h);
                snprintf(path, sizeof path, "%s/%dx%d/03-wifi-password-symbols-press-pipe.png",
                         root, w, h);
                if (paint_layout(sym, &o) != 0 || shoot(path, w, h) != 0) return 1;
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

static uint8_t *g_fit_px;
static int g_fit_w, g_fit_h, g_fit_stride;

static int fit_photo(const pf_el_t *el, int portrait, pf_photo_frame_t *out, void *ud) {
    (void)portrait;
    (void)ud;
    if (!el || !el->placeholder || !g_fit_px) return -1;
    out->px = g_fit_px;
    out->w = g_fit_w;
    out->h = g_fit_h;
    out->stride = g_fit_stride;
    return 0;
}

static void fill_xrgb(uint8_t *p, int w, int h, int stride, uint8_t b, uint8_t g, uint8_t r) {
    int y, x;
    for (y = 0; y < h; y++) {
        uint8_t *row = p + (size_t)y * (size_t)stride;
        for (x = 0; x < w; x++) {
            row[x * 4 + 0] = b;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = r;
            row[x * 4 + 3] = 0xff;
        }
    }
}

static int px_eq(int x, int y, const uint8_t want[4]) {
    const uint8_t *p;
    if (!g_px || x < 0 || y < 0 || x >= g_w || y >= g_h) return 0;
    p = g_px + (size_t)y * (size_t)g_stride + (size_t)x * 4u;
    return p[0] == want[0] && p[1] == want[1] && p[2] == want[2] && p[3] == want[3];
}

static int px_black(int x, int y) {
    const uint8_t *p;
    if (!g_px || x < 0 || y < 0 || x >= g_w || y >= g_h) return 0;
    p = g_px + (size_t)y * (size_t)g_stride + (size_t)x * 4u;
    return p[0] == 0 && p[1] == 0 && p[2] == 0;
}

static int render_fit(const char *id, int portrait, int w, int h) {
    const pf_layout_t *L = pf_layout_get(id, portrait);
    pf_render_opts_t opt;
    lv_obj_t *old;
    if (!L || ensure(L->w, L->h) != 0) return -1;
    g_fit_w = w;
    g_fit_h = h;
    g_fit_stride = w * 4;
    old = lv_screen_active();
    memset(&opt, 0, sizeof opt);
    opt.night = 1;
    opt.photo_for = fit_photo;
    pf_render_layout(L, &opt);
    drop_old(old);
    return 0;
}

/* Live renditions that are not the design-element size are contain-fit and centred. */
static int fit_checks(void) {
    uint8_t src[4];
    uint8_t *tall;
    g_fit_px = (uint8_t *)malloc(600u * 800u * 4u);
    if (!g_fit_px) return 1;
    fill_xrgb(g_fit_px, 600, 800, 600 * 4, 0x8c, 0x46, 0x1e);
    memcpy(src, g_fit_px, 4);
    if (render_fit("20-slideshow", 0, 600, 800) != 0) return 1;
    if (!px_eq(340, 400, src) || !px_eq(939, 400, src) || !px_black(40, 400) || !px_black(940, 400)) {
        fprintf(stderr, "landscape 600x800 is not centred on 1280x800\n");
        return 1;
    }
    free(g_fit_px);
    tall = (uint8_t *)malloc(800u * 1066u * 4u);
    if (!tall) return 1;
    g_fit_px = tall;
    fill_xrgb(g_fit_px, 800, 1066, 800 * 4, 0x1e, 0x46, 0x8c);
    memcpy(src, g_fit_px, 4);
    if (render_fit("20-slideshow", 1, 800, 1066) != 0) return 1;
    if (!px_eq(400, 107, src) || !px_eq(400, 1172, src) || !px_black(400, 0) || !px_black(400, 1173)) {
        fprintf(stderr, "portrait 800x1066 is not centred on 800x1280\n");
        return 1;
    }
    free(g_fit_px);
    g_fit_px = NULL;
    return 0;
}

static int g_inv_n;

static void on_invalidate(lv_event_t *e) {
    if (lv_event_get_code(e) == LV_EVENT_INVALIDATE_AREA) g_inv_n++;
}

/* Slideshow must sit still between transitions: no invalidate, no timer
   faster than 1 s, and the main-loop deadline is the interval remainder. */
static int idle_checks(void) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-idle-cfg-XXXXXX") != 0) cfg[0] = 0;
    char photos[384];
    if (pf_tmp_template(photos, sizeof photos, "pf1007-idle-px-XXXXXX") != 0) photos[0] = 0;
    int i;
    uint32_t left;
    lv_timer_t *tm;
    if (!mkdtemp(cfg) || !mkdtemp(photos)) return 1;
    if (pf_prescale_file("out/test-photos/small.jpg", photos, "one", "album") != 0) {
        fprintf(stderr, "idle prescale failed\n");
        return 1;
    }
    if (ensure(1280, 800) != 0) return 1;
    pf_app_test_launch(cfg, photos, 1, 3600, 0);
    for (i = 0; i < 80; i++) {
        int fd;
        struct pollfd p;
        pf_app_idle();
        lv_timer_handler();
        if (pf_app_test_quiet()) break;
        fd = pf_app_wake_fd();
        if (fd >= 0) {
            /* Drain first. A stale wake would make poll return immediately
               and this loop would not wait for the decoder. */
            pf_app_wake_drain();
            p.fd = fd;
            p.events = POLLIN;
            p.revents = 0;
            poll(&p, 1, 100);
        }
    }
    if (!pf_app_test_quiet()) {
        fprintf(stderr, "slideshow not idle, next_ms %u\n", pf_app_next_ms());
        pf_app_test_close();
        return 1;
    }
    /* match_tick stays at 1, so a refresh timer resumed by the last
       invalidate never runs and never pauses. lv_refr_now is the main
       loop's next tick. A timer that is still armed after a few refreshes
       is a real spin, not that one-shot. */
    for (i = 0; i < 4; i++) {
        lv_timer_t *refr = lv_display_get_refr_timer(lv_display_get_default());
        if (!refr || lv_timer_get_paused(refr)) break;
        lv_refr_now(NULL);
    }
    g_inv_n = 0;
    lv_display_add_event_cb(lv_display_get_default(), on_invalidate, LV_EVENT_INVALIDATE_AREA, NULL);
    pf_app_idle();
    lv_timer_handler();
    if (g_inv_n != 0) {
        fprintf(stderr, "slideshow invalidated %d times while idle\n", g_inv_n);
        pf_app_test_close();
        return 1;
    }
    tm = lv_timer_get_next(NULL);
    while (tm) {
        if (!lv_timer_get_paused(tm) && tm->period < 1000) {
            fprintf(stderr, "slideshow timer period %u still running\n", tm->period);
            pf_app_test_close();
            return 1;
        }
        tm = lv_timer_get_next(tm);
    }
    left = pf_app_next_ms();
    if (left < 3000u * 1000u) {
        fprintf(stderr, "slideshow next_ms %u is under the interval remainder\n", left);
        pf_app_test_close();
        return 1;
    }
    pf_app_test_close();
    return 0;
}

static char g_fix_sync[96];
static char g_fix_ready[96];
static char g_fix_full[96];
static char g_fix_problem[96];
static char g_fix_count[32];
static char g_fix_space[64];
static char g_fix_saved[64];

/* Same bytes as the layout when the provider is fed the design numbers. */
static const char *fix_text(const pf_el_t *el, const char *layout_text, void *ud) {
    const char *id = ud;
    const char *name = pf_str(el->name);
    (void)layout_text;
    if (!id || !name) return NULL;
    if (strcmp(id, "05y-settings-sources-syncing") == 0) {
        if (strcmp(name, "src[0].sub") == 0) return g_fix_sync;
        if (strcmp(name, "src[1].sub") == 0) return g_fix_ready;
    } else if (strcmp(id, "07y-source-detail-syncing") == 0) {
        if (strcmp(name, "info[5].value") == 0) return g_fix_sync;
    } else if (strcmp(id, "07z-source-storage-full") == 0) {
        if (strcmp(name, "info[2].value") == 0) return g_fix_full;
        if (strcmp(name, "info[3].value") == 0) return g_fix_problem;
    } else if (strcmp(id, "09-done") == 0) {
        if (strcmp(name, "progress.count") == 0) return g_fix_count;
    } else if (strcmp(id, "32-settings-about") == 0) {
        if (strcmp(name, "about[3].value") == 0) return g_fix_space;
        if (strcmp(name, "about[4].value") == 0) return g_fix_saved;
    }
    return NULL;
}

static const char *el_by_name(const pf_layout_t *L, const char *name) {
    int i;
    for (i = 0; i < L->n; i++) {
        if (strcmp(pf_str(L->els[i].name), name) == 0) return pf_str(L->els[i].text);
    }
    return NULL;
}

static int text_eq(const pf_layout_t *L, const char *name, const char *want) {
    const char *got = el_by_name(L, name);
    if (!got || strcmp(got, want) != 0) {
        fprintf(stderr, "fixture %s %s got \"%s\" want \"%s\"\n",
                pf_str(L->id), name, got ? got : "(missing)", want);
        return 1;
    }
    return 0;
}

static int progress_is_250(const pf_layout_t *L) {
    int i, saw = 0;
    for (i = 0; i < L->n; i++) {
        const pf_el_t *e = &L->els[i];
        int v;
        if (e->kind != PF_EL_PROGRESS) continue;
        saw = 1;
        v = (e->flags & PF_F_PROGRESS) ? e->aux : 0;
        if (v != 250) return 1;
    }
    return saw ? 0 : 1;
}

static int paint_same(const char *id, int progress, uint8_t *shot, uint8_t *live) {
    const pf_layout_t *L = pf_layout_get(id, 0);
    pf_render_opts_t opt;
    lv_obj_t *old;
    if (!L || ensure(1280, 800) != 0) return 1;
    memset(g_px, 0, (size_t)g_stride * 800u);
    old = lv_screen_active();
    pf_shot_opts(&opt, 1);
    pf_render_layout(L, &opt);
    drop_old(old);
    grab(shot);
    memset(g_px, 0, (size_t)g_stride * 800u);
    old = lv_screen_active();
    pf_shot_opts(&opt, 1);
    opt.text_for = fix_text;
    opt.text_ud = (void *)id;
    if (progress) {
        opt.progress_override = 1;
        opt.progress_permille = 250;
    }
    pf_render_layout(L, &opt);
    drop_old(old);
    grab(live);
    return rows_differ(shot, live, id);
}

static int status_fixtures(uint8_t *shot, uint8_t *live) {
    const pf_layout_t *y, *detail, *full, *done, *about;
    struct tm tm;
    time_t now, tonight;
    char saved[64], space[64];
    if (ensure(1280, 800) != 0) return 1;
    now = time(NULL);
    localtime_r(&now, &tm);
    tm.tm_hour = 22;
    tm.tm_min = 41;
    tm.tm_sec = 0;
    tm.tm_isdst = -1;
    tonight = mktime(&tm);
    pf_status_syncing_line(340, 1284, g_fix_sync, sizeof g_fix_sync);
    pf_status_ready_line(212, tonight, now, 0, g_fix_ready, sizeof g_fix_ready);
    pf_status_full_photos_line(1180, 1284, g_fix_full, sizeof g_fix_full);
    pf_status_full_status(g_fix_problem, sizeof g_fix_problem);
    pf_status_progress_count(12, 48, g_fix_count, sizeof g_fix_count);
    if (pf_status_progress_permille(12, 48) != 250) return 1;
    if (pf_about_format(1284, 3150000000ull, 5050000000ull, 7250000000ull,
                        saved, sizeof saved, space, sizeof space) != 0)
        return 1;
    snprintf(g_fix_saved, sizeof g_fix_saved, "%s", saved);
    snprintf(g_fix_space, sizeof g_fix_space, "%s", space);
    y = pf_layout_get("05y-settings-sources-syncing", 0);
    detail = pf_layout_get("07y-source-detail-syncing", 0);
    full = pf_layout_get("07z-source-storage-full", 0);
    done = pf_layout_get("09-done", 0);
    about = pf_layout_get("32-settings-about", 0);
    if (!y || !detail || !full || !done || !about) return 1;
    if (text_eq(y, "src[0].sub", g_fix_sync) || text_eq(y, "src[1].sub", g_fix_ready) ||
        text_eq(y, "src[0].status", "Syncing") || text_eq(y, "src[1].status", "Ready") ||
        text_eq(detail, "info[5].value", g_fix_sync) ||
        text_eq(detail, "info[4].value", "First copy still running") ||
        text_eq(full, "info[2].value", g_fix_full) ||
        text_eq(full, "info[3].value", g_fix_problem) ||
        text_eq(done, "progress.count", g_fix_count) || progress_is_250(done) ||
        text_eq(about, "about[3].value", g_fix_space) ||
        text_eq(about, "about[4].value", g_fix_saved) ||
        text_eq(about, "about[5].value", "Today, 9:12 AM"))
        return 1;
    pf_saved_usage_test_hook(1, 1284, 3150000000ull, 5050000000ull, 7250000000ull);
    if (paint_same("05y-settings-sources-syncing", 0, shot, live) ||
        paint_same("07y-source-detail-syncing", 0, shot, live) ||
        paint_same("07z-source-storage-full", 0, shot, live) ||
        paint_same("09-done", 1, shot, live) ||
        paint_same("32-settings-about", 0, shot, live)) {
        pf_saved_usage_test_hook(0, 0, 0, 0, 0);
        return 1;
    }
    pf_saved_usage_test_hook(0, 0, 0, 0, 0);
    printf("status fixtures ok\n");
    return 0;
}

/* Every landscape --screen framebuffer against the screenshot renderer. */
static int match_screens(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-match-XXXXXX") != 0) dir[0] = 0;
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
    if (zorder_checks() != 0) return 1;
    if (fit_checks() != 0) return 1;
    if (idle_checks() != 0) return 1;
    if (status_fixtures(shot, live) != 0) return 1;
    printf("match %d\n", n);
    free(shot);
    free(live);
    return 0;
}

static int pump_quiet(void) {
    int i;
    for (i = 0; i < 80; i++) {
        int fd;
        struct pollfd p;
        pf_app_idle();
        lv_timer_handler();
        if (pf_app_test_quiet()) return 0;
        fd = pf_app_wake_fd();
        if (fd >= 0) {
            pf_app_wake_drain();
            p.fd = fd;
            p.events = POLLIN;
            p.revents = 0;
            poll(&p, 1, 100);
        }
    }
    return 1;
}

static int wipe_renditions(const char *dir) {
    DIR *d;
    struct dirent *de;
    int n = 0;
    d = opendir(dir);
    if (!d) return -1;
    while ((de = readdir(d)) != NULL) {
        char path[512];
        if (de->d_name[0] == '.') continue;
        if (!strstr(de->d_name, ".jpg") && !strstr(de->d_name, ".json")) continue;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (unlink(path) == 0) n++;
    }
    closedir(d);
    return n;
}

static void settle_watch(void) {
    int i;
    for (i = 0; i < 40; i++) {
        int fd = pf_app_watch_fd();
        struct pollfd p;
        if (fd < 0) return;
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        if (poll(&p, 1, 25) > 0) {
            pf_app_watch_drain();
            return;
        }
    }
}

/* dir +1 next, -1 previous. autosleep > 0 waits that many seconds, then idle. */
static int samples_return_case(int dir, int interval_s, int autosleep) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-ret-cfg-XXXXXX") != 0) cfg[0] = 0;
    char photos[384];
    if (pf_tmp_template(photos, sizeof photos, "pf1007-ret-px-XXXXXX") != 0) photos[0] = 0;
    char defs[384];
    if (pf_tmp_template(defs, sizeof defs, "pf1007-ret-def-XXXXXX") != 0) defs[0] = 0;
    const char *how = autosleep ? "auto" : (dir > 0 ? "next" : "prev");
    if (!mkdtemp(cfg) || !mkdtemp(photos) || !mkdtemp(defs)) return 1;
    if (pf_prescale_file("out/test-photos/small.jpg", photos, "user", "Family") != 0 ||
        pf_prescale_file("out/test-photos/small.jpg", defs, "sample", "pf1007-defaults") != 0) {
        fprintf(stderr, "samples return %s: prescale failed\n", how);
        return 1;
    }
    if (setenv("PF_DEFAULTS_DIR", defs, 1) != 0) return 1;
    if (ensure(1280, 800) != 0) return 1;
    pf_app_test_launch(cfg, photos, 1, interval_s, 0);
    if (pump_quiet() != 0) {
        fprintf(stderr, "samples return %s: slideshow not idle\n", how);
        pf_app_test_close();
        return 1;
    }
    if (pf_app_test_on_samples()) {
        fprintf(stderr, "samples return %s: started on defaults\n", how);
        pf_app_test_close();
        return 1;
    }
    if (wipe_renditions(photos) < 3) {
        fprintf(stderr, "samples return %s: could not remove the user renditions\n", how);
        pf_app_test_close();
        return 1;
    }
    settle_watch();
    pf_app_idle();
    lv_timer_handler();
    if (pf_app_test_on_samples()) {
        fprintf(stderr, "samples return %s: left before the next change\n", how);
        pf_app_test_close();
        return 1;
    }
    if (autosleep) {
        sleep((unsigned)autosleep);
        pf_app_idle();
        lv_timer_handler();
    } else {
        pf_app_test_nav(dir);
        pf_app_idle();
        lv_timer_handler();
    }
    if (!pf_app_test_on_samples()) {
        fprintf(stderr, "samples return %s: still on user photos (screen %s)\n",
                how, pf_app_test_screen());
        pf_app_test_close();
        return 1;
    }
    pf_app_test_close();
    return 0;
}

static int64_t g_clk;

static int64_t clk_now(void) { return g_clk; }

/* Deterministic clock. Remove one of two, then the last. Samples come back
   on the next interval, not when the directory is emptied. */
static int remove_clock_case(void) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-rmclk-cfg-XXXXXX") != 0) cfg[0] = 0;
    char photos[384];
    if (pf_tmp_template(photos, sizeof photos, "pf1007-rmclk-px-XXXXXX") != 0) photos[0] = 0;
    char defs[384];
    if (pf_tmp_template(defs, sizeof defs, "pf1007-rmclk-def-XXXXXX") != 0) defs[0] = 0;
    const char *path;
    int i, run, rc = 0;
    if (!mkdtemp(cfg) || !mkdtemp(photos) || !mkdtemp(defs)) return 1;
    if (pf_prescale_file("out/test-photos/small.jpg", photos, "aaa", "Family") != 0 ||
        pf_prescale_file("out/test-photos/hd.jpg", photos, "bbb", "Family") != 0 ||
        pf_prescale_file("out/test-photos/wide.jpg", defs, "sample", "pf1007-defaults") != 0) {
        fprintf(stderr, "remove clock: prescale failed\n");
        return 1;
    }
    if (setenv("PF_DEFAULTS_DIR", defs, 1) != 0) return 1;
    if (ensure(1280, 800) != 0) return 1;
    g_clk = 8000000;
    pf_app_test_set_clock(clk_now);
    pf_app_test_launch(cfg, photos, 1, 30, 0);
    if (pump_quiet() != 0) {
        fprintf(stderr, "remove clock: slideshow not idle\n");
        rc = 1;
        goto out;
    }
    path = pf_app_test_path();
    if (!path || !strstr(path, "/aaa.")) {
        fprintf(stderr, "remove clock: started on %s\n", path ? path : "");
        rc = 1;
        goto out;
    }
    {
        char gone[512];
        snprintf(gone, sizeof gone, "%s/aaa.land.jpg", photos);
        unlink(gone);
        snprintf(gone, sizeof gone, "%s/aaa.port.jpg", photos);
        unlink(gone);
        snprintf(gone, sizeof gone, "%s/aaa.json", photos);
        unlink(gone);
    }
    settle_watch();
    pf_app_idle();
    lv_timer_handler();
    if (pf_app_test_on_samples() || !strstr(pf_app_test_path(), "/aaa.")) {
        fprintf(stderr, "remove clock: left aaa before the interval (%s)\n", pf_app_test_path());
        rc = 1;
        goto out;
    }
    g_clk += 30000;
    run = 0;
    for (i = 0; i < 80; i++) {
        uint32_t w;
        int fd;
        struct pollfd p;
        pf_app_idle();
        lv_timer_handler();
        w = pf_app_next_ms();
        if (w == 0) {
            run++;
            if (run > 1) {
                fprintf(stderr, "remove clock: deadline stayed 0\n");
                rc = 1;
                goto out;
            }
        } else {
            run = 0;
        }
        path = pf_app_test_path();
        if (path && strstr(path, "/bbb.") && pf_app_test_quiet()) break;
        fd = pf_app_wake_fd();
        if (fd >= 0) {
            pf_app_wake_drain();
            p.fd = fd;
            p.events = POLLIN;
            p.revents = 0;
            poll(&p, 1, 100);
        }
    }
    path = pf_app_test_path();
    if (pf_app_test_on_samples() || !path || !strstr(path, "/bbb.") || strstr(path, "/aaa.")) {
        fprintf(stderr, "remove clock: next photo is %s samples %d\n",
                path ? path : "", pf_app_test_on_samples());
        rc = 1;
        goto out;
    }
    if (wipe_renditions(photos) < 3) {
        fprintf(stderr, "remove clock: could not remove bbb\n");
        rc = 1;
        goto out;
    }
    settle_watch();
    pf_app_idle();
    lv_timer_handler();
    if (pf_app_test_on_samples()) {
        fprintf(stderr, "remove clock: samples returned before the next change\n");
        rc = 1;
        goto out;
    }
    g_clk += 30000;
    run = 0;
    for (i = 0; i < 80; i++) {
        uint32_t w;
        int fd;
        struct pollfd p;
        pf_app_idle();
        lv_timer_handler();
        w = pf_app_next_ms();
        if (w == 0) {
            run++;
            if (run > 1) {
                fprintf(stderr, "remove clock: deadline stayed 0 after the last photo\n");
                rc = 1;
                goto out;
            }
        } else {
            run = 0;
        }
        if (pf_app_test_on_samples() && pf_app_test_quiet()) break;
        fd = pf_app_wake_fd();
        if (fd >= 0) {
            pf_app_wake_drain();
            p.fd = fd;
            p.events = POLLIN;
            p.revents = 0;
            poll(&p, 1, 100);
        }
    }
    if (!pf_app_test_on_samples()) {
        fprintf(stderr, "remove clock: samples did not return (screen %s path %s)\n",
                pf_app_test_screen(), pf_app_test_path());
        rc = 1;
    }
out:
    pf_app_test_close();
    pf_app_test_set_clock(NULL);
    return rc;
}

static int samples_return_checks(void) {
    int rc = 0;
    if (remove_clock_case() != 0) rc = 1;
    else if (samples_return_case(1, 3600, 0) != 0) rc = 1;
    else if (samples_return_case(-1, 3600, 0) != 0) rc = 1;
    else if (samples_return_case(0, 5, 6) != 0) rc = 1;
    unsetenv("PF_DEFAULTS_DIR");
    if (rc == 0) printf("samples return ok\n");
    return rc;
}

/* Physical 800x1280, then the LVGL rotation the slideshow uses.
   Buffer bytes follow the pre-rotation size. Callers sample the active
   draw-buf header, which is the logical size after a swap. */
static int canvas_phys(lv_display_rotation_t rot) {
    size_t sz;
    int st;
    if (g_disp) {
        lv_display_delete(g_disp);
        free(g_px);
        g_disp = NULL;
        g_px = NULL;
    }
    g_disp = lv_display_create(800, 1280);
    if (!g_disp) return -1;
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_rotation(g_disp, rot);
    st = (int)lv_draw_buf_width_to_stride(800, LV_COLOR_FORMAT_XRGB8888);
    sz = (size_t)st * 1280u;
    if (posix_memalign((void **)&g_px, 64, sz) != 0) return -1;
    memset(g_px, 0, sz);
    lv_display_set_buffers(g_disp, g_px, NULL, (uint32_t)sz, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(g_disp, flush_cb);
    g_w = 800;
    g_h = 1280;
    g_stride = st;
    return 0;
}

static void drop_canvas(void) {
    if (g_disp) {
        lv_display_delete(g_disp);
        g_disp = NULL;
    }
    free(g_px);
    g_px = NULL;
    g_w = 0;
    g_h = 0;
}

static int chan_max(const uint8_t *p, uint32_t rgb) {
    int dr = (int)p[2] - (int)((rgb >> 16) & 255);
    int dg = (int)p[1] - (int)((rgb >> 8) & 255);
    int db = (int)p[0] - (int)(rgb & 255);
    if (dr < 0) dr = -dr;
    if (dg < 0) dg = -dg;
    if (db < 0) db = -db;
    if (dr < dg) dr = dg;
    if (dr < db) dr = db;
    return dr;
}

/* Glyph cores: far from the surface fill and close to the text color. */
static int count_text_px(const uint8_t *px, int stride, int bw, int bh,
                         int x, int y, int w, int h, uint32_t surf, uint32_t ink) {
    int i, j, n = 0;
    if (!px || stride < 4) return -1;
    for (j = 0; j < h; j++) {
        for (i = 0; i < w; i++) {
            const uint8_t *p;
            int dx = x + i, dy = y + j;
            if (dx < 0 || dy < 0 || dx >= bw || dy >= bh) continue;
            p = px + (size_t)dy * (size_t)stride + (size_t)dx * 4u;
            if (chan_max(p, surf) <= 24) continue;
            if (chan_max(p, ink) > 40) continue;
            n++;
        }
    }
    return n;
}

static int count_fill_px(const uint8_t *px, int stride, int bw, int bh,
                         int x, int y, int w, int h, uint32_t surf) {
    int i, j, n = 0;
    if (!px || stride < 4) return -1;
    for (j = 0; j < h; j++) {
        for (i = 0; i < w; i++) {
            const uint8_t *p;
            int dx = x + i, dy = y + j;
            if (dx < 0 || dy < 0 || dx >= bw || dy >= bh) continue;
            p = px + (size_t)dy * (size_t)stride + (size_t)dx * 4u;
            if (chan_max(p, surf) <= 8) n++;
        }
    }
    return n;
}

static int center_far(const uint8_t *px, int stride, int bw, int bh, uint32_t surf) {
    const uint8_t *p;
    if (!px || stride < 4 || bw < 2 || bh < 2) return 0;
    p = px + (size_t)(bh / 2) * (size_t)stride + (size_t)(bw / 2) * 4u;
    return chan_max(p, surf) > 24;
}

/* when == NULL keeps the EXIF date. when == "" clears it. */
static int rewrite_when(const char *dir, const char *when) {
    char path[512];
    char buf[4096];
    char out[4096];
    FILE *f;
    size_t n;
    char *p;
    char *q;
    int wr;
    if (!when) return 0;
    snprintf(path, sizeof path, "%s/room.json", dir);
    f = fopen(path, "rb");
    if (!f) return -1;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    if (n == 0 || n >= sizeof buf - 1) return -1;
    buf[n] = 0;
    p = strstr(buf, "\"datetime_original\":\"");
    if (!p) return -1;
    p += strlen("\"datetime_original\":\"");
    q = strchr(p, '"');
    if (!q) return -1;
    wr = snprintf(out, sizeof out, "%.*s%s%s", (int)(p - buf), buf, when, q);
    if (wr < 0 || (size_t)wr >= sizeof out) return -1;
    f = fopen(path, "wb");
    if (!f) return -1;
    if (fputs(out, f) < 0) {
        fclose(f);
        return -1;
    }
    if (fclose(f) != 0) return -1;
    return 0;
}

static int prep_photos(char *dir, const char *album, const char *when) {
    if (!mkdtemp(dir)) return -1;
    if (pf_prescale_file("out/test-photos/tall.jpg", dir, "room", album) != 0) return -1;
    if (rewrite_when(dir, when) != 0) return -1;
    return 0;
}

/* Stop on the first quiet frame. Briefly expires after 8 s, so do not keep pumping. */
static int pump_live(int want_caption) {
    int i;
    for (i = 0; i < 100; i++) {
        int fd;
        struct pollfd p;
        const char *live;
        int is_cap;
        pf_app_idle();
        lv_timer_handler();
        if (!pf_app_test_quiet()) {
            fd = pf_app_wake_fd();
            if (fd >= 0) {
                pf_app_wake_drain();
                p.fd = fd;
                p.events = POLLIN;
                p.revents = 0;
                poll(&p, 1, 50);
            }
            continue;
        }
        live = pf_app_test_live();
        is_cap = live && strcmp(live, "20c-caption") == 0;
        if (is_cap == want_caption) return 0;
        return -1;
    }
    return -1;
}

static int run_caption_cell(const char *name, const char *photos, int caps, int night,
                            int portrait, int want_text) {
    char cfg[] = "/tmp/pf1007-capc-XXXXXX";
    const uint8_t *px = NULL;
    int stride = 0, bw = 0, bh = 0;
    int bx, by, rw, rh;
    int text_n, fill_n, far, quiet, is_cap;
    uint32_t surf, ink;
    lv_display_t *d;
    lv_draw_buf_t *b;
    const char *live;
    lv_display_rotation_t want_rot;

    if (portrait) {
        if (canvas_phys(LV_DISPLAY_ROTATION_0) != 0) return -1;
        pf_app_test_set_portrait(1);
        bx = 32 + 8;
        by = 1005 + 8;
        rw = 528 - 16;
        rh = 243 - 16;
        want_rot = LV_DISPLAY_ROTATION_0;
    } else {
        if (canvas_phys(LV_DISPLAY_ROTATION_270) != 0) return -1;
        pf_app_test_set_portrait(0);
        bx = 32 + 8;
        by = 629 + 8;
        rw = 946 - 16;
        rh = 139 - 16;
        want_rot = LV_DISPLAY_ROTATION_270;
    }
    pf_app_test_set_night(night);
    if (!mkdtemp(cfg)) {
        fprintf(stderr, "caption %s: mkdtemp\n", name);
        return -1;
    }
    pf_app_test_launch(cfg, photos, 1, 3600, caps);
    if (pump_live(want_text) != 0) {
        fprintf(stderr, "caption %s: quiet %d live %s\n", name, pf_app_test_quiet(),
                pf_app_test_live());
        pf_app_test_close();
        return -1;
    }
    pf_app_render();
    d = lv_display_get_default();
    b = d ? lv_display_get_buf_active(d) : NULL;
    if (!d || !b || !b->data || lv_display_get_rotation(d) != want_rot) {
        fprintf(stderr, "caption %s: display\n", name);
        pf_app_test_close();
        return -1;
    }
    px = b->data;
    stride = (int)b->header.stride;
    bw = (int)b->header.w;
    bh = (int)b->header.h;
    if (portrait) {
        if (bw != 800 || bh != 1280) {
            fprintf(stderr, "caption %s: logical %dx%d\n", name, bw, bh);
            pf_app_test_close();
            return -1;
        }
    } else if (bw != 1280 || bh != 800) {
        fprintf(stderr, "caption %s: logical %dx%d\n", name, bw, bh);
        pf_app_test_close();
        return -1;
    }
    surf = pf_theme_color(PF_C_SURFACE);
    ink = pf_theme_color(PF_C_TEXT);
    text_n = count_text_px(px, stride, bw, bh, bx, by, rw, rh, surf, ink);
    fill_n = count_fill_px(px, stride, bw, bh, bx, by, rw, rh, surf);
    far = center_far(px, stride, bw, bh, surf);
    live = pf_app_test_live();
    is_cap = live && strcmp(live, "20c-caption") == 0;
    quiet = pf_app_test_quiet();
    pf_app_test_close();
    if (!far || !quiet) {
        fprintf(stderr, "caption %s: photo not up text %d fill %d\n", name, text_n, fill_n);
        return -1;
    }
    if (want_text) {
        if (!is_cap || text_n < 2000) {
            fprintf(stderr, "caption %s: text %d fill %d live %s surf %06x ink %06x\n",
                    name, text_n, fill_n, live ? live : "", surf & 0xffffffu, ink & 0xffffffu);
            return -1;
        }
    } else if (is_cap || text_n >= 200 || fill_n >= 4000) {
        fprintf(stderr, "caption %s: box text %d fill %d live %s\n",
                name, text_n, fill_n, live ? live : "");
        return -1;
    }
    return 0;
}

/* Live slideshow. Sheets of 20c-caption paint layout strings (text_for is
   NULL), so a missing live line does not change 20c-caption.png.
   visual_diff.py already compares that sheet in both sizes and both themes. */
static int caption_pixels(void) {
    char room[] = "/tmp/pf1007-capr-XXXXXX";
    char iso[] = "/tmp/pf1007-capi-XXXXXX";
    char blank[] = "/tmp/pf1007-capb-XXXXXX";
    int caps, night, portrait;
    if (access("out/test-photos/tall.jpg", R_OK) != 0) {
        fprintf(stderr, "caption pixels: missing tall.jpg\n");
        return 1;
    }
    if (prep_photos(room, "North Room", NULL) != 0 ||
        prep_photos(iso, "", "2024-03-15 12:00:00") != 0 ||
        prep_photos(blank, "synology", "") != 0) {
        fprintf(stderr, "caption pixels: prescale\n");
        drop_canvas();
        return 1;
    }
    for (caps = 0; caps <= 2; caps++) {
        for (night = 1; night >= 0; night--) {
            for (portrait = 0; portrait <= 1; portrait++) {
                char name[40];
                snprintf(name, sizeof name, "c%d-%s-%s", caps, night ? "night" : "day",
                         portrait ? "port" : "land");
                if (run_caption_cell(name, room, caps, night, portrait, caps != 0) != 0) {
                    drop_canvas();
                    return 1;
                }
            }
        }
    }
    if (run_caption_cell("iso", iso, 2, 1, 0, 1) != 0 ||
        run_caption_cell("blank", blank, 2, 1, 0, 0) != 0) {
        drop_canvas();
        return 1;
    }
    drop_canvas();
    printf("caption pixels ok\n");
    return 0;
}

extern int pf_test_present(void);

int main(int argc, char **argv) {
    int pixels = 0;
    lv_init();
    pf_trace_init();
    if (pf_shot_prepare() != 0) return 1;
    if (argc > 1 && strcmp(argv[1], "--caption-pixels") == 0) pixels = 1;
    if (argc > 1 && strcmp(argv[1], "--match") == 0) {
        if (pf_test_present() != 0) return 1;
        pixels = 1;
    }
    if (pixels) {
        lv_tick_set_cb(tick_cb);
        if (caption_pixels() != 0) return 1;
    }
    if (argc > 1 && strcmp(argv[1], "--match") == 0) {
        lv_tick_set_cb(match_tick);
        if (samples_return_checks() != 0) return 1;
        return match_screens();
    }
    if (pixels) return 0;
    lv_tick_set_cb(tick_cb);
    if (render_theme(1) != 0) return 1;
    if (render_theme(0) != 0) return 1;
    return 0;
}
