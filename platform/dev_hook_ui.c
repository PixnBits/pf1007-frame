#ifndef PF_DEV_HOOK
#error "platform/dev_hook_ui.c is dev-build only (-DPF_DEV_HOOK). It is not part of make frame."
#endif

#include "dev_hook_ui.h"

#include "app.h"
#include "dev_hook.h"
#include "dev_input.h"
#include "input.h"
#include "lvgl.h"

#include <stdlib.h>
#include <string.h>

static int g_hx, g_hy, g_hdown;
static lv_indev_t *g_hook_in;

static void hook_read(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    data->point.x = g_hx;
    data->point.y = g_hy;
    data->state = g_hdown ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

/* tap x y is a layout point of the current orientation (1280x800 landscape,
   800x1280 portrait), not a raw panel pixel. Landscape rotation 270 stores
   pf_lvgl_rot270_pixel. Portrait (rotation 0) stores the point as given. */
static void hook_point(int x, int y) {
    int portrait = pf_app_touch_portrait();
    int rot270 = 0;
    int hor = 800;
    lv_display_t *disp = lv_display_get_default();
    /* Same transform on the frame and on a host display that is rotated 270.
       A rotation-0 window (the simulator) stores the layout point as given. */
    if (disp && lv_display_get_rotation(disp) == LV_DISPLAY_ROTATION_270) rot270 = 1;
    if (disp) hor = (int)lv_display_get_original_horizontal_resolution(disp);
    pf_hook_layout_point(x, y, portrait, rot270, hor, &g_hx, &g_hy);
}

/* Layout point, same as a finger: gesture first, then the LVGL read.
   20x has no zone widget, so an LVGL click alone never opens the bar. */
static void hook_contact(int x, int y, int down) {
    pf_mt_edge_t edge;
    edge.id = 0;
    edge.x = x;
    edge.y = y;
    edge.down = down ? 1 : 0;
    pf_app_mt_frame(pf_app_now_ms(), &edge, 1, down ? 1 : 0, down ? 1 : 0, x, y);
}

static int hook_pixel(int x, int y) {
    hook_point(x, y);
    g_hdown = 1;
    hook_contact(x, y, 1);
    if (g_hook_in) lv_indev_read(g_hook_in);
    lv_timer_handler();
    pf_app_idle();
    g_hdown = 0;
    hook_contact(x, y, 0);
    if (g_hook_in) lv_indev_read(g_hook_in);
    lv_timer_handler();
    pf_app_idle();
    return 0;
}

static void hook_pixel_void(int x, int y) { (void)hook_pixel(x, y); }

static void hook_hold(int n, const int *xs, const int *ys, int down, int64_t now_ms) {
    pf_mt_edge_t edges[2];
    int i;
    if (n > 2) n = 2;
    if (n < 1 || !xs || !ys) return;
    for (i = 0; i < n; i++) {
        edges[i].id = i;
        edges[i].x = xs[i];
        edges[i].y = ys[i];
        edges[i].down = down ? 1 : 0;
    }
    pf_app_mt_frame(now_ms, edges, n, down ? n : 0, down ? 1 : 0, xs[0], ys[0]);
    /* One contact also presses the hook pointer so a button long-press runs.
       Two contacts stay on the multi-touch path and do not press that pointer. */
    if (n == 1) {
        hook_point(xs[0], ys[0]);
        g_hdown = down ? 1 : 0;
        if (g_hook_in) lv_indev_read(g_hook_in);
    }
}

static void hook_key(const char *how) {
    pf_power_t pwr;
    pf_pwr_action_t a;
    int64_t t = pf_app_now_ms();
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

int pf_dev_hook_ui_prepare(void) { return pf_dev_hook_prepare_run(); }

int pf_dev_hook_ui_open(const char *dir) {
    if (!dir || !dir[0]) return -1;
    g_hook_in = lv_indev_create();
    if (!g_hook_in) return -1;
    lv_indev_set_type(g_hook_in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(g_hook_in, hook_read);
    /* TIMER mode would wake the frame every 33 ms and would also read this
       pointer from lv_timer_handler, on top of the explicit read. */
    lv_indev_set_mode(g_hook_in, LV_INDEV_MODE_EVENT);
    pf_dev_input_set_pixel(hook_pixel);
    pf_dev_hook_set_tap(hook_pixel_void);
    pf_dev_hook_set_key(hook_key);
    pf_dev_hook_set_hold(hook_hold);
    pf_dev_hook_set_screen(pf_app_hook_screen);
    pf_dev_hook_set_wifi(pf_app_hook_wifi_rows);
    if (pf_dev_hook_start(dir) != 0) return -1;
    pf_dev_hook_apply_env_seed();
    return 0;
}

int pf_dev_hook_ui_open_prepared(void) {
    const char *run = getenv("PF_RUN_DIR");
    if (!run || !run[0]) return -1;
    return pf_dev_hook_ui_open(run);
}

void pf_dev_hook_ui_pump(void) {
    pf_dev_hook_pump();
    pf_dev_input_step();
    /* Same clock as pf_app_idle. The frame is monotonic. A host override
       advances both together, so a hold2 completes on the app's deadlines. */
    pf_dev_hook_hold_service(pf_app_now_ms());
}

int pf_dev_hook_ui_pixel(int x, int y) { return hook_pixel(x, y); }

void pf_dev_hook_ui_close(void) { pf_dev_hook_stop(); }
