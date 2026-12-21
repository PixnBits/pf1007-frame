#define _POSIX_C_SOURCE 200809L
/* Headless slideshow touches through the frame's service_touch path.
   The fd is a socketpair. Nothing here opens a device node. */
#include "app.h"
#include "backend.h"
#include "config.h"
#include "priv.h"
#include "source_flow.h"
#include "store.h"
#include "source_live.h"
#include "mock_net.h"
#include "decoder.h"
#include "input.h"
#include "layout_gen.h"
#include "icons_gen.h"
#include "theme.h"
#include "mt.h"
#include "touch_svc.h"
#include "prescale.h"
#include "status.h"
#include "trace.h"
#include "type.h"
#include "fonts.h"
#include "render.h"
#include "zone.h"
#include "sun.h"
#include "tz_places.h"
#include "accel.h"
#include "fb_present.h"
#include "supervise.h"
#include "worker.h"
#include "src/net/ca.h"
#include "src/net/timepol.h"
#include "src/update/fetch.h"
#include "src/update/service.h"

#include "lvgl.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <linux/input.h>
#include "tmp_sweep.h"

static int g_fail;
static int64_t g_ms = 1000000;
static int g_rd = -1;
static int g_wr = -1;
static int g_id = 1;
static lv_display_t *g_disp;
static uint8_t *g_px;
static uint8_t *g_snap;
static int g_portrait;
static int g_flushes;
static int g_full;
static int g_stride;
static int g_buf_w, g_buf_h;
static size_t g_px_bytes;
static int g_watch;
static int g_mid_npix;
static char g_lines[64][320];
static int g_nlines;
static int g_drains;
static int g_cap_fd = -1;
static int g_err_fd = -1;

static int64_t fake_now(void) { return g_ms; }
static uint32_t fake_tick(void) { return (uint32_t)g_ms; }

/* The fetcher clock. Not the UI clock. Declared here so this file does not
   include clock.h, which requires PF_SOURCE_DATE_EPOCH. */
void pf_clock_test_hooks(time_t (*now_fn)(void), int (*set_fn)(time_t t));
void pf_clock_test_set_trusted(int on);
void pf_net_test_paths(const char *resolv_path, const char *route_path);
int pf_net_link_up(void);
static time_t g_live_now = 1893456000;
static time_t live_now(void) { return g_live_now; }
static int live_set(time_t t) {
    g_live_now = t;
    return 0;
}

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        g_fail++; \
    } \
} while (0)

/* The reader is this thread. A blocking write of a full socket deadlocks
   it. Drain whole events, then retry. SOCK_SEQPACKET keeps each write one
   event, so a drain cannot split a struct. */
static void drain_touch(void) {
    g_drains++;
    if (g_rd >= 0) pf_touch_svc_fd(g_rd, g_ms);
}

static void ev(unsigned short type, unsigned short code, int value) {
    struct input_event e;
    int spins = 0;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.code = code;
    e.value = value;
    for (;;) {
        ssize_t n = write(g_wr, &e, sizeof e);
        if (n == (ssize_t)sizeof e) return;
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (++spins > 100000) break;
            drain_touch();
            continue;
        }
        break;
    }
    fprintf(stderr, "event write failed\n");
    g_fail++;
}

static void syn(void) { ev(EV_SYN, SYN_REPORT, 0); }

static void finger_down(int x, int y) {
    ev(EV_ABS, ABS_MT_SLOT, 0);
    ev(EV_ABS, ABS_MT_TRACKING_ID, g_id++);
    ev(EV_ABS, ABS_MT_POSITION_X, x);
    ev(EV_ABS, ABS_MT_POSITION_Y, y);
    ev(EV_KEY, BTN_TOUCH, 1);
    ev(EV_ABS, ABS_X, x);
    ev(EV_ABS, ABS_Y, y);
    syn();
}

static void finger_move(int x, int y) {
    ev(EV_ABS, ABS_MT_SLOT, 0);
    ev(EV_ABS, ABS_MT_POSITION_X, x);
    ev(EV_ABS, ABS_MT_POSITION_Y, y);
    ev(EV_ABS, ABS_X, x);
    ev(EV_ABS, ABS_Y, y);
    syn();
}

static void finger_up(void) {
    ev(EV_ABS, ABS_MT_SLOT, 0);
    ev(EV_ABS, ABS_MT_TRACKING_ID, -1);
    ev(EV_KEY, BTN_TOUCH, 0);
    syn();
}

static void service(void) {
    pf_touch_svc_fd(g_rd, g_ms);
    pf_app_idle();
    lv_timer_handler();
}

/* Device loop: touch, then lv_timer_handler, then idle. service() stays
   the older order for the checks above this file's bar cases. */
static void device_turn(void) {
    pf_touch_svc_fd(g_rd, g_ms);
    lv_timer_handler();
    pf_app_idle();
}

/* Timer wakes while the finger stays down. No new evdev data. */
static void hold_for(int ms) {
    int left = ms;
    while (left > 0) {
        int step = left > 33 ? 33 : left;
        g_ms += step;
        left -= step;
        lv_timer_handler();
        pf_app_idle();
    }
}

static void tap_dev(int x, int y) {
    finger_down(x, y);
    device_turn();
    finger_up();
    device_turn();
}

static void swipe_dev(int x0, int y0, int x1, int y1) {
    int i;
    g_ms += 500;
    finger_down(x0, y0);
    device_turn();
    g_ms += 100;
    for (i = 1; i <= 10; i++) {
        int x = x0 + (x1 - x0) * i / 10;
        int y = y0 + (y1 - y0) * i / 10;
        finger_move(x, y);
    }
    finger_up();
    device_turn();
}

static void tap(int x, int y) {
    /* Down and up are separate reads, as on the device. The crash was on press. */
    g_ms += 500;
    finger_down(x, y);
    service();
    finger_up();
    service();
}

static void swipe(int x0, int y0, int x1, int y1) {
    int i;
    g_ms += 500;
    finger_down(x0, y0);
    service();
    for (i = 1; i <= 10; i++) {
        int x = x0 + (x1 - x0) * i / 10;
        int y = y0 + (y1 - y0) * i / 10;
        finger_move(x, y);
    }
    finger_up();
    service();
}

static int pump(void) {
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

static void expire_chip_and_caption(void) {
    /* The flush already ran. Latch the 10 s chip from that present, then
       step past it. Caption is 8 s and is not restarted. */
    pf_app_idle();
    lv_timer_handler();
    g_ms += 11000;
    pf_app_idle();
    lv_timer_handler();
    g_ms += 9000;
    pf_app_idle();
    lv_timer_handler();
}

static int copy_file(const char *src, const char *dst) {
    FILE *in, *out;
    char buf[4096];
    size_t n;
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
    if (fclose(out) != 0) return -1;
    return 0;
}

static void wipe(const char *dir) {
    /* Only the rendition names this test writes. */
    const char *stems[] = {
        "one", "two", "partial", "sample", "extra", "p1", "p2", "p3", "p4",
        "a1", "a2", "a3", "a4", "a5", "aaa", "bbb", "ccc", "ddd",
        "solo", "s1", "s2", "s3"
    };
    int i, n = (int)(sizeof stems / sizeof stems[0]);
    for (i = 0; i < n; i++) {
        char path[512];
        snprintf(path, sizeof path, "%s/%s.land.jpg", dir, stems[i]);
        unlink(path);
        snprintf(path, sizeof path, "%s/%s.port.jpg", dir, stems[i]);
        unlink(path);
        snprintf(path, sizeof path, "%s/%s.json", dir, stems[i]);
        unlink(path);
    }
}

static void rgb_bbox(const uint8_t *a, const uint8_t *b,
                     int *x0, int *y0, int *x1, int *y1, int *npix);

static int area_is_full(const lv_area_t *area) {
    int hor, ver, w, h;
    if (!area || !g_disp) return 0;
    hor = (int)lv_display_get_horizontal_resolution(g_disp);
    ver = (int)lv_display_get_vertical_resolution(g_disp);
    w = area->x2 - area->x1 + 1;
    h = area->y2 - area->y1 + 1;
    return w == hor && h == ver;
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
    g_flushes++;
    if (area_is_full(area)) g_full++;
    if (g_watch && px && g_snap && px == g_px) {
        int x0, y0, x1, y1, npix;
        rgb_bbox(g_snap, px, &x0, &y0, &x1, &y1, &npix);
        if (npix > g_mid_npix) g_mid_npix = npix;
        printf("zone flush %d px_eq=1 pixels=%d area=%d,%d %dx%d\n",
               g_flushes, npix,
               area ? area->x1 : 0, area ? area->y1 : 0,
               area ? area->x2 - area->x1 + 1 : 0,
               area ? area->y2 - area->y1 + 1 : 0);
    } else if (g_watch) {
        printf("zone flush %d px_eq=%d\n", g_flushes, px == g_px);
    }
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

static int orient_points(int *lx, int *ly, int *cx, int *cy, int *rx, int *ry,
                         int *sx0, int *sy0, int *sx1, int *sy1,
                         int *px0, int *py0, int *px1, int *py1) {
    if (!g_portrait) {
        /* Device raw thirds. Right (320,840), left (320,120). */
        *lx = 320; *ly = 120;
        *cx = 320; *cy = 480;
        *rx = 320; *ry = 840;
        *sx0 = 320; *sy0 = 750; *sx1 = 320; *sy1 = 375;
        *px0 = 320; *py0 = 375; *px1 = 320; *py1 = 750;
        return 0;
    }
    /* Portrait logical x is the panel x. Thirds of 800. */
    *lx = 80; *ly = 480;
    *cx = 320; *cy = 480;
    *rx = 560; *ry = 480;
    *sx0 = 560; *sy0 = 480; *sx1 = 160; *sy1 = 480;
    *px0 = 160; *py0 = 480; *px1 = 560; *py1 = 480;
    return 0;
}

static int launch(const char *cfg, const char *photos, int *inited) {
    lv_display_set_rotation(g_disp, g_portrait ? LV_DISPLAY_ROTATION_0 : LV_DISPLAY_ROTATION_270);
    pf_app_test_set_portrait(g_portrait);
    if (!*inited) {
        pf_app_init(cfg, photos);
        *inited = 1;
    }
    pf_app_test_launch(cfg, photos, 1, 3600, 1);
    if (strcmp(pf_app_test_live(), "20e-no-photos-yet") == 0) {
        pf_app_idle();
        lv_timer_handler();
        return 0;
    }
    if (pump() != 0) return -1;
    return 0;
}

static int scenario(const char *user, const char *defs, const char *stage, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-cfg-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    char path[512];
    const char *shown;
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    wipe(defs);

    /* No photos. */
    if (launch(cfg, user, inited) != 0) return -1;
    CHECK(strcmp(pf_app_test_live(), "20e-no-photos-yet") == 0);
    expire_chip_and_caption();
    tap(lx, ly);
    tap(cx, cy);
    tap(rx, ry);
    swipe(sx0, sy0, sx1, sy1);
    swipe(px0, py0, px1, py1);
    CHECK(strcmp(pf_app_test_live(), "20e-no-photos-yet") == 0);
    pf_app_test_close();

    /* Samples. Chip must leave before the taps. */
    if (pf_prescale_file("out/test-photos/small.jpg", defs, "sample", "pf1007-defaults") != 0)
        return -1;
    if (launch(cfg, user, inited) != 0) return -1;
    CHECK(pf_app_test_on_samples() == 1);
    CHECK(strcmp(pf_app_test_live(), "20x-sample-photos") == 0);
    expire_chip_and_caption();
    CHECK(strcmp(pf_app_test_live(), "20-slideshow") == 0);
    tap(cx, cy);
    CHECK(strcmp(pf_app_test_live(), "20t-tap-controls") == 0);
    tap(cx, cy);
    CHECK(strcmp(pf_app_test_live(), "20-slideshow") == 0);
    swipe(sx0, sy0, sx1, sy1);
    swipe(px0, py0, px1, py1);
    CHECK(pf_app_test_on_samples() == 1);

    /* Land only: a tap must not leave the samples. */
    snprintf(path, sizeof path, "%s/partial.land.jpg", user);
    if (copy_file("out/test-photos/small.jpg", path) != 0) return -1;
    tap(rx, ry);
    CHECK(pf_app_test_on_samples() == 1);
    unlink(path);

    /* Complete pair plus json, still unread inotify, then a right tap. */
    if (pf_prescale_file("out/test-photos/small.jpg", stage, "one", "Family") != 0) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", stage, "two", "Family") != 0) return -1;
    snprintf(path, sizeof path, "%s/one.land.jpg", stage);
    {
        char dst[512];
        snprintf(dst, sizeof dst, "%s/one.land.jpg", user);
        if (copy_file(path, dst) != 0) return -1;
        snprintf(path, sizeof path, "%s/one.port.jpg", stage);
        snprintf(dst, sizeof dst, "%s/one.port.jpg", user);
        if (copy_file(path, dst) != 0) return -1;
        snprintf(path, sizeof path, "%s/one.json", stage);
        snprintf(dst, sizeof dst, "%s/one.json", user);
        if (copy_file(path, dst) != 0) return -1;
        snprintf(path, sizeof path, "%s/two.land.jpg", stage);
        snprintf(dst, sizeof dst, "%s/two.land.jpg", user);
        if (copy_file(path, dst) != 0) return -1;
        snprintf(path, sizeof path, "%s/two.port.jpg", stage);
        snprintf(dst, sizeof dst, "%s/two.port.jpg", user);
        if (copy_file(path, dst) != 0) return -1;
        snprintf(path, sizeof path, "%s/two.json", stage);
        snprintf(dst, sizeof dst, "%s/two.json", user);
        if (copy_file(path, dst) != 0) return -1;
    }
    tap(rx, ry);
    if (pump() != 0) return -1;
    CHECK(pf_app_test_on_samples() == 0);
    shown = pf_app_test_path();
    CHECK(shown && strstr(shown, "/one.") != NULL);
    CHECK(strcmp(pf_app_test_live(), "20c-caption") == 0);
    expire_chip_and_caption();
    CHECK(strcmp(pf_app_test_live(), "20-slideshow") == 0);

    /* Next, then previous, on the user photos. */
    tap(rx, ry);
    if (pump() != 0) return -1;
    shown = pf_app_test_path();
    CHECK(shown && strstr(shown, "/two.") != NULL);
    expire_chip_and_caption();
    tap(lx, ly);
    if (pump() != 0) return -1;
    shown = pf_app_test_path();
    CHECK(shown && strstr(shown, "/one.") != NULL);

    swipe(sx0, sy0, sx1, sy1);
    if (pump() != 0) return -1;
    shown = pf_app_test_path();
    CHECK(shown && strstr(shown, "/two.") != NULL);
    swipe(px0, py0, px1, py1);
    if (pump() != 0) return -1;
    shown = pf_app_test_path();
    CHECK(shown && strstr(shown, "/one.") != NULL);
    tap(cx, cy);
    CHECK(strcmp(pf_app_test_live(), "20t-tap-controls") == 0 ||
          strcmp(pf_app_test_live(), "20c-caption") == 0);

    /* One of the two photos removed while it is up. The next tap is the other. */
    snprintf(path, sizeof path, "%s/one.land.jpg", user);
    unlink(path);
    snprintf(path, sizeof path, "%s/one.port.jpg", user);
    unlink(path);
    snprintf(path, sizeof path, "%s/one.json", user);
    unlink(path);
    settle_watch();
    CHECK(pf_app_test_on_samples() == 0);
    tap(rx, ry);
    if (pump() != 0) return -1;
    shown = pf_app_test_path();
    CHECK(shown && strstr(shown, "/two.") != NULL);
    CHECK(shown && strstr(shown, "/one.") == NULL);
    CHECK(pf_app_test_on_samples() == 0);
    tap(lx, ly);
    if (pump() != 0) return -1;
    tap(cx, cy);
    tap(cx, cy);
    tap(rx, ry);
    if (pump() != 0) return -1;
    swipe(sx0, sy0, sx1, sy1);
    if (pump() != 0) return -1;
    swipe(px0, py0, px1, py1);
    if (pump() != 0) return -1;
    shown = pf_app_test_path();
    CHECK(shown && strstr(shown, "/one.") == NULL);
    CHECK(pf_app_test_on_samples() == 0);
    expire_chip_and_caption();

    /* Removal: the next tap returns to the samples. No jump before that tap. */
    wipe(user);
    CHECK(pf_app_test_on_samples() == 0);
    tap(rx, ry);
    if (pump() != 0) return -1;
    CHECK(pf_app_test_on_samples() == 1);
    expire_chip_and_caption();
    tap(lx, ly);
    tap(cx, cy);
    tap(rx, ry);
    swipe(sx0, sy0, sx1, sy1);
    swipe(px0, py0, px1, py1);
    pf_app_test_close();
    return 0;
}

static int left_on_samples(const char *user, const char *defs, const char *stage, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-left-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    char src[512], dst[512];
    const char *shown;
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)cx; (void)cy; (void)sx0; (void)sy0; (void)sx1; (void)sy1;
    (void)px0; (void)py0; (void)px1; (void)py1;
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    if (launch(cfg, user, inited) != 0) return -1;
    CHECK(pf_app_test_on_samples() == 1);
    expire_chip_and_caption();
    snprintf(src, sizeof src, "%s/one.land.jpg", stage);
    snprintf(dst, sizeof dst, "%s/one.land.jpg", user);
    if (copy_file(src, dst) != 0) return -1;
    snprintf(src, sizeof src, "%s/one.port.jpg", stage);
    snprintf(dst, sizeof dst, "%s/one.port.jpg", user);
    if (copy_file(src, dst) != 0) return -1;
    snprintf(src, sizeof src, "%s/one.json", stage);
    snprintf(dst, sizeof dst, "%s/one.json", user);
    if (copy_file(src, dst) != 0) return -1;
    tap(lx, ly);
    if (pump() != 0) return -1;
    CHECK(pf_app_test_on_samples() == 0);
    shown = pf_app_test_path();
    CHECK(shown && strstr(shown, "/one.") != NULL);
    pf_app_test_close();
    return 0;
}

static int showing_bar(void) {
    const char *s = pf_app_test_live();
    return s && (strcmp(s, "20t-tap-controls") == 0 ||
                 strcmp(s, "20x-sample-photos-bar") == 0 ||
                 strcmp(s, "20l-bar") == 0);
}

static int path_has(const char *stem) {
    char frag[64];
    const char *p = pf_app_test_path();
    snprintf(frag, sizeof frag, "/%s.", stem);
    return p && strstr(p, frag) != NULL;
}

static int live_is(const char *name) {
    const char *s = pf_app_test_live();
    return s && strcmp(s, name) == 0;
}

static void logical_to_raw(int lx, int ly, int *tx, int *ty) {
    int px, py;
    if (g_portrait) {
        px = lx;
        py = ly;
    } else {
        py = lx;
        px = 799 - ly;
    }
    if (px < 0) px = 0;
    if (py < 0) py = 0;
    *tx = px * 640 / 800;
    *ty = py * 960 / 1280;
}

static int bar_launch(const char *cfg, const char *photos, int *inited, int interval_s) {
    lv_display_set_rotation(g_disp, g_portrait ? LV_DISPLAY_ROTATION_0 : LV_DISPLAY_ROTATION_270);
    pf_app_test_set_portrait(g_portrait);
    if (!*inited) {
        pf_app_init(cfg, photos);
        *inited = 1;
    }
    pf_app_test_launch(cfg, photos, 1, interval_s, 0);
    if (strcmp(pf_app_test_live(), "20e-no-photos-yet") == 0) return -1;
    if (pump() != 0) return -1;
    return 0;
}

static void wake_only(void) {
    lv_timer_handler();
    pf_app_idle();
}

/* Bar open and closed, through the device touch order. samples selects
   two built-in photos; otherwise two user photos. */
static int bar_gestures(const char *user, const char *defs, int *inited, int samples) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-bar-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int ntx, nty, ptx, pty;
    int64_t opened, acted;
    const char *first = samples ? "extra" : "one";
    const char *second = samples ? "sample" : "two";
    const char *dir = samples ? defs : user;
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    wipe(defs);
    if (pf_prescale_file("out/test-photos/small.jpg", dir, first, "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", dir, second, "Album") != 0) return -1;
    if (bar_launch(cfg, user, inited, 3600) != 0) return -1;
    if (samples) expire_chip_and_caption();
    CHECK(path_has(first));
    CHECK(live_is("20-slideshow"));

    /* Centre, bar closed: open only. */
    g_ms += 500;
    tap_dev(cx, cy);
    opened = g_ms;
    CHECK(showing_bar());
    CHECK(path_has(first));

    /* Right above the band: next, bar stays, 8 s restarts from this tap. */
    g_ms += 500;
    tap_dev(rx, ry);
    acted = g_ms;
    if (pump() != 0) return -1;
    CHECK(path_has(second));
    CHECK(showing_bar());
    g_ms = acted + 7999;
    wake_only();
    CHECK(showing_bar());
    CHECK(path_has(second));
    g_ms = acted + 8000;
    wake_only();
    CHECK(!showing_bar());
    CHECK(path_has(second));

    /* Left above the band: previous, bar stays. */
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    g_ms += 500;
    tap_dev(lx, ly);
    if (pump() != 0) return -1;
    CHECK(path_has(first));
    CHECK(showing_bar());

    /* Centre, bar open: hide, photo unchanged. */
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(!showing_bar());
    CHECK(path_has(first));
    CHECK(live_is("20-slideshow"));

    /* Swipes with the bar open. */
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    swipe_dev(sx0, sy0, sx1, sy1);
    if (pump() != 0) return -1;
    CHECK(path_has(second));
    CHECK(showing_bar());
    swipe_dev(px0, py0, px1, py1);
    if (pump() != 0) return -1;
    CHECK(path_has(first));
    CHECK(showing_bar());
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(!showing_bar());
    CHECK(path_has(first));

    /* 400 ms debounce after opening: no navigate, no toggle.
       Finger-down still restarts the 8 s. */
    g_ms += 500;
    tap_dev(cx, cy);
    opened = g_ms;
    CHECK(showing_bar());
    g_ms += 200;
    tap_dev(cx, cy);
    acted = g_ms;
    CHECK(showing_bar());
    CHECK(path_has(first));
    g_ms = opened + 8000;
    wake_only();
    CHECK(showing_bar());
    CHECK(path_has(first));
    g_ms = acted + 8000;
    wake_only();
    CHECK(!showing_bar());
    CHECK(path_has(first));

    /* Finger-down after the auto-hide repaint is a bare centre tap. */
    g_ms += 500;
    tap_dev(cx, cy);
    opened = g_ms;
    g_ms = opened + 8000;
    wake_only();
    CHECK(!showing_bar());
    CHECK(path_has(first));
    g_ms += 50;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    CHECK(path_has(first));
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(!showing_bar());

    /* Down at 7.9 s, up at 8.1 s: still the bar-open right tap. */
    g_ms += 500;
    tap_dev(cx, cy);
    opened = g_ms;
    CHECK(showing_bar());
    g_ms = opened + 7900;
    finger_down(rx, ry);
    device_turn();
    hold_for(200);
    CHECK(showing_bar());
    CHECK(path_has(first));
    finger_up();
    device_turn();
    if (pump() != 0) return -1;
    CHECK(path_has(second));
    CHECK(showing_bar());

    /* The band cannot auto-hide during a hold that outlasts 8 s.
       One timer wake covers the whole gap; the finger stays down. */
    g_ms += 1000;
    finger_down(cx, cy);
    device_turn();
    g_ms += 9000;
    wake_only();
    CHECK(showing_bar());
    CHECK(path_has(second));
    finger_up();
    device_turn();
    CHECK(showing_bar());
    CHECK(path_has(second));

    /* Back to the first photo, then the band buttons. */
    g_ms += 500;
    tap_dev(lx, ly);
    if (pump() != 0) return -1;
    CHECK(path_has(first));
    CHECK(showing_bar());
    if (g_portrait) logical_to_raw(576, 1104, &ntx, &nty);
    else logical_to_raw(1124, 652, &ntx, &nty);
    g_ms += 500;
    tap_dev(ntx, nty);
    if (pump() != 0) return -1;
    CHECK(path_has(second));
    CHECK(showing_bar());
    if (g_portrait) logical_to_raw(224, 1104, &ntx, &nty);
    else logical_to_raw(820, 652, &ntx, &nty);
    g_ms += 500;
    tap_dev(ntx, nty);
    if (pump() != 0) return -1;
    CHECK(path_has(first));
    CHECK(showing_bar());
    if (g_portrait) logical_to_raw(400, 1104, &ptx, &pty);
    else logical_to_raw(972, 652, &ptx, &pty);
    g_ms += 500;
    tap_dev(ptx, pty);
    CHECK(showing_bar());
    CHECK(path_has(first));
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(live_is("20p-paused"));
    CHECK(path_has(first));

    pf_app_test_close();
    return 0;
}

/* Centre tap on a due interval opens the bar and leaves the photo. */
static int bar_interval(const char *user, const char *defs, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-iv-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int64_t armed;
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)lx; (void)ly; (void)rx; (void)ry;
    (void)sx0; (void)sy0; (void)sx1; (void)sy1;
    (void)px0; (void)py0; (void)px1; (void)py1;
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    wipe(defs);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "two", "Album") != 0) return -1;
    if (bar_launch(cfg, user, inited, 30) != 0) return -1;
    armed = g_ms;
    CHECK(path_has("one"));
    CHECK(live_is("20-slideshow"));

    /* Down just before the tick, up after it. */
    g_ms = armed + 29900;
    finger_down(cx, cy);
    device_turn();
    CHECK(path_has("one"));
    hold_for(200);
    CHECK(path_has("one"));
    CHECK(!showing_bar());
    finger_up();
    device_turn();
    CHECK(showing_bar());
    CHECK(path_has("one"));
    device_turn();
    CHECK(showing_bar());
    CHECK(path_has("one"));

    /* Hide, arm again by waiting out the postponed interval, tap on the tick. */
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(!showing_bar());
    CHECK(path_has("one"));
    armed = g_ms;
    g_ms = armed + 30000;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    CHECK(path_has("one"));
    device_turn();
    CHECK(showing_bar());
    CHECK(path_has("one"));

    pf_app_test_close();
    return 0;
}

static void finger_down_y(int y) {
    ev(EV_ABS, ABS_MT_SLOT, 0);
    ev(EV_ABS, ABS_MT_TRACKING_ID, g_id++);
    ev(EV_ABS, ABS_MT_POSITION_Y, y);
    ev(EV_ABS, ABS_Y, y);
    ev(EV_KEY, BTN_TOUCH, 1);
    syn();
}

struct d7_abs {
    int x, y, slot;
    int fail_slots;
};

static struct d7_abs g_d7;

static int d7_ioctl(int fd, unsigned long req, void *arg) {
    struct input_absinfo *info;
    int32_t probe[1 + PF_MT_SLOTS];
    int32_t *v;
    int i;
    (void)fd;
    if (req == EVIOCGABS(ABS_MT_SLOT)) {
        info = arg;
        memset(info, 0, sizeof *info);
        info->value = g_d7.slot;
        return 0;
    }
    if (req == EVIOCGMTSLOTS(sizeof probe)) {
        if (g_d7.fail_slots) return -1;
        v = arg;
        for (i = 0; i < PF_MT_SLOTS; i++) {
            if (v[0] == ABS_MT_POSITION_X) v[1 + i] = (i == g_d7.slot) ? g_d7.x : 0;
            else if (v[0] == ABS_MT_POSITION_Y) v[1 + i] = (i == g_d7.slot) ? g_d7.y : 0;
            else if (v[0] == ABS_MT_TRACKING_ID) v[1 + i] = -1;
            else return -1;
        }
        return 0;
    }
    return -1;
}

static void seed_xy(int x, int y) {
    memset(&g_d7, 0, sizeof g_d7);
    g_d7.x = x;
    g_d7.y = y;
    pf_touch_svc_seed(g_rd, d7_ioctl);
}

/* acted is the commit. One full interval later the photo moves once. */
static int stay_then_advance(const char *stay, const char *next, int64_t acted) {
    g_ms = acted + 9999;
    wake_only();
    CHECK(path_has(stay));
    CHECK(!showing_bar());
    g_ms = acted + 10000;
    wake_only();
    if (pump() != 0) return -1;
    CHECK(path_has(next));
    CHECK(!showing_bar());
    wake_only();
    CHECK(path_has(next));
    return 0;
}

static int device7_nav(const char *cfg, const char *user, int *inited) {
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int64_t acted;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)cx;
    (void)cy;
    (void)px0;
    (void)py0;
    (void)px1;
    (void)py1;
    if (bar_launch(cfg, user, inited, 10) != 0) return -1;
    CHECK(path_has("one"));
    CHECK(live_is("20-slideshow"));
    g_ms += 500;
    tap_dev(lx, ly);
    if (pump() != 0) return -1;
    acted = g_ms;
    CHECK(path_has("two"));
    CHECK(!showing_bar());
    if (stay_then_advance("two", "one", acted) != 0) return -1;
    if (stay_then_advance("one", "two", g_ms) != 0) return -1;
    if (stay_then_advance("two", "one", g_ms) != 0) return -1;

    g_ms += 1000;
    tap_dev(rx, ry);
    if (pump() != 0) return -1;
    acted = g_ms;
    CHECK(path_has("two"));
    if (stay_then_advance("two", "one", acted) != 0) return -1;

    g_ms += 1000;
    swipe_dev(sx0, sy0, sx1, sy1);
    if (pump() != 0) return -1;
    acted = g_ms;
    CHECK(path_has("two"));
    CHECK(!showing_bar());
    if (stay_then_advance("two", "one", acted) != 0) return -1;

    g_ms += 1000;
    tap_dev(lx, ly);
    if (pump() != 0) return -1;
    acted = g_ms;
    CHECK(path_has("two"));
    if (stay_then_advance("two", "one", acted) != 0) return -1;

    g_ms += 1000;
    tap_dev(rx, ry);
    if (pump() != 0) return -1;
    CHECK(path_has("two"));
    g_ms += 500;
    tap_dev(rx, ry);
    if (pump() != 0) return -1;
    CHECK(path_has("one"));
    g_ms += 500;
    tap_dev(lx, ly);
    if (pump() != 0) return -1;
    CHECK(path_has("two"));
    CHECK(!showing_bar());
    pf_app_test_close();
    return 0;
}

static int centre_race_touch(const char *cfg, const char *user, int *inited, int offset) {
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int64_t due, tap_at, hide;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)lx;
    (void)ly;
    (void)rx;
    (void)ry;
    (void)sx0;
    (void)sy0;
    (void)sx1;
    (void)sy1;
    (void)px0;
    (void)py0;
    (void)px1;
    (void)py1;
    if (bar_launch(cfg, user, inited, 10) != 0) return -1;
    due = g_ms + 10000;
    CHECK(path_has("one"));
    if (offset >= 0) {
        g_ms = due - 50;
        finger_down(cx, cy);
        device_turn();
        g_ms = due;
        wake_only();
        CHECK(path_has("one"));
        CHECK(!showing_bar());
        g_ms = due + offset;
    } else {
        g_ms = due + offset;
        finger_down(cx, cy);
        device_turn();
        CHECK(path_has("one"));
        CHECK(!showing_bar());
    }
    finger_up();
    device_turn();
    CHECK(showing_bar());
    CHECK(path_has("one"));
    if (offset < 0) {
        g_ms = due;
        wake_only();
        CHECK(showing_bar());
        CHECK(path_has("one"));
    }
    tap_at = due + offset;
    g_ms = tap_at + 1000;
    tap_dev(cx, cy);
    CHECK(!showing_bar());
    CHECK(path_has("one"));
    hide = g_ms;
    g_ms = hide + 9999;
    wake_only();
    CHECK(path_has("one"));
    CHECK(!showing_bar());
    g_ms = hide + 10000;
    wake_only();
    if (pump() != 0) return -1;
    CHECK(path_has("two"));
    CHECK(!showing_bar());
    wake_only();
    CHECK(path_has("two"));
    pf_app_test_close();
    return 0;
}

static int finger_holds_tick(const char *cfg, const char *user, int *inited) {
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int64_t due;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)lx;
    (void)ly;
    (void)rx;
    (void)ry;
    (void)sx0;
    (void)sy0;
    (void)sx1;
    (void)sy1;
    (void)px0;
    (void)py0;
    (void)px1;
    (void)py1;
    if (bar_launch(cfg, user, inited, 10) != 0) return -1;
    due = g_ms + 10000;
    g_ms = due - 100;
    finger_down(cx, cy);
    device_turn();
    g_ms = due + 200;
    wake_only();
    CHECK(path_has("one"));
    CHECK(!showing_bar());
    CHECK(!live_is("20l-loading"));
    g_ms = due + 600;
    finger_up();
    device_turn();
    CHECK(!showing_bar());
    if (pump() != 0) return -1;
    CHECK(path_has("two"));
    CHECK(!showing_bar());
    wake_only();
    CHECK(path_has("two"));
    pf_app_test_close();
    return 0;
}

static int seed_touch(const char *cfg, const char *user, int *inited) {
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)lx;
    (void)ly;
    (void)rx;
    (void)ry;
    (void)sx0;
    (void)sy0;
    (void)sx1;
    (void)sy1;
    (void)px0;
    (void)py0;
    (void)px1;
    (void)py1;
    if (bar_launch(cfg, user, inited, 10) != 0) return -1;
    CHECK(path_has("one"));
    if (g_portrait) {
        g_ms += 500;
        seed_xy(80, 480);
        finger_down_y(480);
        device_turn();
        finger_up();
        device_turn();
        if (pump() != 0) return -1;
        CHECK(path_has("two"));
        CHECK(!showing_bar());
        pf_app_test_close();
        if (bar_launch(cfg, user, inited, 10) != 0) return -1;
        g_ms += 500;
        seed_xy(320, 480);
        finger_down_y(480);
        device_turn();
        finger_up();
        device_turn();
        CHECK(showing_bar());
        CHECK(path_has("one"));
        pf_app_test_close();
        return 0;
    }
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    CHECK(path_has("one"));
    g_ms += 500;
    seed_xy(0, 480);
    finger_down_y(480);
    device_turn();
    finger_up();
    device_turn();
    CHECK(showing_bar());
    CHECK(path_has("one"));
    g_ms += 500;
    seed_xy(320, 480);
    finger_down_y(480);
    device_turn();
    finger_up();
    device_turn();
    CHECK(!showing_bar());
    CHECK(path_has("one"));
    CHECK(live_is("20-slideshow"));
    pf_app_test_close();
    return 0;
}

static int device7(const char *user, const char *defs, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-d7-XXXXXX") != 0) cfg[0] = 0;
    int oi;
    static const int offsets[] = {-140, -40, 0, 50};
    if (!mkdtemp(cfg)) return -1;
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    wipe(defs);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "two", "Album") != 0) return -1;
    if (device7_nav(cfg, user, inited) != 0) return -1;
    for (oi = 0; oi < 4; oi++) {
        if (centre_race_touch(cfg, user, inited, offsets[oi]) != 0) return -1;
    }
    if (finger_holds_tick(cfg, user, inited) != 0) return -1;
    if (seed_touch(cfg, user, inited) != 0) return -1;
    return 0;
}

static int launch_prefs(const char *cfg, const char *photos, int *inited,
                        int interval_s, int captions) {
    lv_display_set_rotation(g_disp, g_portrait ? LV_DISPLAY_ROTATION_0 : LV_DISPLAY_ROTATION_270);
    pf_app_test_set_portrait(g_portrait);
    if (!*inited) {
        pf_app_init(cfg, photos);
        *inited = 1;
    }
    pf_app_test_launch(cfg, photos, 1, interval_s, captions);
    if (strcmp(pf_app_test_live(), "20e-no-photos-yet") == 0) return -1;
    if (pump() != 0) return -1;
    return 0;
}

static void rgb_bbox(const uint8_t *a, const uint8_t *b,
                     int *x0, int *y0, int *x1, int *y1, int *npix) {
    int y, x;
    *x0 = g_buf_w;
    *y0 = g_buf_h;
    *x1 = -1;
    *y1 = -1;
    *npix = 0;
    for (y = 0; y < g_buf_h; y++) {
        const uint8_t *ra = a + (size_t)y * (size_t)g_stride;
        const uint8_t *rb = b + (size_t)y * (size_t)g_stride;
        for (x = 0; x < g_buf_w; x++) {
            const uint8_t *pa = ra + x * 4;
            const uint8_t *pb = rb + x * 4;
            if (pa[0] != pb[0] || pa[1] != pb[1] || pa[2] != pb[2]) {
                if (x < *x0) *x0 = x;
                if (y < *y0) *y0 = y;
                if (x > *x1) *x1 = x;
                if (y > *y1) *y1 = y;
                (*npix)++;
            }
        }
    }
}

/* Press and hold. The frame must not change until finger-up. */
static void hold_zone(int x, int y, const char *which, int bar_before, int centre) {
    struct timespec a, b;
    int x0, y0, x1, y1, npix, flushes;
    double ms;
    char path_before[512];
    const char *p = pf_app_test_path();
    g_ms += 500;
    CHECK(showing_bar() == bar_before);
    snprintf(path_before, sizeof path_before, "%s", p ? p : "");
    memcpy(g_snap, g_px, g_px_bytes);
    g_flushes = 0;
    g_mid_npix = 0;
    g_watch = 1;
    clock_gettime(CLOCK_MONOTONIC, &a);
    finger_down(x, y);
    device_turn();
    hold_for(80);
    clock_gettime(CLOCK_MONOTONIC, &b);
    g_watch = 0;
    flushes = g_flushes;
    rgb_bbox(g_snap, g_px, &x0, &y0, &x1, &y1, &npix);
    ms = (double)(b.tv_sec - a.tv_sec) * 1000.0 + (double)(b.tv_nsec - a.tv_nsec) / 1e6;
    if (npix == 0)
        printf("zone hold %s orient=%s bar=%d flushes=%d pixels=0 mid_pixels=%d press_ms=%.3f\n",
               which, g_portrait ? "port" : "land", bar_before, flushes, g_mid_npix, ms);
    else
        printf("zone hold %s orient=%s bar=%d flushes=%d pixels=%d mid_pixels=%d bbox=%d,%d %dx%d press_ms=%.3f\n",
               which, g_portrait ? "port" : "land", bar_before, flushes, npix, g_mid_npix,
               x0, y0, x1 - x0 + 1, y1 - y0 + 1, ms);
    CHECK(flushes == 0);
    CHECK(npix == 0);
    CHECK(g_mid_npix == 0);
    finger_up();
    device_turn();
    if (centre) {
        CHECK(showing_bar() == !bar_before);
    } else {
        p = pf_app_test_path();
        CHECK(p && strcmp(p, path_before) != 0);
        CHECK(showing_bar() == bar_before);
    }
}

static void lat_line(const char *line) {
    if (g_nlines < 64) snprintf(g_lines[g_nlines++], sizeof g_lines[0], "%s", line);
    fprintf(stderr, "%s\n", line);
}

static int ev_at(const char *name, int after) {
    int i;
    size_t nlen = strlen(name);
    for (i = after + 1; i < g_nlines; i++) {
        const char *p = g_lines[i];
        const char *sp;
        if (strncmp(p, "pftrace ", 8) != 0) continue;
        sp = strchr(p + 8, ' ');
        if (!sp) continue;
        sp++;
        if (strncmp(sp, name, nlen) == 0 && (sp[nlen] == ' ' || sp[nlen] == 0)) return i;
    }
    return -1;
}

static int stamp_of(int idx, long long *us) {
    long long ms = 0;
    int frac = 0;
    if (idx < 0) return -1;
    if (sscanf(g_lines[idx], "pftrace %lld.%d", &ms, &frac) != 2) return -1;
    if (frac < 0 || frac > 999) return -1;
    *us = ms * 1000LL + frac;
    return 0;
}

static void print_stage(const char *name, long long from, long long to) {
    if (from < 0 || to < 0) {
        printf("latency stage %s missing\n", name);
        return;
    }
    printf("latency stage %s %.3f ms\n", name, (double)(to - from) / 1000.0);
}

/* 1 us per read, from a fixed origin. Host load cannot stretch the stamps. */
static int64_t g_lat_ns;

static void lat_clock(struct timespec *ts) {
    int64_t ns = g_lat_ns;
    g_lat_ns += 1000;
    ts->tv_sec = (time_t)(ns / 1000000000LL);
    ts->tv_nsec = (long)(ns % 1000000000LL);
}

/* Prefetched tap through the evdev path. Stamps come from lat_clock.
   The device budget is the 100 ms p95 and is not measured here. */
static void latency_tap(int x, int y) {
    int i_down, i_up, i_gest, i_act, i_buf, i_start, i_flush, i_end, i, pre = 0;
    long long down = -1, up = -1, gest = -1, act = -1, buf = -1, start = -1, flush = -1, end = -1;
    long long prev = -1;
    const char *end_line;
    double since_up = -1;
    g_ms += 500;
    g_nlines = 0;
    g_lat_ns = 123456789LL * 1000000000LL;
    pf_trace_test_set_clock(lat_clock);
    pf_trace_test_reset_counts();
    pf_trace_test_set(1);
    pf_trace_test_set_line(lat_line);
    finger_down(x, y);
    device_turn();
    finger_up();
    device_turn();
    pf_trace_test_set_line(NULL);
    pf_trace_test_set_clock(NULL);
    pf_trace_test_set(0);
    printf("latency trace %s %d lines\n", g_portrait ? "port" : "land", g_nlines);
    for (i = 0; i < g_nlines; i++) printf("latency line %s\n", g_lines[i]);
    i_down = ev_at("touch_down", -1);
    i_up = ev_at("touch_up", i_down);
    i_gest = ev_at("gesture", i_up);
    i_act = ev_at("action", i_gest);
    i_buf = ev_at("buffer", i_act);
    i_start = ev_at("transition_start", i_buf);
    i_flush = ev_at("flush", i_start);
    i_end = ev_at("transition_end", i_flush);
    stamp_of(i_down, &down);
    stamp_of(i_up, &up);
    stamp_of(i_gest, &gest);
    stamp_of(i_act, &act);
    stamp_of(i_buf, &buf);
    stamp_of(i_start, &start);
    stamp_of(i_flush, &flush);
    stamp_of(i_end, &end);
    print_stage("down_to_up", down, up);
    print_stage("up_to_gesture", up, gest);
    print_stage("gesture_to_action", gest, act);
    print_stage("action_to_buffer", act, buf);
    print_stage("buffer_to_transition", buf, start);
    print_stage("transition_to_flush", start, flush);
    print_stage("flush_to_end", flush, end);
    print_stage("up_to_end", up, end);
    print_stage("action_to_end", act, end);
    for (i = 0; i < g_nlines; i++) {
        long long us = 0;
        if (i_start >= 0 && i < i_start && ev_at("flush", i - 1) == i) pre++;
        if (stamp_of(i, &us) != 0) continue;
        if (prev >= 0) CHECK(us >= prev);
        prev = us;
    }
    printf("latency flushes_before_transition %d\n", pre);
    CHECK(pre == 0);
    CHECK(i_down >= 0 && i_up > i_down && i_gest > i_up && i_act > i_gest);
    CHECK(i_buf > i_act && i_start > i_buf && i_flush > i_start && i_end > i_flush);
    CHECK(i_buf >= 0 && strstr(g_lines[i_buf], "result=HIT") != NULL);
    CHECK(strstr(g_lines[i_gest], "kind=tap") != NULL);
    end_line = i_end >= 0 ? g_lines[i_end] : "";
    if (strstr(end_line, "since_touch_up_ms="))
        sscanf(strstr(end_line, "since_touch_up_ms="), "since_touch_up_ms=%lf", &since_up);
    printf("latency host since_touch_up_ms=%.3f\n", since_up);
    CHECK(pf_trace_test_clock_calls() > 0);
    CHECK(down >= 0 && down / 1000000LL == 123456789LL);
    CHECK(since_up >= 0 && since_up < 2000.0);
    CHECK(up >= 0 && act >= up && (act - up) < 200000);
}

/* Down, moves, and up, left in the socket for one read. */
static void swipe_write(int x0, int y0, int x1, int y1) {
    int i;
    finger_down(x0, y0);
    for (i = 1; i <= 10; i++) {
        int x = x0 + (x1 - x0) * i / 10;
        int y = y0 + (y1 - y0) * i / 10;
        finger_move(x, y);
    }
    finger_up();
}

/* Four photos. One read holds a hit, a miss, one queued step, and a
   same-direction repeat that must not add another. A reverse third swipe
   replaces the step. A centre tap clears it. The manual decode still lands. */
static int queue_touch(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-q-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)lx;
    (void)ly;
    (void)rx;
    (void)ry;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "p1", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "p2", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/tall.jpg", user, "p3", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/hd.jpg", user, "p4", "Album") != 0) return -1;
    if (bar_launch(cfg, user, inited, 3600) != 0) return -1;
    CHECK(path_has("p1"));

    swipe_write(sx0, sy0, sx1, sy1);
    swipe_write(sx0, sy0, sx1, sy1);
    swipe_write(sx0, sy0, sx1, sy1);
    swipe_write(sx0, sy0, sx1, sy1);
    device_turn();
    if (pump() != 0) return -1;
    CHECK(path_has("p4"));
    pf_app_test_close();

    if (bar_launch(cfg, user, inited, 3600) != 0) return -1;
    CHECK(path_has("p1"));
    swipe_write(sx0, sy0, sx1, sy1);
    swipe_write(sx0, sy0, sx1, sy1);
    swipe_write(px0, py0, px1, py1);
    device_turn();
    if (pump() != 0) return -1;
    CHECK(path_has("p2"));
    pf_app_test_close();

    if (bar_launch(cfg, user, inited, 3600) != 0) return -1;
    CHECK(path_has("p1"));
    swipe_write(sx0, sy0, sx1, sy1);
    swipe_write(sx0, sy0, sx1, sy1);
    swipe_write(sx0, sy0, sx1, sy1);
    finger_down(cx, cy);
    finger_up();
    device_turn();
    if (pump() != 0) return -1;
    CHECK(path_has("p3"));
    CHECK(showing_bar());
    pf_app_test_close();
    return 0;
}

/* Left tap held across the due tick. One change, to the previous photo,
   and the next automatic change is one full interval after finger-up. */
static int held_replaces_tick(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-hold-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int64_t due, up;
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)cx;
    (void)cy;
    (void)rx;
    (void)ry;
    (void)sx0;
    (void)sy0;
    (void)sx1;
    (void)sy1;
    (void)px0;
    (void)py0;
    (void)px1;
    (void)py1;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "p1", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "p2", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/tall.jpg", user, "p3", "Album") != 0) return -1;
    if (bar_launch(cfg, user, inited, 10) != 0) return -1;
    CHECK(path_has("p1"));
    due = g_ms + 10000;
    g_ms = due - 100;
    finger_down(lx, ly);
    device_turn();
    g_ms = due;
    wake_only();
    CHECK(path_has("p1"));
    CHECK(!showing_bar());
    g_ms = due + 100;
    finger_up();
    up = g_ms;
    device_turn();
    if (pump() != 0) return -1;
    CHECK(path_has("p3"));
    CHECK(!showing_bar());
    g_ms = up + 9999;
    wake_only();
    CHECK(path_has("p3"));
    g_ms = up + 10000;
    wake_only();
    if (pump() != 0) return -1;
    CHECK(path_has("p1"));
    pf_app_test_close();
    return 0;
}

/* Poll the decode worker, then the fake clock. A prefetch that invalidates
   shows up as another full flush inside this wait. */
static int quiet_for(int rounds) {
    int i;
    for (i = 0; i < rounds; i++) {
        int fd;
        struct pollfd p;
        pf_app_wake_drain();
        lv_timer_handler();
        pf_app_idle();
        if (pf_app_test_quiet()) return 0;
        fd = pf_app_wake_fd();
        if (fd < 0) continue;
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        poll(&p, 1, 30);
    }
    return pf_app_test_quiet() ? 0 : -1;
}

static void step_clock(int ms) {
    int left = ms;
    while (left > 0) {
        int step = left > 200 ? 200 : left;
        g_ms += step;
        left -= step;
        lv_timer_handler();
        pf_app_idle();
    }
}

/* Two side taps inside 400 ms are two steps. A second report inside 80 ms
   is not. The centre keeps the 400 ms gap. A prefetched change flushes
   once; the caption fade at 3 s is the next full flush. */
static int side_steps_and_flush(const char *user, const char *defs, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-side-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int64_t t0;
    const char *orient;
    if (!mkdtemp(cfg)) return -1;
    orient = g_portrait ? "port" : "land";
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)lx; (void)ly;
    (void)sx0; (void)sy0; (void)sx1; (void)sy1;
    (void)px0; (void)py0; (void)px1; (void)py1;
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    wipe(defs);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "p1", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "p2", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/hd.jpg", user, "p3", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/tall.jpg", user, "p4", "Album") != 0) return -1;
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) return -1;
    CHECK(path_has("p1"));
    CHECK(live_is("20-slideshow"));

    t0 = g_ms;
    tap_dev(rx, ry);
    if (pump() != 0) return -1;
    CHECK(path_has("p2"));
    g_ms = t0 + 200;
    tap_dev(rx, ry);
    if (pump() != 0) return -1;
    CHECK(path_has("p3"));

    g_ms += 500;
    t0 = g_ms;
    tap_dev(rx, ry);
    if (pump() != 0) return -1;
    CHECK(path_has("p4"));
    g_ms = t0 + 40;
    tap_dev(rx, ry);
    if (pump() != 0) return -1;
    CHECK(path_has("p4"));
    g_ms = t0 + 200;
    tap_dev(rx, ry);
    if (pump() != 0) return -1;
    CHECK(path_has("p1"));

    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    CHECK(path_has("p1"));
    g_ms += 200;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    CHECK(path_has("p1"));
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(!showing_bar());
    CHECK(live_is("20-slideshow"));
    pf_app_test_close();

    if (launch_prefs(cfg, user, inited, 5, 1) != 0) return -1;
    if (live_is("20c-caption")) {
        g_ms += 3000;
        wake_only();
    }
    if (quiet_for(50) != 0) return -1;
    CHECK(live_is("20-slideshow"));
    CHECK(path_has("p1"));
    g_full = 0;
    g_flushes = 0;
    t0 = g_ms;
    tap_dev(rx, ry);
    CHECK(path_has("p2"));
    CHECK(live_is("20c-caption"));
    printf("one-flush %s after tap full=%d flushes=%d\n", orient, g_full, g_flushes);
    CHECK(g_full == 1);
    if (quiet_for(50) != 0) return -1;
    printf("one-flush %s after prefetch full=%d\n", orient, g_full);
    CHECK(g_full == 1);
    step_clock(2000);
    printf("one-flush %s after 2s full=%d live=%s\n", orient, g_full, pf_app_test_live());
    CHECK(g_full == 1);
    CHECK(live_is("20c-caption"));
    CHECK(path_has("p2"));
    g_ms = t0 + 3000;
    wake_only();
    CHECK(g_full == 2);
    CHECK(live_is("20-slideshow"));
    CHECK(path_has("p2"));
    pf_app_test_close();
    return 0;
}

/* 20p shows for 10 s at pause, hides while the show stays paused, and
   re-shows for 10 s on screen-on, a waking touch, and leaving Settings.
   After resume it stays down. */
static int pause_chip_wakes(const char *user, const char *defs, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-p20-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int ptx, pty;
    int64_t paused_at, wake_at;
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)lx; (void)ly; (void)rx; (void)ry;
    (void)sx0; (void)sy0; (void)sx1; (void)sy1;
    (void)px0; (void)py0; (void)px1; (void)py1;
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    wipe(defs);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "p1", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "p2", "Album") != 0) return -1;
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) return -1;
    CHECK(path_has("p1"));
    CHECK(live_is("20-slideshow"));

    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    if (g_portrait) logical_to_raw(400, 1104, &ptx, &pty);
    else logical_to_raw(972, 652, &ptx, &pty);
    g_ms += 500;
    paused_at = g_ms;
    tap_dev(ptx, pty);
    CHECK(showing_bar());
    CHECK(path_has("p1"));
    /* Pause while the bar is up. The bar, restarted on that finger-down,
       hides at 8 s. The 10 s chip starts at that hide and lasts until 18 s. */
    g_ms = paused_at + 7999;
    wake_only();
    CHECK(showing_bar());
    g_ms = paused_at + 8000;
    wake_only();
    CHECK(live_is("20p-paused"));
    CHECK(path_has("p1"));
    g_ms = paused_at + 17999;
    wake_only();
    CHECK(live_is("20p-paused"));
    CHECK(path_has("p1"));
    g_ms = paused_at + 18000;
    wake_only();
    CHECK(live_is("20-slideshow"));
    CHECK(path_has("p1"));

    finger_down(cx, cy);
    device_turn();
    CHECK(live_is("20p-paused"));
    wake_at = g_ms;
    finger_up();
    device_turn();
    /* The lift opens the bar, which covers 20p until the bar hides. */
    CHECK(showing_bar());
    g_ms = wake_at + 8000;
    wake_only();
    CHECK(live_is("20p-paused"));
    CHECK(path_has("p1"));
    g_ms = wake_at + 10000;
    wake_only();
    CHECK(live_is("20-slideshow"));
    CHECK(path_has("p1"));

    pf_app_power(1);
    pf_app_power(1);
    wake_only();
    CHECK(live_is("20p-paused"));
    wake_at = g_ms;
    g_ms = wake_at + 9999;
    wake_only();
    CHECK(live_is("20p-paused"));
    g_ms = wake_at + 10000;
    wake_only();
    CHECK(live_is("20-slideshow"));

    pf_app_test_open_settings();
    wake_only();
    CHECK(strcmp(pf_app_test_screen(), "30-settings") == 0);
    pf_app_test_settings_done();
    wake_only();
    CHECK(live_is("20p-paused"));
    wake_at = g_ms;
    g_ms = wake_at + 10000;
    wake_only();
    CHECK(live_is("20-slideshow"));
    CHECK(path_has("p1"));

    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    g_ms += 500;
    paused_at = g_ms;
    tap_dev(ptx, pty);
    CHECK(showing_bar());
    g_ms = paused_at + 8000;
    wake_only();
    CHECK(live_is("20-slideshow"));
    CHECK(path_has("p1"));

    g_ms += 500;
    finger_down(cx, cy);
    device_turn();
    CHECK(live_is("20-slideshow"));
    finger_up();
    device_turn();
    CHECK(showing_bar());
    CHECK(!live_is("20p-paused"));
    g_ms += 8000;
    wake_only();
    CHECK(live_is("20-slideshow"));

    pf_app_power(1);
    pf_app_power(1);
    wake_only();
    CHECK(live_is("20-slideshow"));

    pf_app_test_open_settings();
    wake_only();
    pf_app_test_settings_done();
    wake_only();
    CHECK(live_is("20-slideshow"));
    CHECK(path_has("p1"));
    pf_app_test_close();
    return 0;
}

static int latency_and_zones(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-lat-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)sx0;
    (void)sy0;
    (void)sx1;
    (void)sy1;
    (void)px0;
    (void)py0;
    (void)px1;
    (void)py1;
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) return -1;
    if (!path_has("one")) return -1;
    latency_tap(rx, ry);
    hold_zone(rx, ry, "right", 0, 0);
    hold_zone(lx, ly, "left", 0, 0);
    hold_zone(cx, cy, "centre", 0, 1);
    hold_zone(rx, ry, "right-bar", 1, 0);
    hold_zone(lx, ly, "left-bar", 1, 0);
    hold_zone(cx, cy, "centre-bar", 1, 1);
    pf_app_test_close();
    return 0;
}

static void slot_down(int slot, int x, int y) {
    ev(EV_ABS, ABS_MT_SLOT, slot);
    ev(EV_ABS, ABS_MT_TRACKING_ID, g_id++);
    ev(EV_ABS, ABS_MT_POSITION_X, x);
    ev(EV_ABS, ABS_MT_POSITION_Y, y);
    if (slot == 0) {
        ev(EV_KEY, BTN_TOUCH, 1);
        ev(EV_ABS, ABS_X, x);
        ev(EV_ABS, ABS_Y, y);
    }
    syn();
}

static void slot_up(int slot) {
    ev(EV_ABS, ABS_MT_SLOT, slot);
    ev(EV_ABS, ABS_MT_TRACKING_ID, -1);
    if (slot == 0) ev(EV_KEY, BTN_TOUCH, 0);
    syn();
}

/* Shrink the socket, write more events than it holds, and prove the
   non-blocking drain ran. Restore the large buffer for the gesture bursts. */
static void stress_touch_socket(void) {
    int want = 1024;
    int snd = 0;
    socklen_t sl = sizeof snd;
    int before, i, n;
    setsockopt(g_wr, SOL_SOCKET, SO_SNDBUF, &want, sizeof want);
    setsockopt(g_rd, SOL_SOCKET, SO_RCVBUF, &want, sizeof want);
    if (getsockopt(g_wr, SOL_SOCKET, SO_SNDBUF, &snd, &sl) != 0 ||
        snd < (int)sizeof(struct input_event))
        snd = 4096;
    n = snd / (int)sizeof(struct input_event) + 64;
    before = g_drains;
    for (i = 0; i < n; i++) ev(EV_SYN, SYN_REPORT, 0);
    CHECK(g_drains > before);
    drain_touch();
    want = 1 << 20;
    setsockopt(g_wr, SOL_SOCKET, SO_SNDBUF, &want, sizeof want);
    setsockopt(g_rd, SOL_SOCKET, SO_RCVBUF, &want, sizeof want);
    printf("touch socket stress drains=%d buf=%d events=%d\n", g_drains - before, snd, n);
}

static int wait_bound(void) {
    int i;
    for (i = 0; i < 40; i++) {
        int fd;
        struct pollfd p;
        pf_app_idle();
        lv_timer_handler();
        if (pf_app_test_cache_bound()) return 0;
        fd = pf_app_wake_fd();
        if (fd < 0) continue;
        pf_app_wake_drain();
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        poll(&p, 1, 50);
    }
    return pf_app_test_cache_bound() ? 0 : -1;
}

static void two_finger_hold(int x, int y) {
    slot_down(0, x, y);
    device_turn();
    slot_down(1, x, y);
    device_turn();
    hold_for(3200);
    slot_up(1);
    slot_up(0);
    device_turn();
}

static void tap_hit(int lx, int ly) {
    int tx, ty;
    logical_to_raw(lx, ly, &tx, &ty);
    g_ms += 500;
    tap_dev(tx, ty);
}

/* Hold opens Settings. Done, the 2 min timeout, and Back-to-30 then Done
   all land on the slideshow with the bar down. The next centre tap opens
   the bar. A side tap steps once. A new hold is required for Settings. */
static int settings_return(const char *user, const char *defs, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-set-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int64_t opened;
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)sx0; (void)sy0; (void)sx1; (void)sy1;
    (void)px0; (void)py0; (void)px1; (void)py1;
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    wipe(defs);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0)
        return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "two", "Album") != 0)
        return -1;
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) return -1;
    CHECK(path_has("one"));
    CHECK(live_is("20-slideshow"));
    if (wait_bound() != 0) return -1;
    CHECK(pf_app_test_cache_bound() == 1);

    /* Centre tap shows the bar and does not pause. The interval still runs. */
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    CHECK(!live_is("20p-paused"));
    CHECK(path_has("one"));
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(live_is("20-slideshow"));
    CHECK(path_has("one"));
    g_ms += 3600000;
    wake_only();
    if (pump() != 0) return -1;
    CHECK(path_has("two"));
    CHECK(!showing_bar());

    g_ms += 500;
    two_finger_hold(cx, cy);
    CHECK(strcmp(pf_app_test_screen(), "30-settings") == 0);
    tap_hit(100, 48);
    CHECK(live_is("20-slideshow"));
    CHECK(!showing_bar());
    CHECK(path_has("two"));
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    CHECK(strcmp(pf_app_test_screen(), "30-settings") != 0);
    CHECK(!live_is("20p-paused"));
    CHECK(path_has("two"));
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(!showing_bar());

    g_ms += 500;
    two_finger_hold(cx, cy);
    CHECK(strcmp(pf_app_test_screen(), "30-settings") == 0);
    opened = g_ms;
    g_ms = opened + 120001;
    wake_only();
    CHECK(live_is("20-slideshow"));
    CHECK(!showing_bar());
    CHECK(path_has("two"));
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    CHECK(path_has("two"));
    g_ms += 500;
    tap_dev(cx, cy);

    /* Sub-page Back stays on Settings. Done in the back slot leaves. */
    g_ms += 500;
    two_finger_hold(cx, cy);
    CHECK(strcmp(pf_app_test_screen(), "30-settings") == 0);
    tap_hit(640, 433);
    CHECK(strcmp(pf_app_test_screen(), "31-settings-slideshow") == 0);
    tap_hit(110, 48);
    CHECK(strcmp(pf_app_test_screen(), "30-settings") == 0);
    tap_hit(100, 48);
    CHECK(live_is("20-slideshow"));
    CHECK(!showing_bar());
    CHECK(path_has("two"));
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    g_ms += 500;
    tap_dev(cx, cy);

    /* The leaving touch did not step. The next side tap steps once. */
    g_ms += 500;
    two_finger_hold(rx, ry);
    CHECK(strcmp(pf_app_test_screen(), "30-settings") == 0);
    CHECK(path_has("two"));
    tap_hit(100, 48);
    CHECK(path_has("two"));
    CHECK(!showing_bar());
    CHECK(live_is("20-slideshow"));
    g_ms += 500;
    tap_dev(rx, ry);
    if (pump() != 0) return -1;
    CHECK(path_has("one"));
    CHECK(!showing_bar());

    /* A new 3 s hold still opens Settings. */
    g_ms += 500;
    two_finger_hold(cx, cy);
    CHECK(strcmp(pf_app_test_screen(), "30-settings") == 0);
    tap_hit(100, 48);
    CHECK(live_is("20-slideshow"));

    /* Paused, then Settings, then Done: 20p, and a centre tap does not resume. */
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    if (g_portrait) logical_to_raw(400, 1104, &lx, &ly);
    else logical_to_raw(972, 652, &lx, &ly);
    g_ms += 500;
    tap_dev(lx, ly);
    CHECK(showing_bar());
    g_ms += 8000;
    wake_only();
    CHECK(live_is("20p-paused"));
    two_finger_hold(cx, cy);
    CHECK(strcmp(pf_app_test_screen(), "30-settings") == 0);
    tap_hit(100, 48);
    CHECK(live_is("20p-paused"));
    CHECK(path_has("one"));
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    CHECK(!live_is("20-slideshow") || showing_bar());
    g_ms += 8000;
    wake_only();
    CHECK(live_is("20p-paused"));
    CHECK(path_has("one"));

    pf_app_test_close();
    return 0;
}

/* A press that is not a tap or a swipe, and the last finger after a hold
   ends, flush nothing when the picture did not change. */
static int long_release(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-long-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int i;
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)sx0; (void)sy0; (void)sx1; (void)sy1;
    (void)px0; (void)py0; (void)px1; (void)py1;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "two", "Album") != 0) return -1;
    if (bar_launch(cfg, user, inited, 3600) != 0) return -1;
    CHECK(path_has("one"));
    for (i = 0; i < 2; i++) {
        int x = (i == 0) ? cx : rx;
        int y = (i == 0) ? cy : ry;
        int bar;
        for (bar = 0; bar < 2; bar++) {
            const char *live;
            if (showing_bar() != bar) {
                g_ms += 500;
                tap_dev(cx, cy);
            }
            CHECK(showing_bar() == bar);
            CHECK(path_has("one"));
            live = pf_app_test_live();
            g_ms += 500;
            finger_down(x, y);
            device_turn();
            hold_for(600);
            g_flushes = 0;
            g_full = 0;
            finger_up();
            device_turn();
            CHECK(g_flushes == 0);
            CHECK(g_full == 0);
            CHECK(showing_bar() == bar);
            CHECK(path_has("one"));
            CHECK(live && strcmp(pf_app_test_live(), live) == 0);
        }
    }
    (void)lx; (void)ly;
    if (showing_bar()) {
        g_ms += 500;
        tap_dev(cx, cy);
    }
    CHECK(!showing_bar());
    g_ms += 500;
    slot_down(0, cx, cy);
    device_turn();
    slot_down(1, cx, cy);
    device_turn();
    hold_for(600);
    slot_up(1);
    device_turn();
    g_flushes = 0;
    g_full = 0;
    slot_up(0);
    device_turn();
    CHECK(g_flushes == 0);
    CHECK(g_full == 0);
    CHECK(path_has("one"));
    CHECK(!showing_bar());

    /* Both lifts landed inside the 150 ms drop window, so the hold is still
       active until idle runs after that window. A clock jump with no idle
       would let the next press meet that stale hold. */
    g_ms += 200;
    device_turn();

    /* The hold that opens Settings is still down. The lift is not a tap
       and does not paint. The next centre tap is an ordinary bar open. */
    g_ms += 500;
    slot_down(0, cx, cy);
    device_turn();
    slot_down(1, cx, cy);
    device_turn();
    hold_for(3200);
    CHECK(strcmp(pf_app_test_screen(), "30-settings") == 0);
    g_flushes = 0;
    g_full = 0;
    slot_up(1);
    slot_up(0);
    device_turn();
    CHECK(g_flushes == 0);
    CHECK(g_full == 0);
    CHECK(strcmp(pf_app_test_screen(), "30-settings") == 0);
    CHECK(path_has("one"));
    tap_hit(100, 48);
    CHECK(live_is("20-slideshow"));
    CHECK(!showing_bar());
    CHECK(path_has("one"));
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    CHECK(path_has("one"));
    pf_app_test_close();
    return 0;
}

/* Side taps inside 400 ms, with the prefetch held so the second tap is a
   miss. The reverse tap replaces the queued step. A centre tap clears it. */
static int queue_taps(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-qt-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)sx0; (void)sy0; (void)sx1; (void)sy1;
    (void)px0; (void)py0; (void)px1; (void)py1;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "p1", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "p2", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/tall.jpg", user, "p3", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/hd.jpg", user, "p4", "Album") != 0) return -1;
    if (bar_launch(cfg, user, inited, 3600) != 0) return -1;
    CHECK(path_has("p1"));
    if (wait_bound() != 0) {
        pf_worker_test_stall(0);
        return -1;
    }

    pf_worker_test_stall(1);
    g_ms += 500;
    tap_dev(rx, ry);
    CHECK(path_has("p2"));
    g_ms += 200;
    tap_dev(rx, ry);
    CHECK(path_has("p2"));
    g_ms += 200;
    tap_dev(rx, ry);
    g_ms += 200;
    tap_dev(lx, ly);
    CHECK(path_has("p2"));
    pf_worker_test_stall(0);
    if (pump() != 0) return -1;
    CHECK(path_has("p2"));
    CHECK(!showing_bar());

    if (wait_bound() != 0) {
        pf_worker_test_stall(0);
        return -1;
    }
    pf_worker_test_stall(1);
    g_ms += 500;
    tap_dev(rx, ry);
    CHECK(path_has("p3"));
    g_ms += 200;
    tap_dev(rx, ry);
    CHECK(path_has("p3"));
    g_ms += 200;
    tap_dev(rx, ry);
    g_ms += 200;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    CHECK(path_has("p3"));
    pf_worker_test_stall(0);
    if (pump() != 0) return -1;
    CHECK(path_has("p4"));
    CHECK(showing_bar());
    pf_app_test_close();
    return 0;
}

/* Settings is drawn from the landscape layout in both orientations. The
   interval stepper sits at x >= 800, which portrait's 800-wide logical
   screen clamps off. Rotate for that one press, then put the display back. */
static void land_raw(int lx, int ly, int *tx, int *ty) {
    int px = 799 - ly;
    int py = lx;
    if (px < 0) px = 0;
    if (py < 0) py = 0;
    if (px > 799) px = 799;
    if (py > 1279) py = 1279;
    *tx = px * 640 / 800;
    *ty = py * 960 / 1280;
}

static int hit_center(const char *screen, const char *name, int *lx, int *ly) {
    /* The layout the live render uses. Settings stays landscape until the
       rotation preference is on. Wi-Fi lists follow the logical canvas. */
    const pf_layout_t *L = pf_layout_get(screen,
                                         pf_app_test_layout_portrait(screen) ? 1 : 0);
    int i;
    if (!L) return -1;
    for (i = 0; i < L->n; i++) {
        const char *n = pf_str(L->els[i].name);
        if (!n || strcmp(n, name) != 0) continue;
        *lx = (int)L->els[i].x + (int)L->els[i].w / 2;
        *ly = (int)L->els[i].y + (int)L->els[i].h / 2;
        return 0;
    }
    return -1;
}

static int tap_interval_minus(void) {
    int lx, ly, tx, ty;
    lv_display_rotation_t saved;
    if (hit_center("31-settings-slideshow", "interval.minus", &lx, &ly) != 0)
        return -1;
    saved = lv_display_get_rotation(g_disp);
    if (g_portrait) {
        lv_display_set_rotation(g_disp, LV_DISPLAY_ROTATION_270);
        lv_timer_handler();
    }
    land_raw(lx, ly, &tx, &ty);
    g_ms += 500;
    tap_dev(tx, ty);
    if (g_portrait) {
        lv_display_set_rotation(g_disp, saved);
        lv_timer_handler();
    }
    return 0;
}

static int enter_interval(int cx, int cy) {
    g_ms += 500;
    two_finger_hold(cx, cy);
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) return -1;
    tap_hit(640, 433);
    if (strcmp(pf_app_test_screen(), "31-settings-slideshow") != 0) return -1;
    if (tap_interval_minus() != 0) return -1;
    return 0;
}

static int leave_done(void) {
    tap_hit(110, 48);
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) return -1;
    tap_hit(100, 48);
    return 0;
}

/* Finish a decode the tick just started. A deadline under 1 s keeps
   pf_app_test_quiet false, so this watches the worker fd instead. */
static int drain_decode(void) {
    int i;
    for (i = 0; i < 40; i++) {
        int fd = pf_app_wake_fd();
        struct pollfd p;
        pf_app_idle();
        lv_timer_handler();
        if (fd < 0) return 0;
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        if (poll(&p, 1, 100) <= 0) return 0;
        pf_app_wake_drain();
    }
    return -1;
}

static void settle_library(void) {
    int i;
    for (i = 0; i < 6; i++) {
        int fd = pf_app_watch_fd();
        if (fd >= 0) {
            struct pollfd p;
            p.fd = fd;
            p.events = POLLIN;
            p.revents = 0;
            if (poll(&p, 1, 100) > 0) pf_app_watch_drain();
        }
        pf_app_idle();
        lv_timer_handler();
    }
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

static int seed_stems(const char *dir, const char *const *stems, int n) {
    static const char *src[] = {
        "out/test-photos/small.jpg",
        "out/test-photos/wide.jpg",
        "out/test-photos/tall.jpg",
        "out/test-photos/hd.jpg",
        "out/test-photos/small.jpg"
    };
    int i;
    for (i = 0; i < n; i++) {
        if (pf_prescale_file(src[i % 5], dir, stems[i], "Album") != 0) return -1;
    }
    return 0;
}

static void want_path(const char *stem) {
    if (path_has(stem)) return;
    fprintf(stderr, "FAIL path want /%s. have %s live %s\n",
            stem, pf_app_test_path(), pf_app_test_live() ? pf_app_test_live() : "");
    g_fail++;
}

static int hold_then_step(const char *stay, const char *next, int64_t back, int ms) {
    g_ms = back + ms - 1;
    wake_only();
    if (drain_decode() != 0) return -1;
    want_path(stay);
    g_ms = back + ms;
    wake_only();
    if (drain_decode() != 0) return -1;
    want_path(next);
    return 0;
}

/* Done and the 2 min timeout arm one full current interval on the photo
   that was up. Five photos: 20 s is 4 steps of 5 s and 2 steps of 10 s,
   and 120 s is 24 and 12. None of those counts wraps back to a1. */
static int settings_interval(const char *user, const char *defs, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-iv-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int64_t back;
    static const char *five[] = {"a1", "a2", "a3", "a4", "a5"};
    static const char *three[] = {"a1", "a2", "a3"};
    static const char *removed[] = {"aaa", "bbb", "ccc", "ddd"};
    static const char *samples[] = {"s1", "s2", "s3"};
    static const char *solo[] = {"solo"};
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)rx; (void)ry; (void)sx0; (void)sy0; (void)sx1; (void)sy1;
    (void)px0; (void)py0; (void)px1; (void)py1;
    setenv("PF_DEFAULTS_DIR", defs, 1);

    wipe(user);
    wipe(defs);
    if (seed_stems(user, five, 5) != 0) return -1;
    if (launch_prefs(cfg, user, inited, 10, 0) != 0) goto fail;
    want_path("a1");
    if (enter_interval(cx, cy) != 0) goto fail;
    g_ms += 20000;
    if (leave_done() != 0) goto fail;
    if (pump() != 0) goto fail;
    back = g_ms;
    CHECK(live_is("20-slideshow"));
    CHECK(!showing_bar());
    want_path("a1");
    if (hold_then_step("a1", "a2", back, 5000) != 0) goto fail;

    wipe(user);
    if (seed_stems(user, five, 5) != 0) goto fail;
    if (launch_prefs(cfg, user, inited, 10, 0) != 0) goto fail;
    want_path("a1");
    if (enter_interval(cx, cy) != 0) goto fail;
    g_ms += 120001;
    wake_only();
    if (pump() != 0) goto fail;
    back = g_ms;
    CHECK(live_is("20-slideshow"));
    CHECK(!showing_bar());
    want_path("a1");
    if (hold_then_step("a1", "a2", back, 5000) != 0) goto fail;

    wipe(user);
    if (seed_stems(user, three, 3) != 0) goto fail;
    if (launch_prefs(cfg, user, inited, 10, 0) != 0) goto fail;
    want_path("a1");
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    if (g_portrait) logical_to_raw(400, 1104, &lx, &ly);
    else logical_to_raw(972, 652, &lx, &ly);
    g_ms += 500;
    tap_dev(lx, ly);
    CHECK(showing_bar());
    g_ms += 8000;
    wake_only();
    CHECK(live_is("20p-paused"));
    want_path("a1");
    if (enter_interval(cx, cy) != 0) goto fail;
    g_ms += 25000;
    if (leave_done() != 0) goto fail;
    if (pump() != 0) goto fail;
    back = g_ms;
    CHECK(live_is("20p-paused"));
    want_path("a1");
    g_ms = back + 9999;
    wake_only();
    CHECK(live_is("20p-paused"));
    want_path("a1");
    g_ms = back + 10000;
    wake_only();
    CHECK(live_is("20-slideshow"));
    want_path("a1");
    g_ms = back + 25000;
    wake_only();
    if (drain_decode() != 0) goto fail;
    want_path("a1");
    CHECK(!live_is("20p-paused"));
    g_ms += 500;
    tap_dev(cx, cy);
    CHECK(showing_bar());
    want_path("a1");
    g_ms += 8000;
    wake_only();
    CHECK(live_is("20p-paused"));
    want_path("a1");

    wipe(user);
    if (seed_stems(user, removed, 4) != 0) goto fail;
    if (launch_prefs(cfg, user, inited, 10, 0) != 0) goto fail;
    want_path("aaa");
    if (enter_interval(cx, cy) != 0) goto fail;
    unlink_stem(user, "aaa");
    g_ms += 25000;
    settle_library();
    if (leave_done() != 0) goto fail;
    if (pump() != 0) goto fail;
    back = g_ms;
    CHECK(live_is("20-slideshow"));
    want_path("bbb");
    if (hold_then_step("bbb", "ccc", back, 5000) != 0) goto fail;

    wipe(user);
    wipe(defs);
    if (seed_stems(user, solo, 1) != 0) goto fail;
    if (seed_stems(defs, samples, 3) != 0) goto fail;
    if (launch_prefs(cfg, user, inited, 10, 0) != 0) goto fail;
    want_path("solo");
    CHECK(pf_app_test_on_samples() == 0);
    if (enter_interval(cx, cy) != 0) goto fail;
    unlink_stem(user, "solo");
    g_ms += 25000;
    settle_library();
    if (leave_done() != 0) goto fail;
    if (pump() != 0) goto fail;
    back = g_ms;
    CHECK(pf_app_test_on_samples() == 1);
    want_path("s1");
    if (hold_then_step("s1", "s2", back, 5000) != 0) goto fail;
    CHECK(pf_app_test_on_samples() == 1);

    wipe(user);
    wipe(defs);
    if (seed_stems(user, three, 3) != 0) goto fail;
    if (launch_prefs(cfg, user, inited, 10, 1) != 0) goto fail;
    want_path("a1");
    if (enter_interval(cx, cy) != 0) goto fail;
    g_ms += 20000;
    if (leave_done() != 0) goto fail;
    if (pump() != 0) goto fail;
    back = g_ms;
    CHECK(live_is("20c-caption"));
    want_path("a1");
    g_ms = back + 2999;
    wake_only();
    CHECK(live_is("20c-caption"));
    want_path("a1");
    g_ms = back + 3000;
    wake_only();
    CHECK(live_is("20-slideshow"));
    want_path("a1");
    if (hold_then_step("a1", "a2", back, 5000) != 0) goto fail;
    CHECK(live_is("20c-caption"));

    wipe(user);
    wipe(defs);
    pf_app_test_close();
    return 0;
fail:
    wipe(user);
    wipe(defs);
    pf_app_test_close();
    return -1;
}

/* stderr while a hold is in progress. A file, not a pipe: the same
   process writes the log and would block on a full pipe. */
static int capture_begin(void) {
    char path[384];
    if (pf_tmp_template(path, sizeof path, "pf1007-holdlift-XXXXXX") != 0) path[0] = 0;
    int fd;
    fflush(stderr);
    fd = mkstemp(path);
    if (fd < 0) return -1;
    unlink(path);
    g_err_fd = dup(STDERR_FILENO);
    if (g_err_fd < 0) {
        close(fd);
        return -1;
    }
    if (dup2(fd, STDERR_FILENO) < 0) {
        close(fd);
        close(g_err_fd);
        g_err_fd = -1;
        return -1;
    }
    close(fd);
    g_cap_fd = dup(STDERR_FILENO);
    if (g_cap_fd < 0) {
        dup2(g_err_fd, STDERR_FILENO);
        close(g_err_fd);
        g_err_fd = -1;
        return -1;
    }
    return 0;
}

static int capture_end(char *buf, size_t cap) {
    char tmp[65536];
    ssize_t n = 0;
    int hit = 0;
    fflush(stderr);
    if (g_err_fd >= 0) {
        dup2(g_err_fd, STDERR_FILENO);
        close(g_err_fd);
        g_err_fd = -1;
    }
    if (g_cap_fd >= 0) {
        if (lseek(g_cap_fd, 0, SEEK_SET) >= 0) {
            n = read(g_cap_fd, tmp, sizeof tmp - 1);
            if (n < 0) n = 0;
        }
        tmp[n] = 0;
        hit = strstr(tmp, "unhandled") != NULL;
        if (buf && cap) {
            size_t c = (size_t)n;
            if (c >= cap) c = cap - 1;
            memcpy(buf, tmp, c);
            buf[c] = 0;
        }
        close(g_cap_fd);
        g_cap_fd = -1;
    } else if (buf && cap) {
        buf[0] = 0;
    }
    return hit;
}

/* 0: the other finger lifts first. 1: the primary (slot 0) lifts first.
   2: both tracking ids go up before the next read. */
static int hold_then_lift(int x, int y, int style) {
    if (style == 0) {
        slot_up(1);
        device_turn();
        slot_up(0);
        device_turn();
    } else if (style == 1) {
        slot_up(0);
        device_turn();
        slot_up(1);
        device_turn();
    } else {
        slot_up(1);
        slot_up(0);
        device_turn();
    }
    return 0;
}

/* Two-finger hold opens Settings. The lift is not a zone click on 30,
   in any order, on any third. Done then a centre tap opens the bar. */
static int hold_lift(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-hl-XXXXXX") != 0) cfg[0] = 0;
    int lx, ly, cx, cy, rx, ry, sx0, sy0, sx1, sy1, px0, py0, px1, py1;
    int xs[3], ys[3], zi, style, u_enter;
    const char *zone_name[3] = {"prev", "centre", "next"};
    const char *style_name[3] = {"other-first", "primary-first", "together"};
    if (!mkdtemp(cfg)) return -1;
    orient_points(&lx, &ly, &cx, &cy, &rx, &ry, &sx0, &sy0, &sx1, &sy1, &px0, &py0, &px1, &py1);
    (void)sx0; (void)sy0; (void)sx1; (void)sy1;
    (void)px0; (void)py0; (void)px1; (void)py1;
    xs[0] = lx; ys[0] = ly;
    xs[1] = cx; ys[1] = cy;
    xs[2] = rx; ys[2] = ry;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "two", "Album") != 0) return -1;
    if (bar_launch(cfg, user, inited, 3600) != 0) return -1;
    CHECK(path_has("one"));
    CHECK(live_is("20-slideshow"));
    u_enter = pf_app_test_unhandled();
    for (zi = 0; zi < 3; zi++) {
        for (style = 0; style < 3; style++) {
            char saved[512];
            char err[4096];
            int c0, u0, hit, fails;
            const char *path;
            printf("hold lift %s %s %s\n", g_portrait ? "portrait" : "landscape",
                   zone_name[zi], style_name[style]);
            if (showing_bar()) {
                g_ms += 500;
                tap_dev(cx, cy);
            }
            CHECK(!showing_bar());
            CHECK(live_is("20-slideshow"));
            path = pf_app_test_path();
            snprintf(saved, sizeof saved, "%s", path ? path : "");
            c0 = pf_app_test_clicks();
            u0 = pf_app_test_unhandled();
            fails = g_fail;
            if (capture_begin() != 0) return -1;
            g_ms += 500;
            slot_down(0, xs[zi], ys[zi]);
            device_turn();
            slot_down(1, xs[zi], ys[zi]);
            device_turn();
            hold_for(3200);
            /* Past the 300 ms screen-change ignore, as on the device. */
            g_ms += 400;
            lv_timer_handler();
            pf_app_idle();
            hold_then_lift(xs[zi], ys[zi], style);
            hit = capture_end(err, sizeof err);
            if (strcmp(pf_app_test_screen(), "30-settings") != 0) {
                fprintf(stderr, "hold lift: screen %s after %s %s\n",
                        pf_app_test_screen(), zone_name[zi], style_name[style]);
                if (err[0]) fprintf(stderr, "%s", err);
                return -1;
            }
            if (hit || pf_app_test_clicks() != c0 || pf_app_test_unhandled() != u0 ||
                strcmp(pf_app_test_path(), saved) != 0) {
                fprintf(stderr,
                        "hold lift leaked %s %s clicks %d unhandled %d path %s\n",
                        zone_name[zi], style_name[style],
                        pf_app_test_clicks() - c0, pf_app_test_unhandled() - u0,
                        pf_app_test_path());
                if (err[0]) fprintf(stderr, "%s", err);
                g_fail++;
                return -1;
            }
            if (g_fail != fails) return -1;
            tap_hit(100, 48);
            CHECK(live_is("20-slideshow"));
            CHECK(!showing_bar());
            CHECK(strcmp(pf_app_test_screen(), "30-settings") != 0);
            CHECK(strcmp(pf_app_test_path(), saved) == 0);
            CHECK(pf_app_test_clicks() > c0);
            CHECK(pf_app_test_unhandled() == u0);
            g_ms += 500;
            tap_dev(cx, cy);
            CHECK(showing_bar());
            CHECK(strcmp(pf_app_test_screen(), "30-settings") != 0);
            CHECK(!live_is("20p-paused"));
            CHECK(strcmp(pf_app_test_path(), saved) == 0);
            g_ms += 500;
            tap_dev(cx, cy);
            CHECK(!showing_bar());
            CHECK(live_is("20-slideshow"));
            CHECK(strcmp(pf_app_test_path(), saved) == 0);
            if (g_fail != fails) return -1;
        }
    }
    CHECK(pf_app_test_unhandled() == u_enter);
    pf_app_test_close();
    printf("hold lift %s ok\n", g_portrait ? "portrait" : "landscape");
    return 0;
}

static int touch_read_error(void) {
    int sp[2];
    int rc;
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sp) != 0) return -1;
    if (fcntl(sp[0], F_SETFL, O_NONBLOCK) != 0) {
        close(sp[0]);
        close(sp[1]);
        return -1;
    }
    /* Peer is gone. A stuck fd must report the error instead of reading forever. */
    close(sp[1]);
    rc = pf_touch_svc_fd(sp[0], g_ms);
    close(sp[0]);
    if (rc == 0) {
        fprintf(stderr, "touch fd read error was ignored\n");
        return -1;
    }
    return 0;
}

static int set_prefs(int interval_s, int shuffle) {
    be_prefs_t p;
    if (be_prefs_get(&p) != BE_OK) return -1;
    p.interval_s = interval_s;
    p.shuffle = shuffle ? 1 : 0;
    if (be_prefs_set(&p) != BE_OK) return -1;
    return 0;
}

static int show_settings(void) {
    pf_app_test_open_settings();
    g_ms += 400;
    pf_app_idle();
    return strcmp(pf_app_test_screen(), "30-settings") == 0 ? 0 : -1;
}

static int expect_text(const char *el, const char *want) {
    char got[160];
    const char *s = pf_app_test_text(el);
    snprintf(got, sizeof got, "%s", s ? s : "(null)");
    if (want && strcmp(got, want) == 0) return 0;
    fprintf(stderr, "text %s want \"%s\" got \"%s\" on %s\n",
            el, want ? want : "(null)", got, pf_app_test_screen());
    g_fail++;
    return -1;
}

/* Landscape Colors: two-line box y, or the single-line label when the
   second line is hidden. value_y is ignored while the line is hidden. */
static int expect_theme_row(int label_y, int value_y, int value_hidden) {
    int ly = pf_render_test_theme_y("theme.label");
    int vy = pf_render_test_theme_y("theme.value");
    int hidden = pf_app_test_hidden("theme.value");
    if (ly != label_y || hidden != value_hidden ||
        (!value_hidden && vy != value_y)) {
        fprintf(stderr,
                "colors row on %s label %d want %d value %d want %d hidden %d want %d\n",
                pf_app_test_screen() ? pf_app_test_screen() : "(null)",
                ly, label_y, vy, value_y, hidden, value_hidden);
        g_fail++;
        return -1;
    }
    return 0;
}

static int tap_named(const char *screen, const char *name) {
    int lx, ly;
    if (hit_center(screen, name, &lx, &ly) != 0) {
        fprintf(stderr, "no hit %s on %s\n", name, screen);
        g_fail++;
        return -1;
    }
    tap_hit(lx, ly);
    return 0;
}

static int render_now(void) {
    pf_app_idle();
    lv_timer_handler();
    return 0;
}

/* A Settings row opens its screen. Back returns to 30 and keeps the page. */
static int open_back(const char *row, const char *screen) {
    if (tap_named("30-settings", row) != 0) return -1;
    if (strcmp(pf_app_test_screen(), screen) != 0) {
        fprintf(stderr, "%s opened %s\n", row, pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (tap_named(screen, "back") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) {
        fprintf(stderr, "back from %s landed on %s\n", screen, pf_app_test_screen());
        g_fail++;
        return -1;
    }
    return 0;
}

static int dotted_version(const char *s) {
    int dots = 0;
    int digits = 0;
    if (!s || !s[0]) return 0;
    while (*s) {
        if (*s >= '0' && *s <= '9') {
            digits++;
            s++;
            continue;
        }
        if (*s == '.' && digits > 0) {
            dots++;
            digits = 0;
            s++;
            continue;
        }
        return 0;
    }
    return dots >= 1 && dots <= 3 && digits > 0;
}

static int expect_version(const char *el) {
    const char *s = pf_app_test_text(el);
    int ok = 0;
    if (s && strcmp(s, "Version 1.4.2") != 0) {
        if (strcmp(s, "Test build") == 0 || strcmp(s, "Update ready") == 0 ||
            strcmp(s, "Update didn't work") == 0)
            ok = 1;
        else if (strncmp(s, "Version ", 8) == 0 && dotted_version(s + 8))
            ok = 1;
    }
    if (!ok) {
        fprintf(stderr, "version %s got \"%s\"\n", el, s ? s : "(null)");
        g_fail++;
        return -1;
    }
    return 0;
}

static int set_theme(int theme) {
    be_prefs_t p;
    if (be_prefs_get(&p) != BE_OK) return -1;
    p.theme = theme;
    if (be_prefs_set(&p) != BE_OK) return -1;
    return 0;
}

/* Long press opens 12 with the slide timer paused. Cancel, a short press,
   and the 30 s deadline return through the slideshow rules. From 01 the
   same deadline returns to welcome. */
static int power_menu_closes(const char *user, const char *defs, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-pm-XXXXXX") != 0) cfg[0] = 0;
    int64_t opened;
    if (!mkdtemp(cfg)) return -1;
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    wipe(defs);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0)
        return -1;
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) return -1;
    CHECK(live_is("20-slideshow"));
    CHECK(!showing_bar());

    pf_app_power(2);
    opened = g_ms;
    render_now();
    if (strcmp(pf_app_test_screen(), "12-power-menu") != 0 ||
        strcmp(pf_app_test_live(), "12-power-menu") != 0) {
        fprintf(stderr, "power opened %s live %s\n",
                pf_app_test_screen(), pf_app_test_live());
        g_fail++;
        return -1;
    }
    g_ms = opened + 29999;
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "12-power-menu") != 0) {
        fprintf(stderr, "menu closed early on %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    g_ms = opened + 30000;
    pf_app_idle();
    if (!live_is("20-slideshow") || showing_bar()) {
        fprintf(stderr, "menu timeout landed %s bar %d\n",
                pf_app_test_live(), showing_bar());
        g_fail++;
        return -1;
    }

    pf_app_power(2);
    render_now();
    if (tap_named("12-power-menu", "pm.cancel") != 0) return -1;
    if (!live_is("20-slideshow") || showing_bar()) {
        fprintf(stderr, "cancel landed %s bar %d\n", pf_app_test_live(), showing_bar());
        g_fail++;
        return -1;
    }

    pf_app_power(2);
    render_now();
    pf_app_power(1);
    pf_app_idle();
    if (!live_is("20-slideshow") || showing_bar()) {
        fprintf(stderr, "short press landed %s bar %d\n",
                pf_app_test_live(), showing_bar());
        g_fail++;
        return -1;
    }

    pf_app_test_launch(cfg, user, 0, 3600, 0);
    render_now();
    if (strcmp(pf_app_test_screen(), "01-welcome") != 0) {
        fprintf(stderr, "welcome opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    pf_app_power(2);
    opened = g_ms;
    render_now();
    if (strcmp(pf_app_test_screen(), "12-power-menu") != 0) {
        fprintf(stderr, "welcome power opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    g_ms = opened + 29999;
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "12-power-menu") != 0) {
        fprintf(stderr, "welcome menu closed early on %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    g_ms = opened + 30000;
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "01-welcome") != 0) {
        fprintf(stderr, "welcome menu timeout landed %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }

    pf_app_test_close();
    printf("power menu ok\n");
    return 0;
}

/* Hold crosses 1500 ms and 12 is up in that same call. It closes 30 s
   after it was shown. A release whose timestamps already span the hold
   opens 12 even when no tick ran while the key was down. */
static int power_hold_frame(const char *user, const char *defs, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-ph-XXXXXX") != 0) cfg[0] = 0;
    pf_power_t pwr;
    int64_t shown;
    if (!mkdtemp(cfg)) return -1;
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    wipe(defs);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0)
        return -1;
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) return -1;
    if (!live_is("20-slideshow")) {
        fprintf(stderr, "hold start %s\n", pf_app_test_live());
        g_fail++;
        return -1;
    }
    pf_power_init(&pwr);
    g_ms = 5000000;
    if (pf_power_event(&pwr, g_ms, 1) != PF_PWR_NONE) {
        g_fail++;
        return -1;
    }
    g_ms += 1500;
    if (pf_power_tick(&pwr, g_ms) != PF_PWR_LONG) {
        fprintf(stderr, "hold tick missed the threshold\n");
        g_fail++;
        return -1;
    }
    pf_app_power(2);
    shown = g_ms;
    if (strcmp(pf_app_test_screen(), "12-power-menu") != 0 ||
        strcmp(pf_app_test_live(), "12-power-menu") != 0) {
        fprintf(stderr, "hold frame opened %s live %s\n",
                pf_app_test_screen(), pf_app_test_live());
        g_fail++;
        return -1;
    }
    g_ms = shown + 29999;
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "12-power-menu") != 0) {
        fprintf(stderr, "hold menu closed early\n");
        g_fail++;
        return -1;
    }
    g_ms = shown + 30000;
    pf_app_idle();
    if (!live_is("20-slideshow")) {
        fprintf(stderr, "hold menu timeout landed %s\n", pf_app_test_live());
        g_fail++;
        return -1;
    }
    pf_power_init(&pwr);
    if (pf_power_event(&pwr, g_ms, 1) != PF_PWR_NONE ||
        pf_power_event(&pwr, g_ms + 2200, 0) != PF_PWR_LONG) {
        fprintf(stderr, "late release was not a long press\n");
        g_fail++;
        return -1;
    }
    g_ms += 2200;
    pf_app_power(2);
    if (strcmp(pf_app_test_screen(), "12-power-menu") != 0) {
        fprintf(stderr, "late release opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    pf_app_test_close();
    printf("power hold ok\n");
    return 0;
}

static char g_pa_run[512];
static int g_pa_ack;
static char g_pa_seen[80];

static void pa_write_ack(unsigned id) {
    char tmp[640];
    char dst[640];
    char body[64];
    int fd, n;
    size_t off = 0;
    n = snprintf(body, sizeof body, "id=%u\nresult=ok\n", id);
    if (n < 0 || (size_t)n >= sizeof body) return;
    snprintf(tmp, sizeof tmp, "%s/.ack.%ld", g_pa_run, (long)getpid());
    snprintf(dst, sizeof dst, "%s/priv-ack", g_pa_run);
    fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
    if (fd < 0) return;
    while (off < (size_t)n) {
        ssize_t w = write(fd, body + off, (size_t)n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp);
            return;
        }
        off += (size_t)w;
    }
    if (fsync(fd) != 0 || close(fd) != 0) {
        unlink(tmp);
        return;
    }
    if (rename(tmp, dst) != 0) unlink(tmp);
}

static void pa_hook(unsigned id, const char *verb, const char *slot, void *ud) {
    const char *t = pf_app_test_text("title");
    (void)verb;
    (void)slot;
    (void)ud;
    snprintf(g_pa_seen, sizeof g_pa_seen, "%s", t ? t : "");
    if (g_pa_ack) pa_write_ack(id);
}

static int pa_request(const char *verb, const char *slot) {
    char path[640];
    char buf[256];
    char line[64];
    int fd;
    size_t off = 0;
    snprintf(path, sizeof path, "%s/priv-request", g_pa_run);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    while (off + 1 < sizeof buf) {
        ssize_t r = read(fd, buf + off, sizeof buf - 1 - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    close(fd);
    buf[off] = 0;
    snprintf(line, sizeof line, "verb=%s\n", verb);
    if (!strstr(buf, line)) return -1;
    if (!slot) return strstr(buf, "slot=") ? -1 : 0;
    snprintf(line, sizeof line, "slot=%s\n", slot);
    return strstr(buf, line) ? 0 : -1;
}

static int finger_on(const char *screen, const char *name) {
    int lx, ly, tx, ty;
    if (hit_center(screen, name, &lx, &ly) != 0) {
        fprintf(stderr, "no hit %s on %s\n", name, screen);
        g_fail++;
        return -1;
    }
    logical_to_raw(lx, ly, &tx, &ty);
    g_ms += 500;
    finger_down(tx, ty);
    device_turn();
    return 0;
}

static void finger_off(void) {
    finger_up();
    device_turn();
    g_ms += 200;
    lv_timer_handler();
    pf_app_idle();
}

static int file_there(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

/* Settings from 12, restart and power-off requests, the 60 s reset cancel,
   the 3 s reset hold, and rollback only when the other slot is valid. */
static int power_actions(const char *user, const char *defs, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-pa-XXXXXX") != 0) cfg[0] = 0;
    char photo[512];
    char slotfile[512];
    unsigned id;
    int64_t opened;
    be_prefs_t prefs;
    if (!mkdtemp(cfg)) return -1;
    snprintf(g_pa_run, sizeof g_pa_run, "%s/run", cfg);
    if (mkdir(g_pa_run, 0755) != 0) return -1;
    pf_priv_set_dir(g_pa_run);
    pf_priv_set_timeout_ms(80);
    pf_priv_test_hook(pa_hook, NULL);
    g_pa_ack = 0;
    g_pa_seen[0] = 0;
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    wipe(defs);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0)
        goto fail;
    snprintf(photo, sizeof photo, "%s/one.land.jpg", user);
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) goto fail;

    pf_app_power(2);
    render_now();
    if (tap_named("12-power-menu", "pm.settings") != 0) goto fail;
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) {
        fprintf(stderr, "power settings opened %s\n", pf_app_test_screen());
        g_fail++;
        goto fail;
    }
    pf_app_test_settings_done();
    render_now();
    if (!live_is("20-slideshow")) {
        fprintf(stderr, "settings done landed %s\n", pf_app_test_live());
        g_fail++;
        goto fail;
    }

    pf_app_power(1);
    pf_app_power(2);
    render_now();
    if (strcmp(pf_app_test_screen(), "12-power-menu") != 0) {
        fprintf(stderr, "blanked long press opened %s\n", pf_app_test_screen());
        g_fail++;
        goto fail;
    }
    if (tap_named("12-power-menu", "pm.cancel") != 0) goto fail;

    pf_app_power(2);
    render_now();
    id = pf_priv_last_id();
    g_pa_seen[0] = 0;
    if (tap_named("12-power-menu", "pm.restart") != 0) goto fail;
    if (expect_text("title", "Couldn't restart") != 0) goto fail;
    if (expect_text("pm.note[0]", "Nothing was changed.") != 0) goto fail;
    if (strcmp(g_pa_seen, "Restarting\xe2\x80\xa6") != 0) {
        fprintf(stderr, "restart busy title \"%s\"\n", g_pa_seen);
        g_fail++;
        goto fail;
    }
    if (pf_priv_last_id() != id + 1 || pa_request("reboot", NULL) != 0) {
        fprintf(stderr, "restart request id %u verb missing\n", pf_priv_last_id());
        g_fail++;
        goto fail;
    }
    if (strcmp(pf_app_test_screen(), "12-power-menu") != 0) goto fail;
    if (tap_named("12-power-menu", "pm.cancel") != 0) goto fail;
    if (!live_is("20-slideshow")) goto fail;

    pf_app_power(2);
    render_now();
    id = pf_priv_last_id();
    if (finger_on("12-power-menu", "pm.off") != 0) goto fail;
    hold_for(400);
    finger_off();
    if (expect_text("pm.off.label", "Keep holding\xe2\x80\xa6") != 0) goto fail;
    if (pf_priv_last_id() != id) {
        fprintf(stderr, "early power off sent a request\n");
        g_fail++;
        goto fail;
    }
    if (strcmp(pf_app_test_screen(), "12-power-menu") != 0) goto fail;

    /* Two contacts on one button must not fire the long-press. */
    {
        int lx, ly, tx, ty;
        if (hit_center("12-power-menu", "pm.off", &lx, &ly) != 0) goto fail;
        logical_to_raw(lx, ly, &tx, &ty);
        g_ms += 500;
        slot_down(0, tx, ty);
        device_turn();
        slot_down(1, tx + 40, ty + 20);
        device_turn();
        hold_for(2200);
        if (pf_app_test_text("title") && strstr(pf_app_test_text("title"), "Turning off")) {
            fprintf(stderr, "two contacts fired pm.off\n");
            g_fail++;
            goto fail;
        }
        slot_up(1);
        slot_up(0);
        device_turn();
        g_ms += 200;
        device_turn();
        if (strcmp(pf_app_test_screen(), "12-power-menu") != 0) goto fail;
    }

    g_pa_ack = 1;
    g_pa_seen[0] = 0;
    if (finger_on("12-power-menu", "pm.off") != 0) goto fail;
    hold_for(2100);
    if (expect_text("title", "Turning off\xe2\x80\xa6") != 0) goto fail;
    if (pa_request("poweroff", NULL) != 0) {
        g_fail++;
        goto fail;
    }
    finger_off();
    g_pa_ack = 0;
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) goto fail;

    if (show_settings() != 0) goto fail;
    g_pa_ack = 1;
    g_pa_seen[0] = 0;
    if (tap_named("30-settings", "page.next") != 0) goto fail;
    if (tap_named("30-settings", "set.wifi") != 0) goto fail;
    if (strcmp(pf_app_test_screen(), "35-settings-restart-reset") != 0) goto fail;
    if (tap_named("35-settings-restart-reset", "rr.restart") != 0) goto fail;
    if (expect_text("title", "Restarting\xe2\x80\xa6") != 0) goto fail;
    if (pa_request("reboot", NULL) != 0) goto fail;
    g_pa_ack = 0;
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) goto fail;

    if (show_settings() != 0) goto fail;
    if (tap_named("30-settings", "page.next") != 0) goto fail;
    if (tap_named("30-settings", "set.wifi") != 0) goto fail;
    if (tap_named("35-settings-restart-reset", "rr.reset") != 0) goto fail;
    if (strcmp(pf_app_test_screen(), "11-recovery-confirm") != 0) goto fail;
    opened = g_ms;
    g_ms = opened + 59999;
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "11-recovery-confirm") != 0) {
        fprintf(stderr, "recovery closed early on %s\n", pf_app_test_screen());
        g_fail++;
        goto fail;
    }
    g_ms = opened + 60000;
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "35-settings-restart-reset") != 0) {
        fprintf(stderr, "recovery timeout landed %s\n", pf_app_test_screen());
        g_fail++;
        goto fail;
    }

    if (tap_named("35-settings-restart-reset", "rr.reset") != 0) goto fail;
    id = pf_priv_last_id();
    if (finger_on("11-recovery-confirm", "rec.reset") != 0) goto fail;
    hold_for(1000);
    finger_off();
    if (pf_priv_last_id() != id) {
        fprintf(stderr, "early reset sent a request\n");
        g_fail++;
        goto fail;
    }
    if (be_prefs_get(&prefs) != BE_OK || prefs.setup_done != 1) {
        fprintf(stderr, "early reset changed setup\n");
        g_fail++;
        goto fail;
    }
    if (expect_text("title", "Reset this frame?") != 0) goto fail;
    if (strcmp(pf_app_test_screen(), "11-recovery-confirm") != 0) goto fail;
    if (pf_app_test_hidden("rec.prev") != 1) {
        fprintf(stderr, "previous version shown with no slot file\n");
        g_fail++;
        goto fail;
    }
    pf_app_jump("11-recovery-confirm");
    pf_app_idle();
    if (pf_app_test_hidden("rec.prev") != 0) {
        fprintf(stderr, "pinned recovery hid the previous-version line\n");
        g_fail++;
        goto fail;
    }
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) goto fail;

    snprintf(slotfile, sizeof slotfile, "%s/ui/other_slot", cfg);
    {
        char body[] = "valid=1\nslot=b\n";
        if (pf_config_write("ui/other_slot", body, sizeof body - 1, 0) != 0) goto fail;
    }
    if (be_prefs_get(&prefs) != BE_OK) goto fail;
    if (show_settings() != 0) goto fail;
    if (tap_named("30-settings", "page.next") != 0) goto fail;
    if (tap_named("30-settings", "set.wifi") != 0) goto fail;
    if (tap_named("35-settings-restart-reset", "rr.reset") != 0) goto fail;
    if (pf_app_test_hidden("rec.prev") != 0) {
        fprintf(stderr, "previous version hidden while the other slot is valid\n");
        g_fail++;
        goto fail;
    }
    if (tap_named("11-recovery-confirm", "rec.prev") != 0) goto fail;
    if (expect_text("title", "Go back to the previous version?") != 0) goto fail;
    if (expect_text("rec.reset.label", "Hold to go back") != 0) goto fail;
    g_pa_seen[0] = 0;
    if (finger_on("11-recovery-confirm", "rec.reset") != 0) goto fail;
    hold_for(2100);
    if (expect_text("title", "Couldn't go back") != 0) goto fail;
    if (expect_text("rec.body[0]", "Nothing was changed.") != 0) goto fail;
    if (pa_request("rollback", "b") != 0) {
        g_fail++;
        goto fail;
    }
    finger_off();
    if (be_prefs_get(&prefs) != BE_OK || prefs.setup_done != 1 || prefs.interval_s != 3600) {
        fprintf(stderr, "rollback changed prefs\n");
        g_fail++;
        goto fail;
    }
    if (!file_there(slotfile)) goto fail;
    if (tap_named("11-recovery-confirm", "rec.cancel") != 0) goto fail;
    if (expect_text("title", "Reset this frame?") != 0) goto fail;
    if (tap_named("11-recovery-confirm", "rec.prev") != 0) goto fail;
    g_pa_ack = 1;
    g_pa_seen[0] = 0;
    if (finger_on("11-recovery-confirm", "rec.reset") != 0) goto fail;
    hold_for(2100);
    if (strcmp(g_pa_seen, "Restarting\xe2\x80\xa6") != 0) {
        fprintf(stderr, "rollback busy title \"%s\"\n", g_pa_seen);
        g_fail++;
        goto fail;
    }
    if (expect_text("title", "Restarting\xe2\x80\xa6") != 0) goto fail;
    if (pa_request("rollback", "b") != 0) goto fail;
    if (be_prefs_get(&prefs) != BE_OK || prefs.setup_done != 1) goto fail;
    if (!file_there(slotfile)) goto fail;
    finger_off();
    g_pa_ack = 0;
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) goto fail;

    if (pf_store_secret_put("wifi", "home", "secret-wifi") != 0) goto fail;
    if (pf_store_secret_put("pin", "home", "1234") != 0) goto fail;
    {
        const char *sources = "home\tsynology\tHome\tnas.local\t1\n";
        const char *orient = "enabled=1\nfixed=R90\n";
        if (pf_config_write("sources.txt", sources, strlen(sources), 0) != 0) goto fail;
        if (pf_config_write("orientation.txt", orient, strlen(orient), 0) != 0) goto fail;
    }
    prefs.brightness = 3;
    prefs.theme = 2;
    if (be_prefs_set(&prefs) != BE_OK) goto fail;
    if (show_settings() != 0) goto fail;
    if (tap_named("30-settings", "page.next") != 0) goto fail;
    if (tap_named("30-settings", "set.wifi") != 0) goto fail;
    if (tap_named("35-settings-restart-reset", "rr.reset") != 0) goto fail;
    id = pf_priv_last_id();
    g_pa_seen[0] = 0;
    if (finger_on("11-recovery-confirm", "rec.reset") != 0) goto fail;
    hold_for(3200);
    if (strcmp(g_pa_seen, "Resetting\xe2\x80\xa6") != 0) {
        fprintf(stderr, "reset busy title \"%s\"\n", g_pa_seen);
        g_fail++;
        goto fail;
    }
    if (expect_text("title", "Couldn't reset") != 0) goto fail;
    if (expect_text("rec.body[0]", "The reset is saved. The frame did not restart.") != 0)
        goto fail;
    if (pf_priv_last_id() != id + 1 || pa_request("reboot", NULL) != 0) {
        g_fail++;
        goto fail;
    }
    if (!file_there(photo)) {
        fprintf(stderr, "keep-sources reset removed a photo\n");
        g_fail++;
        goto fail;
    }
    {
        char path[512];
        char buf[128];
        snprintf(path, sizeof path, "%s/secrets/wifi-home", cfg);
        if (file_there(path)) {
            fprintf(stderr, "keep-sources left the wifi secret\n");
            g_fail++;
            goto fail;
        }
        snprintf(path, sizeof path, "%s/secrets/pin-home", cfg);
        if (!file_there(path)) {
            fprintf(stderr, "keep-sources removed the pin\n");
            g_fail++;
            goto fail;
        }
        if (pf_config_read("sources.txt", buf, sizeof buf, NULL) != 0 ||
            strstr(buf, "home\t") == NULL) {
            fprintf(stderr, "keep-sources removed the source\n");
            g_fail++;
            goto fail;
        }
        if (pf_config_read("orientation.txt", buf, sizeof buf, NULL) != 0 ||
            strcmp(buf, "enabled=0\nfixed=R0\n") != 0) {
            fprintf(stderr, "keep-sources left the old orientation\n");
            g_fail++;
            goto fail;
        }
        if (!file_there(slotfile)) {
            fprintf(stderr, "keep-sources removed the other slot\n");
            g_fail++;
            goto fail;
        }
        if (be_prefs_get(&prefs) != BE_OK || prefs.setup_done != 0 || prefs.brightness != 0 ||
            prefs.theme != 0) {
            fprintf(stderr, "keep-sources left old prefs\n");
            g_fail++;
            goto fail;
        }
    }
    finger_off();
    if (expect_text("rec.reset.label", "Hold to restart") != 0) goto fail;
    id = pf_priv_last_id();
    g_pa_seen[0] = 0;
    if (finger_on("11-recovery-confirm", "rec.reset") != 0) goto fail;
    hold_for(2100);
    if (expect_text("title", "Couldn't reset") != 0) goto fail;
    if (expect_text("rec.body[0]", "The reset is saved. The frame did not restart.") != 0)
        goto fail;
    if (pf_priv_last_id() != id + 1 || pa_request("reboot", NULL) != 0) goto fail;
    finger_off();
    if (tap_named("11-recovery-confirm", "rec.cancel") != 0) goto fail;
    if (strcmp(pf_app_test_screen(), "01-welcome") != 0) {
        fprintf(stderr, "saved reset cancel landed %s\n", pf_app_test_screen());
        g_fail++;
        goto fail;
    }

    pf_priv_test_hook(NULL, NULL);
    pf_priv_set_timeout_ms(-1);
    pf_priv_set_dir(NULL);
    pf_app_test_close();
    printf("power actions ok\n");
    return 0;
fail:
    pf_priv_test_hook(NULL, NULL);
    pf_priv_set_timeout_ms(-1);
    pf_priv_set_dir(NULL);
    pf_app_test_close();
    return -1;
}

static void fill_aps(be_wifi_script_ap_t *rows) {
    static const char *names[] = {
        "Alpha", "Bravo", "Charlie", "Delta", "Echo", "Foxtrot"
    };
    int i;
    memset(rows, 0, 6 * sizeof rows[0]);
    for (i = 0; i < 6; i++) {
        snprintf(rows[i].ssid, sizeof rows[i].ssid, "%s", names[i]);
        rows[i].sec = BE_SEC_WPA2;
        rows[i].dbm = -40 - i * 10;
        rows[i].seen_passive = 1;
        rows[i].seen_active = 1;
    }
}

static int text_is(const char *el, const char *want) {
    char got[160];
    const char *s = pf_app_test_text(el);
    snprintf(got, sizeof got, "%s", s ? s : "");
    return want && strcmp(got, want) == 0;
}

static int wait_page(const char *screen, const char *page, int budget_ms) {
    int left = budget_ms;
    while (left > 0) {
        int step = left > 200 ? 200 : left;
        g_ms += step;
        left -= step;
        pf_app_idle();
        lv_timer_handler();
        if (strcmp(pf_app_test_screen(), screen) == 0 && text_is("page", page))
            return 0;
    }
    fprintf(stderr, "list %s did not reach %s (screen %s page %s busy %d starts %d)\n",
            screen, page, pf_app_test_screen(),
            pf_app_test_text("page") ? pf_app_test_text("page") : "(null)",
            be_wifi_scan_busy(), be_wifi_scan_starts());
    return -1;
}

/* Let a running pass finish. script_set while a pass is on never completes. */
static int wait_scan_idle(void) {
    int i;
    for (i = 0; i < 40; i++) {
        if (!be_wifi_scan_busy()) return 0;
        g_ms += 200;
        pf_app_idle();
        lv_timer_handler();
    }
    return -1;
}

/* Walk to the next scan and stop while it is still running. */
static int start_pending_scan(void) {
    int i;
    for (i = 0; i < 40; i++) {
        if (be_wifi_scan_busy()) return 0;
        g_ms += 500;
        pf_app_idle();
        lv_timer_handler();
    }
    return -1;
}

/* Press, let a scan finish while the finger is down, then release. */
static int press_through_scan(be_wifi_script_ap_t *rows, int n, int lx, int ly) {
    int tx, ty;
    rows[0].dbm += 1;
    if (wait_scan_idle() != 0) return -1;
    be_wifi_script_set(rows, n, 2000, 1);
    if (start_pending_scan() != 0) return -1;
    logical_to_raw(lx, ly, &tx, &ty);
    finger_down(tx, ty);
    device_turn();
    g_ms += 2500;
    lv_timer_handler();
    pf_app_idle();
    finger_up();
    device_turn();
    return 0;
}

static int gesture(be_wifi_script_ap_t *rows, const char *screen, const char *name,
                   const char *log) {
    int lx, ly;
    char err[8192];
    int rc;
    if (hit_center(screen, name, &lx, &ly) != 0) {
        fprintf(stderr, "no hit %s on %s\n", name, screen);
        return -1;
    }
    if (capture_begin() != 0) return -1;
    rc = press_through_scan(rows, 6, lx, ly);
    capture_end(err, sizeof err);
    if (rc != 0) {
        fprintf(stderr, "scan did not run for %s\n%s\n", name, err);
        return -1;
    }
    if (log && !strstr(err, log)) {
        fprintf(stderr, "missing \"%s\" for %s\n%s\n", log, name, err);
        g_fail++;
        return -1;
    }
    return 0;
}

/* Settings label, Settings pager, and Wi-Fi taps whose scan lands mid-press. */
static int list_taps(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-tap-XXXXXX") != 0) cfg[0] = 0;
    be_wifi_script_ap_t rows[6];
    int u0;
    if (!mkdtemp(cfg)) return -1;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0)
        return -1;
    if (launch_prefs(cfg, user, inited, 30, 1) != 0) return -1;
    u0 = pf_app_test_unhandled();

    if (set_prefs(30, 0) != 0) return -1;
    if (show_settings() != 0) return -1;
    if (expect_text("set.slideshow.value", "Every 30 s") != 0) return -1;
    if (set_prefs(60, 1) != 0) return -1;
    if (show_settings() != 0) return -1;
    if (expect_text("set.slideshow.value", "Every minute, shuffled") != 0) return -1;
    if (set_prefs(300, 1) != 0) return -1;
    if (show_settings() != 0) return -1;
    if (expect_text("set.slideshow.value", "Every 5 minutes, shuffled") != 0) return -1;
    if (set_prefs(3600, 0) != 0) return -1;
    if (show_settings() != 0) return -1;
    if (expect_text("set.slideshow.value", "Every hour") != 0) return -1;
    if (set_prefs(86400, 1) != 0) return -1;
    if (show_settings() != 0) return -1;
    if (expect_text("set.slideshow.value", "Every day, shuffled") != 0) return -1;

    if (set_prefs(60, 1) != 0) return -1;
    if (show_settings() != 0) return -1;
    if (expect_text("set.slideshow.value", "Every minute, shuffled") != 0) return -1;
    if (tap_named("30-settings", "set.slideshow") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "31-settings-slideshow") != 0) return -1;
    if (tap_named("31-settings-slideshow", "shuffle[1]") != 0) return -1;
    if (tap_named("31-settings-slideshow", "interval.minus") != 0) return -1;
    if (tap_named("31-settings-slideshow", "back") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) return -1;
    if (expect_text("set.slideshow.value", "Every 30 s") != 0) return -1;

    if (be_source_add_synology("example-album", "viewer", "example-pass", NULL) != BE_OK)
        return -1;
    if (open_back("set.sources", "05s-settings-photo-sources") != 0) return -1;
    if (expect_text("page", "1 of 2") != 0) return -1;
    if (open_back("set.screen", "33-settings-screen") != 0) return -1;
    if (expect_text("page", "1 of 2") != 0) return -1;
    if (open_back("set.rotation", "34-settings-rotation") != 0) return -1;
    if (expect_text("page", "1 of 2") != 0) return -1;
    if (set_theme(1) != 0) return -1;
    if (expect_text("set.screen.value", "Day, off at night") != 0) return -1;
    if (set_theme(0) != 0) return -1;
    if (expect_text("set.screen.value", "Room light, off at night") != 0) return -1;

    if (tap_named("30-settings", "page.next") != 0) return -1;
    if (expect_text("page", "2 of 2") != 0) return -1;
    if (expect_text("set.sources.label", "About & updates") != 0) return -1;
    if (tap_named("30-settings", "set.sources") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "32-settings-about") != 0) return -1;
    if (tap_named("32-settings-about", "back") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) return -1;
    if (expect_text("page", "2 of 2") != 0) return -1;
    if (expect_version("set.sources.value") != 0) return -1;
    if (open_back("set.wifi", "35-settings-restart-reset") != 0) return -1;
    if (expect_text("page", "2 of 2") != 0) return -1;
    if (tap_named("30-settings", "page.next") != 0) return -1;
    if (expect_text("page", "2 of 2") != 0) return -1;
    if (tap_named("30-settings", "page.prev") != 0) return -1;
    if (expect_text("page", "1 of 2") != 0) return -1;
    if (expect_text("set.slideshow.value", "Every 30 s") != 0) return -1;

    fill_aps(rows);
    be_wifi_script_set(rows, 6, 300, 1);
    if (tap_named("30-settings", "set.wifi") != 0) return -1;
    if (wait_page("36-settings-wifi", "1 of 2", 4000) != 0) return -1;

    if (gesture(rows, "36-settings-wifi", "type-name", "03n-network-name") != 0)
        return -1;
    if (strcmp(pf_app_test_screen(), "03n-network-name") != 0) return -1;
    /* 03n borrows the 03 layout. Back from Settings returns to 36. */
    if (tap_named("03-wifi-password", "back") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "36-settings-wifi") != 0) return -1;
    if (gesture(rows, "36-settings-wifi", "scan", "scan again") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "36-settings-wifi") != 0) return -1;
    if (gesture(rows, "36-settings-wifi", "page.next", NULL) != 0) return -1;
    if (expect_text("page", "2 of 2") != 0) return -1;
    if (expect_text("net[0].name", "Echo") != 0) return -1;
    if (expect_text("net[1].name", "Foxtrot") != 0) return -1;
    if (gesture(rows, "36-settings-wifi", "net[0]", NULL) != 0) return -1;
    if (strcmp(pf_app_test_screen(), "03-wifi-password") != 0) return -1;
    {
        char title[160];
        const char *s = pf_app_test_text("title");
        snprintf(title, sizeof title, "%s", s ? s : "");
        if (!strstr(title, "Echo")) {
            fprintf(stderr, "row opened \"%s\"\n", title);
            g_fail++;
            return -1;
        }
    }
    if (tap_named("03-wifi-password", "back") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "36-settings-wifi") != 0) return -1;
    if (gesture(rows, "36-settings-wifi", "back", NULL) != 0) return -1;
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) return -1;

    fill_aps(rows);
    be_wifi_script_set(rows, 6, 300, 1);
    pf_app_test_open_wifi();
    if (wait_page("02-wifi-list", "1 of 2", 4000) != 0) return -1;
    if (gesture(rows, "02-wifi-list", "page.next", NULL) != 0) return -1;
    if (expect_text("page", "2 of 2") != 0) return -1;
    if (expect_text("net[0].name", "Echo") != 0) return -1;
    if (expect_text("net[1].name", "Foxtrot") != 0) return -1;

    pf_app_test_open("08n-preferences-never");
    g_ms += 400;
    render_now();
    if (strcmp(pf_app_test_screen(), "08n-preferences-never") != 0) return -1;
    if (tap_named("08n-preferences-never", "sleep.mode[0]") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "08-preferences") != 0) {
        fprintf(stderr, "scheduled landed %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (expect_text("sleep.value", "10:00 PM \xe2\x80\x93 7:00 AM") != 0) return -1;

    if (pf_app_test_unhandled() != u0) {
        fprintf(stderr, "list taps unhandled %d\n", pf_app_test_unhandled() - u0);
        g_fail++;
        return -1;
    }
    pf_app_test_close();
    printf("list taps ok\n");
    return 0;
}

static time_t utc_ymdh(int y, int mo, int d, int hh, int mm) {
    struct tm t;
    time_t out = 0;
    memset(&t, 0, sizeof t);
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = hh;
    t.tm_min = mm;
    if (pf_zone_utc("Etc/UTC", &t, &out) != 0) return (time_t)-1;
    return out;
}

static int prefs_theme(void) {
    be_prefs_t p;
    if (be_prefs_get(&p) != BE_OK) return -1;
    return p.theme;
}

static int slurp_file(const char *path, char *buf, size_t cap, size_t *n) {
    FILE *f = fopen(path, "rb");
    size_t got;
    if (!f) return -1;
    if (cap < 2) {
        fclose(f);
        return -1;
    }
    got = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[got] = 0;
    if (n) *n = got;
    return 0;
}

static int write_zone_file(const char *zone, const char *fmt) {
    char body[160];
    int n = snprintf(body, sizeof body, "zone=%s\nformat=%s\n", zone, fmt);
    if (n < 0 || (size_t)n >= sizeof body) return -1;
    return pf_config_write("time.txt", body, (size_t)n, 0);
}

static int next_is_long(const char *tag) {
    uint32_t w = pf_app_next_ms();
    if (w < 1000) {
        fprintf(stderr, "%s next_ms %u\n", tag, w);
        g_fail++;
        return -1;
    }
    return 0;
}

static int colors_room(const pf_layout_t *L) {
    const pf_el_t *value = NULL;
    const pf_el_t *label = NULL;
    int i;
    if (!L) return -1;
    for (i = 0; i < L->n; i++) {
        const char *n = pf_str(L->els[i].name);
        if (!n) continue;
        if (strcmp(n, "theme.value") == 0) value = &L->els[i];
        if (strcmp(n, "theme.label") == 0) label = &L->els[i];
    }
    if (!value || !label) return -1;
    if (value->anchor == PF_ANCHOR_RS)
        return (int)value->at_x - ((int)label->x + (int)label->w) - 24;
    return (int)value->w;
}

static int line_fits(const char *screen, int portrait, const char *text) {
    const pf_layout_t *L = pf_layout_get(screen, portrait);
    int room = colors_room(L);
    int width = pf_type_width_px(pf_font_for_style(PF_STYLE_META), text);
    if (room < 1 || width < 1 || width > room) {
        fprintf(stderr, "subline \"%s\" on %s portrait %d width %d room %d\n",
                text, screen, portrait, width, room);
        g_fail++;
        return -1;
    }
    return 0;
}

static int colors_fit(void) {
    static const char *zones[] = {
        "Europe/Berlin", "America/Los_Angeles", "America/New_York",
        "America/Chicago", "America/Denver", "America/Phoenix",
        "America/Anchorage", "Pacific/Honolulu", "America/Detroit", "Etc/UTC"
    };
    static const char *screens[] = { "33-settings-screen", "08-preferences" };
    int i, s, p;
    for (i = 0; i < 10; i++) {
        const pf_tz_place *place = pf_tz_lookup(zones[i]);
        char a[96], b[96];
        if (!place) {
            fprintf(stderr, "offered zone %s missing\n", zones[i]);
            g_fail++;
            return -1;
        }
        if (place->kind_none) {
            snprintf(a, sizeof a, "Night at 7:00 PM \xc2\xb7 fixed time for UTC");
            snprintf(b, sizeof b, "Night at 19:00 \xc2\xb7 fixed time for UTC");
        } else {
            snprintf(a, sizeof a, "Night at 12:58 PM \xc2\xb7 %s", place->city);
            snprintf(b, sizeof b, "Night at 12:58 \xc2\xb7 %s", place->city);
        }
        for (s = 0; s < 2; s++) {
            for (p = 0; p < 2; p++) {
                if (line_fits(screens[s], p, a) != 0) return -1;
                if (line_fits(screens[s], p, b) != 0) return -1;
            }
        }
    }
    for (s = 0; s < 2; s++) {
        for (p = 0; p < 2; p++) {
            if (line_fits(screens[s], p, "Waits for the clock to be set") != 0) return -1;
            if (line_fits(screens[s], p, "Follows the light in the room") != 0) return -1;
        }
    }
    return 0;
}

/* Auto is stored 3. Room stays 0 and is not rewritten until a tap. */
static int colors_auto(const char *user, int *inited) {
    char cfg[384];
    char cfg08[384];
    time_t day, night, early;
    const char *sun_day = "Night at 5:51 PM \xc2\xb7 Phoenix";
    const char *sun_night = "Day at 6:36 AM \xc2\xb7 Phoenix";
    const char *waiting = "Waits for the clock to be set";
    const char *room_line = "Follows the light in the room";
    int rc = -1;
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-col-XXXXXX") != 0) cfg[0] = 0;
    if (pf_tmp_template(cfg08, sizeof cfg08, "pf1007-asan-c08-XXXXXX") != 0) cfg08[0] = 0;
    if (!mkdtemp(cfg) || !mkdtemp(cfg08)) return -1;
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) goto out;
    if (colors_fit() != 0) goto out;

    if (show_settings() != 0) goto out;
    if (set_theme(3) != 0 || expect_text("set.screen.value", "Auto, off at night") != 0)
        goto out;
    if (set_theme(0) != 0 || expect_text("set.screen.value", "Room light, off at night") != 0)
        goto out;
    if (set_theme(1) != 0 || expect_text("set.screen.value", "Day, off at night") != 0)
        goto out;
    if (set_theme(2) != 0 || expect_text("set.screen.value", "Night, off at night") != 0)
        goto out;
    if (set_theme(0) != 0) goto out;

    day = utc_ymdh(2026, 10, 18, 21, 14);
    night = utc_ymdh(2026, 10, 19, 2, 14);
    early = utc_ymdh(1970, 1, 1, 0, 5);
    if (day <= 0 || night <= 0 || early < 0) goto out;
    if (write_zone_file("America/Phoenix", "12h") != 0) goto out;
    g_live_now = day;
    pf_clock_test_hooks(live_now, live_set);
    pf_clock_test_set_trusted(1);
    pf_app_test_open("33-settings-screen");
    render_now();
    if (strcmp(pf_app_test_screen(), "33-settings-screen") != 0) goto out;

    if (tap_named("33-settings-screen", "theme[0]") != 0) goto out;
    if (prefs_theme() != 3 || pf_theme_is_night() != 0) {
        fprintf(stderr, "Auto tap theme %d night %d\n", prefs_theme(), pf_theme_is_night());
        g_fail++;
        goto out;
    }
    if (expect_text("theme.value", sun_day) != 0) goto out;
    if (expect_theme_row(402, 442, 0) != 0) goto out;

    if (tap_named("33-settings-screen", "theme[1]") != 0) goto out;
    if (prefs_theme() != 0 || pf_theme_is_night() != 1) {
        fprintf(stderr, "Room tap theme %d night %d\n", prefs_theme(), pf_theme_is_night());
        g_fail++;
        goto out;
    }
    if (expect_text("theme.value", room_line) != 0) goto out;
    if (expect_theme_row(402, 442, 0) != 0) goto out;

    if (tap_named("33-settings-screen", "theme[2]") != 0) goto out;
    if (prefs_theme() != 1 || pf_theme_is_night() != 0 ||
        pf_app_test_hidden("theme.value") != 1) {
        fprintf(stderr, "Day tap theme %d night %d hidden %d\n",
                prefs_theme(), pf_theme_is_night(), pf_app_test_hidden("theme.value"));
        g_fail++;
        goto out;
    }
    if (expect_theme_row(420, 0, 1) != 0) goto out;

    if (tap_named("33-settings-screen", "theme[3]") != 0) goto out;
    if (prefs_theme() != 2 || pf_theme_is_night() != 1 ||
        pf_app_test_hidden("theme.value") != 1) {
        fprintf(stderr, "Night tap theme %d night %d\n", prefs_theme(), pf_theme_is_night());
        g_fail++;
        goto out;
    }
    if (expect_theme_row(420, 0, 1) != 0) goto out;

    /* 08 and 08n share these offsets from their own theme.rule at 672. */
    pf_app_test_open("08-preferences");
    render_now();
    if (strcmp(pf_app_test_screen(), "08-preferences") != 0) goto out;
    if (expect_theme_row(612, 0, 1) != 0) goto out;
    if (tap_named("08-preferences", "theme[0]") != 0) goto out;
    if (expect_text("theme.value", sun_day) != 0) goto out;
    if (expect_theme_row(594, 634, 0) != 0) goto out;
    if (tap_named("08-preferences", "theme[1]") != 0) goto out;
    if (expect_text("theme.value", room_line) != 0) goto out;
    if (expect_theme_row(594, 634, 0) != 0) goto out;
    if (tap_named("08-preferences", "theme[2]") != 0) goto out;
    if (expect_theme_row(612, 0, 1) != 0) goto out;
    if (tap_named("08-preferences", "theme[3]") != 0) goto out;
    if (expect_theme_row(612, 0, 1) != 0) goto out;

    pf_app_test_open("08n-preferences-never");
    render_now();
    if (strcmp(pf_app_test_screen(), "08n-preferences-never") != 0) goto out;
    if (expect_theme_row(612, 0, 1) != 0) goto out;
    if (tap_named("08n-preferences-never", "theme[0]") != 0) goto out;
    if (expect_text("theme.value", sun_day) != 0) goto out;
    if (expect_theme_row(594, 634, 0) != 0) goto out;
    if (tap_named("08n-preferences-never", "theme[1]") != 0) goto out;
    if (expect_text("theme.value", room_line) != 0) goto out;
    if (expect_theme_row(594, 634, 0) != 0) goto out;
    if (tap_named("08n-preferences-never", "theme[3]") != 0) goto out;
    if (expect_theme_row(612, 0, 1) != 0) goto out;

    pf_app_test_open("33-settings-screen");
    render_now();
    if (strcmp(pf_app_test_screen(), "33-settings-screen") != 0) goto out;
    if (expect_theme_row(420, 0, 1) != 0) goto out;

    if (tap_named("33-settings-screen", "theme[0]") != 0) goto out;
    if (prefs_theme() != 3 || pf_theme_is_night() != 0) goto out;
    if (expect_text("theme.value", sun_day) != 0) goto out;

    g_live_now = night;
    render_now();
    if (pf_theme_is_night() != 0 || expect_text("theme.value", sun_day) != 0) {
        fprintf(stderr, "settings applied early night %d\n", pf_theme_is_night());
        g_fail++;
        goto out;
    }
    {
        uint32_t w = pf_app_next_ms();
        if (w < 1000 || w > 35000) {
            fprintf(stderr, "colors idle wait %u\n", w);
            g_fail++;
            goto out;
        }
    }
    g_ms += 30000;
    render_now();
    if (pf_theme_is_night() != 1 || expect_text("theme.value", sun_night) != 0) {
        fprintf(stderr, "settings late night %d\n", pf_theme_is_night());
        g_fail++;
        goto out;
    }
    if (next_is_long("after settings switch") != 0) goto out;

    pf_app_test_settings_done();
    render_now();
    if (!pf_app_test_live() || strncmp(pf_app_test_live(), "20", 2) != 0) {
        fprintf(stderr, "slideshow is %s\n", pf_app_test_live() ? pf_app_test_live() : "(null)");
        g_fail++;
        goto out;
    }
    pf_clock_test_set_trusted(0);
    g_live_now = night;
    render_now();
    if (pf_theme_is_night() != 0) {
        fprintf(stderr, "untrusted slideshow night %d\n", pf_theme_is_night());
        g_fail++;
        goto out;
    }
    if (next_is_long("untrusted night wall") != 0) goto out;
    pf_app_test_open("33-settings-screen");
    render_now();
    if (expect_text("theme.value", waiting) != 0 || pf_theme_is_night() != 0) goto out;
    pf_app_test_settings_done();
    render_now();
    g_live_now = early;
    render_now();
    if (pf_theme_is_night() != 0) goto out;
    if (next_is_long("untrusted 1970") != 0) goto out;
    pf_app_test_open("33-settings-screen");
    render_now();
    if (expect_text("theme.value", waiting) != 0) goto out;
    pf_app_test_settings_done();
    render_now();
    g_live_now = night;
    pf_clock_test_set_trusted(1);
    render_now();
    if (pf_theme_is_night() != 1) {
        fprintf(stderr, "trusted slideshow night %d\n", pf_theme_is_night());
        g_fail++;
        goto out;
    }
    if (next_is_long("trusted slideshow") != 0) goto out;
    pf_app_test_open("33-settings-screen");
    render_now();
    if (expect_text("theme.value", sun_night) != 0 || pf_theme_is_night() != 1) goto out;

    pf_clock_test_set_trusted(0);
    pf_app_test_launch(cfg08, user, 0, 3600, 0);
    {
        char path[512], before[1024], after[1024];
        size_t nb = 0, na = 0;
        snprintf(path, sizeof path, "%s/prefs.txt", pf_config_dir());
        if (slurp_file(path, before, sizeof before, &nb) != 0) goto out;
        if (!strstr(before, "theme=0")) {
            fprintf(stderr, "08 prefs missing theme=0\n");
            g_fail++;
            goto out;
        }
        pf_app_test_open("08-preferences");
        render_now();
        if (pf_app_test_theme_slot() != 0) {
            fprintf(stderr, "08 slot %d\n", pf_app_test_theme_slot());
            g_fail++;
            goto out;
        }
        if (prefs_theme() != 0 || pf_theme_is_night() != 0) goto out;
        if (expect_text("theme.value", waiting) != 0) goto out;
        if (expect_theme_row(594, 634, 0) != 0) goto out;
        if (slurp_file(path, after, sizeof after, &na) != 0 || na != nb ||
            memcmp(before, after, nb) != 0) {
            fprintf(stderr, "08 render rewrote prefs\n");
            g_fail++;
            goto out;
        }
        if (tap_named("08-preferences", "continue") != 0) goto out;
        if (prefs_theme() != 3) {
            fprintf(stderr, "08 continue theme %d\n", prefs_theme());
            g_fail++;
            goto out;
        }
    }
    printf("auto colors ok\n");
    rc = 0;
out:
    pf_clock_test_set_trusted(0);
    pf_clock_test_hooks(NULL, NULL);
    pf_app_test_set_night(1);
    return rc;
}

static int sun_to_local(void *ud, time_t utc, struct tm *out) {
    return pf_zone_local(ud ? (const char *)ud : "", utc, out, NULL);
}

static int sun_to_utc(void *ud, const struct tm *local, time_t *utc) {
    return pf_zone_utc(ud ? (const char *)ud : "", local, utc);
}

static int sun_expect(const char *zone, time_t now, char *line, size_t n, int *night) {
    pf_sun_query q;
    pf_sun_view v;
    const pf_tz_place *place = pf_tz_lookup(zone);
    if (!place || !line || n == 0) return -1;
    memset(&q, 0, sizeof q);
    q.theme = 3;
    q.trusted = 1;
    q.have_place = 1;
    q.kind_none = place->kind_none ? 1 : 0;
    q.lat = place->lat;
    q.lon = place->lon;
    q.city = place->city;
    q.now = now;
    q.format_24 = 0;
    q.to_local = sun_to_local;
    q.to_utc = sun_to_utc;
    q.ud = (void *)zone;
    pf_sun_compute(&q, &v);
    snprintf(line, n, "%s", v.line);
    if (night) *night = v.night;
    return 0;
}

static int clock_held(int64_t ms, time_t wall, const char *tag) {
    if (g_ms == ms && g_live_now == wall) return 0;
    fprintf(stderr, "FAIL %s: time advanced ms %lld->%lld wall %lld->%lld\n",
            tag, (long long)ms, (long long)g_ms,
            (long long)wall, (long long)g_live_now);
    g_fail++;
    return -1;
}

/* First paint of 08, before any idle wait. Stored theme stays 0. */
static int test_08_auto_preview_immediate(const char *user, int *inited) {
    char cfg[384];
    time_t day;
    const char *sun_day = "Night at 5:51 PM \xc2\xb7 Phoenix";
    const char *room_line = "Follows the light in the room";
    const char *orient = g_portrait ? "portrait" : "landscape";
    int64_t ms_at;
    time_t wall_at;
    int bad = g_fail;
    int rc = -1;

    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-c08i-XXXXXX") != 0) cfg[0] = 0;
    if (!mkdtemp(cfg)) return -1;
    day = utc_ymdh(2026, 10, 18, 21, 14);
    if (day <= 0) return -1;
    /* launch_prefs forces setup done. First boot is the direct launch. */
    lv_display_set_rotation(g_disp, g_portrait ? LV_DISPLAY_ROTATION_0
                                               : LV_DISPLAY_ROTATION_270);
    pf_app_test_set_portrait(g_portrait);
    pf_app_test_launch(cfg, user, 0, 3600, 0);
    g_live_now = day;
    pf_clock_test_hooks(live_now, live_set);
    pf_clock_test_set_trusted(1);
    if (write_zone_file("America/Phoenix", "12h") != 0) goto out;
    /* Welcome syncs first, the way a boot does, and leaves Room's night. */
    pf_app_test_set_night(1);
    render_now();
    if (strcmp(pf_app_test_screen(), "01-welcome") != 0 || pf_theme_is_night() != 1) {
        fprintf(stderr, "FAIL test_08_auto_preview_immediate %s: welcome %s night %d\n",
                orient, pf_app_test_screen(), pf_theme_is_night());
        g_fail++;
        goto out;
    }
    ms_at = g_ms;
    wall_at = g_live_now;
    pf_app_test_open("08-preferences");
    render_now();
    if (clock_held(ms_at, wall_at, "test_08_auto_preview_immediate") != 0) goto out;
    if (strcmp(pf_app_test_screen(), "08-preferences") != 0) goto out;
    if (pf_app_test_theme_slot() != 0) {
        fprintf(stderr, "FAIL test_08_auto_preview_immediate %s: slot %d\n",
                orient, pf_app_test_theme_slot());
        g_fail++;
        goto out;
    }
    if (prefs_theme() != 0) {
        fprintf(stderr, "FAIL test_08_auto_preview_immediate %s: stored %d\n",
                orient, prefs_theme());
        g_fail++;
        goto out;
    }
    if (expect_text("theme.value", sun_day) != 0) goto out;
    if (pf_theme_is_night() != 0) {
        fprintf(stderr, "FAIL test_08_auto_preview_immediate %s: night palette, want Day\n",
                orient);
        g_fail++;
        goto out;
    }
    pf_app_test_open("01-welcome");
    render_now();
    if (clock_held(ms_at, wall_at, "test_08_auto_preview_immediate leave") != 0) goto out;
    if (prefs_theme() != 0 || pf_theme_is_night() != 1) {
        fprintf(stderr, "FAIL test_08_auto_preview_immediate %s: leave theme %d night %d\n",
                orient, prefs_theme(), pf_theme_is_night());
        g_fail++;
        goto out;
    }
    pf_app_test_open("33-settings-screen");
    render_now();
    if (expect_text("theme.value", room_line) != 0 || pf_theme_is_night() != 1 ||
        prefs_theme() != 0)
        goto out;
    printf("test_08_auto_preview_immediate %s ok\n", orient);
    rc = 0;
out:
    pf_clock_test_set_trusted(0);
    pf_clock_test_hooks(NULL, NULL);
    pf_app_test_set_night(1);
    if (rc != 0 && g_fail == bad)
        fprintf(stderr, "FAIL test_08_auto_preview_immediate %s\n", orient);
    return rc;
}

/* A click inside 300 ms of go() is dropped, and the same name again inside
   250 ms is dropped. Step past both. The zone-change render does not. */
static void click_name_settled(const char *name) {
    g_ms += 400;
    pf_app_test_click_name(name);
}

/* Zone B replaces A's city and time on the next render. No idle wait. */
static int test_auto_zone_change_immediate(const char *user, int *inited) {
    char cfg[384];
    char calc[160];
    time_t when;
    const char *phoenix = "Day at 6:36 AM \xc2\xb7 Phoenix";
    const char *honolulu = "Night at 6:04 PM \xc2\xb7 Honolulu";
    int night_b = -1;
    int64_t ms_at;
    time_t wall_at;
    int bad = g_fail;
    int rc = -1;

    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-zone-XXXXXX") != 0) cfg[0] = 0;
    if (!mkdtemp(cfg)) return -1;
    when = utc_ymdh(2026, 10, 19, 2, 14);
    if (when <= 0) return -1;
    if (sun_expect("Pacific/Honolulu", when, calc, sizeof calc, &night_b) != 0) goto out;
    if (strcmp(calc, honolulu) != 0 || night_b != 0) {
        fprintf(stderr, "FAIL test_auto_zone_change_immediate: calc \"%s\" night %d\n",
                calc, night_b);
        g_fail++;
        goto out;
    }
    if (launch_prefs(cfg, user, inited, 3600, 1) != 0) {
        fprintf(stderr, "FAIL test_auto_zone_change_immediate: launch %s\n",
                pf_app_test_live() ? pf_app_test_live() : "(null)");
        g_fail++;
        goto out;
    }
    if (set_theme(3) != 0) {
        fprintf(stderr, "FAIL test_auto_zone_change_immediate: set theme\n");
        g_fail++;
        goto out;
    }
    g_live_now = when;
    pf_clock_test_hooks(live_now, live_set);
    pf_clock_test_set_trusted(1);
    if (write_zone_file("America/Phoenix", "12h") != 0) goto out;
    pf_app_test_set_rotation_pref(0);
    pf_app_test_open("33-settings-screen");
    render_now();
    if (strcmp(pf_app_test_screen(), "33-settings-screen") != 0) {
        fprintf(stderr, "FAIL test_auto_zone_change_immediate: screen %s\n",
                pf_app_test_screen() ? pf_app_test_screen() : "(null)");
        g_fail++;
        goto out;
    }
    if (expect_text("theme.value", phoenix) != 0) goto out;
    if (pf_theme_is_night() != 1) {
        fprintf(stderr, "FAIL test_auto_zone_change_immediate: phoenix night %d line \"%s\"\n",
                pf_theme_is_night(),
                pf_app_test_text("theme.value") ? pf_app_test_text("theme.value") : "(null)");
        g_fail++;
        goto out;
    }

    click_name_settled("back");
    render_now();
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) {
        fprintf(stderr, "FAIL test_auto_zone_change_immediate: back %s\n",
                pf_app_test_screen() ? pf_app_test_screen() : "(null)");
        g_fail++;
        goto out;
    }
    click_name_settled("page.prev");
    click_name_settled("page.next");
    render_now();
    if (expect_text("page", "2 of 2") != 0) goto out;
    click_name_settled("set.slideshow");
    render_now();
    if (strcmp(pf_app_test_screen(), "37-time-zone") != 0) {
        fprintf(stderr, "FAIL test_auto_zone_change_immediate: opened %s\n",
                pf_app_test_screen());
        g_fail++;
        goto out;
    }
    click_name_settled("page.next");
    render_now();
    if (strcmp(pf_app_test_screen(), "37p2-time-zone") != 0) {
        fprintf(stderr, "FAIL test_auto_zone_change_immediate: page %s\n",
                pf_app_test_screen());
        g_fail++;
        goto out;
    }
    /* Past the open debounce. The select and the next render do not move time. */
    g_ms += 400;
    ms_at = g_ms;
    wall_at = g_live_now;
    pf_app_test_click_name("net[2]");
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) {
        fprintf(stderr, "FAIL test_auto_zone_change_immediate: select landed %s\n",
                pf_app_test_screen());
        g_fail++;
        goto out;
    }
    pf_app_test_open("33-settings-screen");
    render_now();
    if (clock_held(ms_at, wall_at, "test_auto_zone_change_immediate") != 0) goto out;
    if (expect_text("theme.value", honolulu) != 0) goto out;
    if (pf_theme_is_night() != 0) {
        fprintf(stderr, "FAIL test_auto_zone_change_immediate: honolulu night %d line \"%s\"\n",
                pf_theme_is_night(),
                pf_app_test_text("theme.value") ? pf_app_test_text("theme.value") : "(null)");
        g_fail++;
        goto out;
    }
    printf("test_auto_zone_change_immediate ok\n");
    rc = 0;
out:
    pf_clock_test_set_trusted(0);
    pf_clock_test_hooks(NULL, NULL);
    pf_app_test_set_night(1);
    if (rc != 0 && g_fail == bad)
        fprintf(stderr, "FAIL test_auto_zone_change_immediate\n");
    return rc;
}

static int prefs_file_stat(struct stat *st) {
    char path[512];
    const char *dir = pf_config_dir();
    if (!dir || !dir[0] || !st) return -1;
    snprintf(path, sizeof path, "%s/prefs.txt", dir);
    return stat(path, st);
}

/* pf_config_write renames into place, so a same-byte rewrite in the same
   second still gets a new inode. Whole-second st_mtime misses that. */
static int same_prefs_stamp(const struct stat *a, const struct stat *b) {
    if (!a || !b) return 0;
    if (a->st_ino != b->st_ino) return 0;
    if (a->st_mtim.tv_sec != b->st_mtim.tv_sec ||
        a->st_mtim.tv_nsec != b->st_mtim.tv_nsec)
        return 0;
    if (a->st_ctim.tv_sec != b->st_ctim.tv_sec ||
        a->st_ctim.tv_nsec != b->st_ctim.tv_nsec)
        return 0;
    return 1;
}

static int prefs_stamp_same(const struct stat *before, const char *tag) {
    struct stat after;
    if (prefs_file_stat(&after) != 0 || !same_prefs_stamp(before, &after)) {
        fprintf(stderr, "FAIL %s: prefs rewritten\n", tag);
        g_fail++;
        return -1;
    }
    return 0;
}

static int prefs_stamp_wrote(const struct stat *before, int theme, const char *tag) {
    struct stat after;
    if (prefs_file_stat(&after) != 0 || same_prefs_stamp(before, &after) ||
        prefs_theme() != theme) {
        fprintf(stderr, "FAIL %s: wanted theme %d write, got %d\n",
                tag, theme, prefs_theme());
        g_fail++;
        return -1;
    }
    return 0;
}

static int test_colors_same_pick_no_write(const char *user, int *inited) {
    char cfg[384];
    char cfg_preview[384];
    struct stat st;
    int bad = g_fail;
    int rc = -1;

    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-csame-XXXXXX") != 0) cfg[0] = 0;
    if (pf_tmp_template(cfg_preview, sizeof cfg_preview, "pf1007-asan-cprev-XXXXXX") != 0)
        cfg_preview[0] = 0;
    if (!mkdtemp(cfg) || !mkdtemp(cfg_preview)) return -1;
    if (launch_prefs(cfg, user, inited, 3600, 0) != 0) goto out;
    if (set_theme(1) != 0) goto out;
    pf_app_test_open("33-settings-screen");
    render_now();
    if (strcmp(pf_app_test_screen(), "33-settings-screen") != 0) goto out;
    if (pf_app_test_theme_slot() != 2 || pf_app_test_option_checked("theme[2]") != 1) {
        fprintf(stderr, "FAIL test_colors_same_pick_no_write: 33 slot %d\n",
                pf_app_test_theme_slot());
        g_fail++;
        goto out;
    }
    if (prefs_file_stat(&st) != 0) goto out;
    click_name_settled("theme[2]");
    if (prefs_stamp_same(&st, "test_colors_same_pick_no_write 33 re-tap") != 0) goto out;
    if (prefs_theme() != 1) goto out;
    click_name_settled("theme[0]");
    if (prefs_stamp_wrote(&st, 3, "test_colors_same_pick_no_write 33 other") != 0) goto out;
    if (prefs_file_stat(&st) != 0) goto out;
    render_now();
    click_name_settled("theme[0]");
    if (prefs_stamp_same(&st, "test_colors_same_pick_no_write 33 auto re-tap") != 0) goto out;

    pf_app_test_open("08-preferences");
    render_now();
    if (strcmp(pf_app_test_screen(), "08-preferences") != 0) goto out;
    if (pf_app_test_theme_slot() != 0 || pf_app_test_option_checked("theme[0]") != 1) {
        fprintf(stderr, "FAIL test_colors_same_pick_no_write: 08 slot %d\n",
                pf_app_test_theme_slot());
        g_fail++;
        goto out;
    }
    if (prefs_file_stat(&st) != 0) goto out;
    click_name_settled("theme[0]");
    if (prefs_stamp_same(&st, "test_colors_same_pick_no_write 08 re-tap") != 0) goto out;
    if (prefs_theme() != 3) goto out;
    click_name_settled("theme[3]");
    if (prefs_stamp_wrote(&st, 2, "test_colors_same_pick_no_write 08 other") != 0) goto out;
    if (prefs_file_stat(&st) != 0) goto out;
    render_now();
    click_name_settled("theme[3]");
    if (prefs_stamp_same(&st, "test_colors_same_pick_no_write 08 night re-tap") != 0) goto out;

    /* Preview: stored 0 is shown as Auto. Room is already stored. Auto is not.
       launch_prefs would mark setup done and show Room instead. */
    pf_app_test_launch(cfg_preview, user, 0, 3600, 0);
    pf_app_test_open("08-preferences");
    render_now();
    if (pf_app_test_theme_slot() != 0 || prefs_theme() != 0) {
        fprintf(stderr, "FAIL test_colors_same_pick_no_write: preview slot %d theme %d\n",
                pf_app_test_theme_slot(), prefs_theme());
        g_fail++;
        goto out;
    }
    if (prefs_file_stat(&st) != 0) goto out;
    click_name_settled("theme[1]");
    if (prefs_stamp_same(&st, "test_colors_same_pick_no_write preview Room") != 0) goto out;
    if (prefs_theme() != 0) goto out;

    if (set_theme(0) != 0) goto out;
    pf_app_test_launch(cfg_preview, user, 0, 3600, 0);
    pf_app_test_open("08-preferences");
    render_now();
    if (pf_app_test_option_checked("theme[0]") != 1 || prefs_theme() != 0) goto out;
    if (prefs_file_stat(&st) != 0) goto out;
    click_name_settled("theme[0]");
    if (prefs_stamp_wrote(&st, 3, "test_colors_same_pick_no_write preview Auto") != 0) goto out;

    printf("test_colors_same_pick_no_write ok\n");
    rc = 0;
out:
    if (rc != 0 && g_fail == bad)
        fprintf(stderr, "FAIL test_colors_same_pick_no_write\n");
    return rc;
}

static int expect_row(int slot, const char *meta, int name_c, int meta_c,
                      int tap, int arrow, int check) {
    pf_app_wifi_row_t v;
    if (pf_app_test_wifi_row(slot, &v) != 0) {
        fprintf(stderr, "empty wifi row %d on %s\n", slot, pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (strcmp(v.meta, meta) != 0 || v.name_color != name_c || v.meta_color != meta_c ||
        v.tappable != tap || v.arrow != arrow || v.check != check) {
        fprintf(stderr,
                "row %d on %s page %s: meta \"%s\" want \"%s\" name %d/%d meta %d/%d tap %d/%d arrow %d/%d check %d/%d\n",
                slot, pf_app_test_screen(),
                pf_app_test_text("page") ? pf_app_test_text("page") : "?",
                v.meta, meta, v.name_color, name_c, v.meta_color, meta_c,
                v.tappable, tap, v.arrow, arrow, v.check, check);
        g_fail++;
        return -1;
    }
    return 0;
}

static void fill_mixed(be_wifi_script_ap_t *rows) {
    static const char *names[] = {
        "Alpha", "Bravo", "Charlie", "Delta", "Echo", "Foxtrot", "Golf", "Hotel"
    };
    static const be_sec_t sec[] = {
        BE_SEC_WPA2, BE_SEC_OPEN, BE_SEC_WPA2, BE_SEC_WPA3,
        BE_SEC_WPA2, BE_SEC_OPEN, BE_SEC_WPA2, BE_SEC_WPA3
    };
    int i;
    memset(rows, 0, 8 * sizeof rows[0]);
    for (i = 0; i < 8; i++) {
        snprintf(rows[i].ssid, sizeof rows[i].ssid, "%s", names[i]);
        rows[i].sec = sec[i];
        rows[i].dbm = -30 - i;
        rows[i].seen_passive = 1;
        rows[i].seen_active = 1;
        if (sec[i] == BE_SEC_WPA3) {
            rows[i].disabled = 1;
            snprintf(rows[i].reason, sizeof rows[i].reason, "Not supported yet");
        }
    }
}

/* A page change rebuilds the list: networks unseen for a minute drop, then
   signal order (settings pins the connected SSID first). */
static int settle_list(const char *screen) {
    int i;
    for (i = 0; i < 30; i++) {
        g_ms += 200;
        pf_app_idle();
        lv_timer_handler();
        if (strcmp(pf_app_test_screen(), screen) == 0 && !be_wifi_scan_busy()) break;
    }
    if (strcmp(pf_app_test_screen(), screen) != 0 || be_wifi_scan_busy()) {
        fprintf(stderr, "list %s not idle (screen %s busy %d page %s)\n",
                screen, pf_app_test_screen(), be_wifi_scan_busy(),
                pf_app_test_text("page") ? pf_app_test_text("page") : "?");
        g_fail++;
        return -1;
    }
    /* go() marks the list open at the same instant the scan finishes.
       Clicks in the next 300 ms are ignored, so the page change that
       drops networks unseen for a minute never runs. Step past that. */
    g_ms += 400;
    pf_app_idle();
    lv_timer_handler();
    if (tap_named(screen, "page.next") != 0) return -1;
    if (tap_named(screen, "page.prev") != 0) return -1;
    /* The page label reads the row count from the last present. */
    render_now();
    return strcmp(pf_app_test_screen(), screen) == 0 ? 0 : -1;
}

/* Screen 02 keeps signal order, so the connected SSID can sit on page 2.
   Screen 36 pins that SSID first. Slot 0 of the other page must not look connected. */
static int wifi_row_states(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-rows-XXXXXX") != 0) cfg[0] = 0;
    be_wifi_script_ap_t rows[8];
    if (!mkdtemp(cfg)) return -1;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0)
        return -1;
    if (launch_prefs(cfg, user, inited, 30, 1) != 0) return -1;
    /* power_hold_frame assigns g_ms backward. Rows scanned after that
       point have last_seen ahead of now until rebuild drops them. Step
       past the one-minute age window for everything scanned before it. */
    g_ms += 120000;
    fill_mixed(rows);
    be_wifi_script_set(rows, 8, 300, 1);
    if (be_wifi_connect("Echo", "correct-password") != BE_OK) return -1;
    pf_app_test_open_wifi();
    if (settle_list("02-wifi-list") != 0) return -1;
    if (expect_text("page", "1 of 2") != 0) return -1;
    if (!text_is("net[0].name", "Alpha")) {
        fprintf(stderr, "02 page 1 slot 0 is %s\n",
                pf_app_test_text("net[0].name") ? pf_app_test_text("net[0].name") : "(null)");
        g_fail++;
        return -1;
    }
    if (expect_row(0, "Secured", PF_C_TEXT, PF_C_TEXT_2, 1, 1, 0) != 0) return -1;
    if (expect_row(1, "Open: not private", PF_C_TEXT, PF_C_ERR, 1, 1, 0) != 0) return -1;
    if (expect_row(2, "Secured", PF_C_TEXT, PF_C_TEXT_2, 1, 1, 0) != 0) return -1;
    if (expect_row(3, "Not supported yet", PF_C_TEXT_3, PF_C_TEXT_3, 0, 0, 0) != 0) return -1;
    if (tap_named("02-wifi-list", "net[2]") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "03-wifi-password") != 0) {
        fprintf(stderr, "02 slot 2 opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (tap_named("03-wifi-password", "back") != 0) return -1;
    if (settle_list("02-wifi-list") != 0) return -1;
    if (tap_named("02-wifi-list", "page.next") != 0) return -1;
    if (expect_text("page", "2 of 2") != 0) return -1;
    if (expect_text("net[0].name", "Echo") != 0) return -1;
    if (expect_row(0, "Connected", PF_C_TEXT, PF_C_OK, 0, 0, 1) != 0) return -1;
    if (expect_row(1, "Open: not private", PF_C_TEXT, PF_C_ERR, 1, 1, 0) != 0) return -1;
    if (expect_row(2, "Secured", PF_C_TEXT, PF_C_TEXT_2, 1, 1, 0) != 0) return -1;
    if (expect_row(3, "Not supported yet", PF_C_TEXT_3, PF_C_TEXT_3, 0, 0, 0) != 0) return -1;
    if (tap_named("02-wifi-list", "net[0]") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "02-wifi-list") != 0) {
        fprintf(stderr, "connected row opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (tap_named("02-wifi-list", "net[3]") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "02-wifi-list") != 0) {
        fprintf(stderr, "wpa3 row opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (tap_named("02-wifi-list", "net[1]") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "02o-open-network") != 0) {
        fprintf(stderr, "open row opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    /* 02o borrows the 04e layout. Back returns to the list. */
    if (tap_named("04e-wifi-wrong-password", "back") != 0) return -1;

    if (show_settings() != 0) return -1;
    if (expect_text("set.wifi.value", "Echo") != 0) return -1;
    if (tap_named("30-settings", "set.wifi") != 0) return -1;
    if (settle_list("36-settings-wifi") != 0) return -1;
    if (expect_text("page", "1 of 2") != 0) return -1;
    if (!text_is("net[0].name", "Echo")) {
        fprintf(stderr, "36 page 1 slot 0 is %s\n",
                pf_app_test_text("net[0].name") ? pf_app_test_text("net[0].name") : "(null)");
        g_fail++;
        return -1;
    }
    if (expect_row(0, "Connected", PF_C_TEXT, PF_C_OK, 0, 0, 1) != 0) return -1;
    if (expect_row(1, "Secured", PF_C_TEXT, PF_C_TEXT_2, 1, 1, 0) != 0) return -1;
    if (expect_row(2, "Open: not private", PF_C_TEXT, PF_C_ERR, 1, 1, 0) != 0) return -1;
    if (expect_row(3, "Secured", PF_C_TEXT, PF_C_TEXT_2, 1, 1, 0) != 0) return -1;
    if (tap_named("36-settings-wifi", "net[0]") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "36-settings-wifi") != 0) {
        fprintf(stderr, "36 connected row opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (tap_named("36-settings-wifi", "net[1]") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "03-wifi-password") != 0) {
        fprintf(stderr, "36 secured row opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (tap_named("03-wifi-password", "back") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "36-settings-wifi") != 0) return -1;
    if (tap_named("36-settings-wifi", "page.next") != 0) return -1;
    if (expect_text("page", "2 of 2") != 0) return -1;
    if (expect_text("net[0].name", "Delta") != 0) return -1;
    if (expect_row(0, "Not supported yet", PF_C_TEXT_3, PF_C_TEXT_3, 0, 0, 0) != 0) return -1;
    if (expect_row(1, "Open: not private", PF_C_TEXT, PF_C_ERR, 1, 1, 0) != 0) return -1;
    if (expect_row(2, "Secured", PF_C_TEXT, PF_C_TEXT_2, 1, 1, 0) != 0) return -1;
    if (expect_row(3, "Not supported yet", PF_C_TEXT_3, PF_C_TEXT_3, 0, 0, 0) != 0) return -1;
    if (tap_named("36-settings-wifi", "net[0]") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "36-settings-wifi") != 0 ||
        !text_is("page", "2 of 2")) {
        fprintf(stderr, "36 page 2 slot 0 left the list (%s %s)\n",
                pf_app_test_screen(),
                pf_app_test_text("page") ? pf_app_test_text("page") : "?");
        g_fail++;
        return -1;
    }
    if (tap_named("36-settings-wifi", "net[2]") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "03-wifi-password") != 0) {
        fprintf(stderr, "36 page 2 slot 2 opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    pf_app_test_close();
    printf("wifi rows ok\n");
    return 0;
}

int be_wifi_test_connects(void);

/* Saved wifi.conf while the link is down: the row says Saved, not Connected. */
static int wifi_saved_disconnected(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-joined-XXXXXX") != 0) cfg[0] = 0;
    be_wifi_script_ap_t rows[8];
    const char *body =
        "v=1\n"
        "network\n"
        "ssid_hex=4563686f\n"
        "key_mgmt=WPA-PSK\n"
        "psk=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n";
    char before[512], after[512];
    size_t nbefore = 0, nafter = 0;
    int connects;
    if (!mkdtemp(cfg)) return -1;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0)
        return -1;
    if (launch_prefs(cfg, user, inited, 30, 1) != 0) return -1;
    g_ms += 120000;
    if (pf_config_write("secrets/wifi.conf", body, strlen(body), 1) != 0) return -1;
    if (pf_config_read("secrets/wifi.conf", before, sizeof before, &nbefore) != 0) return -1;
    before[nbefore] = 0;
    connects = be_wifi_test_connects();
    fill_mixed(rows);
    be_wifi_script_set(rows, 8, 300, 1);
    if (show_settings() != 0) return -1;
    if (expect_text("set.wifi.value", "Not connected") != 0) return -1;
    if (tap_named("30-settings", "set.wifi") != 0) return -1;
    if (settle_list("36-settings-wifi") != 0) return -1;
    if (tap_named("36-settings-wifi", "page.next") != 0) return -1;
    if (expect_text("page", "2 of 2") != 0) return -1;
    if (expect_text("net[0].name", "Echo") != 0) return -1;
    if (expect_row(0, "Saved", PF_C_TEXT, PF_C_TEXT_2, 1, 1, 0) != 0) return -1;
    if (tap_named("36-settings-wifi", "net[0]") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "03-wifi-password") == 0 ||
        strcmp(pf_app_test_screen(), "04-wifi-connecting") != 0) {
        fprintf(stderr, "saved_disconnected opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (be_wifi_test_connects() != connects + 1) {
        fprintf(stderr, "saved network connect calls %d\n",
                be_wifi_test_connects() - connects);
        g_fail++;
        return -1;
    }
    if (pf_config_read("secrets/wifi.conf", after, sizeof after, &nafter) != 0) return -1;
    after[nafter] = 0;
    if (nafter != nbefore || memcmp(before, after, nbefore) != 0) {
        fprintf(stderr, "saved network rewrote wifi.conf\n");
        g_fail++;
        return -1;
    }
    pf_app_test_close();
    printf("saved_disconnected ok\n");
    return 0;
}

static int source_ready_row(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-src-XXXXXX") != 0) cfg[0] = 0;
    pf_app_source_row_t row;
    if (!mkdtemp(cfg)) return -1;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0)
        return -1;
    if (launch_prefs(cfg, user, inited, 30, 1) != 0) return -1;
    if (be_source_add_synology("example-album", "viewer", "example-pass", NULL) != BE_OK)
        return -1;
    be_source_script_photos("example-album", 12);
    be_source_script_sync("example-album", BE_SYNC_READY);
    if (show_settings() != 0) return -1;
    if (tap_named("30-settings", "set.sources") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "05s-settings-photo-sources") != 0) {
        fprintf(stderr, "sources opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    render_now();
    {
        be_source_t list[8];
        int nsrc = 0, album = -1, nas = -1, i;
        char stname[32], subname[32];
        if (be_sources_list(list, 8, &nsrc) != BE_OK) return -1;
        for (i = 0; i < nsrc; i++) {
            if (strcmp(list[i].id, "example-album") == 0) album = i;
            if (strcmp(list[i].id, "example-nas") == 0) nas = i;
        }
        if (album < 0) {
            fprintf(stderr, "example-album missing from %d sources\n", nsrc);
            g_fail++;
            return -1;
        }
        /* The old example-nas seed is absent. A row with that id, if a test
           added one, stays Ready with no photos. The count follows the source. */
        if (nas >= 0) {
            if (pf_app_test_source_row(nas, &row) != 0) return -1;
            if (strcmp(row.status, "Ready") != 0 ||
                strcmp(row.subtitle, "Synology NAS · 0 photos") != 0 ||
                row.status_color != PF_C_OK || row.icon != PF_ICON_CHECK) {
                fprintf(stderr, "seed row \"%s\" / \"%s\" color %d icon %d\n",
                        row.status, row.subtitle, row.status_color, row.icon);
                g_fail++;
                return -1;
            }
        }
        if (pf_app_test_source_row(album, &row) != 0) return -1;
        if (strcmp(row.status, "Ready") != 0 ||
            strcmp(row.subtitle, "Synology NAS · 12 photos") != 0 ||
            row.status_color != PF_C_OK || row.icon != PF_ICON_CHECK) {
            fprintf(stderr, "ready row \"%s\" / \"%s\" color %d icon %d\n",
                    row.status, row.subtitle, row.status_color, row.icon);
            g_fail++;
            return -1;
        }
        snprintf(stname, sizeof stname, "src[%d].status", album);
        snprintf(subname, sizeof subname, "src[%d].sub", album);
        if (expect_text(stname, "Ready") != 0) return -1;
        if (expect_text(subname, "Synology NAS · 12 photos") != 0) return -1;
        be_source_script_sync("example-album", BE_SYNC_CHECKING);
        render_now();
        if (pf_app_test_source_row(album, &row) != 0) return -1;
        if (strcmp(row.status, "Checking") != 0 ||
            strcmp(row.subtitle, "Synology NAS · checking") != 0 ||
            row.status_color != PF_C_ACCENT || row.icon != PF_ICON_DOTS) {
            fprintf(stderr, "checking row \"%s\" / \"%s\" color %d icon %d\n",
                    row.status, row.subtitle, row.status_color, row.icon);
            g_fail++;
            return -1;
        }
        if (expect_text(stname, "Checking") != 0) return -1;
        if (expect_text(subname, "Synology NAS · checking") != 0) return -1;
        if (nas >= 0) {
            if (pf_app_test_source_row(nas, &row) != 0) return -1;
            if (strcmp(row.status, "Ready") != 0 ||
                strcmp(row.subtitle, "Synology NAS · 0 photos") != 0) {
                fprintf(stderr, "seed row changed \"%s\" / \"%s\"\n",
                        row.status, row.subtitle);
                g_fail++;
                return -1;
            }
        }
    }
    pf_app_test_close();
    printf("source ready ok\n");
    return 0;
}

static int secret_exact(const char *path, const char *url, const char *pw) {
    char buf[512];
    char expect[512];
    struct stat st;
    FILE *f;
    size_t n;
    if (stat(path, &st) != 0 || (st.st_mode & 0777) != 0600) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    snprintf(expect, sizeof expect, "share_url=%s\npassword=%s\n", url, pw);
    return strcmp(buf, expect) == 0 ? 0 : -1;
}

static int index_has_tab(const char *dir) {
    char path[192];
    char line[256];
    FILE *f;
    snprintf(path, sizeof path, "%s/synology.index", dir);
    f = fopen(path, "r");
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        if (strchr(line, '\t')) {
            fclose(f);
            return 1;
        }
    }
    fclose(f);
    return 0;
}

static int wait_screen(const char *want) {
    int i;
    for (i = 0; i < 400; i++) {
        if (strcmp(pf_app_test_screen(), "06c-synology-checking") != 0) break;
        pf_app_idle();
        lv_timer_handler();
        poll(NULL, 0, 50);
    }
    if (strcmp(pf_app_test_screen(), want) != 0) {
        fprintf(stderr, "link screen %s want %s\n", pf_app_test_screen(), want);
        g_fail++;
        return -1;
    }
    return 0;
}

static int write_state_name(const char *cfg, const char *state) {
    char path[192];
    FILE *f;
    snprintf(path, sizeof path, "%s/synology.state", cfg);
    f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "state=%s\n", state);
    fclose(f);
    return 0;
}

/* Add a share link through the UI, against the local mock. Wrong password
   and an expired link must not rewrite the secret. Remove wipes it. */
static int share_link_e2e(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-sy-XXXXXX") != 0) cfg[0] = 0;
    char photo[160], resolv[160], jpeg_path[160], secret[192], extra[192], stem[192];
    char floor[160], rowname[16];
    uint8_t rgb[12] = {255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255};
    unsigned char *jpeg = NULL;
    size_t jpeg_len = 0;
    pf_mock *mock = NULL;
    pf_mock_opt opt;
    pf_sy_cfg point;
    be_source_status_t st;
    be_source_t list[8];
    pf_app_source_row_t row;
    memset(&st, 0, sizeof st);
    memset(&row, 0, sizeof row);
    FILE *jf = NULL;
    FILE *rf = NULL;
    int rc = -1;
    int launched = 0;
    int nsrc = 0;
    int slot = -1;
    int i;
    const char *url = "https://share1.quickconnect.to/mo/sharing/AbCdEf";
    const char *pw = "pw-ZZ-do-not-log";
    const char *badpw = "not-the-password";

    if (!mkdtemp(cfg)) return -1;
    snprintf(photo, sizeof photo, "%s/ph", cfg);
    snprintf(resolv, sizeof resolv, "%s/resolv.conf", cfg);
    snprintf(jpeg_path, sizeof jpeg_path, "%s/tiny.jpg", cfg);
    snprintf(secret, sizeof secret, "%s/secrets/synology.conf", cfg);
    snprintf(extra, sizeof extra, "%s/secrets/synology-share1.conf", cfg);
    snprintf(floor, sizeof floor, "%s/floor", cfg);
    if (mkdir(photo, 0755) != 0) goto out;
    if (pf_jpeg_encode_rgb(jpeg_path, rgb, 2, 2, 90) != 0) goto out;
    jf = fopen(jpeg_path, "rb");
    if (!jf) goto out;
    if (fseek(jf, 0, SEEK_END) != 0) goto out;
    jpeg_len = (size_t)ftell(jf);
    if (jpeg_len == 0 || jpeg_len > 1024 * 1024) goto out;
    rewind(jf);
    jpeg = (unsigned char *)malloc(jpeg_len);
    if (!jpeg || fread(jpeg, 1, jpeg_len, jf) != jpeg_len) goto out;
    fclose(jf);
    jf = NULL;

    memset(&opt, 0, sizeof opt);
    opt.sharing_id = "AbCdEf";
    opt.password = pw;
    opt.sid = "sid-ZZ-do-not-log";
    opt.n_items = 1;
    opt.fail_list_offset = -1;
    opt.jpeg = jpeg;
    opt.jpeg_len = jpeg_len;
    opt.sntp_mode = 4;
    opt.sntp_stratum = 1;
    g_live_now = 1893456000;
    opt.sntp_unix = g_live_now;
    pf_clock_test_hooks(live_now, live_set);
    pf_time_test_verify(0);
    pf_time_restart();
    pf_time_test_floor_path(floor);
    if (pf_mock_start(&mock, cfg, &opt) != 0) {
        fprintf(stderr, "share mock start failed\n");
        g_fail++;
        goto out;
    }
    rf = fopen(resolv, "w");
    if (!rf) goto out;
    fprintf(rf, "nameserver 127.0.0.1:%d\n", pf_mock_dns_port(mock));
    fclose(rf);
    rf = NULL;
    if (pf_mock_arm_ca(mock) != 0) {
        fprintf(stderr, "share ca arm failed\n");
        g_fail++;
        goto out;
    }
    memset(&point, 0, sizeof point);
    snprintf(point.qc_host, sizeof point.qc_host, "qc.test.local");
    snprintf(point.relay_host, sizeof point.relay_host, "relay.test.local");
    point.https_port = pf_mock_https_port(mock);
    point.ntp_port = pf_mock_sntp_port(mock);
    snprintf(point.resolv_path, sizeof point.resolv_path, "%s", resolv);
    snprintf(point.photo_dir, sizeof point.photo_dir, "%s", photo);

    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0) goto out;
    if (launch_prefs(cfg, user, inited, 30, 1) != 0) goto out;
    launched = 1;
    pf_source_live_test_point(&point);
    be_source_test_use_live(1);

    pf_app_test_submit_link(url, pw);
    if (wait_screen("06s-synology-added") != 0) goto out;
    if (secret_exact(secret, url, pw) != 0) {
        fprintf(stderr, "secret missing or not mode 0600 after add\n");
        g_fail++;
        goto out;
    }
    if (access(extra, F_OK) == 0) {
        fprintf(stderr, "per-id secret was written\n");
        g_fail++;
        goto out;
    }
    snprintf(stem, sizeof stem, "%s/sy-1.land.jpg", photo);
    if (!index_has_tab(photo) || access(stem, R_OK) != 0) {
        fprintf(stderr, "fetcher did not list a photo\n");
        g_fail++;
        goto out;
    }
    {
        char expect[96];
        pf_status_ready_line(1, 1893456000, 1893456000, 0, expect, sizeof expect);
        if (be_source_status("share1", &st) != BE_OK || st.sync != BE_SYNC_READY ||
            strcmp(st.status_line, "Ready") != 0 ||
            strcmp(st.subtitle, expect) != 0) {
            fprintf(stderr, "ready status \"%s\" / \"%s\" sync %d\n",
                    st.status_line, st.subtitle, (int)st.sync);
            g_fail++;
            goto out;
        }
    }
    if (strcmp(pf_source_list_screen(0, 0), "05-sources") != 0 ||
        strcmp(pf_source_list_screen(1, 0), "05s-settings-photo-sources") != 0 ||
        strcmp(pf_source_detail_screen((int)st.sync), "07-source-detail") != 0) {
        fprintf(stderr, "ready screens drifted\n");
        g_fail++;
        goto out;
    }
    if (show_settings() != 0) goto out;
    if (tap_named("30-settings", "set.sources") != 0) goto out;
    if (strcmp(pf_app_test_screen(), "05s-settings-photo-sources") != 0) {
        fprintf(stderr, "sources opened %s\n", pf_app_test_screen());
        g_fail++;
        goto out;
    }
    render_now();
    if (be_sources_list(list, 8, &nsrc) != BE_OK) goto out;
    for (i = 0; i < nsrc; i++) {
        if (strcmp(list[i].id, "share1") == 0) slot = i;
    }
    {
        char expect[96];
        pf_status_ready_line(1, 1893456000, 1893456000, 0, expect, sizeof expect);
        if (slot < 0 || pf_app_test_source_row(slot, &row) != 0 ||
            strcmp(row.status, "Ready") != 0 ||
            strcmp(row.subtitle, expect) != 0 ||
            row.status_color != PF_C_OK || row.icon != PF_ICON_CHECK) {
            fprintf(stderr, "05s row slot %d \"%s\" / \"%s\"\n", slot, row.status, row.subtitle);
            g_fail++;
            goto out;
        }
    }
    snprintf(rowname, sizeof rowname, "src[%d]", slot);
    if (tap_named("05s-settings-photo-sources", rowname) != 0) goto out;
    if (strcmp(pf_app_test_screen(), "07-source-detail") != 0) {
        fprintf(stderr, "detail opened %s\n", pf_app_test_screen());
        g_fail++;
        goto out;
    }
    if (write_state_name(cfg, "storage_full") != 0) goto out;
    if (tap_named("07-source-detail", "back") != 0) goto out;
    if (strcmp(pf_app_test_screen(), "05s-settings-photo-sources") != 0) {
        fprintf(stderr, "back from detail opened %s\n", pf_app_test_screen());
        g_fail++;
        goto out;
    }
    if (tap_named("05s-settings-photo-sources", rowname) != 0) goto out;
    if (be_source_status("share1", &st) != BE_OK || st.sync != BE_SYNC_FULL ||
        strcmp(pf_app_test_screen(), "07z-source-storage-full") != 0 ||
        strcmp(pf_source_detail_screen((int)st.sync), "07z-source-storage-full") != 0) {
        fprintf(stderr, "full screen %s sync %d\n", pf_app_test_screen(), (int)st.sync);
        g_fail++;
        goto out;
    }
    pf_synology_test_busy(1);
    if (tap_named("07z-source-storage-full", "back") != 0) goto out;
    if (be_source_status("share1", &st) != BE_OK || st.sync != BE_SYNC_SYNCING ||
        strcmp(pf_app_test_screen(), "05y-settings-sources-syncing") != 0 ||
        strcmp(pf_source_list_screen(1, 1), "05y-settings-sources-syncing") != 0 ||
        strcmp(pf_source_detail_screen((int)st.sync), "07y-source-detail-syncing") != 0) {
        fprintf(stderr, "syncing screen %s sync %d\n", pf_app_test_screen(), (int)st.sync);
        g_fail++;
        goto out;
    }
    if (tap_named("05y-settings-sources-syncing", rowname) != 0) goto out;
    if (strcmp(pf_app_test_screen(), "07y-source-detail-syncing") != 0) {
        fprintf(stderr, "syncing detail opened %s\n", pf_app_test_screen());
        g_fail++;
        goto out;
    }
    pf_synology_test_busy(0);

    pf_app_test_submit_link(url, badpw);
    if (wait_screen("06aw-synology-wrong-password") != 0) goto out;
    if (secret_exact(secret, url, pw) != 0) {
        fprintf(stderr, "wrong password rewrote the secret\n");
        g_fail++;
        goto out;
    }
    opt.login_code = 404;
    pf_mock_update(mock, &opt);
    pf_app_test_submit_link(url, pw);
    if (wait_screen("06x-link-expired") != 0) goto out;
    if (secret_exact(secret, url, pw) != 0) {
        fprintf(stderr, "expired link rewrote the secret\n");
        g_fail++;
        goto out;
    }
    if (be_source_drop("share1", 0) != BE_OK || access(secret, F_OK) == 0) {
        fprintf(stderr, "remove left the secret\n");
        g_fail++;
        goto out;
    }
    printf("share link ok\n");
    rc = 0;
out:
    be_source_check_cancel();
    pf_synology_test_busy(0);
    be_source_test_use_live(0);
    pf_source_live_test_point(NULL);
    if (mock) pf_mock_stop(mock);
    if (jf) fclose(jf);
    if (rf) fclose(rf);
    free(jpeg);
    pf_ca_test_hook(NULL, NULL, 0);
    pf_clock_test_hooks(NULL, NULL);
    pf_time_test_verify(1);
    pf_time_test_floor_path("/tmp/pf1007-sec-floor-absent");
    if (launched) pf_app_test_close();
    return rc;
}

static int bytes_has(const unsigned char *buf, size_t n, const char *needle) {
    size_t m = strlen(needle);
    size_t i;
    if (!buf || m == 0 || n < m) return 0;
    for (i = 0; i + m <= n; i++) {
        if (memcmp(buf + i, needle, m) == 0) return 1;
    }
    return 0;
}

static int read_file_bytes(const char *path, unsigned char *buf, size_t cap, size_t *n) {
    FILE *f = fopen(path, "rb");
    size_t got;
    if (!f) return -1;
    got = fread(buf, 1, cap, f);
    fclose(f);
    *n = got;
    return 0;
}

static int grab_begin(char *path, int *saved) {
    int fd = mkstemp(path);
    if (fd < 0) return -1;
    *saved = dup(STDERR_FILENO);
    if (*saved < 0 || dup2(fd, STDERR_FILENO) < 0) {
        close(fd);
        unlink(path);
        return -1;
    }
    close(fd);
    return 0;
}

static void grab_end(int saved) {
    fflush(stderr);
    if (saved >= 0) {
        dup2(saved, STDERR_FILENO);
        close(saved);
    }
}

/* Names, sizes, and a byte sum. A failure must not create or rewrite a file. */
static int stamp_tree(const char *dir, char *out, size_t cap) {
    char lines[64][160];
    int n = 0;
    size_t used = 0;
    DIR *d;
    struct dirent *de;
    int i, j;
    out[0] = 0;
    d = opendir(dir);
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        char path[512], sub[512];
        struct stat st;
        unsigned sum = 0;
        if (de->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            DIR *sd = opendir(path);
            struct dirent *se;
            if (n >= 64) {
                closedir(d);
                return -1;
            }
            snprintf(lines[n], sizeof lines[n], "%s/\n", de->d_name);
            n++;
            if (!sd) continue;
            while ((se = readdir(sd)) != NULL) {
                unsigned char chunk[4096];
                size_t got = 0;
                FILE *f;
                if (se->d_name[0] == '.') continue;
                snprintf(sub, sizeof sub, "%s/%s", path, se->d_name);
                if (stat(sub, &st) != 0 || S_ISDIR(st.st_mode)) continue;
                f = fopen(sub, "rb");
                sum = 0;
                if (f) {
                    while ((got = fread(chunk, 1, sizeof chunk, f)) > 0) {
                        size_t k;
                        for (k = 0; k < got; k++) sum += chunk[k];
                    }
                    fclose(f);
                }
                if (n >= 64) {
                    closedir(sd);
                    closedir(d);
                    return -1;
                }
                snprintf(lines[n], sizeof lines[n], "%s/%s %ld %u\n", de->d_name, se->d_name,
                         (long)st.st_size, sum);
                n++;
            }
            closedir(sd);
            continue;
        }
        {
            unsigned char chunk[4096];
            size_t got;
            FILE *f = fopen(path, "rb");
            sum = 0;
            if (f) {
                while ((got = fread(chunk, 1, sizeof chunk, f)) > 0) {
                    size_t k;
                    for (k = 0; k < got; k++) sum += chunk[k];
                }
                fclose(f);
            }
        }
        if (n >= 64) {
            closedir(d);
            return -1;
        }
        snprintf(lines[n], sizeof lines[n], "%s %ld %u\n", de->d_name, (long)st.st_size, sum);
        n++;
    }
    closedir(d);
    for (i = 0; i < n; i++) {
        for (j = i + 1; j < n; j++) {
            if (strcmp(lines[j], lines[i]) < 0) {
                char tmp[160];
                memcpy(tmp, lines[i], sizeof tmp);
                memcpy(lines[i], lines[j], sizeof tmp);
                memcpy(lines[j], tmp, sizeof tmp);
            }
        }
    }
    for (i = 0; i < n; i++) {
        size_t add = strlen(lines[i]);
        if (used + add + 1 >= cap) return -1;
        memcpy(out + used, lines[i], add + 1);
        used += add;
    }
    return 0;
}

static int tree_has_pw(const char *dir, const char *pw) {
    DIR *d = opendir(dir);
    struct dirent *de;
    unsigned char buf[8192];
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        char path[512];
        struct stat st;
        size_t n = 0;
        if (de->d_name[0] == '.') continue;
        if (strcmp(de->d_name, "ui.log") == 0) {
            fprintf(stderr, "ui.log appeared under %s\n", dir);
            closedir(d);
            return 1;
        }
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (tree_has_pw(path, pw)) {
                closedir(d);
                return 1;
            }
            continue;
        }
        if (read_file_bytes(path, buf, sizeof buf - 1, &n) != 0) continue;
        if (bytes_has(buf, n, pw)) {
            fprintf(stderr, "password bytes in %s\n", path);
            closedir(d);
            return 1;
        }
    }
    closedir(d);
    return 0;
}

static const char *k_share_pw = "pw-keep-7";
static const char *k_share_off = "https://offline.quickconnect.to/mo/sharing/AbCdEf";
static const char *k_share_ok = "https://share1.quickconnect.to/mo/sharing/AbCdEf";

static void script_plain(void) {
    be_source_test_use_live(0);
    be_source_script_result(BE_LINK_NONE);
    be_source_script_delay(0);
    be_source_script_wifi(1);
}

static int link_shows_code(void) {
    const char *s;
    render_now();
    s = pf_app_test_text("link.value");
    return s && strstr(s, "AbCdEf") != NULL;
}

/* Fail, then Edit details. The link and the password are still filled. */
static int share_pw_retained_on_edit(void) {
    const char *shown;
    script_plain();
    pf_app_test_submit_link(k_share_off, k_share_pw);
    if (wait_screen("06e-source-unreachable") != 0) return -1;
    if (!pf_app_test_share_pw_is(k_share_pw)) {
        fprintf(stderr, "unreachable cleared the password\n");
        g_fail++;
        return -1;
    }
    if (tap_named("06e-source-unreachable", "edit") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "06a-synology-form") != 0) {
        fprintf(stderr, "edit details opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    render_now();
    shown = pf_app_test_text("password.value");
    if (!pf_app_test_share_pw_is(k_share_pw) || !link_shows_code() ||
        !shown || strstr(shown, k_share_pw) || strlen(shown) != strlen(k_share_pw) * 3) {
        fprintf(stderr, "edit details did not keep the link and password\n");
        g_fail++;
        return -1;
    }
    be_source_script_result(BE_LINK_CLOCK);
    pf_app_test_submit_link(k_share_ok, k_share_pw);
    if (wait_screen("06tm-clock-closed") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "06e-source-unreachable") == 0 ||
        !pf_app_test_share_pw_is(k_share_pw)) {
        fprintf(stderr, "clock gate opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (tap_named("06tm-clock-closed", "edit") != 0) return -1;
    render_now();
    if (strcmp(pf_app_test_screen(), "06a-synology-form") != 0 ||
        !pf_app_test_share_pw_is(k_share_pw) || !link_shows_code()) {
        fprintf(stderr, "clock edit details lost the draft\n");
        g_fail++;
        return -1;
    }
    script_plain();
    return 0;
}

/* A failed check must not write the password, a secret, or a log. */
static int share_pw_never_persisted_on_failure(const char *cfg) {
    char before[4096], after[4096];
    char log[384];
    if (pf_tmp_template(log, sizeof log, "pf1007-pwlog-XXXXXX") != 0) log[0] = 0;
    unsigned char buf[8192];
    size_t n = 0;
    int saved = -1;
    int rc;
    script_plain();
    if (stamp_tree(cfg, before, sizeof before) != 0) return -1;
    if (grab_begin(log, &saved) != 0) return -1;
    pf_app_test_submit_link(k_share_off, k_share_pw);
    rc = wait_screen("06e-source-unreachable");
    grab_end(saved);
    if (rc != 0) {
        unlink(log);
        return -1;
    }
    if (stamp_tree(cfg, after, sizeof after) != 0 || strcmp(before, after) != 0) {
        fprintf(stderr, "failure changed config files\n");
        g_fail++;
        unlink(log);
        return -1;
    }
    if (tree_has_pw(cfg, k_share_pw)) {
        g_fail++;
        unlink(log);
        return -1;
    }
    if (read_file_bytes(log, buf, sizeof buf, &n) == 0 && bytes_has(buf, n, k_share_pw)) {
        fprintf(stderr, "password bytes in stderr after failure\n");
        g_fail++;
        unlink(log);
        return -1;
    }
    unlink(log);
    if (!pf_app_test_share_pw_is(k_share_pw)) {
        fprintf(stderr, "failure wipe removed the in-RAM password\n");
        g_fail++;
        return -1;
    }
    return 0;
}

static int pw_is_clear(const char *why) {
    if (pf_app_test_share_pw_clear()) return 0;
    fprintf(stderr, "password still in RAM after %s\n", why);
    g_fail++;
    return -1;
}

/* Success, back, skip, and the settings timeout each zero the buffer.
   Cancel keeps the link and the password. */
static int share_pw_wiped_on_exit(const char *cfg) {
    char secret[512];
    unsigned char buf[512];
    size_t n = 0;
    struct stat st;
    script_plain();
    be_source_script_delay(60000);
    pf_app_test_submit_link(k_share_ok, k_share_pw);
    if (strcmp(pf_app_test_screen(), "06c-synology-checking") != 0) {
        fprintf(stderr, "cancel setup opened %s\n", pf_app_test_screen());
        g_fail++;
        be_source_script_delay(0);
        return -1;
    }
    if (!pf_app_test_share_pw_is(k_share_pw)) {
        fprintf(stderr, "check started with an empty password\n");
        g_fail++;
        be_source_script_delay(0);
        return -1;
    }
    /* go() only marks the screen dirty. A tap before the paint hits the
       previous screen, and the release is not a click on Cancel. */
    render_now();
    if (tap_named("06c-synology-checking", "cancel") != 0) return -1;
    be_source_script_delay(0);
    if (strcmp(pf_app_test_screen(), "06a-synology-form") != 0) {
        fprintf(stderr, "cancel opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (!pf_app_test_share_pw_is(k_share_pw)) {
        fprintf(stderr, "cancel cleared the password\n");
        g_fail++;
        return -1;
    }

    script_plain();
    pf_app_test_submit_link(k_share_off, k_share_pw);
    if (wait_screen("06e-source-unreachable") != 0) return -1;
    if (tap_named("06e-source-unreachable", "edit") != 0) return -1;
    if (!pf_app_test_share_pw_is(k_share_pw)) {
        fprintf(stderr, "back path lost the password before leaving\n");
        g_fail++;
        return -1;
    }
    if (tap_named("06a-synology-form", "back") != 0) return -1;
    if (strncmp(pf_app_test_screen(), "06", 2) == 0) {
        fprintf(stderr, "back stayed on %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (pw_is_clear("back") != 0) return -1;

    pf_app_test_submit_link(k_share_off, k_share_pw);
    if (wait_screen("06e-source-unreachable") != 0) return -1;
    if (tap_named("06e-source-unreachable", "skip") != 0) return -1;
    if (strncmp(pf_app_test_screen(), "06", 2) == 0) {
        fprintf(stderr, "skip stayed on %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (pw_is_clear("skip") != 0) return -1;

    be_source_script_result(BE_LINK_OK);
    pf_app_test_submit_link(k_share_ok, k_share_pw);
    if (wait_screen("06s-synology-added") != 0) return -1;
    snprintf(secret, sizeof secret, "%s/secrets/synology.conf", cfg);
    if (stat(secret, &st) != 0 || (st.st_mode & 0777) != 0600 ||
        read_file_bytes(secret, buf, sizeof buf - 1, &n) != 0 ||
        !bytes_has(buf, n, k_share_pw)) {
        fprintf(stderr, "success did not write the secret before the wipe\n");
        g_fail++;
        return -1;
    }
    if (pw_is_clear("success") != 0) return -1;
    if (be_source_drop("share1", 0) != BE_OK) {
        fprintf(stderr, "drop after success failed\n");
        g_fail++;
        return -1;
    }
    script_plain();

    if (show_settings() != 0) return -1;
    if (tap_named("30-settings", "set.sources") != 0) return -1;
    pf_app_test_submit_link(k_share_off, k_share_pw);
    if (wait_screen("06e-source-unreachable") != 0) return -1;
    if (!pf_app_test_share_pw_is(k_share_pw)) {
        fprintf(stderr, "settings path lost the password before the timeout\n");
        g_fail++;
        return -1;
    }
    g_ms += 130000;
    pf_app_idle();
    if (strncmp(pf_app_test_screen(), "20", 2) != 0) {
        fprintf(stderr, "settings timeout opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    if (pw_is_clear("settings timeout") != 0) return -1;
    script_plain();
    return 0;
}

static int open_share_keyboard(void) {
    pf_app_test_open("06a-synology-form");
    /* The open marks the screen dirty. Paint it before the link tap. */
    render_now();
    if (tap_named("06a-synology-form", "link") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "06k-synology-keyboard") != 0) {
        fprintf(stderr, "share keyboard opened %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    return 0;
}

/* Every 06k key id, and the field, is handled. None log "unhandled". */
static int kbd_06k_every_key(void) {
    char log[384];
    if (pf_tmp_template(log, sizeof log, "pf1007-klog-XXXXXX") != 0) log[0] = 0;
    unsigned char buf[65536];
    size_t n = 0;
    int saved = -1;
    int nkeys = 0;
    int i;
    int saw_slash = 0, saw_dotcom = 0, saw_dot = 0, saw_dash = 0, saw_next = 0;
    const pf_layout_t *L = pf_layout_get("06k-synology-keyboard", 0);
    if (!L) return -1;
    if (open_share_keyboard() != 0) return -1;
    if (grab_begin(log, &saved) != 0) return -1;
    if (tap_named("06k-synology-keyboard", "field") != 0) {
        grab_end(saved);
        unlink(log);
        return -1;
    }
    for (i = 0; i < L->n; i++) {
        const char *name = pf_str(L->els[i].name);
        if (L->els[i].kind != PF_EL_KEY || !name) continue;
        if (strcmp(pf_app_test_screen(), "06k-synology-keyboard") != 0 &&
            open_share_keyboard() != 0) {
            grab_end(saved);
            unlink(log);
            return -1;
        }
        if (tap_named("06k-synology-keyboard", name) != 0) {
            grab_end(saved);
            unlink(log);
            return -1;
        }
        if (strcmp(name, "key./") == 0) saw_slash = 1;
        if (strcmp(name, "key.dotcom") == 0) saw_dotcom = 1;
        if (strcmp(name, "key..") == 0) saw_dot = 1;
        if (strcmp(name, "key.-") == 0) saw_dash = 1;
        if (strcmp(name, "key.Next") == 0) saw_next = 1;
        nkeys++;
    }
    grab_end(saved);
    if (read_file_bytes(log, buf, sizeof buf - 1, &n) == 0 && bytes_has(buf, n, "unhandled")) {
        fprintf(stderr, "06k logged unhandled\n");
        g_fail++;
        unlink(log);
        return -1;
    }
    unlink(log);
    if (nkeys < 40 || !saw_slash || !saw_dotcom || !saw_dot || !saw_dash || !saw_next) {
        fprintf(stderr, "06k keys %d slash %d dotcom %d dot %d dash %d next %d\n",
                nkeys, saw_slash, saw_dotcom, saw_dot, saw_dash, saw_next);
        g_fail++;
        return -1;
    }
    printf("06k keys %d\n", nkeys);
    return 0;
}

/* Jump and the splash idle both leave the share flow without go().
   The Wi-Fi password is a different buffer and stays. */
static int share_pw_jump_splash_and_signal(void) {
    const char *scr;
    int rc = -1;
    script_plain();
    /* Earlier Wi-Fi cases clear the field. Put the screenshot default back,
       then leave a non-share screen. That jump must not wipe it. */
    pf_app_test_restore_wifi_pw();
    pf_app_test_open("01-welcome");
    pf_app_jump("03-wifi-password");
    if (strcmp(pf_app_test_screen(), "03-wifi-password") != 0 ||
        !pf_app_test_wifi_pw_is("home-wifi!")) {
        fprintf(stderr, "wifi password screen wiped or missed %s\n", pf_app_test_screen());
        g_fail++;
        goto done;
    }
    be_source_script_delay(60000);
    pf_app_test_submit_link(k_share_ok, k_share_pw);
    if (strcmp(pf_app_test_screen(), "06c-synology-checking") != 0 ||
        !pf_app_test_share_pw_is(k_share_pw)) {
        fprintf(stderr, "jump setup opened %s\n", pf_app_test_screen());
        g_fail++;
        goto done;
    }
    pf_app_jump("06a-synology-form");
    if (strcmp(pf_app_test_screen(), "06a-synology-form") != 0 ||
        !pf_app_test_share_pw_is(k_share_pw)) {
        fprintf(stderr, "jump inside the share flow wiped\n");
        g_fail++;
        goto done;
    }
    pf_app_jump("01-welcome");
    if (strcmp(pf_app_test_screen(), "01-welcome") != 0) {
        fprintf(stderr, "jump away opened %s\n", pf_app_test_screen());
        g_fail++;
        goto done;
    }
    if (pw_is_clear("jump") != 0) goto done;
    be_source_script_delay(60000);
    pf_app_test_submit_link(k_share_ok, k_share_pw);
    if (strcmp(pf_app_test_screen(), "06c-synology-checking") != 0 ||
        !pf_app_test_share_pw_is(k_share_pw)) {
        fprintf(stderr, "splash setup opened %s\n", pf_app_test_screen());
        g_fail++;
        goto done;
    }
    pf_app_test_arm_splash();
    pf_app_idle();
    scr = pf_app_test_screen();
    if (strcmp(scr, "B0-boot-image") != 0 && strcmp(scr, "B1-ui-starting") != 0 &&
        strcmp(scr, "B2-still-starting") != 0) {
        fprintf(stderr, "splash idle opened %s\n", scr);
        g_fail++;
        goto done;
    }
    if (pw_is_clear("splash") != 0) goto done;
    pf_app_test_plant_secrets();
    if (pf_app_test_secrets_clear()) {
        fprintf(stderr, "planted secrets were already clear\n");
        g_fail++;
        goto done;
    }
    pf_app_wipe_secrets();
    if (!pf_app_test_secrets_clear()) {
        fprintf(stderr, "wipe left a secret byte\n");
        g_fail++;
        goto done;
    }
    rc = 0;
done:
    pf_app_test_disarm_splash();
    pf_app_test_restore_wifi_pw();
    be_source_script_delay(0);
    pf_app_test_open("01-welcome");
    script_plain();
    return rc;
}

static int share_flow_cases(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-pw-XXXXXX") != 0) cfg[0] = 0;
    if (!mkdtemp(cfg)) return -1;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0) return -1;
    if (launch_prefs(cfg, user, inited, 30, 1) != 0) return -1;
    if (share_pw_never_persisted_on_failure(cfg) != 0) return -1;
    if (share_pw_retained_on_edit() != 0) return -1;
    if (share_pw_wiped_on_exit(cfg) != 0) return -1;
    if (share_pw_jump_splash_and_signal() != 0) return -1;
    if (kbd_06k_every_key() != 0) return -1;
    printf("share flow ok\n");
    return 0;
}

void test_net(int *n, int *fail);
void test_update(int *n, int *fail);
void test_update_svc(int *n, int *fail);
void test_apply(int *n, int *fail);
void test_sec(int *n, int *fail);
int test_live_text(void);

static int dumpable_off(void) {
    int before = prctl(PR_GET_DUMPABLE);
    if (before != 1) {
        fprintf(stderr, "dumpable started at %d\n", before);
        return 1;
    }
    pf_app_harden();
    if (prctl(PR_GET_DUMPABLE) != 0) {
        fprintf(stderr, "dumpable stayed %d\n", prctl(PR_GET_DUMPABLE));
        return 1;
    }
    return 0;
}

static int zone_case(const char *dir, const char *zone, const char *want) {
    char body[160];
    int n;
    pf_config_set_dir(dir);
    n = snprintf(body, sizeof body, "zone=%s\nformat=12h\n", zone ? zone : "");
    if (n < 0 || (size_t)n >= sizeof body) return -1;
    if (pf_config_write("time.txt", body, (size_t)n, 0) != 0) return -1;
    pf_app_test_open_settings_page(1);
    g_ms += 400;
    pf_app_idle();
    return expect_text("set.slideshow.value", want);
}

/* A bad zone= stays America/Phoenix. A real IANA name is shown. */
static int zone_display(const char *saved_dir) {
    char bad[384];
    if (pf_tmp_template(bad, sizeof bad, "pf1007-asan-zone-XXXXXX") != 0) bad[0] = 0;
    char dot[384];
    if (pf_tmp_template(dot, sizeof dot, "pf1007-asan-zone-XXXXXX") != 0) dot[0] = 0;
    char longz[384];
    if (pf_tmp_template(longz, sizeof longz, "pf1007-asan-zone-XXXXXX") != 0) longz[0] = 0;
    char good[384];
    if (pf_tmp_template(good, sizeof good, "pf1007-asan-zone-XXXXXX") != 0) good[0] = 0;
    char back[384];
    if (pf_tmp_template(back, sizeof back, "pf1007-asan-zone-XXXXXX") != 0) back[0] = 0;
    char slash[384];
    if (pf_tmp_template(slash, sizeof slash, "pf1007-asan-zone-XXXXXX") != 0) slash[0] = 0;
    char keep[512];
    char over[80];
    snprintf(keep, sizeof keep, "%s", saved_dir ? saved_dir : "");
    if (!mkdtemp(bad) || !mkdtemp(dot) || !mkdtemp(longz) || !mkdtemp(good) ||
        !mkdtemp(back) || !mkdtemp(slash))
        return -1;
    if (zone_case(bad, "Europe/../Berlin", "Arizona") != 0) return -1;
    if (zone_case(slash, "/Europe/Berlin", "Arizona") != 0) return -1;
    if (zone_case(dot, "Foo.Bar", "Arizona") != 0) return -1;
    memset(over, 'A', 64);
    over[64] = 0;
    if (zone_case(longz, over, "Arizona") != 0) return -1;
    if (zone_case(good, "America/New_York", "Eastern Time") != 0) return -1;
    if (zone_case(back, "Europe/Berlin", "Berlin") != 0) return -1;
    if (keep[0]) pf_config_set_dir(keep);
    return 0;
}

/* --screen 08 sets g_pin. The pinned preferences screen still takes a tap. */
static int pinned_prefs_tap(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-pin08-XXXXXX") != 0) cfg[0] = 0;
    if (!mkdtemp(cfg)) return -1;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0) return -1;
    if (launch_prefs(cfg, user, inited, 60, 1) != 0) return -1;
    pf_app_jump("08-preferences");
    g_ms += 400;
    pf_app_idle();
    if (tap_named("08-preferences", "sleep.mode[1]") != 0) return -1;
    if (strcmp(pf_app_test_screen(), "08n-preferences-never") != 0) {
        fprintf(stderr, "pinned 08 tap landed %s\n", pf_app_test_screen());
        g_fail++;
        return -1;
    }
    return 0;
}

/* 09 Start is grey until a photo is cached. 20e leaves when that file
   arrives, with no tap. Both go through the idle inotify sync. */
static int start_fill_is(uint32_t rgb) {
    const pf_layout_t *L = pf_layout_get("09-done", 0);
    lv_obj_t *scr;
    lv_color_t want;
    uint32_t i, n;
    int x = 0, y = 0, w = 0, h = 0;
    int ei;
    if (!L) return 0;
    for (ei = 0; ei < L->n; ei++) {
        const char *nm = pf_str(L->els[ei].name);
        if (!nm || strcmp(nm, "start") != 0) continue;
        if (L->els[ei].kind != PF_EL_BUTTON) continue;
        x = (int)L->els[ei].x;
        y = (int)L->els[ei].y;
        w = (int)L->els[ei].w;
        h = (int)L->els[ei].h;
        break;
    }
    if (w < 1 || h < 1) return 0;
    scr = lv_screen_active();
    if (!scr) return 0;
    want = lv_color_hex(rgb);
    n = lv_obj_get_child_count(scr);
    for (i = 0; i < n; i++) {
        lv_obj_t *o = lv_obj_get_child(scr, (int32_t)i);
        if ((int)lv_obj_get_x(o) != x || (int)lv_obj_get_y(o) != y) continue;
        if ((int)lv_obj_get_width(o) != w || (int)lv_obj_get_height(o) != h) continue;
        if (lv_obj_get_style_bg_opa(o, 0) < LV_OPA_COVER) continue;
        if (lv_color_eq(lv_obj_get_style_bg_color(o, 0), want)) return 1;
    }
    return 0;
}

static void nudge_watch(void) {
    int fd = pf_app_watch_fd();
    struct pollfd p;
    if (fd < 0) return;
    p.fd = fd;
    p.events = POLLIN;
    p.revents = 0;
    if (poll(&p, 1, 50) > 0) pf_app_watch_drain();
}

static int screen_is_show(void) {
    const char *sc = pf_app_test_screen();
    return sc && strncmp(sc, "20e", 3) != 0 && strncmp(sc, "20", 2) == 0;
}

static int f01_photo_adopt(const char *user, const char *defs, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-f01-XXXXXX") != 0) cfg[0] = 0;
    int i;
    int fails;
    uint32_t off_rgb, on_rgb;
    if (!mkdtemp(cfg)) return -1;
    setenv("PF_DEFAULTS_DIR", defs, 1);
    wipe(user);
    wipe(defs);
    lv_display_set_rotation(g_disp, LV_DISPLAY_ROTATION_270);
    pf_app_test_set_portrait(0);
    if (!*inited) {
        pf_app_init(cfg, user);
        *inited = 1;
    }
    pf_app_test_launch(cfg, user, 0, 60, 0);
    pf_app_test_open("09-done");
    g_ms += 400;
    render_now();
    fails = g_fail;
    off_rgb = pf_theme_color(PF_C_SURFACE_2);
    on_rgb = pf_theme_color(PF_C_ACCENT);
    CHECK(strcmp(pf_app_test_screen(), "09-done") == 0);
    CHECK(pf_app_test_start_off() == 1);
    CHECK(start_fill_is(off_rgb));
    if (g_fail != fails) return -1;
    if (tap_named("09-done", "start") != 0) return -1;
    CHECK(strcmp(pf_app_test_screen(), "09-done") == 0);
    CHECK(pf_app_test_start_off() == 1);
    CHECK(start_fill_is(off_rgb));
    if (g_fail != fails) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "one", "") != 0) return -1;
    /* start_off clears as soon as the file is on disk. The grey fill
       changes only after the watch idle paints. Idle first. */
    for (i = 0; i < 40; i++) {
        nudge_watch();
        g_ms += 100;
        pf_app_idle();
        lv_timer_handler();
        if (strcmp(pf_app_test_screen(), "09-done") != 0) break;
        if (!pf_app_test_start_off() && start_fill_is(on_rgb)) break;
    }
    CHECK(strcmp(pf_app_test_screen(), "09-done") == 0);
    CHECK(pf_app_test_start_off() == 0);
    CHECK(start_fill_is(on_rgb));
    if (g_fail != fails) return -1;
    if (tap_named("09-done", "start") != 0) return -1;
    CHECK(screen_is_show());
    if (g_fail != fails) return -1;

    wipe(user);
    pf_app_test_launch(cfg, user, 1, 60, 0);
    g_ms += 400;
    pf_app_idle();
    lv_timer_handler();
    CHECK(strcmp(pf_app_test_screen(), "20e-no-photos-yet") == 0);
    CHECK(strcmp(pf_app_test_live(), "20e-no-photos-yet") == 0);
    if (g_fail != fails) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "one", "") != 0) return -1;
    for (i = 0; i < 40; i++) {
        if (screen_is_show()) break;
        nudge_watch();
        g_ms += 100;
        pf_app_idle();
        lv_timer_handler();
    }
    CHECK(screen_is_show());
    if (g_fail != fails) {
        fprintf(stderr, "f01 adopt screen %s live %s\n",
                pf_app_test_screen(), pf_app_test_live());
        return -1;
    }
    pf_app_test_close();
    return 0;
}

/* SPEC §2.1 content column (margin 96 landscape, 56 portrait) and §3.15
   hold panel. Hits may use the margin. The column applies to the hold
   title and the pager count and arrows. */
static void lay_canvas(int *sw, int *sh, int *margin) {
    int w = (int)lv_display_get_horizontal_resolution(g_disp);
    int h = (int)lv_display_get_vertical_resolution(g_disp);
    if (sw) *sw = w;
    if (sh) *sh = h;
    if (margin) *margin = w > 800 ? 96 : 56;
}

static int lay_on_screen(int x1, int y1, int x2, int y2, int sw, int sh) {
    return x1 >= -1 && y1 >= -1 && x2 <= sw && y2 <= sh;
}

static int lay_in_column(int x1, int x2, int sw, int margin) {
    return x1 >= margin - 1 && x2 <= sw - margin;
}

typedef struct {
    int sw, sh, margin;
    int clip;
    int pages;
    int px1, py1, px2, py2;
    int hold_n;
    int hold_out;
} lay_ink_t;

static int lay_ink_cb(const char *text, int x1, int y1, int x2, int y2, void *ud) {
    lay_ink_t *k = ud;
    int n = 0, a = 0, b = 0;
    char show[80];
    snprintf(show, sizeof show, "%s", text ? text : "");
    if (!lay_on_screen(x1, y1, x2, y2, k->sw, k->sh)) {
        if (k->clip < 8)
            fprintf(stderr, "text clip \"%s\" %d,%d-%d,%d on %dx%d\n",
                    show, x1, y1, x2, y2, k->sw, k->sh);
        k->clip++;
    }
    if (strcmp(show, "Keep holding for Settings") == 0) {
        k->hold_n++;
        if (!lay_in_column(x1, x2, k->sw, k->margin)) {
            fprintf(stderr, "hold title outside column %d..%d margin %d sw %d\n",
                    x1, x2, k->margin, k->sw);
            k->hold_out++;
        }
    }
    if (sscanf(show, "%d of %d%n", &a, &b, &n) == 2 && show[n] == 0) {
        if (k->pages == 0) {
            k->pages = 1;
            k->px1 = x1;
            k->py1 = y1;
            k->px2 = x2;
            k->py2 = y2;
            if (!lay_in_column(x1, x2, k->sw, k->margin)) {
                fprintf(stderr, "page \"%s\" outside column %d..%d\n", show, x1, x2);
                k->clip++;
            }
        } else if (x1 != k->px1 || y1 != k->py1 || x2 != k->px2 || y2 != k->py2) {
            fprintf(stderr, "duplicate page text \"%s\" at %d,%d\n", show, x1, y1);
            k->clip++;
        }
    }
    return 0;
}

typedef struct {
    int sw, sh, margin;
    int clip;
    int band;
    int nback, nchev;
    int back_cx, back_cy, back_x1, back_x2;
    int chev_cx, chev_cy, chev_x1, chev_x2;
    const void *back_src;
    const void *chev_src;
} lay_obj_t;

static void lay_walk(lv_obj_t *o, lay_obj_t *k, int depth) {
    uint32_t i, n;
    lv_area_t a;
    int ow, oh, cx, cy;
    if (!o || lv_obj_is_hidden(o)) return;
    if (depth > 0) {
        lv_obj_get_coords(o, &a);
        ow = (int)(a.x2 - a.x1 + 1);
        oh = (int)(a.y2 - a.y1 + 1);
        if (ow > 0 && oh > 0 &&
            !lay_on_screen((int)a.x1, (int)a.y1, (int)a.x2, (int)a.y2, k->sw, k->sh)) {
            if (k->clip < 8)
                fprintf(stderr, "control clip %d,%d %dx%d on %dx%d\n",
                        (int)a.x1, (int)a.y1, ow, oh, k->sw, k->sh);
            k->clip++;
        }
        if (ow > 0 && oh > 0 && k->band >= 0 && lv_obj_check_type(o, &lv_image_class)) {
            const void *src = lv_image_get_src(o);
            cx = ((int)a.x1 + (int)a.x2) / 2;
            cy = ((int)a.y1 + (int)a.y2) / 2;
            if (abs(cy - k->band) <= 80 && src == k->back_src && k->nback < 4) {
                if (k->nback == 0) {
                    k->back_cx = cx;
                    k->back_cy = cy;
                    k->back_x1 = (int)a.x1;
                    k->back_x2 = (int)a.x2;
                }
                k->nback++;
            } else if (abs(cy - k->band) <= 80 && src == k->chev_src && k->nchev < 4) {
                if (k->nchev == 0) {
                    k->chev_cx = cx;
                    k->chev_cy = cy;
                    k->chev_x1 = (int)a.x1;
                    k->chev_x2 = (int)a.x2;
                }
                k->nchev++;
            }
        }
    }
    n = lv_obj_get_child_count(o);
    for (i = 0; i < n; i++) lay_walk(lv_obj_get_child(o, (int32_t)i), k, depth + 1);
}

static int lay_find_box(lv_obj_t *o, int x, int y, int w, int h) {
    uint32_t i, n;
    lv_area_t a;
    if (!o || lv_obj_is_hidden(o)) return 0;
    lv_obj_get_coords(o, &a);
    if ((int)(a.x2 - a.x1 + 1) == w && (int)(a.y2 - a.y1 + 1) == h &&
        (int)a.x1 == x && (int)a.y1 == y)
        return 1;
    n = lv_obj_get_child_count(o);
    for (i = 0; i < n; i++)
        if (lay_find_box(lv_obj_get_child(o, (int32_t)i), x, y, w, h)) return 1;
    return 0;
}

static void lay_paint(void) {
    lv_obj_t *scr;
    pf_app_render();
    scr = lv_screen_active();
    if (scr) lv_obj_update_layout(scr);
}

/* kind 0: no pager. kind 1: page 1 of many (prev off, next on).
   kind 2: one page, both arrows off, or no pager at all. */
static int lay_check(int kind, const char *page) {
    lay_ink_t ink;
    lay_obj_t obj;
    lv_obj_t *scr = lv_screen_active();
    int before = g_fail;
    int prev, next, cy;
    const char *got;
    memset(&ink, 0, sizeof ink);
    memset(&obj, 0, sizeof obj);
    lay_canvas(&ink.sw, &ink.sh, &ink.margin);
    obj.sw = ink.sw;
    obj.sh = ink.sh;
    obj.margin = ink.margin;
    obj.band = -1;
    obj.back_src = pf_icon_dsc(PF_ICON_BACK, 32, 0);
    obj.chev_src = pf_icon_dsc(PF_ICON_CHEV, 32, 0);
    if (pf_type_visit(lay_ink_cb, &ink) < 0) g_fail++;
    if (ink.pages == 1) obj.band = (ink.py1 + ink.py2) / 2;
    lay_walk(scr, &obj, 0);
    if (ink.clip || obj.clip) g_fail++;
    prev = pf_app_test_control_off("page.prev");
    next = pf_app_test_control_off("page.next");
    got = pf_app_test_text("page");
    if (kind == 0) {
        if (ink.pages != 0 || prev != -1 || next != -1 || (got && got[0])) {
            fprintf(stderr, "pager present on %s text %s prev %d next %d\n",
                    pf_app_test_screen(), got ? got : "(none)", prev, next);
            g_fail++;
        }
    } else if (kind == 2 && ink.pages == 0 && prev == -1 && next == -1 &&
               obj.nback == 0 && obj.nchev == 0) {
        /* Absent pager is allowed on a single page. */
    } else {
        cy = (ink.py1 + ink.py2) / 2;
        if (ink.pages != 1 || !page || !got || strcmp(got, page) != 0) {
            fprintf(stderr, "page on %s want %s got %s ink %d\n",
                    pf_app_test_screen(), page ? page : "(none)",
                    got ? got : "(none)", ink.pages);
            g_fail++;
        }
        if (obj.nback != 1 || obj.nchev != 1) {
            fprintf(stderr, "pager arrows on %s back %d chev %d (want 1, 1)\n",
                    pf_app_test_screen(), obj.nback, obj.nchev);
            g_fail++;
        } else {
            if (abs(obj.back_cy - cy) > 40 || abs(obj.chev_cy - cy) > 40 ||
                abs(obj.back_cy - obj.chev_cy) > 40) {
                fprintf(stderr, "pager not one row back y %d count %d chev %d\n",
                        obj.back_cy, cy, obj.chev_cy);
                g_fail++;
            }
            if (!(obj.back_cx < (ink.px1 + ink.px2) / 2 &&
                  (ink.px1 + ink.px2) / 2 < obj.chev_cx)) {
                fprintf(stderr, "pager order back x %d count %d chev %d\n",
                        obj.back_cx, (ink.px1 + ink.px2) / 2, obj.chev_cx);
                g_fail++;
            }
            if (!lay_in_column(obj.back_x1, obj.back_x2, obj.sw, obj.margin) ||
                !lay_in_column(obj.chev_x1, obj.chev_x2, obj.sw, obj.margin)) {
                fprintf(stderr, "pager arrows outside column %d..%d and %d..%d\n",
                        obj.back_x1, obj.back_x2, obj.chev_x1, obj.chev_x2);
                g_fail++;
            }
        }
        if (kind == 1) {
            if (prev != 1 || next != 0) {
                fprintf(stderr, "page 1 arrows prev off %d next off %d\n", prev, next);
                g_fail++;
            }
        } else if (prev != 1 || next != 1) {
            fprintf(stderr, "single page arrows prev off %d next off %d\n", prev, next);
            g_fail++;
        }
    }
    return g_fail == before ? 0 : -1;
}

static void lay_raw_logical(int tx, int ty, int *lx, int *ly) {
    int px = tx * 800 / 640;
    int py = ty * 1280 / 960;
    if (g_portrait) {
        *lx = px;
        *ly = py;
    } else {
        *lx = py;
        *ly = 799 - px;
    }
}

/* lower contacts put the panel at the top. Lift before the hold completes. */
static int lay_hold(int lower) {
    int tx, ty, lx, ly, sw, sh, margin, py, fails;
    lv_obj_t *scr;
    lay_ink_t ink;
    lay_obj_t obj;
    tx = g_portrait ? 400 : (lower ? 80 : 560);
    ty = g_portrait ? (lower ? 675 : 150) : 480;
    lay_raw_logical(tx, ty, &lx, &ly);
    lay_canvas(&sw, &sh, &margin);
    if ((ly >= sh / 2) != lower) {
        fprintf(stderr, "hold point raw %d,%d logical %d,%d not half %d\n",
                tx, ty, lx, ly, lower);
        g_fail++;
        return -1;
    }
    g_ms += 500;
    slot_down(0, tx, ty);
    device_turn();
    slot_down(1, tx, ty);
    device_turn();
    scr = lv_screen_active();
    if (scr) lv_obj_update_layout(scr);
    py = lower ? 24 : sh - 24 - 152;
    fails = g_fail;
    if (!scr || !lay_find_box(scr, pf_hold_panel_x(sw), py, 600, 152) ||
        !lay_find_box(scr, pf_hold_panel_x(sw) - 8, py - 8, 616, 168)) {
        fprintf(stderr, "hold panel missing at %d,%d on %dx%d %s\n",
                pf_hold_panel_x(sw), py, sw, sh, g_portrait ? "portrait" : "landscape");
        g_fail++;
    }
    memset(&ink, 0, sizeof ink);
    ink.sw = sw;
    ink.sh = sh;
    ink.margin = margin;
    if (pf_type_visit(lay_ink_cb, &ink) < 0) g_fail++;
    if (ink.hold_n < 1 || ink.hold_out || ink.clip) {
        fprintf(stderr, "hold title seen %d column %d text clip %d\n",
                ink.hold_n, ink.hold_out, ink.clip);
        g_fail++;
    }
    memset(&obj, 0, sizeof obj);
    obj.sw = sw;
    obj.sh = sh;
    obj.margin = margin;
    obj.band = -1;
    lay_walk(scr, &obj, 0);
    if (obj.clip) g_fail++;
    slot_up(1);
    slot_up(0);
    device_turn();
    /* Lifts in the same millisecond stay inside the 150 ms drop window, so
       the hold is still active. Step past it with no fingers down. */
    g_ms += 200;
    device_turn();
    if (strcmp(pf_app_test_screen(), "30-settings") == 0) {
        fprintf(stderr, "partial hold opened settings\n");
        g_fail++;
    }
    return g_fail == fails ? 0 : -1;
}

static void lay_fill(be_wifi_script_ap_t *rows, int n) {
    int i;
    memset(rows, 0, (size_t)n * sizeof rows[0]);
    for (i = 0; i < n; i++) {
        if (i == 0) snprintf(rows[i].ssid, sizeof rows[i].ssid, "pf1007-lab");
        else snprintf(rows[i].ssid, sizeof rows[i].ssid, "net%c", 'A' + (i - 1));
        rows[i].sec = BE_SEC_WPA2;
        rows[i].dbm = -40 - i;
        rows[i].seen_passive = 1;
        rows[i].seen_active = 1;
    }
}

/* Age leftover scheduler rows, then open the list so a new scan starts. */
static int lay_scan_list(be_wifi_script_ap_t *rows, int n, const char *page) {
    g_ms += 120000;
    be_wifi_script_set(rows, n, 300, 0);
    pf_app_test_open("30-settings");
    pf_app_test_open_wifi();
    if (wait_page("02-wifi-list", page, 8000) != 0) return -1;
    lay_paint();
    if (expect_text("net[0].name", "pf1007-lab") != 0) return -1;
    return 0;
}

static int layout_bounds(const char *user, int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-lay-XXXXXX") != 0) cfg[0] = 0;
    be_wifi_script_ap_t rows[16];
    const char *many = g_portrait ? "1 of 3" : "1 of 4";
    const char *scan = g_portrait ? "1 of 4" : "1 of 6";
    int before = g_fail;
    pf_app_test_set_rotation_pref(0);
    pf_app_test_set_from_settings(0);
    if (!mkdtemp(cfg)) return -1;
    wipe(user);
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0)
        return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "two", "Album") != 0)
        return -1;
    if (bar_launch(cfg, user, inited, 3600) != 0) return -1;
    if (lay_hold(1) != 0 || lay_hold(0) != 0) goto fail;

    lay_fill(rows, 16);
    if (lay_scan_list(rows, 16, many) != 0) goto fail;
    if (lay_check(1, many) != 0) goto fail;

    pf_app_test_open("02-wifi-list-scanning");
    lay_paint();
    if (strcmp(pf_app_test_screen(), "02-wifi-list-scanning") != 0) {
        fprintf(stderr, "scanning left for %s\n", pf_app_test_screen());
        g_fail++;
        goto fail;
    }
    if (lay_check(1, scan) != 0) goto fail;

    pf_app_test_open("02-wifi-list-looking");
    lay_paint();
    if (strcmp(pf_app_test_screen(), "02-wifi-list-looking") != 0) {
        fprintf(stderr, "looking left for %s\n", pf_app_test_screen());
        g_fail++;
        goto fail;
    }
    if (lay_check(0, NULL) != 0) goto fail;

    pf_app_test_set_from_settings(1);
    pf_app_test_open("36-settings-wifi");
    lay_paint();
    if (strcmp(pf_app_test_screen(), "36-settings-wifi") != 0) goto fail;
    if (lay_check(1, many) != 0) goto fail;

    lay_fill(rows, 1);
    if (lay_scan_list(rows, 1, "1 of 1") != 0) goto fail;
    if (lay_check(2, "1 of 1") != 0) goto fail;

    pf_app_test_set_from_settings(1);
    pf_app_test_open("36-settings-wifi");
    lay_paint();
    if (lay_check(2, "1 of 1") != 0) goto fail;

    if (!g_portrait) {
        if (show_settings() != 0) goto fail;
        lay_paint();
        if (lay_check(1, "1 of 2") != 0) goto fail;
    } else {
        pf_app_test_set_rotation_pref(1);
        if (show_settings() != 0) goto fail;
        lay_paint();
        if (lay_check(0, NULL) != 0) goto fail;
    }
    pf_app_test_set_rotation_pref(0);
    pf_app_test_set_from_settings(0);
    pf_app_test_close();
    printf("layout bounds %s ok\n", g_portrait ? "portrait" : "landscape");
    return g_fail == before ? 0 : -1;
fail:
    pf_app_test_set_rotation_pref(0);
    pf_app_test_set_from_settings(0);
    pf_app_test_close();
    return -1;
}

/* Automatic's idle wake is 250 ms, so pf_app_test_quiet never returns while
   a device is present. Settle by watching the slideshow, not pump(). */
#define ACHECK(name, cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s\n", name); \
        g_fail++; \
        goto done; \
    } \
} while (0)

static char g_rot_dev[768];

static int rot_set_raw(const char *x, const char *y, const char *z);

static int rot_write(const char *path, const char *body) {
    int fd;
    size_t n;
    ssize_t w;
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    n = strlen(body);
    w = write(fd, body, n);
    if (close(fd) != 0) return -1;
    return w == (ssize_t)n ? 0 : -1;
}

static int rot_mkdir(const char *path) {
    if (mkdir(path, 0755) == 0 || errno == EEXIST) return 0;
    return -1;
}

static int rot_write_at(const char *dir, const char *name, const char *body) {
    char path[800];
    if (snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path) return -1;
    return rot_write(path, body);
}

static int rot_plant(const char *root) {
    char bus[512], iio[512], devs[640], top[640], plat[700], linkpath[800];
    if (snprintf(bus, sizeof bus, "%s/bus", root) >= (int)sizeof bus) return -1;
    if (snprintf(iio, sizeof iio, "%s/bus/iio", root) >= (int)sizeof iio) return -1;
    if (snprintf(devs, sizeof devs, "%s/bus/iio/devices", root) >= (int)sizeof devs) return -1;
    if (snprintf(top, sizeof top, "%s/devices", root) >= (int)sizeof top) return -1;
    if (snprintf(plat, sizeof plat, "%s/devices/platform", root) >= (int)sizeof plat) return -1;
    if (snprintf(g_rot_dev, sizeof g_rot_dev, "%s/iio:device0", plat) >= (int)sizeof g_rot_dev)
        return -1;
    if (snprintf(linkpath, sizeof linkpath, "%s/iio:device0", devs) >= (int)sizeof linkpath)
        return -1;
    if (rot_mkdir(bus) != 0 || rot_mkdir(iio) != 0 || rot_mkdir(devs) != 0 ||
        rot_mkdir(top) != 0 || rot_mkdir(plat) != 0 || rot_mkdir(g_rot_dev) != 0)
        return -1;
    if (symlink("../../../devices/platform/iio:device0", linkpath) != 0) return -1;
    if (rot_write_at(g_rot_dev, "name", "sc7a20\n") != 0) return -1;
    /* 100 Hz is already fast enough, so open does not rewrite the rate. */
    if (rot_write_at(g_rot_dev, "sampling_frequency_available",
                     "1 10 25 50 100 200 400 1600\n") != 0)
        return -1;
    if (rot_write_at(g_rot_dev, "sampling_frequency", "100\n") != 0) return -1;
    return rot_set_raw("-1000\n", "0\n", "0\n");
}

static int axis_n(const char *s) {
    char *end = NULL;
    long v;
    if (!s) return 0;
    errno = 0;
    v = strtol(s, &end, 10);
    if (end == s || errno == ERANGE) return 0;
    if (v > 4096 || v < -4096) return 0;
    return (int)v;
}

static int rot_set_raw(const char *x, const char *y, const char *z) {
    if (rot_write_at(g_rot_dev, "in_accel_x_raw", x) != 0) return -1;
    if (rot_write_at(g_rot_dev, "in_accel_y_raw", y) != 0) return -1;
    if (rot_write_at(g_rot_dev, "in_accel_z_raw", z) != 0) return -1;
    /* The reader is scripted. Each idle publishes these axes at g_ms. */
    pf_accel_test_set_axes(axis_n(x), axis_n(y), axis_n(z));
    return 0;
}

static int pose_is(int portrait) {
    lv_display_rotation_t want = portrait ? LV_DISPLAY_ROTATION_0 : LV_DISPLAY_ROTATION_270;
    return lv_display_get_rotation(g_disp) == want &&
           pf_app_touch_portrait() == (portrait ? 1 : 0);
}

/* rot is PF_ROT_R0..R270. Portrait layouts are R90 and R270. */
static int rot_is(int rot) {
    lv_display_rotation_t want = LV_DISPLAY_ROTATION_270;
    int portrait = 0;
    int lw, lh;
    if (rot == PF_ROT_R90) {
        want = LV_DISPLAY_ROTATION_0;
        portrait = 1;
    } else if (rot == PF_ROT_R180) {
        want = LV_DISPLAY_ROTATION_90;
    } else if (rot == PF_ROT_R270) {
        want = LV_DISPLAY_ROTATION_180;
        portrait = 1;
    } else if (rot != PF_ROT_R0) {
        return 0;
    }
    lw = (int)lv_display_get_horizontal_resolution(g_disp);
    lh = (int)lv_display_get_vertical_resolution(g_disp);
    if (lv_display_get_rotation(g_disp) != want) return 0;
    if (pf_app_touch_rot() != rot) return 0;
    if (pf_app_touch_portrait() != portrait) return 0;
    if (portrait) return lw == 800 && lh == 1280;
    return lw == 1280 && lh == 800;
}

static int orient_is(const char *want) {
    char buf[128];
    if (pf_config_read("orientation.txt", buf, sizeof buf, NULL) != 0) return 0;
    return strcmp(buf, want) == 0;
}

/* Layout point to raw 640x960. Inverse of pf_panel_to_logical for the
   live touch rotation. Does not touch the suite's g_portrait. */
static void layout_rot_raw(int rot, int lx, int ly, int *tx, int *ty) {
    int px, py;
    if (rot == PF_ROT_R90) {
        px = lx;
        py = ly;
    } else if (rot == PF_ROT_R180) {
        px = ly;
        py = 1279 - lx;
    } else if (rot == PF_ROT_R270) {
        px = 799 - lx;
        py = 1279 - ly;
    } else {
        py = lx;
        px = 799 - ly;
    }
    if (px < 0) px = 0;
    if (py < 0) py = 0;
    if (px > 799) px = 799;
    if (py > 1279) py = 1279;
    *tx = px * 640 / 800;
    *ty = py * 960 / 1280;
}

/* Hit the layout that is on screen. The test's g_portrait stays as it was. */
static int tap_named_now(const char *screen, const char *name) {
    int lx, ly, tx, ty;
    if (hit_center(screen, name, &lx, &ly) != 0) {
        fprintf(stderr, "no hit %s on %s\n", name, screen);
        g_fail++;
        return -1;
    }
    layout_rot_raw(pf_app_touch_rot(), lx, ly, &tx, &ty);
    g_ms += 500;
    tap_dev(tx, ty);
    return 0;
}

static int slide_up(void) {
    int i;
    for (i = 0; i < 80; i++) {
        int fd;
        struct pollfd p;
        pf_app_idle();
        lv_timer_handler();
        if (live_is("20-slideshow") && pf_app_panel(NULL) != NULL) return 0;
        fd = pf_app_wake_fd();
        if (fd < 0) continue;
        pf_app_wake_drain();
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        poll(&p, 1, 100);
    }
    return -1;
}

/* Steady means every 250 ms sample. A 1500 ms jump is a gap. */
static void idle_through(int64_t end) {
    int64_t t = g_ms;
    if (t >= end) return;
    while (t + 250 < end) {
        t += 250;
        g_ms = t;
        pf_app_idle();
        lv_timer_handler();
    }
    g_ms = end;
    pf_app_idle();
    lv_timer_handler();
}

static int auto_rotation(int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-rot-XXXXXX") != 0) cfg[0] = 0;
    char photos[384];
    if (pf_tmp_template(photos, sizeof photos, "pf1007-asan-rotp-XXXXXX") != 0) photos[0] = 0;
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-asan-sys-XXXXXX") != 0) root[0] = 0;
    char orient_path[640];
    int64_t t0;
    int rc = -1;
    if (!mkdtemp(cfg) || !mkdtemp(photos) || !mkdtemp(root)) return -1;
    if (pf_prescale_file("out/test-photos/small.jpg", photos, "one", "Album") != 0)
        goto done;
    /* Device stays absent until the off check has run. */
    if (launch_prefs(cfg, photos, inited, 3600, 0) != 0) goto done;
    if (show_settings() != 0) goto done;
    if (tap_named_now("30-settings", "set.rotation") != 0) goto done;
    if (strcmp(pf_app_test_screen(), "34-settings-rotation") != 0) goto done;
    ACHECK("auto_off_without_device", pf_app_test_control_off("rot[0]") == 1);
    ACHECK("auto_off_without_device", pf_app_test_hidden("rot.note[0]") == 0);
    if (rot_plant(root) != 0) goto done;
    pf_accel_set_root(root);
    /* hit_off and hide are live. The hit rect itself is built on the next render. */
    pf_app_idle();
    lv_timer_handler();
    ACHECK("auto_on_with_device", pf_app_test_control_off("rot[0]") == 0);
    ACHECK("auto_on_with_device", pf_app_test_hidden("rot.note[0]") == 1);
    if (tap_named_now("34-settings-rotation", "back") != 0) goto done;
    if (tap_named_now("30-settings", "set.rotation") != 0) goto done;
    if (strcmp(pf_app_test_screen(), "34-settings-rotation") != 0) goto done;

    if (tap_named_now("34-settings-rotation", "rot[0]") != 0) goto done;
    ACHECK("auto_config_enabled", orient_is("enabled=1\nfixed=R0\n") && pose_is(0));
    if (tap_named_now("34-settings-rotation", "back") != 0) goto done;
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) goto done;
    if (expect_text("set.rotation.value", "Automatic") != 0) {
        fprintf(stderr, "FAIL auto_config_enabled\n");
        goto done;
    }
    if (tap_named_now("30-settings", "set.rotation") != 0) goto done;
    if (tap_named_now("34-settings-rotation", "rot[2]") != 0) goto done;
    ACHECK("auto_config_enabled", orient_is("enabled=0\nfixed=R90\n") && rot_is(PF_ROT_R270));
    if (tap_named_now("34-settings-rotation", "rot[0]") != 0) goto done;
    ACHECK("auto_config_enabled", orient_is("enabled=1\nfixed=R90\n") && rot_is(PF_ROT_R270));
    if (tap_named_now("34-settings-rotation", "rot[1]") != 0) goto done;
    ACHECK("auto_config_enabled", orient_is("enabled=0\nfixed=R0\n") && pose_is(0));
    if (tap_named_now("34-settings-rotation", "rot[0]") != 0) goto done;
    ACHECK("auto_config_enabled", orient_is("enabled=1\nfixed=R0\n") && pose_is(0));

    pf_app_test_settings_done();
    pf_app_idle();
    lv_timer_handler();
    if (!live_is("20-slideshow")) goto done;
    /* -Y only after the finger is down, so this idle cannot start it. */
    finger_down(320, 480);
    device_turn();
    if (rot_set_raw("-4\n", "-1020\n", "257\n") != 0) goto done;
    hold_for(2000);
    ACHECK("auto_no_switch_finger_down", pose_is(0));
    finger_up();
    device_turn();
    t0 = g_ms;
    ACHECK("auto_no_switch_finger_down", pose_is(0));
    idle_through(t0 + 1499);
    ACHECK("auto_no_switch_finger_down", pose_is(0));
    idle_through(t0 + 1500);
    ACHECK("auto_no_switch_finger_down", pose_is(1));

    /* Relaunch from -X so settle cannot turn the picture. */
    if (rot_set_raw("-1000\n", "0\n", "0\n") != 0) goto done;
    if (snprintf(orient_path, sizeof orient_path, "%s/orientation.txt", cfg) >= (int)sizeof orient_path)
        goto done;
    if (rot_write(orient_path, "enabled=1\nfixed=R0\n") != 0) goto done;
    lv_display_set_rotation(g_disp, LV_DISPLAY_ROTATION_270);
    pf_app_test_set_portrait(0);
    pf_app_test_launch(cfg, photos, 1, 3600, 0);
    if (slide_up() != 0) goto done;
    ACHECK("auto_boot_enabled", pose_is(0));
    if (show_settings() != 0) goto done;
    if (expect_text("set.rotation.value", "Automatic") != 0) {
        fprintf(stderr, "FAIL auto_boot_enabled\n");
        goto done;
    }
    pf_app_test_settings_done();
    pf_app_idle();
    lv_timer_handler();
    if (rot_set_raw("-4\n", "-1020\n", "257\n") != 0) goto done;
    pf_app_idle();
    lv_timer_handler();
    t0 = g_ms;
    ACHECK("auto_boot_enabled", pose_is(0) && orient_is("enabled=1\nfixed=R0\n"));
    idle_through(t0 + 1499);
    ACHECK("auto_boot_enabled", pose_is(0));
    idle_through(t0 + 1500);
    ACHECK("auto_boot_enabled", pose_is(1) && orient_is("enabled=1\nfixed=R0\n"));
    rc = 0;
done:
    pf_accel_set_root(NULL);
    return rc;
}

/* Through ui/app.c. Each name is one phase, so a stubbed poll fails all
   three and a stubbed finger block fails the last. */
#define RCHECK(name, cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s\n", name); \
        g_fail++; \
        rc = -1; \
    } \
} while (0)

static int auto_app_launch(const char *cfg, const char *photos, int *inited) {
    g_portrait = 0;
    lv_display_set_rotation(g_disp, LV_DISPLAY_ROTATION_270);
    pf_app_test_set_portrait(0);
    if (!*inited) {
        pf_app_init(cfg, photos);
        *inited = 1;
    }
    pf_app_test_launch(cfg, photos, 1, 3600, 0);
    if (slide_up() != 0) return -1;
    return 0;
}

static int auto_app_rotation(int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-arot-XXXXXX") != 0) cfg[0] = 0;
    char photos[384];
    if (pf_tmp_template(photos, sizeof photos, "pf1007-asan-arotp-XXXXXX") != 0) photos[0] = 0;
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-asan-asys-XXXXXX") != 0) root[0] = 0;
    char orient_path[640];
    int64_t t0;
    int rc = 0;
    int saved_portrait = g_portrait;
    int down = 0;
    if (!mkdtemp(cfg) || !mkdtemp(photos) || !mkdtemp(root)) return -1;
    if (pf_prescale_file("out/test-photos/small.jpg", photos, "one", "Album") != 0)
        goto done;
    if (rot_plant(root) != 0) goto fail;
    if (snprintf(orient_path, sizeof orient_path, "%s/orientation.txt", cfg) >= (int)sizeof orient_path)
        goto fail;
    pf_accel_set_root(root);

    if (rot_set_raw("-4\n", "-1020\n", "257\n") != 0) goto fail;
    if (rot_write(orient_path, "enabled=1\nfixed=R0\n") != 0) goto fail;
    if (auto_app_launch(cfg, photos, inited) != 0) goto fail;
    t0 = g_ms;
    pf_app_idle();
    lv_timer_handler();
    RCHECK("auto_app_neg_y_portrait", pose_is(0));
    idle_through(t0 + 1499);
    RCHECK("auto_app_neg_y_portrait", pose_is(0));
    idle_through(t0 + 1500);
    RCHECK("auto_app_neg_y_portrait", pose_is(1));

    if (rot_set_raw("-1000\n", "0\n", "0\n") != 0) goto fail;
    if (rot_write(orient_path, "enabled=1\nfixed=R90\n") != 0) goto fail;
    if (auto_app_launch(cfg, photos, inited) != 0) goto fail;
    t0 = g_ms;
    pf_app_idle();
    lv_timer_handler();
    RCHECK("auto_app_neg_x_landscape", rot_is(PF_ROT_R270));
    idle_through(t0 + 1499);
    RCHECK("auto_app_neg_x_landscape", rot_is(PF_ROT_R270));
    idle_through(t0 + 1500);
    RCHECK("auto_app_neg_x_landscape", pose_is(0));

    if (rot_set_raw("-1000\n", "0\n", "0\n") != 0) goto fail;
    if (rot_write(orient_path, "enabled=1\nfixed=R0\n") != 0) goto fail;
    if (auto_app_launch(cfg, photos, inited) != 0) goto fail;
    RCHECK("auto_app_finger_blocks", pose_is(0));
    if (rot_set_raw("-4\n", "-1020\n", "257\n") != 0) goto fail;
    finger_down(320, 480);
    down = 1;
    device_turn();
    hold_for(2000);
    RCHECK("auto_app_finger_blocks", pose_is(0));
    finger_up();
    down = 0;
    device_turn();
    RCHECK("auto_app_finger_blocks", pose_is(0));
    t0 = g_ms;
    idle_through(t0 + 1499);
    RCHECK("auto_app_finger_blocks", pose_is(0));
    idle_through(t0 + 1500);
    RCHECK("auto_app_finger_blocks", pose_is(1));
    goto done;
fail:
    rc = -1;
done:
    if (down) finger_up();
    g_portrait = saved_portrait;
    lv_display_set_rotation(g_disp, saved_portrait ? LV_DISPLAY_ROTATION_0 : LV_DISPLAY_ROTATION_270);
    pf_app_test_set_portrait(saved_portrait);
    pf_accel_set_root(NULL);
    return rc;
}

static void idle_once(void) {
    pf_app_idle();
    lv_timer_handler();
}

static void hold_raw(const char *x, const char *y, const char *z, int64_t ms) {
    int64_t t0;
    if (rot_set_raw(x, y, z) != 0) return;
    t0 = g_ms;
    idle_once();
    idle_through(t0 + ms);
}

/* The worker publishes the panel on its own clock. A few idles at the
   current fake time do not move the rotation window. */
static void pump_for_panel(void) {
    int i;
    for (i = 0; i < 80 && !pf_app_panel(NULL); i++) {
        pf_app_idle();
        lv_timer_handler();
        usleep(25000);
    }
}

/* Presented panel at the current rotation equals the same buffer presented
   at base, turned 180. A stamped pixel is not its own opposite, so a
   straight copy fails even when the photo is one flat colour. */
static int panel_matches_180(lv_display_rotation_t base) {
    uint32_t ss = lv_draw_buf_width_to_stride(800, LV_COLOR_FORMAT_XRGB8888);
    size_t n;
    uint8_t *work = NULL, *straight = NULL, *turned = NULL;
    lv_display_rotation_t saved;
    int st = 0;
    const uint8_t *panel;
    int y;
    int i;
    int mismatch = 0, asymmetric = 0;
    unsigned spins;
    static const int spot[][2] = {
        {3, 5}, {0, 0}, {1, 2}, {13, 17}, {40, 80}, {400, 100},
        {640, 900}, {799, 1279}, {50, 1200}, {200, 400}
    };
    if (ss < 800u * 4u) return 0;
    pump_for_panel();
    panel = pf_app_panel(&st);
    if (!panel || st < (int)ss) return 0;
    n = (size_t)ss * 1280u;
    work = (uint8_t *)calloc(1, n);
    straight = (uint8_t *)calloc(1, n);
    turned = (uint8_t *)calloc(1, n);
    if (!work || !straight || !turned) {
        free(work);
        free(straight);
        free(turned);
        return 0;
    }
    for (y = 0; y < 1280; y++)
        memcpy(work + (size_t)y * ss, panel + (size_t)y * (size_t)st, ss);
    work[(size_t)5 * ss + 3u * 4u + 0] = 0x11;
    work[(size_t)5 * ss + 3u * 4u + 1] = 0x22;
    work[(size_t)5 * ss + 3u * 4u + 2] = 0x33;
    work[(size_t)5 * ss + 3u * 4u + 3] = 0x44;
    work[(size_t)(1279 - 5) * ss + (size_t)(799 - 3) * 4u + 0] = 0x55;
    work[(size_t)(1279 - 5) * ss + (size_t)(799 - 3) * 4u + 1] = 0x66;
    work[(size_t)(1279 - 5) * ss + (size_t)(799 - 3) * 4u + 2] = 0x77;
    work[(size_t)(1279 - 5) * ss + (size_t)(799 - 3) * 4u + 3] = 0x88;
    saved = lv_display_get_rotation(g_disp);
    spins = pf_present_rotate_calls();
    if (pf_present_placed(g_disp, work, (int)ss, turned, 800, 1280, (int)ss) != 0) {
        lv_display_set_rotation(g_disp, saved);
        free(work);
        free(straight);
        free(turned);
        return 0;
    }
    lv_display_set_rotation(g_disp, base);
    if (pf_present_placed(g_disp, work, (int)ss, straight, 800, 1280, (int)ss) != 0) {
        lv_display_set_rotation(g_disp, saved);
        free(work);
        free(straight);
        free(turned);
        return 0;
    }
    lv_display_set_rotation(g_disp, saved);
    if (pf_present_rotate_calls() != spins) {
        free(work);
        free(straight);
        free(turned);
        return 0;
    }
    for (i = 0; i < (int)(sizeof spot / sizeof spot[0]); i++) {
        int x = spot[i][0];
        y = spot[i][1];
        const uint8_t *tb = turned + (size_t)y * ss + (size_t)x * 4u;
        const uint8_t *sb = straight + (size_t)(1279 - y) * ss + (size_t)(799 - x) * 4u;
        const uint8_t *same = straight + (size_t)y * ss + (size_t)x * 4u;
        if (memcmp(tb, sb, 4) != 0) mismatch = 1;
        if (memcmp(same, sb, 4) != 0) asymmetric = 1;
    }
    free(work);
    free(straight);
    free(turned);
    return mismatch == 0 && asymmetric == 1;
}

static int present_copy(uint8_t *dst, uint32_t ss) {
    int st = 0;
    const uint8_t *panel = pf_app_panel(&st);
    if (!dst || !panel || st < (int)ss) return -1;
    return pf_present_placed(g_disp, panel, st, dst, 800, 1280, (int)ss);
}

static int64_t wall_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

/* Four poses, the frame's turn sequence, a 1 s cadence, and a blocked read.
   One assertion does not skip the later ones. */
static int auto_four_poses(int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-four-XXXXXX") != 0) cfg[0] = 0;
    char photos[384];
    if (pf_tmp_template(photos, sizeof photos, "pf1007-asan-fourp-XXXXXX") != 0) photos[0] = 0;
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-asan-fours-XXXXXX") != 0) root[0] = 0;
    char rundir[384];
    if (pf_tmp_template(rundir, sizeof rundir, "pf1007-asan-run-XXXXXX") != 0) rundir[0] = 0;
    char orient_path[640];
    char saved_run[512];
    uint8_t *kick_a = NULL, *kick_b = NULL;
    uint32_t ss;
    size_t nbytes;
    pf_supervise_t *sup = NULL;
    int64_t t0, start, now, worst = 0;
    int rc = 0;
    int saved_portrait = g_portrait;
    int slow = 0, heart = 0, saw = 0, run_swapped = 0;
    const char *old_run;
    saved_run[0] = 0;
    if (!mkdtemp(cfg) || !mkdtemp(photos) || !mkdtemp(root)) return -1;
    if (pf_prescale_file("out/test-photos/small.jpg", photos, "one", "Album") != 0)
        goto done;
    if (rot_plant(root) != 0) goto fail;
    if (snprintf(orient_path, sizeof orient_path, "%s/orientation.txt", cfg) >= (int)sizeof orient_path)
        goto fail;
    pf_accel_set_root(root);
    pf_accel_test_script(1);
    pf_accel_test_kick_enable(1);
    pf_accel_test_block(0);

    if (rot_write(orient_path, "enabled=1\nfixed=R0\n") != 0) goto fail;
    if (rot_set_raw("-1000\n", "0\n", "0\n") != 0) goto fail;
    if (auto_app_launch(cfg, photos, inited) != 0) goto fail;

    hold_raw("-1000\n", "0\n", "0\n", 1500);
    RCHECK("pose_r0", rot_is(PF_ROT_R0));
    hold_raw("0\n", "-1000\n", "0\n", 1500);
    RCHECK("pose_r90", rot_is(PF_ROT_R90));
    hold_raw("1000\n", "0\n", "0\n", 1500);
    RCHECK("pose_r180", rot_is(PF_ROT_R180) && panel_matches_180(LV_DISPLAY_ROTATION_270));
    hold_raw("0\n", "1000\n", "0\n", 1500);
    RCHECK("pose_r270", rot_is(PF_ROT_R270) && panel_matches_180(LV_DISPLAY_ROTATION_0));
    hold_raw("100\n", "-200\n", "1000\n", 1500);
    RCHECK("pose_flat", rot_is(PF_ROT_R270));
    hold_raw("-1000\n", "-1000\n", "0\n", 1500);
    RCHECK("pose_tie", rot_is(PF_ROT_R270));
    hold_raw("-599\n", "0\n", "0\n", 1500);
    RCHECK("pose_weak", rot_is(PF_ROT_R270));

    /* R0, CW, R0, CCW, upside-down, R0, CCW, upside-down. */
    hold_raw("-1000\n", "0\n", "0\n", 1500);
    RCHECK("seq_r0", rot_is(PF_ROT_R0));
    hold_raw("0\n", "-1000\n", "0\n", 1500);
    RCHECK("seq_cw", rot_is(PF_ROT_R90));
    hold_raw("-1000\n", "0\n", "0\n", 1500);
    RCHECK("seq_r0b", rot_is(PF_ROT_R0));
    hold_raw("0\n", "1000\n", "0\n", 1500);
    RCHECK("seq_ccw", rot_is(PF_ROT_R270) && panel_matches_180(LV_DISPLAY_ROTATION_0));
    hold_raw("1000\n", "0\n", "0\n", 1500);
    RCHECK("seq_180", rot_is(PF_ROT_R180) && panel_matches_180(LV_DISPLAY_ROTATION_270));
    hold_raw("-1000\n", "0\n", "0\n", 1500);
    RCHECK("seq_r0c", rot_is(PF_ROT_R0));
    hold_raw("0\n", "1000\n", "0\n", 1500);
    RCHECK("seq_ccw2", rot_is(PF_ROT_R270));
    hold_raw("1000\n", "0\n", "0\n", 1500);
    RCHECK("seq_180b", rot_is(PF_ROT_R180));

    hold_raw("-1000\n", "0\n", "0\n", 1500);
    RCHECK("cadence_base", rot_is(PF_ROT_R0));
    pf_accel_test_kick_enable(0);
    t0 = g_ms;
    pf_accel_test_publish(0, 1000, 0, 1, t0);
    idle_once();
    g_ms = t0 + 250;
    idle_once();
    g_ms = t0 + 500;
    idle_once();
    g_ms = t0 + 750;
    idle_once();
    RCHECK("cadence_1100", rot_is(PF_ROT_R0));
    g_ms = t0 + 1100;
    pf_accel_test_publish(0, 1000, 0, 1, g_ms);
    idle_once();
    RCHECK("cadence_1100", rot_is(PF_ROT_R0));
    g_ms = t0 + 2200;
    pf_accel_test_publish(0, 1000, 0, 1, g_ms);
    idle_once();
    RCHECK("cadence_1100", rot_is(PF_ROT_R270));
    pf_accel_test_kick_enable(1);

    hold_raw("-1000\n", "0\n", "0\n", 1500);
    RCHECK("gap_base", rot_is(PF_ROT_R0));
    pf_accel_test_kick_enable(0);
    t0 = g_ms;
    pf_accel_test_publish(0, -1000, 0, 1, t0);
    idle_once();
    g_ms = t0 + 2100;
    pf_accel_test_publish(0, -1000, 0, 1, g_ms);
    idle_once();
    RCHECK("gap_restart", rot_is(PF_ROT_R0));
    g_ms = t0 + 2100 + 1500;
    pf_accel_test_publish(0, -1000, 0, 1, g_ms);
    idle_once();
    RCHECK("gap_restart", rot_is(PF_ROT_R90));
    pf_accel_test_kick_enable(1);

    hold_raw("-1000\n", "0\n", "0\n", 1500);
    RCHECK("stale_base", rot_is(PF_ROT_R0));
    pf_accel_test_kick_enable(0);
    pf_accel_test_publish(0, 1000, 0, 1, g_ms - 2500);
    idle_once();
    g_ms += 250;
    idle_once();
    RCHECK("stale_sample", rot_is(PF_ROT_R0));
    pf_accel_test_publish(0, 1000, 0, 0, g_ms);
    idle_once();
    RCHECK("stale_sample", rot_is(PF_ROT_R0));
    pf_accel_test_publish(1000, 0, 0, 1, g_ms - 2001);
    idle_once();
    RCHECK("stale_sample", rot_is(PF_ROT_R0));
    pf_accel_test_kick_enable(1);

    /* Blocking sensor reads must stay off the main thread. */
    if (rot_set_raw("0\n", "1000\n", "0\n") != 0) goto fail;
    RCHECK("stall_ready", rot_is(PF_ROT_R0) && pf_accel_present() == 1);
    RCHECK("stall_ready", pf_app_next_ms() <= 250);
    old_run = getenv("PF_RUN_DIR");
    saved_run[0] = 0;
    if (old_run) snprintf(saved_run, sizeof saved_run, "%s", old_run);
    if (!mkdtemp(rundir) || setenv("PF_RUN_DIR", rundir, 1) != 0) goto fail;
    run_swapped = 1;
    sup = pf_supervise_new();
    if (!sup) goto fail;
    pf_accel_test_kick_enable(0);
    pf_accel_test_publish(0, 1000, 0, 1, g_ms - 3000);
    pf_accel_test_block(1);
    pf_accel_test_script(0);
    start = wall_ms();
    while (wall_ms() - start < 3500) {
        struct timespec a, b;
        int64_t dt;
        clock_gettime(CLOCK_MONOTONIC, &a);
        pf_app_idle();
        clock_gettime(CLOCK_MONOTONIC, &b);
        dt = (int64_t)(b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
        if (dt > worst) worst = dt;
        if (dt >= 100) slow = 1;
        now = wall_ms();
        pf_supervise_pump(sup, now, now, 0);
        if (pf_supervise_check(sup, now) != 0) {
            heart = 1;
            fprintf(stderr, "FAIL stall_heart %s\n", pf_supervise_fault_line(sup));
            break;
        }
        if (pf_app_next_ms() > 250) saw = 1;
        usleep(20000);
    }
    RCHECK("stall_idle", !slow);
    if (slow) fprintf(stderr, "stall_idle worst %lld ms\n", (long long)worst);
    RCHECK("stall_heart", !heart);
    RCHECK("stall_still", rot_is(PF_ROT_R0) && !pf_worker_wedged());
    RCHECK("stall_next", !saw);
    pf_accel_reader_stop();
    pf_accel_test_block(0);
    pf_accel_test_script(1);
    pf_accel_test_kick_enable(1);
    pf_accel_reader_start();
    if (sup) {
        pf_supervise_free(sup);
        sup = NULL;
    }
    if (run_swapped) {
        if (saved_run[0]) setenv("PF_RUN_DIR", saved_run, 1);
        else unsetenv("PF_RUN_DIR");
        run_swapped = 0;
    }

    /* fixed=R90 is the kickstand portrait, the same transform as +Y. */
    ss = lv_draw_buf_width_to_stride(800, LV_COLOR_FORMAT_XRGB8888);
    nbytes = (size_t)ss * 1280u;
    kick_a = (uint8_t *)calloc(1, nbytes);
    kick_b = (uint8_t *)calloc(1, nbytes);
    if (!kick_a || !kick_b || ss < 800u * 4u) {
        RCHECK("kickstand_boot", 0);
        goto done;
    }
    if (rot_set_raw("0\n", "1000\n", "0\n") != 0) goto fail;
    if (rot_write(orient_path, "enabled=0\nfixed=R90\n") != 0) goto fail;
    if (auto_app_launch(cfg, photos, inited) != 0) goto fail;
    idle_once();
    pump_for_panel();
    RCHECK("kickstand_boot", rot_is(PF_ROT_R270) && orient_is("enabled=0\nfixed=R90\n"));
    RCHECK("kickstand_boot", present_copy(kick_a, ss) == 0);
    if (show_settings() != 0) {
        RCHECK("kickstand_switch", 0);
    } else if (tap_named_now("30-settings", "set.rotation") != 0 ||
               tap_named_now("34-settings-rotation", "rot[0]") != 0) {
        RCHECK("kickstand_switch", 0);
    } else {
        RCHECK("kickstand_switch", orient_is("enabled=1\nfixed=R90\n") && rot_is(PF_ROT_R270));
        pf_app_test_settings_done();
        idle_once();
        t0 = g_ms;
        idle_through(t0 + 2000);
        RCHECK("kickstand_switch", rot_is(PF_ROT_R270));
        pump_for_panel();
        RCHECK("kickstand_match", present_copy(kick_b, ss) == 0 && memcmp(kick_a, kick_b, nbytes) == 0);
    }
    goto done;
fail:
    rc = -1;
done:
    pf_accel_reader_stop();
    pf_accel_test_block(0);
    pf_accel_test_script(1);
    pf_accel_test_kick_enable(1);
    if (sup) pf_supervise_free(sup);
    if (run_swapped) {
        if (saved_run[0]) setenv("PF_RUN_DIR", saved_run, 1);
        else unsetenv("PF_RUN_DIR");
    }
    free(kick_a);
    free(kick_b);
    g_portrait = saved_portrait;
    lv_display_set_rotation(g_disp, saved_portrait ? LV_DISPLAY_ROTATION_0 : LV_DISPLAY_ROTATION_270);
    pf_app_test_set_portrait(saved_portrait);
    pf_accel_set_root(NULL);
    return rc;
}

/* 1 Hz: each axis blocks about 2 s, so the 3-axis read is 6 s and the
   next publish is 6.8 s later (the 800 ms pause). The main loop still
   wakes every 250 ms. Kick stays off, or those wakes would publish a
   fresh sample and hide the gap. */
enum {
    SLOW_READ_MS = 6000,
    SLOW_PERIOD_MS = 6800,
    SLOW_BUDGET_MS = 30000,
    SLOW_FLIP_MS = 60000
};

/* 0 when the pose changes to want inside the budget. The sample clock
   is the 6.8 s grid. g_ms steps by 250 and may notice a sample late. */
static int slow_reach(int x, int y, int z, int want, int64_t budget_ms) {
    int64_t origin = g_ms;
    int64_t end = origin + budget_ms;
    int start = pf_app_touch_rot();
    int n = 0;
    while (g_ms <= end) {
        int64_t due = origin + (int64_t)n * SLOW_PERIOD_MS;
        if (n < 16 && due <= end && g_ms >= due) {
            pf_accel_test_publish_read(x, y, z, 1, due, SLOW_READ_MS);
            n++;
        }
        idle_once();
        if (rot_is(want) && pf_app_touch_rot() != start) return 0;
        if (g_ms >= end) break;
        g_ms += 250;
    }
    return -1;
}

/* 0 when the pose stays want for the whole budget. oks NULL means
   every sample is good. */
static int slow_stable(int want, int64_t budget_ms, const int *xs, const int *ys,
                       const int *zs, const int *oks, int npat) {
    int64_t origin = g_ms;
    int64_t end = origin + budget_ms;
    int n = 0;
    if (!xs || !ys || !zs || npat <= 0) return -1;
    while (g_ms <= end) {
        int64_t due = origin + (int64_t)n * SLOW_PERIOD_MS;
        if (n < 16 && due <= end && g_ms >= due) {
            int i = n % npat;
            int ok = oks ? oks[i] : 1;
            pf_accel_test_publish_read(xs[i], ys[i], zs[i], ok, due, SLOW_READ_MS);
            n++;
        }
        idle_once();
        if (!rot_is(want)) return -1;
        if (g_ms >= end) break;
        g_ms += 250;
    }
    return rot_is(want) ? 0 : -1;
}

/* Two -Y samples older than the scaled limit, one period apart.
   Fed, the second would commit. */
static int slow_stale_holds(void) {
    int64_t now = g_ms;
    int64_t age = pf_accel_gap_limit(SLOW_READ_MS) + 1;
    pf_accel_test_publish_read(0, -1000, 0, 1, now - age - SLOW_PERIOD_MS, SLOW_READ_MS);
    idle_once();
    if (!rot_is(PF_ROT_R0)) return -1;
    g_ms = now;
    pf_accel_test_publish_read(0, -1000, 0, 1, now - age, SLOW_READ_MS);
    idle_once();
    if (!rot_is(PF_ROT_R0)) return -1;
    g_ms = now + 250;
    idle_once();
    if (!rot_is(PF_ROT_R0)) return -1;
    g_ms = now + age;
    idle_once();
    return rot_is(PF_ROT_R0) ? 0 : -1;
}

static int auto_slow(int *inited) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-slow-XXXXXX") != 0) cfg[0] = 0;
    char photos[384];
    if (pf_tmp_template(photos, sizeof photos, "pf1007-asan-slowp-XXXXXX") != 0) photos[0] = 0;
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-asan-slows-XXXXXX") != 0) root[0] = 0;
    char orient_path[640];
    uint8_t *kick_a = NULL, *kick_b = NULL;
    uint32_t ss;
    size_t nbytes;
    int rc = 0;
    int saved_portrait = g_portrait;
    const int y_alt_x[2] = {0, 0};
    const int y_alt_y[2] = {-1000, 1000};
    const int y_alt_z[2] = {0, 0};
    const int z_alt_x[2] = {0, 0};
    /* Z-dominant first. The -Y/+Y run ends on -Y inside the freshness
       limit, so this phase opens with a sample that drops that candidate. */
    const int z_alt_y[2] = {0, -1000};
    const int z_alt_z[2] = {1000, 0};
    if (!mkdtemp(cfg) || !mkdtemp(photos) || !mkdtemp(root)) return -1;
    if (pf_prescale_file("out/test-photos/small.jpg", photos, "one", "Album") != 0)
        goto done;
    if (rot_plant(root) != 0) goto fail;
    if (snprintf(orient_path, sizeof orient_path, "%s/orientation.txt", cfg) >= (int)sizeof orient_path)
        goto fail;
    pf_accel_set_root(root);
    pf_accel_test_script(1);
    pf_accel_test_kick_enable(1);
    pf_accel_test_block(0);
    ss = lv_draw_buf_width_to_stride(800, LV_COLOR_FORMAT_XRGB8888);
    nbytes = (size_t)ss * 1280u;
    kick_a = (uint8_t *)calloc(1, nbytes);
    kick_b = (uint8_t *)calloc(1, nbytes);
    if (!kick_a || !kick_b || ss < 800u * 4u) goto fail;

    if (rot_write(orient_path, "enabled=1\nfixed=R0\n") != 0) goto fail;
    if (rot_set_raw("0\n", "-1000\n", "0\n") != 0) goto fail;
    if (auto_app_launch(cfg, photos, inited) != 0) goto fail;
    hold_raw("0\n", "-1000\n", "0\n", 1500);
    RCHECK("slow_pose_r0", rot_is(PF_ROT_R90));
    pf_accel_test_kick_enable(0);

    if (slow_reach(-1000, 0, 0, PF_ROT_R0, SLOW_BUDGET_MS) != 0) {
        fprintf(stderr, "slow_pose_r0 at +%lld ms rot %d\n",
                (long long)SLOW_BUDGET_MS, pf_app_touch_rot());
        RCHECK("slow_pose_r0", 0);
    } else {
        RCHECK("slow_pose_r0", rot_is(PF_ROT_R0));
    }
    if (slow_reach(0, -1000, 0, PF_ROT_R90, SLOW_BUDGET_MS) != 0) {
        fprintf(stderr, "slow_pose_r90 at +%lld ms rot %d\n",
                (long long)SLOW_BUDGET_MS, pf_app_touch_rot());
        RCHECK("slow_pose_r90", 0);
    } else {
        RCHECK("slow_pose_r90", rot_is(PF_ROT_R90));
    }
    if (slow_reach(1000, 0, 0, PF_ROT_R180, SLOW_BUDGET_MS) != 0) {
        fprintf(stderr, "slow_pose_r180 at +%lld ms rot %d\n",
                (long long)SLOW_BUDGET_MS, pf_app_touch_rot());
        RCHECK("slow_pose_r180", 0);
    } else {
        RCHECK("slow_pose_r180",
               rot_is(PF_ROT_R180) && panel_matches_180(LV_DISPLAY_ROTATION_270));
    }
    if (slow_reach(0, 1000, 0, PF_ROT_R270, SLOW_BUDGET_MS) != 0) {
        fprintf(stderr, "slow_pose_r270 at +%lld ms rot %d\n",
                (long long)SLOW_BUDGET_MS, pf_app_touch_rot());
        RCHECK("slow_pose_r270", 0);
    } else {
        RCHECK("slow_pose_r270",
               rot_is(PF_ROT_R270) && panel_matches_180(LV_DISPLAY_ROTATION_0));
    }

    pump_for_panel();
    if (!rot_is(PF_ROT_R270) || present_copy(kick_b, ss) != 0) {
        RCHECK("slow_kickstand", 0);
    } else if (show_settings() != 0 ||
               tap_named_now("30-settings", "set.rotation") != 0 ||
               tap_named_now("34-settings-rotation", "rot[2]") != 0) {
        RCHECK("slow_kickstand", 0);
    } else {
        RCHECK("slow_kickstand",
               orient_is("enabled=0\nfixed=R90\n") && rot_is(PF_ROT_R270));
        pf_app_test_settings_done();
        idle_once();
        pump_for_panel();
        RCHECK("slow_kickstand",
               present_copy(kick_a, ss) == 0 && memcmp(kick_a, kick_b, nbytes) == 0);
    }

    /* Back to Automatic, then a steady -X, so the jitter starts at R0. */
    pf_accel_test_kick_enable(1);
    if (show_settings() != 0 ||
        tap_named_now("30-settings", "set.rotation") != 0 ||
        tap_named_now("34-settings-rotation", "rot[0]") != 0) {
        RCHECK("slow_flipflop", 0);
        goto done;
    }
    pf_app_test_settings_done();
    idle_once();
    hold_raw("-1000\n", "0\n", "0\n", 1500);
    pf_accel_test_kick_enable(0);
    if (!rot_is(PF_ROT_R0) || !orient_is("enabled=1\nfixed=R90\n")) {
        RCHECK("slow_flipflop", 0);
        goto done;
    }
    if (slow_stable(PF_ROT_R0, SLOW_FLIP_MS, y_alt_x, y_alt_y, y_alt_z, NULL, 2) != 0) {
        fprintf(stderr, "slow_flipflop y alternation rot %d\n", pf_app_touch_rot());
        RCHECK("slow_flipflop", 0);
    } else {
        RCHECK("slow_flipflop", rot_is(PF_ROT_R0));
    }
    if (slow_stable(PF_ROT_R0, SLOW_FLIP_MS, z_alt_x, z_alt_y, z_alt_z, NULL, 2) != 0) {
        fprintf(stderr, "slow_flipflop z alternation rot %d\n", pf_app_touch_rot());
        RCHECK("slow_flipflop", 0);
    } else {
        RCHECK("slow_flipflop", rot_is(PF_ROT_R0));
    }
    if (slow_stale_holds() != 0) {
        fprintf(stderr, "slow_flipflop stale rot %d\n", pf_app_touch_rot());
        RCHECK("slow_flipflop", 0);
    } else {
        RCHECK("slow_flipflop", rot_is(PF_ROT_R0));
    }
    /* After the jitter, two steady slow samples still commit. The fixed
       2000 ms gap never reaches this. */
    if (slow_reach(0, -1000, 0, PF_ROT_R90, SLOW_BUDGET_MS) != 0) {
        fprintf(stderr, "slow_flipflop recover rot %d\n", pf_app_touch_rot());
        RCHECK("slow_flipflop", 0);
    } else {
        RCHECK("slow_flipflop", rot_is(PF_ROT_R90));
    }
    goto done;
fail:
    rc = -1;
done:
    pf_accel_reader_stop();
    pf_accel_test_block(0);
    pf_accel_test_script(1);
    pf_accel_test_kick_enable(1);
    free(kick_a);
    free(kick_b);
    g_portrait = saved_portrait;
    lv_display_set_rotation(g_disp, saved_portrait ? LV_DISPLAY_ROTATION_0 : LV_DISPLAY_ROTATION_270);
    pf_app_test_set_portrait(saved_portrait);
    pf_accel_set_root(NULL);
    return rc;
}

#undef RCHECK
#undef ACHECK

/* Fresh setup has no seeded NAS. Continue warns and proceeds. Start shows
   built-in defaults when the user directory is empty. */
static int no_default_nas(const char *user, int *inited) {
    char cfg[384];
    char empty_defs[384];
    be_source_t list[8];
    int n = 0;
    int i;
    int fails;
    const char *warn = "Built-in default photos will be used.";
    const char *done_value = "Built-in default photos";
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-asan-nonas-XXXXXX") != 0) return -1;
    if (pf_tmp_template(empty_defs, sizeof empty_defs, "pf1007-asan-nonasdef-XXXXXX") != 0)
        return -1;
    if (!mkdtemp(cfg) || !mkdtemp(empty_defs)) return -1;
    setenv("PF_DEFAULTS_DIR", "assets/defaults", 1);
    wipe(user);
    lv_display_set_rotation(g_disp, LV_DISPLAY_ROTATION_270);
    pf_app_test_set_portrait(0);
    pf_app_test_set_sources_settings(0);
    if (!*inited) {
        pf_app_init(cfg, user);
        *inited = 1;
    }
    fails = g_fail;

    pf_app_test_launch(cfg, user, 0, 60, 0);
    CHECK(be_sources_list(list, 8, &n) == BE_OK);
    CHECK(n == 0);
    for (i = 0; i < n; i++)
        CHECK(strcmp(list[i].id, "example-nas") != 0);

    pf_app_test_open("05e-sources-empty");
    g_ms += 400;
    render_now();
    CHECK(strcmp(pf_app_test_screen(), "05e-sources-empty") == 0);
    expect_text("msg.body[0]", warn);
    pf_app_test_select("05e-sources-empty", 1);
    expect_text("msg.body[0]", warn);
    expect_text("msg.body[1]", "");
    pf_app_test_set_portrait(0);
    pf_app_test_open("05e-sources-empty");
    g_ms += 400;
    render_now();

    if (tap_named("05e-sources-empty", "add") != 0) return -1;
    CHECK(strcmp(pf_app_test_screen(), "06a-synology-form") == 0);

    pf_app_test_set_sources_settings(1);
    pf_app_test_open("05e-sources-empty");
    g_ms += 400;
    render_now();
    CHECK(pf_app_test_hidden("continue") == 1);
    pf_app_test_set_sources_settings(0);
    pf_app_test_open("05e-sources-empty");
    g_ms += 400;
    render_now();
    CHECK(pf_app_test_hidden("continue") == 0);
    if (tap_named("05e-sources-empty", "continue") != 0) return -1;
    CHECK(strcmp(pf_app_test_screen(), "08-preferences") == 0);

    pf_app_test_launch(cfg, user, 0, 60, 0);
    pf_app_test_open("09-done");
    g_ms += 400;
    render_now();
    CHECK(strcmp(pf_app_test_screen(), "09-done") == 0);
    expect_text("conn[1].label", "Photos");
    expect_text("conn[1].value", done_value);
    CHECK(pf_app_test_hidden("conn[2].label") == 1);
    CHECK(pf_app_test_start_off() == 0);

    setenv("PF_DEFAULTS_DIR", empty_defs, 1);
    render_now();
    CHECK(pf_app_test_start_off() == 1);
    if (tap_named("09-done", "start") != 0) return -1;
    CHECK(strcmp(pf_app_test_screen(), "09-done") == 0);

    setenv("PF_DEFAULTS_DIR", "assets/defaults", 1);
    render_now();
    CHECK(pf_app_test_start_off() == 0);
    if (tap_named("09-done", "start") != 0) return -1;
    CHECK(screen_is_show());
    CHECK(pf_app_test_on_samples() == 1);

    wipe(user);
    if (pf_prescale_file("out/test-photos/wide.jpg", user, "one", "") != 0) return -1;
    pf_app_test_launch(cfg, user, 0, 60, 0);
    pf_app_test_open("09-done");
    g_ms += 400;
    render_now();
    CHECK(pf_app_test_start_off() == 0);
    if (tap_named("09-done", "start") != 0) return -1;
    CHECK(screen_is_show());
    CHECK(pf_app_test_on_samples() == 0);

    wipe(user);
    pf_app_test_launch(cfg, user, 0, 60, 0);
    CHECK(be_source_add_synology("cabin", "viewer", "example-pass", "cabin.local") == BE_OK);
    pf_app_test_open("09-done");
    g_ms += 400;
    render_now();
    expect_text("conn[1].label", "Synology NAS");
    expect_text("conn[1].value", "cabin.local");
    CHECK(pf_app_test_hidden("conn[2].value") == 1);

    pf_app_test_set_sources_settings(0);
    pf_app_test_set_portrait(0);
    pf_app_test_close();
    unsetenv("PF_DEFAULTS_DIR");
    if (g_fail != fails) return -1;
    printf("no default nas ok\n");
    return 0;
}

void test_source_photos(int *n, int *fail);
int test_remove_ui(void);

/* Settings > About & updates. The numbers match the hold in ui/app.c:
   a finished check stays up 5 s when the 2 min timer has already fired,
   and a check that never finishes still returns after 3 min. */
enum { SC55_RESULT_MS = 5000, SC55_CHECK_CAP_MS = 180000 };

static char g_sc55_resolv[512];

static void sc55_plant(int state, int64_t last, int err, const char *ver) {
    pf_update_status_t st;
    memset(&st, 0, sizeof st);
    st.state = state;
    st.last_check = last;
    st.error = err;
    if (ver && ver[0]) snprintf(st.version, sizeof st.version, "%s", ver);
    pf_update_test_status(&st);
}

static int sc55_status_has(const char *frag) {
    int i;
    for (i = 0; i < 3; i++) {
        char name[32];
        const char *s;
        snprintf(name, sizeof name, "update.status[%d]", i);
        s = pf_app_test_text(name);
        if (s && frag && strstr(s, frag)) return 1;
    }
    return 0;
}

static void sc55_status_dump(const char *why) {
    const char *s = pf_app_test_text("update.status[0]");
    fprintf(stderr, "%s on %s status0 \"%s\"\n", why,
            pf_app_test_screen() ? pf_app_test_screen() : "(null)",
            s ? s : "(null)");
}

static int sc55_arm_link(const char *dir) {
    FILE *f;
    snprintf(g_sc55_resolv, sizeof g_sc55_resolv, "%s/resolv.conf", dir);
    f = fopen(g_sc55_resolv, "w");
    if (!f) return -1;
    if (fputs("nameserver 192.0.2.1\n", f) < 0) {
        fclose(f);
        return -1;
    }
    if (fclose(f) != 0) return -1;
    pf_net_test_paths(g_sc55_resolv, NULL);
    return pf_net_link_up() == 1 ? 0 : -1;
}

static int sc55_open_about(void) {
    pf_app_test_open_settings_page(1);
    g_ms += 400;
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) {
        fprintf(stderr, "sc55 settings opened %s\n",
                pf_app_test_screen() ? pf_app_test_screen() : "(null)");
        g_fail++;
        return -1;
    }
    pf_app_test_click_name("set.sources");
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "32-settings-about") != 0) {
        fprintf(stderr, "sc55 about opened %s\n",
                pf_app_test_screen() ? pf_app_test_screen() : "(null)");
        g_fail++;
        return -1;
    }
    return 0;
}

static int sc55_bars(int sel) {
    int i, bad = 0;
    for (i = 0; i < 3; i++) {
        char bar[32], lab[32];
        int shown, checked, want = (i == sel);
        snprintf(bar, sizeof bar, "update.mode[%d].bar", i);
        snprintf(lab, sizeof lab, "update.mode[%d]", i);
        shown = pf_app_test_option_bar_shown(bar);
        checked = pf_app_test_option_checked(lab);
        if (shown != want || checked != want) {
            fprintf(stderr, "bug1 mode sel %d idx %d bar %d checked %d want %d\n",
                    sel, i, shown, checked, want);
            bad = 1;
        }
    }
    if (bad) g_fail++;
    return bad ? -1 : 0;
}

static int sc55_bug1(void) {
    int before = g_fail;
    int sel;
    /* State 0 is unsupported and hides the radios. Up to date leaves them
       up. ignored() drops a tap in the first 300 ms after the open click. */
    sc55_plant(PF_UPD_ST_UPTODATE, 1893456000, 0, "");
    if (sc55_open_about() != 0) return -1;
    g_ms += 400;
    pf_app_idle();
    sc55_bars(0);
    for (sel = 1; sel <= 2; sel++) {
        char name[32];
        snprintf(name, sizeof name, "update.mode[%d]", sel);
        g_ms += 400;
        pf_app_test_click_name(name);
        pf_app_idle();
        sc55_bars(sel);
    }
    g_ms += 400;
    pf_app_test_click_name("update.mode[0]");
    pf_app_idle();
    sc55_bars(0);
    if (g_fail != before) return -1;
    printf("sc55 bug1 mode bars ok\n");
    return 0;
}

static int sc55_drive_check(int64_t t0, int end_state, int64_t end_last, int err,
                            const char *ver, const char *frag, const char *why) {
    int fl;
    sc55_plant(PF_UPD_ST_UPTODATE, t0, 0, "");
    g_ms += 600;
    pf_app_idle();
    pf_app_test_click_name("update.check");
    pf_app_idle();
    if (!sc55_status_has("Checking for updates")) {
        sc55_status_dump("bug2 check did not start");
        g_fail++;
        return -1;
    }
    sc55_plant(PF_UPD_ST_CHECKING, t0, 0, "");
    g_ms += 600;
    pf_app_idle();
    if (!sc55_status_has("Checking for updates")) {
        sc55_status_dump("bug2 left checking early");
        g_fail++;
        return -1;
    }
    sc55_plant(end_state, end_last, err, ver);
    g_ms += 600;
    fl = g_flushes;
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "32-settings-about") != 0) {
        fprintf(stderr, "bug2 %s left the screen for %s\n", why,
                pf_app_test_screen() ? pf_app_test_screen() : "(null)");
        g_fail++;
        return -1;
    }
    if (!sc55_status_has(frag)) {
        sc55_status_dump(why);
        g_fail++;
    }
    if (g_flushes <= fl) {
        fprintf(stderr, "bug2 %s did not repaint (flushes %d -> %d)\n",
                why, fl, g_flushes);
        g_fail++;
    }
    return 0;
}

static int sc55_bug2(void) {
    int before = g_fail;
    const int64_t wall = 1893456000;
    if (sc55_open_about() != 0) return -1;
    sc55_drive_check(wall, PF_UPD_ST_UPTODATE, wall + 60, 0, "",
                     "Up to date", "bug2 uptodate new time");
    if (sc55_open_about() != 0) return -1;
    sc55_drive_check(wall, PF_UPD_ST_UPTODATE, wall, 0, "",
                     "Up to date", "bug2 uptodate same time");
    if (sc55_open_about() != 0) return -1;
    sc55_drive_check(wall, PF_UPD_ST_FAILED, wall, PF_UPF_HTTP, "",
                     "Couldn't reach", "bug2 server error");
    if (sc55_open_about() != 0) return -1;
    sc55_drive_check(wall, PF_UPD_ST_READY, wall, 0, "1.0.2",
                     "is ready", "bug2 update ready");
    if (g_fail != before) return -1;
    printf("sc55 bug2 check repaint ok\n");
    return 0;
}

static void sc55_blank_contact(void) {
    pf_mt_edge_t e;
    memset(&e, 0, sizeof e);
    e.id = 7;
    e.x = 8;
    e.y = 760;
    e.down = 1;
    pf_app_mt_frame(g_ms, &e, 1, 1, 1, 8, 760);
}

static int sc55_expect_show(const char *why) {
    const char *s = pf_app_test_screen();
    if (s && strncmp(s, "20", 2) == 0) return 0;
    fprintf(stderr, "%s stayed on %s\n", why, s ? s : "(null)");
    g_fail++;
    return -1;
}

static int sc55_idle_returns(void) {
    if (show_settings() != 0) {
        fprintf(stderr, "bug3 settings open failed\n");
        g_fail++;
        return -1;
    }
    g_ms += 120001;
    pf_app_idle();
    return sc55_expect_show("bug3 idle timeout");
}

static int sc55_blank_resets(void) {
    if (show_settings() != 0) {
        fprintf(stderr, "bug3 blank setup failed\n");
        g_fail++;
        return -1;
    }
    g_ms += 100000;
    sc55_blank_contact();
    g_ms += 30000;
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "30-settings") != 0) {
        fprintf(stderr, "bug3 blank touch did not keep settings (%s)\n",
                pf_app_test_screen() ? pf_app_test_screen() : "(null)");
        g_fail++;
        return -1;
    }
    g_ms += 120001;
    pf_app_idle();
    return sc55_expect_show("bug3 blank touch idle");
}

/* Settings is already past the 300 ms open debounce (show_settings).
   A 50 ms down→up on a named control must still navigate. Finger-down
   resets the 2 min idle clock; it must not re-arm ignored(). */
static int sc58_fast_tap(void) {
    int lx, ly, tx, ty;
    if (show_settings() != 0) {
        fprintf(stderr, "fast tap settings open failed\n");
        g_fail++;
        return -1;
    }
    if (hit_center("30-settings", "set.slideshow", &lx, &ly) != 0) {
        fprintf(stderr, "fast tap no hit set.slideshow\n");
        g_fail++;
        return -1;
    }
    logical_to_raw(lx, ly, &tx, &ty);
    finger_down(tx, ty);
    device_turn();
    g_ms += 50;
    finger_up();
    device_turn();
    if (strcmp(pf_app_test_screen(), "31-settings-slideshow") != 0) {
        fprintf(stderr, "fast tap dropped: stayed on %s\n",
                pf_app_test_screen() ? pf_app_test_screen() : "(null)");
        g_fail++;
        return -1;
    }
    printf("sc58 fast settings tap ok\n");
    return 0;
}

static int sc55_check_hold(void) {
    const int64_t wall = 1893456000;
    if (sc55_open_about() != 0) return -1;
    sc55_plant(PF_UPD_ST_UPTODATE, wall, 0, "");
    g_ms += 600;
    pf_app_idle();
    pf_app_test_click_name("update.check");
    pf_app_idle();
    sc55_plant(PF_UPD_ST_CHECKING, wall, 0, "");
    g_ms += 600;
    pf_app_idle();
    g_ms += 130000;
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "32-settings-about") != 0) {
        fprintf(stderr, "bug3 in-flight check returned to %s\n",
                pf_app_test_screen() ? pf_app_test_screen() : "(null)");
        g_fail++;
        return -1;
    }
    sc55_plant(PF_UPD_ST_READY, wall + 90, 0, "1.0.2");
    g_ms += 600;
    pf_app_idle();
    if (strcmp(pf_app_test_screen(), "32-settings-about") != 0 ||
        !sc55_status_has("is ready")) {
        sc55_status_dump("bug3 result was not held");
        g_fail++;
        return -1;
    }
    g_ms += SC55_RESULT_MS;
    pf_app_idle();
    return sc55_expect_show("bug3 after brief result");
}

static int sc55_check_cap(void) {
    const int64_t wall = 1893456000;
    if (sc55_open_about() != 0) return -1;
    sc55_plant(PF_UPD_ST_UPTODATE, wall, 0, "");
    g_ms += 600;
    pf_app_idle();
    pf_app_test_click_name("update.check");
    pf_app_idle();
    sc55_plant(PF_UPD_ST_CHECKING, wall, 0, "");
    g_ms += 600;
    pf_app_idle();
    g_ms += SC55_CHECK_CAP_MS + 1;
    pf_app_idle();
    return sc55_expect_show("bug3 check hard cap");
}

static int sc55_bug3(void) {
    int bad = 0;
    if (sc55_idle_returns() != 0) bad = 1;
    if (sc55_blank_resets() != 0) bad = 1;
    if (sc55_check_hold() != 0) bad = 1;
    if (sc55_check_cap() != 0) bad = 1;
    if (!bad) printf("sc55 bug3 settings timer ok\n");
    return bad ? -1 : 0;
}

static int sc55_settings_ui(const char *user) {
    char cfg[384];
    int inited = 0;
    int bad = 0;
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-sc55-XXXXXX") != 0) cfg[0] = 0;
    if (!cfg[0] || !mkdtemp(cfg)) return -1;
    pf_clock_test_hooks(live_now, live_set);
    pf_clock_test_set_trusted(1);
    if (sc55_arm_link(cfg) != 0) {
        fprintf(stderr, "sc55 link is down\n");
        return -1;
    }
    if (pf_prescale_file("out/test-photos/small.jpg", user, "one", "Album") != 0) {
        fprintf(stderr, "sc55 prescale failed\n");
        return -1;
    }
    g_portrait = 0;
    if (launch_prefs(cfg, user, &inited, 60, 0) != 0) {
        fprintf(stderr, "sc55 launch failed screen %s\n",
                pf_app_test_live() ? pf_app_test_live() : "(null)");
        return -1;
    }
    if (sc55_bug1() != 0) {
        fprintf(stderr, "BUG1 FAIL\n");
        bad = 1;
    }
    if (sc55_bug2() != 0) {
        fprintf(stderr, "BUG2 FAIL\n");
        bad = 1;
    }
    if (sc55_bug3() != 0) {
        fprintf(stderr, "BUG3 FAIL\n");
        bad = 1;
    }
    if (sc58_fast_tap() != 0) {
        fprintf(stderr, "FAST TAP FAIL\n");
        bad = 1;
    }
    return bad ? -1 : 0;
}

int main(void) {
    int sec_n = 0, sec_fail = 0;
    char user[384];
    if (pf_tmp_template(user, sizeof user, "pf1007-asan-user-XXXXXX") != 0) user[0] = 0;
    char defs[384];
    if (pf_tmp_template(defs, sizeof defs, "pf1007-asan-def-XXXXXX") != 0) defs[0] = 0;
    char stage[384];
    if (pf_tmp_template(stage, sizeof stage, "pf1007-asan-stage-XXXXXX") != 0) stage[0] = 0;
    int sp[2];
    int inited = 0;
    int stride, w = 800, h = 1280;
    size_t sz;
    const char *asan_only = getenv("PF_ASAN_ONLY");
    int only_sc55 = asan_only && strcmp(asan_only, "sc55") == 0;

    if (pf_type_bounds_test() != 0) return 1;
    if (dumpable_off() != 0) return 1;
    if (!mkdtemp(user) || !mkdtemp(defs) || !mkdtemp(stage)) return 1;
    /* One datagram per event. A full socket returns EAGAIN for the whole
       event, and the writer can drain without tearing a read. */
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sp) != 0) return 1;
    g_rd = sp[0];
    g_wr = sp[1];
    if (fcntl(g_rd, F_SETFL, O_NONBLOCK) != 0) return 1;
    if (fcntl(g_wr, F_SETFL, O_NONBLOCK) != 0) return 1;
    /* Normal bursts still fit in one write. The stress case shrinks this. */
    {
        int bufsz = 1 << 20;
        setsockopt(g_rd, SOL_SOCKET, SO_RCVBUF, &bufsz, sizeof bufsz);
        setsockopt(g_wr, SOL_SOCKET, SO_SNDBUF, &bufsz, sizeof bufsz);
    }

    if (!only_sc55) {
        test_net(&sec_n, &sec_fail);
        test_update(&sec_n, &sec_fail);
        test_update_svc(&sec_n, &sec_fail);
        test_apply(&sec_n, &sec_fail);
        {
            pf_update_status_t st;
            pf_update_service_stop();
            memset(&st, 0, sizeof st);
            st.state = PF_UPD_ST_UNSUPPORTED;
            pf_update_test_status(&st);
        }
        test_sec(&sec_n, &sec_fail);
        test_source_photos(&sec_n, &sec_fail);
        if (sec_fail) {
            fprintf(stderr, "asan net %d tests, %d failures\n", sec_n, sec_fail);
            return 1;
        }
    }
    lv_init();
    pf_trace_init();
    lv_tick_set_cb(fake_tick);
    g_disp = lv_display_create(w, h);
    if (!g_disp) return 1;
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_rotation(g_disp, LV_DISPLAY_ROTATION_270);
    stride = (int)lv_draw_buf_width_to_stride((uint32_t)w, LV_COLOR_FORMAT_XRGB8888);
    g_stride = stride;
    g_buf_w = w;
    g_buf_h = h;
    sz = (size_t)stride * (size_t)h;
    g_px_bytes = sz;
    if (posix_memalign((void **)&g_px, 64, sz) != 0) return 1;
    g_snap = (uint8_t *)malloc(sz);
    if (!g_snap) return 1;
    memset(g_px, 0, sz);
    lv_display_set_buffers(g_disp, g_px, NULL, (uint32_t)sz, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(g_disp, flush_cb);
    pf_touch_svc_init(g_disp);
    pf_app_test_set_clock(fake_now);
    if (touch_read_error() != 0) {
        fprintf(stderr, "touch read error failed\n");
        return 1;
    }
    stress_touch_socket();

    if (only_sc55) {
        g_portrait = 0;
        if (sc55_settings_ui(user) != 0) {
            fprintf(stderr, "sc55 settings ui failed\n");
            return 1;
        }
        printf("asan touch ok\n");
        return 0;
    }

    g_portrait = 0;
    if (no_default_nas(user, &inited) != 0) {
        fprintf(stderr, "no default nas failed\n");
        return 1;
    }
    if (scenario(user, defs, stage, &inited) != 0) {
        fprintf(stderr, "landscape scenario failed\n");
        return 1;
    }
    if (left_on_samples(user, defs, stage, &inited) != 0) {
        fprintf(stderr, "landscape left tap failed\n");
        return 1;
    }
    if (bar_gestures(user, defs, &inited, 1) != 0) {
        fprintf(stderr, "landscape sample bar failed\n");
        return 1;
    }
    if (bar_gestures(user, defs, &inited, 0) != 0) {
        fprintf(stderr, "landscape user bar failed\n");
        return 1;
    }
    if (bar_interval(user, defs, &inited) != 0) {
        fprintf(stderr, "landscape interval bar failed\n");
        return 1;
    }
    if (device7(user, defs, &inited) != 0) {
        fprintf(stderr, "landscape device7 failed\n");
        return 1;
    }
    if (latency_and_zones(user, &inited) != 0) {
        fprintf(stderr, "landscape latency failed\n");
        return 1;
    }
    if (side_steps_and_flush(user, defs, &inited) != 0) {
        fprintf(stderr, "landscape side/flush failed\n");
        return 1;
    }
    if (pause_chip_wakes(user, defs, &inited) != 0) {
        fprintf(stderr, "landscape 20p failed\n");
        return 1;
    }
    if (queue_touch(user, &inited) != 0) {
        fprintf(stderr, "landscape queue failed\n");
        return 1;
    }
    if (held_replaces_tick(user, &inited) != 0) {
        fprintf(stderr, "landscape held tick failed\n");
        return 1;
    }
    if (settings_return(user, defs, &inited) != 0) {
        fprintf(stderr, "landscape settings return failed\n");
        return 1;
    }
    if (settings_interval(user, defs, &inited) != 0) {
        fprintf(stderr, "landscape settings interval failed\n");
        return 1;
    }
    if (long_release(user, &inited) != 0) {
        fprintf(stderr, "landscape long release failed\n");
        return 1;
    }
    if (hold_lift(user, &inited) != 0) {
        fprintf(stderr, "landscape hold lift failed\n");
        return 1;
    }
    if (queue_taps(user, &inited) != 0) {
        fprintf(stderr, "landscape queue taps failed\n");
        return 1;
    }
    if (list_taps(user, &inited) != 0) {
        fprintf(stderr, "landscape list taps failed\n");
        return 1;
    }
    if (colors_auto(user, &inited) != 0) {
        fprintf(stderr, "landscape auto colors failed\n");
        return 1;
    }
    if (test_08_auto_preview_immediate(user, &inited) != 0) {
        fprintf(stderr, "landscape 08 auto preview failed\n");
        return 1;
    }
    if (test_auto_zone_change_immediate(user, &inited) != 0) {
        fprintf(stderr, "landscape zone change failed\n");
        return 1;
    }
    if (test_colors_same_pick_no_write(user, &inited) != 0) {
        fprintf(stderr, "landscape colors re-tap failed\n");
        return 1;
    }
    if (power_menu_closes(user, defs, &inited) != 0) {
        fprintf(stderr, "landscape power menu failed\n");
        return 1;
    }
    if (power_hold_frame(user, defs, &inited) != 0) {
        fprintf(stderr, "landscape power hold failed\n");
        return 1;
    }
    if (power_actions(user, defs, &inited) != 0) {
        fprintf(stderr, "landscape power actions failed\n");
        return 1;
    }
    if (zone_display(pf_config_dir()) != 0) {
        fprintf(stderr, "zone display failed\n");
        return 1;
    }
    if (pinned_prefs_tap(user, &inited) != 0) {
        fprintf(stderr, "pinned 08 tap failed\n");
        return 1;
    }
    if (wifi_row_states(user, &inited) != 0) {
        fprintf(stderr, "landscape wifi rows failed\n");
        return 1;
    }
    if (wifi_saved_disconnected(user, &inited) != 0) {
        fprintf(stderr, "landscape saved_disconnected failed\n");
        return 1;
    }
    if (source_ready_row(user, &inited) != 0) {
        fprintf(stderr, "landscape source row failed\n");
        return 1;
    }
    if (share_link_e2e(user, &inited) != 0) {
        fprintf(stderr, "landscape share link failed\n");
        return 1;
    }
    if (share_flow_cases(user, &inited) != 0) {
        fprintf(stderr, "landscape share flow failed\n");
        return 1;
    }
    if (f01_photo_adopt(user, defs, &inited) != 0) {
        fprintf(stderr, "landscape f01 adopt failed\n");
        return 1;
    }
    if (layout_bounds(user, &inited) != 0) {
        fprintf(stderr, "landscape layout bounds failed\n");
        return 1;
    }
    if (auto_rotation(&inited) != 0) {
        fprintf(stderr, "landscape auto rotation failed\n");
        return 1;
    }
    if (auto_app_rotation(&inited) != 0) {
        fprintf(stderr, "landscape auto app rotation failed\n");
        return 1;
    }
    if (auto_four_poses(&inited) != 0) {
        fprintf(stderr, "landscape four-pose rotation failed\n");
        return 1;
    }
    if (auto_slow(&inited) != 0) {
        fprintf(stderr, "landscape slow rotation failed\n");
        return 1;
    }

    g_portrait = 1;
    if (test_08_auto_preview_immediate(user, &inited) != 0) {
        fprintf(stderr, "portrait 08 auto preview failed\n");
        return 1;
    }
    if (scenario(user, defs, stage, &inited) != 0) {
        fprintf(stderr, "portrait scenario failed\n");
        return 1;
    }
    if (left_on_samples(user, defs, stage, &inited) != 0) {
        fprintf(stderr, "portrait left tap failed\n");
        return 1;
    }
    if (bar_gestures(user, defs, &inited, 1) != 0) {
        fprintf(stderr, "portrait sample bar failed\n");
        return 1;
    }
    if (bar_gestures(user, defs, &inited, 0) != 0) {
        fprintf(stderr, "portrait user bar failed\n");
        return 1;
    }
    if (bar_interval(user, defs, &inited) != 0) {
        fprintf(stderr, "portrait interval bar failed\n");
        return 1;
    }
    if (device7(user, defs, &inited) != 0) {
        fprintf(stderr, "portrait device7 failed\n");
        return 1;
    }
    if (latency_and_zones(user, &inited) != 0) {
        fprintf(stderr, "portrait latency failed\n");
        return 1;
    }
    if (side_steps_and_flush(user, defs, &inited) != 0) {
        fprintf(stderr, "portrait side/flush failed\n");
        return 1;
    }
    if (pause_chip_wakes(user, defs, &inited) != 0) {
        fprintf(stderr, "portrait 20p failed\n");
        return 1;
    }
    if (queue_touch(user, &inited) != 0) {
        fprintf(stderr, "portrait queue failed\n");
        return 1;
    }
    if (held_replaces_tick(user, &inited) != 0) {
        fprintf(stderr, "portrait held tick failed\n");
        return 1;
    }
    if (settings_return(user, defs, &inited) != 0) {
        fprintf(stderr, "portrait settings return failed\n");
        return 1;
    }
    if (settings_interval(user, defs, &inited) != 0) {
        fprintf(stderr, "portrait settings interval failed\n");
        return 1;
    }
    if (long_release(user, &inited) != 0) {
        fprintf(stderr, "portrait long release failed\n");
        return 1;
    }
    if (hold_lift(user, &inited) != 0) {
        fprintf(stderr, "portrait hold lift failed\n");
        return 1;
    }
    if (queue_taps(user, &inited) != 0) {
        fprintf(stderr, "portrait queue taps failed\n");
        return 1;
    }
    if (layout_bounds(user, &inited) != 0) {
        fprintf(stderr, "portrait layout bounds failed\n");
        return 1;
    }

    if (test_live_text() != 0) {
        fprintf(stderr, "live text failed\n");
        g_fail++;
    }
    pf_app_test_set_clock(NULL);
    if (pf_app_test_unhandled() != 0) {
        fprintf(stderr, "unhandled slideshow/settings logs: %d\n",
                pf_app_test_unhandled());
        g_fail++;
    }
    if (g_fail) {
        fprintf(stderr, "asan touch %d failures\n", g_fail);
        return 1;
    }
    if (test_remove_ui() != 0) {
        fprintf(stderr, "remove ui failed\n");
        return 1;
    }
    printf("asan touch ok\n");
    return 0;
}
