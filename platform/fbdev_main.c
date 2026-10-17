#define _POSIX_C_SOURCE 200809L
#include "lvgl.h"
#include "app.h"
#include "input.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <linux/input.h>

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

int main(int argc, char **argv) {
    const char *config = NULL;
    lv_display_t *disp;
    lv_indev_t *touch;
    int pfd;
    pf_power_t power;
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

    touch = NULL;
    if (pf_input_scan_dir("/dev/input", "silead_ts", pf_evdev_read_name, NULL, path, sizeof path) == 0) {
        touch = lv_evdev_create(LV_INDEV_TYPE_POINTER, path);
        if (touch) lv_evdev_set_calibration(touch, 0, 0, 639, 959);
    } else {
        fprintf(stderr, "pf1007: silead_ts not found\n");
    }
    (void)touch;

    pfd = open_named("axp20x-pek");
    pf_power_init(&power);
    pf_app_init(config);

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
        pf_app_idle();
        lv_timer_handler();
        usleep(5000);
    }
}
