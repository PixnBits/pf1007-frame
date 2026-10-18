#define _POSIX_C_SOURCE 200809L
/* Headless slideshow touches through the frame's service_touch path.
   The fd is a socketpair. Nothing here opens a device node. */
#include "app.h"
#include "touch_svc.h"
#include "prescale.h"

#include "lvgl.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <linux/input.h>

static int g_fail;
static int64_t g_ms = 1000000;
static int g_rd = -1;
static int g_wr = -1;
static int g_id = 1;
static lv_display_t *g_disp;
static uint8_t *g_px;
static int g_portrait;

static int64_t fake_now(void) { return g_ms; }
static uint32_t fake_tick(void) { return (uint32_t)g_ms; }

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        g_fail++; \
    } \
} while (0)

static void ev(unsigned short type, unsigned short code, int value) {
    struct input_event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.code = code;
    e.value = value;
    if (write(g_wr, &e, sizeof e) != (ssize_t)sizeof e) {
        fprintf(stderr, "event write failed\n");
        g_fail++;
    }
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
    const char *stems[] = {"one", "two", "partial", "sample"};
    int i;
    for (i = 0; i < 4; i++) {
        char path[512];
        snprintf(path, sizeof path, "%s/%s.land.jpg", dir, stems[i]);
        unlink(path);
        snprintf(path, sizeof path, "%s/%s.port.jpg", dir, stems[i]);
        unlink(path);
        snprintf(path, sizeof path, "%s/%s.json", dir, stems[i]);
        unlink(path);
    }
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
    (void)area;
    (void)px;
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
    char cfg[] = "/tmp/pf1007-asan-cfg-XXXXXX";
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
    CHECK(strcmp(pf_app_test_live(), "20x-sample-photos-bar") == 0);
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
    char cfg[] = "/tmp/pf1007-asan-left-XXXXXX";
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

int main(void) {
    char user[] = "/tmp/pf1007-asan-user-XXXXXX";
    char defs[] = "/tmp/pf1007-asan-def-XXXXXX";
    char stage[] = "/tmp/pf1007-asan-stage-XXXXXX";
    int sp[2];
    int inited = 0;
    int stride, w = 800, h = 1280;
    size_t sz;

    if (!mkdtemp(user) || !mkdtemp(defs) || !mkdtemp(stage)) return 1;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sp) != 0) return 1;
    g_rd = sp[0];
    g_wr = sp[1];
    if (fcntl(g_rd, F_SETFL, O_NONBLOCK) != 0) return 1;

    lv_init();
    lv_tick_set_cb(fake_tick);
    g_disp = lv_display_create(w, h);
    if (!g_disp) return 1;
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_rotation(g_disp, LV_DISPLAY_ROTATION_270);
    stride = (int)lv_draw_buf_width_to_stride((uint32_t)w, LV_COLOR_FORMAT_XRGB8888);
    sz = (size_t)stride * (size_t)h;
    if (posix_memalign((void **)&g_px, 64, sz) != 0) return 1;
    memset(g_px, 0, sz);
    lv_display_set_buffers(g_disp, g_px, NULL, (uint32_t)sz, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(g_disp, flush_cb);
    pf_touch_svc_init(g_disp);
    pf_app_test_set_clock(fake_now);

    g_portrait = 0;
    if (scenario(user, defs, stage, &inited) != 0) {
        fprintf(stderr, "landscape scenario failed\n");
        return 1;
    }
    if (left_on_samples(user, defs, stage, &inited) != 0) {
        fprintf(stderr, "landscape left tap failed\n");
        return 1;
    }

    g_portrait = 1;
    if (scenario(user, defs, stage, &inited) != 0) {
        fprintf(stderr, "portrait scenario failed\n");
        return 1;
    }
    if (left_on_samples(user, defs, stage, &inited) != 0) {
        fprintf(stderr, "portrait left tap failed\n");
        return 1;
    }

    pf_app_test_set_clock(NULL);
    if (g_fail) {
        fprintf(stderr, "asan touch %d failures\n", g_fail);
        return 1;
    }
    printf("asan touch ok\n");
    return 0;
}
