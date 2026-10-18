#include "lvgl.h"
#include "app.h"
#include "input.h"
#include "screen_names.h"

#include <poll.h>
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>

static int poll_ms(uint32_t wait) {
    if (wait == UINT32_MAX) return -1;
    if (wait > (uint32_t)2147483647) return 2147483647;
    return (int)wait;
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
    if (!lv_sdl_window_create(1280, 800)) {
        fprintf(stderr, "pf1007: SDL window failed\n");
        return 1;
    }
    lv_sdl_mouse_create();
    pf_app_init(config, cli.photo_dir);
    if (cli.screen) pf_app_jump(cli.screen);
    else pf_app_start();
    for (;;) {
        uint32_t wait;
        int wake;
        struct pollfd fds;
        lv_next = lv_timer_handler();
        pf_app_idle();
        wait = pf_loop_wait_ms(lv_next, pf_app_next_ms());
        wake = pf_app_wake_fd();
        if (wake >= 0) {
            fds.fd = wake;
            fds.events = POLLIN;
            fds.revents = 0;
            if (poll(&fds, 1, poll_ms(wait)) > 0 && (fds.revents & POLLIN))
                pf_app_wake_drain();
        } else if (wait > 0 && wait != UINT32_MAX) {
            usleep(wait * 1000u);
        }
    }
}
