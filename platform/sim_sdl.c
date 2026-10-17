#include "lvgl.h"
#include "app.h"

#include <stdio.h>
#include <unistd.h>

int main(void) {
    lv_init();
    if (!lv_sdl_window_create(1280, 800)) {
        fprintf(stderr, "pf1007: SDL window failed\n");
        return 1;
    }
    lv_sdl_mouse_create();
    pf_app_init("out/sim-config");
    for (;;) {
        uint32_t wait;
        pf_app_idle();
        wait = lv_timer_handler();
        usleep(wait ? wait * 1000u : 5000u);
    }
}
