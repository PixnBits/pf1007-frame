/* Symbols pf_fbdev_main references after the single-instance lock.
   The locked path returns before any of these run. The removal check
   reaches lv_init and the framebuffer spy, which returns before set_file.
   None of these open /dev/fb0 or an input node. */

#include "lvgl.h"
#include "app.h"
#include "backlight.h"
#include "fb_present.h"
#include "render.h"
#include "touch_svc.h"

static char g_disp_dummy;

void lv_init(void) {}

void lv_tick_set_cb(lv_tick_get_cb_t cb) { (void)cb; }

lv_display_t *lv_linux_fbdev_create(void) { return (lv_display_t *)&g_disp_dummy; }

void lv_linux_fbdev_set_skip_unblank(lv_display_t *disp, bool skip) {
    (void)disp;
    (void)skip;
}

lv_result_t lv_linux_fbdev_set_file(lv_display_t *disp, const char *file) {
    (void)disp;
    (void)file;
    return LV_RESULT_INVALID;
}

void lv_display_set_rotation(lv_display_t *disp, lv_display_rotation_t rotation) {
    (void)disp;
    (void)rotation;
}

void lv_display_set_flush_cb(lv_display_t *disp, lv_display_flush_cb_t flush_cb) {
    (void)disp;
    (void)flush_cb;
}

lv_display_rotation_t lv_display_get_rotation(lv_display_t *disp) {
    (void)disp;
    return LV_DISPLAY_ROTATION_0;
}

void lv_display_flush_ready(lv_display_t *disp) { (void)disp; }

uint32_t lv_timer_handler(void) { return 1000; }

void pf_app_wipe_secrets(void) {}
void pf_app_init(const char *config_dir, const char *photo_cli) {
    (void)config_dir;
    (void)photo_cli;
}
void pf_app_set_backlight(struct pf_backlight *b) { (void)b; }
void pf_app_jump(const char *id) { (void)id; }
void pf_app_boot_begin(void) {}
void pf_app_boot_finish(void) {}
void pf_app_shutdown(void) {}
uint32_t pf_app_next_ms(void) { return 1000; }
int pf_app_wake_fd(void) { return -1; }
int pf_app_watch_fd(void) { return -1; }
int pf_app_wpa_fd(void) { return -1; }
int pf_app_wpa_mon_fd(void) { return -1; }
void pf_app_wake_drain(void) {}
void pf_app_watch_drain(void) {}
void pf_app_wpa_drain(void) {}
void pf_app_power(int action) { (void)action; }
void pf_app_idle(void) {}
int pf_app_past_splash(void) { return 0; }
const uint8_t *pf_app_panel(int *stride) {
    if (stride) *stride = 0;
    return NULL;
}

void pf_touch_svc_init(lv_display_t *disp) { (void)disp; }
void pf_touch_svc_seed(int fd, int (*ioctl_fn)(int fd, unsigned long req, void *arg)) {
    (void)fd;
    (void)ioctl_fn;
}
int pf_touch_svc_fd(int fd, int64_t now_ms) {
    (void)fd;
    (void)now_ms;
    return 0;
}

int pf_present_frame(lv_display_t *disp, const lv_area_t *area, const uint8_t *src,
                     uint8_t *fb, int fb_w, int fb_h, int fb_stride,
                     const uint8_t *panel, int panel_stride, int panel_copy) {
    (void)disp;
    (void)area;
    (void)src;
    (void)fb;
    (void)fb_w;
    (void)fb_h;
    (void)fb_stride;
    (void)panel;
    (void)panel_stride;
    (void)panel_copy;
    return 0;
}

int pf_render_panel_copy(void) { return 0; }
