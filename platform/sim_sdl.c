#include "lvgl.h"
#include "app.h"
#include "input.h"
#include "screen_names.h"
#include "trace.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#ifdef PF_DEV_HOOK
#include "dev_hook.h"
#include "dev_input.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>

static int g_hx, g_hy, g_hdown;
static lv_indev_t *g_hook_in;

static void hook_read(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    data->point.x = g_hx;
    data->point.y = g_hy;
    data->state = g_hdown ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static int sim_pixel(int x, int y) {
    g_hx = x;
    g_hy = y;
    g_hdown = 1;
    lv_timer_handler();
    pf_app_idle();
    usleep(350000);
    g_hdown = 0;
    lv_timer_handler();
    pf_app_idle();
    return 0;
}

static void sim_pixel_void(int x, int y) { (void)sim_pixel(x, y); }

static void sim_key(const char *how) {
    pf_power_t pwr;
    pf_pwr_action_t a;
    struct timespec ts;
    int64_t t;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    t = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    pf_power_init(&pwr);
    pf_power_event(&pwr, t, 1);
    if (how && strcmp(how, "long") == 0) {
        t += 1500;
        a = pf_power_tick(&pwr, t);
        if (a == PF_PWR_LONG) pf_app_power(2);
        t += 50;
        pf_power_event(&pwr, t, 0);
    } else {
        t += 200;
        a = pf_power_event(&pwr, t, 0);
        if (a == PF_PWR_SHORT) pf_app_power(1);
    }
}

static int sim_hook_up(void) {
    const char *run = getenv("PF_RUN_DIR");
    if (!run || !run[0]) {
        if (mkdir("out", 0755) != 0 && errno != EEXIST) return -1;
        if (mkdir("out/sim-run", 0700) != 0 && errno != EEXIST) return -1;
        if (setenv("PF_RUN_DIR", "out/sim-run", 1) != 0) return -1;
        run = "out/sim-run";
    }
    g_hook_in = lv_indev_create();
    if (!g_hook_in) return -1;
    lv_indev_set_type(g_hook_in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(g_hook_in, hook_read);
    pf_dev_input_set_pixel(sim_pixel);
    pf_dev_hook_set_tap(sim_pixel_void);
    pf_dev_hook_set_text(pf_dev_input_text);
    pf_dev_hook_set_key(sim_key);
    pf_dev_hook_set_screen(pf_app_test_screen);
    return pf_dev_hook_start(run);
}
#endif

/* No ready-file contract in the simulator. Wipe, then leave. */
static void on_quit(int sig) {
    (void)sig;
    pf_app_wipe_secrets();
    _exit(0);
}

static int poll_ms(uint32_t wait) {
    return (int)pf_poll_bound_ms(wait);
}

int main(int argc, char **argv) {
    pf_cli_t cli;
    const char *config = "out/sim-config";
    uint32_t lv_next = 0;

    if (pf_cli_parse(argc, argv, &cli) != 0) {
        fprintf(stderr, "pf1007: %s\n", cli.error ? cli.error : "bad arguments");
        return 1;
    }
    if (cli.list) {
        pf_screen_list_print();
        return 0;
    }
    if (cli.config_dir) config = cli.config_dir;

    lv_init();
    pf_trace_init();
    if (!lv_sdl_window_create(1280, 800)) {
        fprintf(stderr, "pf1007: SDL window failed\n");
        return 1;
    }
    lv_sdl_mouse_create();
    pf_app_init(config, cli.photo_dir);
#ifdef PF_DEV_HOOK
    if (sim_hook_up() != 0) {
        fprintf(stderr, "pf1007: dev hook failed\n");
        return 1;
    }
#endif
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_quit;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGTERM, &sa, NULL);
    }
    if (cli.screen) pf_app_jump(cli.screen);
    else pf_app_start();
    for (;;) {
        uint32_t wait;
        int wake, watch, wpa, mon, nfd = 0;
        struct pollfd fds[4];
        lv_next = lv_timer_handler();
        pf_app_idle();
#ifdef PF_DEV_HOOK
        pf_dev_hook_pump();
#endif
        wait = pf_poll_bound_ms(pf_loop_wait_ms(lv_next, pf_app_next_ms()));
        wake = pf_app_wake_fd();
        watch = pf_app_watch_fd();
        wpa = pf_app_wpa_fd();
        mon = pf_app_wpa_mon_fd();
        if (wake >= 0) {
            fds[nfd].fd = wake;
            fds[nfd].events = POLLIN;
            fds[nfd].revents = 0;
            nfd++;
        }
        if (watch >= 0) {
            fds[nfd].fd = watch;
            fds[nfd].events = POLLIN;
            fds[nfd].revents = 0;
            nfd++;
        }
        if (wpa >= 0) {
            fds[nfd].fd = wpa;
            fds[nfd].events = POLLIN;
            fds[nfd].revents = 0;
            nfd++;
        }
        if (mon >= 0 && mon != wpa) {
            fds[nfd].fd = mon;
            fds[nfd].events = POLLIN;
            fds[nfd].revents = 0;
            nfd++;
        }
        if (nfd > 0) {
            if (poll(fds, (nfds_t)nfd, poll_ms(wait)) > 0) {
                int i;
                for (i = 0; i < nfd; i++) {
                    if (!(fds[i].revents & (POLLIN | POLLERR | POLLHUP))) continue;
                    if (fds[i].fd == wake) pf_app_wake_drain();
                    if (fds[i].fd == watch) pf_app_watch_drain();
                    if (fds[i].fd == wpa || fds[i].fd == mon) pf_app_wpa_drain();
                }
            }
        } else if (wait > 0) {
            usleep(wait * 1000u);
        }
    }
}
