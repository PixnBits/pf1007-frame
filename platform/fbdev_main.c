#include "lvgl.h"
#include "app.h"
#include "input.h"
#include "mt.h"
#include "backlight.h"
#include "screen_names.h"
#include "fb_present.h"

#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <linux/fb.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/timerfd.h>

static lv_display_t *g_disp;
static lv_indev_t *g_touch;
static int g_px, g_py, g_pressed;
static pf_mt_state_t g_mt, g_mt_prev;
static uint8_t *g_fb;
static int g_fb_w, g_fb_h, g_fb_stride;

/* Second mapping of the fb the driver already opened. Tests never call this.
   Stock PARTIAL flush would also rotate the rect; this is the path the
   present test checks, so the device and the test share one blit. */
static int map_fb(void) {
    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    void *p;
    if (fd < 0) return -1;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) < 0 || ioctl(fd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        close(fd);
        return -1;
    }
    g_fb_w = (int)vinfo.xres;
    g_fb_h = (int)vinfo.yres;
    g_fb_stride = (int)finfo.line_length;
    if (g_fb_w < 1 || g_fb_h < 1 || g_fb_stride < 4 || finfo.smem_len < (size_t)g_fb_stride) {
        close(fd);
        return -1;
    }
    p = mmap(NULL, finfo.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return -1;
    g_fb = (uint8_t *)p;
    return 0;
}

static void frame_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
    if (g_fb && area && px)
        pf_present_area(disp, area, px, g_fb, g_fb_w, g_fb_h, g_fb_stride);
    lv_display_flush_ready(disp);
}

static void pointer_read(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    data->point.x = g_px;
    data->point.y = g_py;
    data->state = g_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void map_panel(int rx, int ry, int *px, int *py) {
    int hor = g_disp ? lv_display_get_horizontal_resolution(g_disp) : 800;
    int ver = g_disp ? lv_display_get_vertical_resolution(g_disp) : 1280;
    if (hor < 2) hor = 800;
    if (ver < 2) ver = 1280;
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    *px = rx * (hor - 1) / 639;
    *py = ry * (ver - 1) / 959;
    if (*px > hor - 1) *px = hor - 1;
    if (*py > ver - 1) *py = ver - 1;
}

static uint32_t tick_cb(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000));
}

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int open_named(const char *want) {
    char path[256];
    if (pf_input_scan_dir("/dev/input", want, pf_evdev_read_name, NULL, path, sizeof path) != 0) {
        fprintf(stderr, "pf1007: input %s not found\n", want);
        return -1;
    }
    return open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
}

static int poll_ms(uint32_t wait) {
    if (wait == UINT32_MAX) return -1;
    if (wait > (uint32_t)2147483647) return 2147483647;
    return (int)wait;
}

static void arm_timerfd(int fd, uint32_t wait) {
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    if (fd < 0) return;
    if (wait > 0 && wait != UINT32_MAX) {
        its.it_value.tv_sec = (time_t)(wait / 1000u);
        its.it_value.tv_nsec = (long)(wait % 1000u) * 1000000L;
    }
    timerfd_settime(fd, 0, &its, NULL);
}

static void drain_u64(int fd) {
    uint64_t v;
    if (fd < 0) return;
    while (read(fd, &v, sizeof v) == (ssize_t)sizeof v) {
    }
}

static void service_touch(int fd) {
    struct input_event ev;
    while (read(fd, &ev, sizeof ev) == (ssize_t)sizeof ev) {
        if (!pf_mt_feed(&g_mt, &ev, 1)) continue;
        {
            pf_mt_edge_t edges[8];
            int n = pf_mt_edges(&g_mt_prev, &g_mt, edges, 8);
            int i, lx = 0, ly = 0;
            g_mt_prev = g_mt;
            for (i = 0; i < n; i++) {
                int x, y;
                pf_touch_raw_to_logical(PF_ROT_R0, edges[i].x, edges[i].y, &x, &y);
                edges[i].x = x;
                edges[i].y = y;
            }
            g_pressed = 0;
            if (g_mt.primary >= 0) {
                int rx = g_mt.slot[g_mt.primary].x;
                int ry = g_mt.slot[g_mt.primary].y;
                map_panel(rx, ry, &g_px, &g_py);
                g_pressed = 1;
                pf_touch_raw_to_logical(PF_ROT_R0, rx, ry, &lx, &ly);
            }
            pf_app_mt_frame(now_ms(), edges, n, g_mt.n_down, g_pressed, lx, ly);
        }
    }
    /* Gestures use the evdev edges above. This read is only so a press
       reaches LVGL widgets without a 33 ms poll. */
    if (g_touch) lv_indev_read(g_touch);
}

int main(int argc, char **argv) {
    pf_cli_t cli;
    const char *config = NULL;
    lv_display_t *disp;
    lv_indev_t *touch;
    int pfd;
    int tfd = -1;
    int timerfd;
    pf_power_t power;
    pf_backlight_t *bl;
    char path[256];
    uint32_t lv_next = 0;

    if (pf_cli_parse(argc, argv, &cli) != 0) {
        fprintf(stderr, "pf1007: %s\n", cli.error ? cli.error : "bad arguments");
        return 1;
    }
    if (cli.list) {
        pf_screen_list_print();
        return 0;
    }
    config = cli.config_dir;

    lv_init();
    lv_tick_set_cb(tick_cb);
    disp = lv_linux_fbdev_create();
    if (!disp) {
        fprintf(stderr, "pf1007: /dev/fb0 unavailable\n");
        return 1;
    }
    /* Splash already drew B0. Unblanking here would flash an empty frame. */
    lv_linux_fbdev_set_skip_unblank(disp, true);
    if (lv_linux_fbdev_set_file(disp, "/dev/fb0") != LV_RESULT_OK) {
        fprintf(stderr, "pf1007: /dev/fb0 unavailable\n");
        return 1;
    }
    /* Physical fb is 800x1280. ROTATION_270 matches SPEC §4.2 R0:
       panel(px,py) -> logical(lx=py, ly=799-px). ROTATION_90 does not. */
    lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_270);
    if (map_fb() == 0)
        lv_display_set_flush_cb(disp, frame_flush);
    else
        fprintf(stderr, "pf1007: framebuffer map failed; stock flush kept\n");
    g_disp = disp;

    touch = lv_indev_create();
    if (touch) {
        lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(touch, pointer_read);
        lv_indev_set_display(touch, disp);
        /* TIMER mode runs the pointer every LV_DEF_REFR_PERIOD (33 ms) and
           wakes the frame between slideshow changes. EVENT mode stays paused
           until a touch read, then only while a finger is down. */
        lv_indev_set_mode(touch, LV_INDEV_MODE_EVENT);
        g_touch = touch;
    }
    pf_mt_init(&g_mt);
    pf_mt_init(&g_mt_prev);
    if (pf_input_scan_dir("/dev/input", "silead_ts", pf_evdev_read_name, NULL, path, sizeof path) == 0)
        tfd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    else
        fprintf(stderr, "pf1007: silead_ts not found\n");

    pfd = open_named("axp20x-pek");
    pf_power_init(&power);
    pf_app_init(config, cli.photo_dir);
    bl = pf_backlight_sysfs(NULL);
    if (!bl) fprintf(stderr, "pf1007: backlight unavailable\n");
    pf_app_set_backlight(bl);
    if (cli.screen) pf_app_jump(cli.screen);
    else {
        /* B0 is the first flush. Then seed contacts that are already down, then load. */
        pf_app_boot_begin();
        if (tfd >= 0) service_touch(tfd);
        pf_app_boot_finish();
    }
    timerfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);

    for (;;) {
        uint32_t extra = pf_loop_wait_ms(pf_app_next_ms(), pf_power_next_ms(&power, now_ms()));
        uint32_t wait = pf_loop_wait_ms(lv_next, extra);
        struct pollfd fds[5];
        int np = 0;
        int ix_touch = -1, ix_power = -1, ix_timer = -1, ix_wake = -1, ix_watch = -1;
        int wake = pf_app_wake_fd();
        int watch = pf_app_watch_fd();
        pf_pwr_action_t a;
        arm_timerfd(timerfd, wait);
        if (tfd >= 0) {
            ix_touch = np;
            fds[np].fd = tfd;
            fds[np].events = POLLIN;
            fds[np].revents = 0;
            np++;
        }
        if (pfd >= 0) {
            ix_power = np;
            fds[np].fd = pfd;
            fds[np].events = POLLIN;
            fds[np].revents = 0;
            np++;
        }
        if (timerfd >= 0) {
            ix_timer = np;
            fds[np].fd = timerfd;
            fds[np].events = POLLIN;
            fds[np].revents = 0;
            np++;
        }
        if (wake >= 0) {
            ix_wake = np;
            fds[np].fd = wake;
            fds[np].events = POLLIN;
            fds[np].revents = 0;
            np++;
        }
        if (watch >= 0) {
            ix_watch = np;
            fds[np].fd = watch;
            fds[np].events = POLLIN;
            fds[np].revents = 0;
            np++;
        }
        if (np == 0) {
            if (wait == UINT32_MAX) usleep(1000000);
            else if (wait > 0) usleep(wait * 1000u);
        } else {
            poll(fds, (nfds_t)np, poll_ms(wait));
        }
        if (ix_touch >= 0 && (fds[ix_touch].revents & (POLLIN | POLLERR | POLLHUP)))
            service_touch(tfd);
        if (ix_power >= 0 && (fds[ix_power].revents & (POLLIN | POLLERR | POLLHUP))) {
            struct input_event ev;
            while (read(pfd, &ev, sizeof ev) == (ssize_t)sizeof ev) {
                if (ev.type != EV_KEY || ev.code != KEY_POWER) continue;
                if (ev.value == 1) a = pf_power_event(&power, now_ms(), 1);
                else if (ev.value == 0) a = pf_power_event(&power, now_ms(), 0);
                else a = pf_power_tick(&power, now_ms());
                if (a == PF_PWR_SHORT) pf_app_power(1);
                else if (a == PF_PWR_LONG) pf_app_power(2);
            }
        }
        if (ix_timer >= 0 && (fds[ix_timer].revents & POLLIN)) drain_u64(timerfd);
        if (ix_wake >= 0 && (fds[ix_wake].revents & POLLIN)) pf_app_wake_drain();
        if (ix_watch >= 0 && (fds[ix_watch].revents & POLLIN)) pf_app_watch_drain();
        a = pf_power_tick(&power, now_ms());
        if (a == PF_PWR_LONG) pf_app_power(2);
        lv_next = lv_timer_handler();
        pf_app_idle();
    }
}
