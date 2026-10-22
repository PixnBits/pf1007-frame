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
#include "dev_hook_ui.h"

#include <stdlib.h>
#include <sys/stat.h>

static int sim_hook_up(void) {
    const char *run = getenv("PF_RUN_DIR");
    if (!run || !run[0]) {
        if (mkdir("out", 0755) != 0 && errno != EEXIST) return -1;
        if (mkdir("out/sim-run", 0700) != 0 && errno != EEXIST) return -1;
        if (setenv("PF_RUN_DIR", "out/sim-run", 1) != 0) return -1;
    }
    /* Same owner, mode 0700, and not-a-symlink check as an explicit run dir.
       A bad existing directory is refused. It is not chmodded into compliance. */
    if (pf_dev_hook_prepare_run() != 0) return -1;
    run = getenv("PF_RUN_DIR");
    return pf_dev_hook_ui_open(run);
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
        pf_dev_hook_ui_pump();
#endif
        wait = pf_poll_bound_ms(pf_loop_wait_ms(lv_next, pf_app_next_ms()));
#ifdef PF_DEV_HOOK
        if (wait > pf_dev_hook_poll_ms()) wait = pf_dev_hook_poll_ms();
#endif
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
