#include "lvgl.h"
#include "app.h"
#include "input.h"
#include "backlight.h"
#include "screen_names.h"
#include "fb_present.h"
#include "touch_svc.h"
#include "trace.h"
#include "render.h"
#include "ready.h"
#include "supervise.h"
#include "single.h"
#include "config.h"
#include "src/net/timesync.h"
#include "src/sources/synology.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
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

#ifdef PF_DEV_HOOK
#include "dev_hook.h"
#include "dev_hook_ui.h"
#endif

#ifdef PF_TEST
#include "fbdev_test.h"
static int g_fb_opens;
static int g_input_opens;
/* Volatile so a test build keeps every later call. The value stays 1. */
static volatile int g_block_dev = 1;

void pf_fbdev_test_reset(void) {
    g_fb_opens = 0;
    g_input_opens = 0;
}

int pf_fbdev_test_fb_opens(void) { return g_fb_opens; }
int pf_fbdev_test_input_opens(void) { return g_input_opens; }

static int block_fb(void) {
    g_fb_opens++;
    return g_block_dev != 0;
}

static int block_input(void) {
    g_input_opens++;
    return g_block_dev != 0;
}
#endif

static lv_display_t *g_disp;
static uint8_t *g_fb;
static int g_fb_w, g_fb_h, g_fb_stride;
static volatile sig_atomic_t g_quit;
static int g_own_flush;

static void on_quit(int sig) {
    (void)sig;
    /* Volatile stores only. The flag lets the loop join and unlink, then _exit.
       _exit here would skip the ready file and the heartbeat file. */
    pf_app_wipe_secrets();
    g_quit = 1;
}

/* Second mapping of the fb the driver already opened. Tests never call this.
   Stock PARTIAL flush would also rotate the rect; this is the path the
   present test checks, so the device and the test share one blit. */
static int map_fb(void) {
#ifdef PF_TEST
    if (block_fb()) return -1;
#endif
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
    /* Off is one branch: no clock, no format. On, duration includes the copy.
       A bare slideshow copies the panel buffer. Chrome still rotates its rect. */
    const uint8_t *panel = NULL;
    int panel_stride = 0;
    int panel_copy = 0;
    int rotated = 0;
    if (pf_render_panel_copy()) {
        panel = pf_app_panel(&panel_stride);
        panel_copy = panel != NULL;
    }
    if (__builtin_expect(pf_trace_on, 0)) {
        int64_t t0 = pf_trace_now_ns();
        if (g_fb && area && px)
            pf_present_frame(disp, area, px, g_fb, g_fb_w, g_fb_h, g_fb_stride,
                             panel, panel_stride, panel_copy);
        if (!panel_copy && disp && lv_display_get_rotation(disp) != LV_DISPLAY_ROTATION_0)
            rotated = 1;
        if (area)
            pf_trace_flush(pf_trace_now_ns() - t0, area->x1, area->y1,
                           area->x2 - area->x1 + 1, area->y2 - area->y1 + 1, rotated);
    } else if (g_fb && area && px) {
        pf_present_frame(disp, area, px, g_fb, g_fb_w, g_fb_h, g_fb_stride,
                         panel, panel_stride, panel_copy);
    }
    lv_display_flush_ready(disp);
    /* After the pixels. B0/B1/B2 stay quiet; the first later frame writes once. */
    pf_ready_on_present(pf_app_past_splash());
}

static uint32_t tick_cb(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000));
}

static int64_t clock_ms(clockid_t clk) {
    struct timespec ts;
    clock_gettime(clk, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int64_t now_ms(void) { return clock_ms(CLOCK_MONOTONIC); }

static int open_named(const char *want) {
#ifdef PF_TEST
    if (block_input()) return -1;
#endif
    char path[256];
    if (pf_input_scan_dir("/dev/input", want, pf_evdev_read_name, NULL, path, sizeof path) != 0) {
        fprintf(stderr, "pf1007: input %s not found\n", want);
        return -1;
    }
    return open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
}

/* One log line lives at the exit. This open stays quiet. */
static int open_touch_fd(void) {
#ifdef PF_TEST
    if (block_input()) return -1;
#endif
    char path[256];
    int fd;
    if (pf_input_scan_dir("/dev/input", "silead_ts", pf_evdev_read_name, NULL, path, sizeof path) != 0)
        return -1;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd >= 0) pf_touch_svc_seed(fd, NULL);
    return fd;
}

static int fail_line(int code) {
    fprintf(stderr, "%s\n", pf_exit_line(code));
    return code;
}

static int poll_ms(uint32_t wait) {
    /* Never -1. A capped wait still returns on SIGTERM because SA_RESTART is off. */
    return (int)pf_poll_bound_ms(wait);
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

#ifdef PF_TEST
int pf_fbdev_main(int argc, char **argv)
#else
int main(int argc, char **argv)
#endif
{
    pf_cli_t cli;
    const char *config = NULL;
    lv_display_t *disp;
    int pfd;
    int tfd = -1;
    int timerfd;
    pf_power_t power;
    pf_backlight_t *bl;
    uint32_t lv_next = 0;

    if (pf_cli_parse(argc, argv, &cli) != 0) {
        fprintf(stderr, "pf1007: %s\n", cli.error ? cli.error : "bad arguments");
        return PF_EXIT_USAGE;
    }
    if (cli.list) {
        pf_screen_list_print();
        return PF_EXIT_OK;
    }
    /* Fixed path /run/pf1007/ui.lock, before the dev hook, fb, and input.
       A refusal must not open a device. The path ignores PF_RUN_DIR. */
    {
        int locked = pf_single_acquire();
        if (locked != 0) return locked;
    }
#ifdef PF_DEV_HOOK
    if (pf_dev_hook_ui_prepare() != 0) {
        fprintf(stderr, "pf1007: dev hook failed\n");
        return PF_EXIT_FATAL;
    }
#endif
    /* --screen is a dev pin. It must not publish ready. */
    if (cli.screen) pf_ready_set_dev_only(1);
    config = cli.config_dir;
    if (config) pf_config_set_dir(config);
    if (pf_startup_status(pf_config_readable(), 1, 1, 1) != 0)
        return fail_line(PF_EXIT_CONFIG);

    lv_init();
    pf_trace_init();
    lv_tick_set_cb(tick_cb);
    disp = NULL;
    if (pf_fault_get() != PF_FAULT_DISPLAY) disp = lv_linux_fbdev_create();
    if (pf_startup_status(1, disp != NULL, 1, 1) != 0) return fail_line(PF_EXIT_DISPLAY);
    /* Splash already drew B0. Unblanking here would flash an empty frame. */
    lv_linux_fbdev_set_skip_unblank(disp, true);
#ifdef PF_TEST
    if (block_fb()) return fail_line(PF_EXIT_DISPLAY);
#endif
    if (lv_linux_fbdev_set_file(disp, "/dev/fb0") != LV_RESULT_OK) return fail_line(PF_EXIT_DISPLAY);
    /* Drop a ready file left by a crash before this process presents. */
    pf_ready_on_exit();
    /* Physical fb is 800x1280. ROTATION_270 matches SPEC §4.2 R0:
       panel(px,py) -> logical(lx=py, ly=799-px). ROTATION_90 does not. */
    lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_270);
    if (map_fb() == 0) {
        lv_display_set_flush_cb(disp, frame_flush);
        g_own_flush = 1;
    } else {
        fprintf(stderr, "pf1007: framebuffer map failed; stock flush kept\n");
    }
    g_disp = disp;
    pf_touch_svc_init(disp);

    /* The kernel omits ABS values that still equal the device's current
       value. After a restart the first event can drop X or Y, and a zeroed
       slot would read that axis as 0. Seed from this same read-only fd. */
    tfd = -1;
    if (pf_fault_get() != PF_FAULT_TOUCH) tfd = open_touch_fd();
    if (pf_startup_status(1, 1, tfd >= 0, 1) != 0) return fail_line(PF_EXIT_TOUCH);

    pfd = open_named("axp20x-pek");
    pf_power_init(&power);
    pf_app_init(config, cli.photo_dir);
#ifdef PF_DEV_HOOK
    /* Boot reads setup_done. A seed applied after boot_begin never reaches 01. */
    pf_dev_hook_apply_env_seed();
#endif
    bl = pf_backlight_sysfs(NULL);
    if (!bl) fprintf(stderr, "pf1007: backlight unavailable\n");
    pf_app_set_backlight(bl);
    {
        struct sigaction sa;
        char photo[512];
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_quit;
        sigemptyset(&sa.sa_mask);
        /* No SA_RESTART: poll returns so the loop can unlink the ready file
           and join the fetcher. */
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGINT, &sa, NULL);
        if (pf_config_resolve_photo_dir(cli.photo_dir, photo, sizeof photo) != 0)
            snprintf(photo, sizeof photo, "%s", pf_photo_dir_default());
        /* CAP_SYS_TIME on the helper applies only when this process is not root.
           The clock runner is the same rule and does not need a photo source. */
        if (!pf_synology_fetcher_allowed(getuid()))
            fprintf(stderr, "pf1007: ui is uid 0; fetcher not started\n");
        else
            pf_synology_service_start(pf_config_dir(), photo);
        if (!pf_timesync_allowed(getuid()))
            fprintf(stderr, "pf1007: ui is uid 0; clock sync not started\n");
        else
            pf_timesync_service_start(pf_config_dir());
    }
    if (cli.screen) pf_app_jump(cli.screen);
    else {
        /* B0 is the first flush. Then seed contacts that are already down, then load. */
        pf_app_boot_begin();
        if (tfd >= 0) pf_touch_svc_fd(tfd, now_ms());
        pf_app_boot_finish();
    }
    /* Stock flush has no hook. The handoff present already ran inside boot. */
    if (!g_own_flush) pf_ready_on_present(pf_app_past_splash());
    timerfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    {
        pf_supervise_t *sup = pf_supervise_new();
        int exit_code = PF_EXIT_OK;
        if (pf_startup_status(1, 1, 1, 1) != 0) {
            pf_app_shutdown();
            pf_synology_service_stop();
            pf_timesync_service_stop();
            pf_supervise_free(sup);
            return fail_line(PF_EXIT_FATAL);
        }
        pf_supervise_clear_files();
        if (!sup || pf_supervise_start(sup) != 0) {
            pf_app_shutdown();
            pf_synology_service_stop();
            pf_timesync_service_stop();
            pf_supervise_free(sup);
            return fail_line(PF_EXIT_FATAL);
        }
#ifdef PF_DEV_HOOK
        if (pf_dev_hook_ui_open_prepared() != 0) {
            fprintf(stderr, "pf1007: dev hook failed\n");
            pf_app_shutdown();
            pf_synology_service_stop();
            pf_timesync_service_stop();
            pf_supervise_shutdown(sup);
            pf_supervise_free(sup);
            return PF_EXIT_FATAL;
        }
#endif

    while (!g_quit && exit_code == PF_EXIT_OK) {
        uint32_t extra = pf_loop_wait_ms(pf_app_next_ms(), pf_power_next_ms(&power, now_ms()));
        uint32_t wait = pf_poll_bound_ms(pf_loop_wait_ms(lv_next, extra));
#ifdef PF_DEV_HOOK
        if (wait > pf_dev_hook_poll_ms()) wait = pf_dev_hook_poll_ms();
#endif
        struct pollfd fds[7];
        int np = 0;
        int ix_touch = -1, ix_power = -1, ix_timer = -1, ix_wake = -1, ix_watch = -1;
        int ix_wpa = -1, ix_mon = -1;
        int wake = pf_app_wake_fd();
        int watch = pf_app_watch_fd();
        int wpa = pf_app_wpa_fd();
        int mon = pf_app_wpa_mon_fd();
        pf_pwr_action_t a;
        pf_ready_set_servicing(1);
        pf_ready_on_present(pf_app_past_splash());
        pf_supervise_pump(sup, now_ms(), clock_ms(CLOCK_BOOTTIME), pf_ready_is_up());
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
        if (wpa >= 0) {
            ix_wpa = np;
            fds[np].fd = wpa;
            fds[np].events = POLLIN;
            fds[np].revents = 0;
            np++;
        }
        if (mon >= 0 && mon != wpa) {
            ix_mon = np;
            fds[np].fd = mon;
            fds[np].events = POLLIN;
            fds[np].revents = 0;
            np++;
        }
        if (np == 0) {
            if (wait > 0) usleep(wait * 1000u);
        } else {
            poll(fds, (nfds_t)np, poll_ms(wait));
        }
        if (g_quit) break;
        if (ix_touch >= 0 && (fds[ix_touch].revents & (POLLIN | POLLERR | POLLHUP))) {
            if (pf_touch_svc_fd(tfd, now_ms()) != 0) {
                close(tfd);
                tfd = open_touch_fd();
                if (tfd < 0) {
                    exit_code = fail_line(PF_EXIT_TOUCH);
                    break;
                }
            }
        }
        if (ix_power >= 0 && (fds[ix_power].revents & (POLLIN | POLLERR | POLLHUP))) {
            struct input_event ev;
            while (read(pfd, &ev, sizeof ev) == (ssize_t)sizeof ev) {
                int64_t t = now_ms();
                int64_t sec, usec, ms;
                if (ev.type != EV_KEY || ev.code != KEY_POWER) continue;
                /* Kernel time, so a hold that completed while the loop was
                   busy is still 1500 ms when the events are read.
                   _TIME_BITS=64 on armhf names the stamp __sec/__usec.
                   input_event_sec is time.tv_sec where that field exists. */
#ifdef input_event_sec
                sec = (int64_t)ev.input_event_sec;
                usec = (int64_t)ev.input_event_usec;
#else
                sec = (int64_t)ev.time.tv_sec;
                usec = (int64_t)ev.time.tv_usec;
#endif
                if (sec > 0 || usec > 0) {
                    ms = sec * 1000 + usec / 1000;
                    if (ms > 0) t = ms;
                }
                if (ev.value == 1) a = pf_power_event(&power, t, 1);
                else if (ev.value == 0) a = pf_power_event(&power, t, 0);
                else a = pf_power_tick(&power, t);
                if (a == PF_PWR_SHORT) pf_app_power(1);
                else if (a == PF_PWR_LONG) pf_app_power(2);
            }
        }
        if (ix_timer >= 0 && (fds[ix_timer].revents & POLLIN)) drain_u64(timerfd);
        if (ix_wake >= 0 && (fds[ix_wake].revents & POLLIN)) pf_app_wake_drain();
        if (ix_watch >= 0 && (fds[ix_watch].revents & POLLIN)) pf_app_watch_drain();
        if ((ix_wpa >= 0 && (fds[ix_wpa].revents & (POLLIN | POLLERR | POLLHUP))) ||
            (ix_mon >= 0 && (fds[ix_mon].revents & (POLLIN | POLLERR | POLLHUP))))
            pf_app_wpa_drain();
        a = pf_power_tick(&power, now_ms());
        if (a == PF_PWR_LONG) pf_app_power(2);
#ifdef PF_DEV_HOOK
        pf_dev_hook_ui_pump();
#endif
        lv_next = lv_timer_handler();
        pf_app_idle();
        pf_ready_on_present(pf_app_past_splash());
        pf_supervise_pump(sup, now_ms(), clock_ms(CLOCK_BOOTTIME), pf_ready_is_up());
    }
    pf_supervise_request_stop(sup);
    pf_app_shutdown();
    pf_synology_service_stop();
    pf_timesync_service_stop();
    pf_supervise_shutdown(sup);
    pf_supervise_free(sup);
#ifdef PF_DEV_HOOK
    pf_dev_hook_ui_close();
#endif
    pf_ready_on_exit();
    if (g_quit) _exit(PF_EXIT_OK);
    return exit_code;
    }
}
