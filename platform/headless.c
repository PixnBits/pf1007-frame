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

#include "src/misc/lv_timer_private.h"

#include <poll.h>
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
    char cfg[] = "/tmp/pf1007-idle-cfg-XXXXXX";
    char photos[] = "/tmp/pf1007-idle-px-XXXXXX";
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
    if (fit_checks() != 0) return 1;
    if (idle_checks() != 0) return 1;
    printf("match %d\n", n);
    free(shot);
    free(live);
    return 0;
}

extern int pf_test_present(void);

int main(int argc, char **argv) {
    lv_init();
    if (pf_shot_prepare() != 0) return 1;
    if (argc > 1 && strcmp(argv[1], "--match") == 0) {
        if (pf_test_present() != 0) return 1;
        lv_tick_set_cb(match_tick);
        return match_screens();
    }
    lv_tick_set_cb(tick_cb);
    if (render_theme(1) != 0) return 1;
    if (render_theme(0) != 0) return 1;
    return 0;
}
