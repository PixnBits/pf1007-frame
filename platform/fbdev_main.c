#define _POSIX_C_SOURCE 200809L
#include "lvgl.h"
#include "app.h"
#include "input.h"
#include "mt.h"
#include "backlight.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <linux/input.h>

static lv_display_t *g_disp;
static int g_px, g_py, g_pressed;
static pf_mt_state_t g_mt, g_mt_prev;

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
}

int main(int argc, char **argv) {
    const char *config = NULL;
    lv_display_t *disp;
    lv_indev_t *touch;
    int pfd;
    int tfd = -1;
    pf_power_t power;
    pf_backlight_t *bl;
    int i;
    char path[256];

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--config-dir") == 0 && i + 1 < argc) config = argv[++i];
    }

    lv_init();
    lv_tick_set_cb(tick_cb);
    disp = lv_linux_fbdev_create();
    if (!disp || lv_linux_fbdev_set_file(disp, "/dev/fb0") != LV_RESULT_OK) {
        fprintf(stderr, "pf1007: /dev/fb0 unavailable\n");
        return 1;
    }
    /* Physical fb is 800x1280. ROTATION_270 matches SPEC §4.2 R0:
       panel(px,py) -> logical(lx=py, ly=799-px). ROTATION_90 does not. */
    lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_270);
    g_disp = disp;

    touch = lv_indev_create();
    if (touch) {
        lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(touch, pointer_read);
        lv_indev_set_display(touch, disp);
    }
    pf_mt_init(&g_mt);
    pf_mt_init(&g_mt_prev);
    if (pf_input_scan_dir("/dev/input", "silead_ts", pf_evdev_read_name, NULL, path, sizeof path) == 0)
        tfd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    else
        fprintf(stderr, "pf1007: silead_ts not found\n");

    pfd = open_named("axp20x-pek");
    pf_power_init(&power);
    pf_app_init(config);
    bl = pf_backlight_sysfs(NULL);
    if (!bl) fprintf(stderr, "pf1007: backlight unavailable\n");
    pf_app_set_backlight(bl);

    for (;;) {
        if (pfd >= 0) {
            struct input_event ev;
            while (read(pfd, &ev, sizeof ev) == (ssize_t)sizeof ev) {
                pf_pwr_action_t a;
                if (ev.type != EV_KEY || ev.code != KEY_POWER) continue;
                if (ev.value == 1) a = pf_power_event(&power, now_ms(), 1);
                else if (ev.value == 0) a = pf_power_event(&power, now_ms(), 0);
                else a = pf_power_tick(&power, now_ms());
                if (a == PF_PWR_SHORT) pf_app_power(1);
                else if (a == PF_PWR_LONG) pf_app_power(2);
            }
        }
        {
            pf_pwr_action_t a = pf_power_tick(&power, now_ms());
            if (a == PF_PWR_LONG) pf_app_power(2);
        }
        if (tfd >= 0) service_touch(tfd);
        pf_app_idle();
        lv_timer_handler();
        usleep(5000);
    }
}
