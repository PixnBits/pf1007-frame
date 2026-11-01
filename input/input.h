#ifndef PF_INPUT_H
#define PF_INPUT_H

#include <stddef.h>
#include <stdint.h>

/* SPEC §4.2. R0 is pfslide's landscape: touch lx = py, ly = 799 - px. */
typedef enum {
    PF_ROT_R0 = 0,
    PF_ROT_R90 = 1,
    PF_ROT_R180 = 2,
    PF_ROT_R270 = 3
} pf_rot_t;

/* LVGL's lv_display_rotate_point(LV_DISPLAY_ROTATION_270) with a physical
   800-wide framebuffer matches R0. ROTATION_90 matches R180 instead.
   See pf_lvgl_rot270_point. */
#define PF_FRAME_LV_ROTATION_270 270

/* SPEC §0: px = tx * 800 / 640, py = ty * 1280 / 960, integer division. */
void pf_touch_raw_to_panel(int tx, int ty, int *px, int *py);
void pf_panel_to_logical(pf_rot_t rot, int px, int py, int *lx, int *ly);
void pf_touch_raw_to_logical(pf_rot_t rot, int tx, int ty, int *lx, int *ly);

/* Duplicate of LVGL rotate270_argb8888 and rotate_point(ROTATION_270). */
void pf_lvgl_rot270_pixel(int lx, int ly, int logical_h, int *px, int *py);
void pf_lvgl_rot270_point(int px, int py, int hor_res, int *lx, int *ly);
/* Dev-hook tap storage. x,y are layout pixels of the current orientation
   (1280x800 landscape, 800x1280 portrait), not raw panel pixels.
   Landscape with LVGL rotation 270 stores pf_lvgl_rot270_pixel using the
   unrotated framebuffer width (hor, 800). Portrait stores the point as given. */
void pf_hook_layout_point(int x, int y, int portrait, int rot270, int hor, int *sx, int *sy);

/* Inverse of lv_display_rotate_point for a physical 800x1280 framebuffer.
   lv_rot is LV_DISPLAY_ROTATION_*: 0 identity, 1 (90) R180, 2 (180) R270,
   3 (270) R0. hor and ver are the original, unswapped resolutions. */
void pf_hook_layout_for_lv(int x, int y, int lv_rot, int hor, int ver, int *sx, int *sy);

typedef struct {
    const char *path;
    const char *name;
} pf_named_dev_t;

const char *pf_input_match_name(const pf_named_dev_t *devs, int n, const char *want);

/* Scan dir for event<digits> nodes. read_name returns 0 and fills buf. */
int pf_input_scan_dir(const char *dir, const char *want,
                      int (*read_name)(const char *path, char *buf, size_t n, void *ud),
                      void *ud, char *out_path, size_t out_n);

/* ioctl(EVIOCGNAME) reader for pf_input_scan_dir. */
int pf_evdev_read_name(const char *path, char *buf, size_t n, void *ud);

/* Two-finger hold. duration 3000 ms, drop tolerance 150 ms, move 40 px.
   Progress is 0.15 at the second contact, then linear to 1 at duration. */
typedef struct pf_hold pf_hold_t;

typedef enum {
    PF_HOLD_IDLE = 0,
    PF_HOLD_ACTIVE,
    PF_HOLD_DONE,
    PF_HOLD_CANCEL
} pf_hold_state_t;

pf_hold_t *pf_hold_new(int duration_ms, int drop_ms, int move_px);
void pf_hold_free(pf_hold_t *h);
void pf_hold_reset(pf_hold_t *h);
/* down=1 contact, down=0 lift. id is the tracking id. */
pf_hold_state_t pf_hold_event(pf_hold_t *h, int64_t t_ms, int id, int x, int y, int down);
pf_hold_state_t pf_hold_poll(pf_hold_t *h, int64_t t_ms);
float pf_hold_progress(const pf_hold_t *h, int64_t t_ms);
int pf_hold_is_active(const pf_hold_t *h);
void pf_hold_centroid(const pf_hold_t *h, int *x, int *y);
int64_t pf_hold_t0(const pf_hold_t *h);
/* Panel 600x152. Lower half of the screen puts it at y 24; otherwise bottom. */
int pf_hold_panel_x(int screen_w);
int pf_hold_panel_y(int centroid_y, int screen_h);

/* p(t) = 0.15 + 0.85 * min(t/T, 1). elapsed <= 0 is the touch-down jump. */
float pf_hold_fraction(int64_t elapsed_ms, int64_t duration_ms);
/* round(w * p). 320 at t=0 is 48; 672 at t=0 is 101. */
int pf_hold_fill_px(int w, int64_t elapsed_ms, int64_t duration_ms);

/* Single-finger hold button (SPEC §3.14). Drop window is 150 ms. A point more
   than 24 px outside the button rect cancels. Release before T does not fire.
   A gesture that ends with the finger down for under 500 ms is PF_BTN_SHORT. */
typedef struct pf_btn_hold pf_btn_hold_t;

typedef enum {
    PF_BTN_IDLE = 0,
    PF_BTN_ACTIVE,
    PF_BTN_FIRED,
    PF_BTN_DONE,
    PF_BTN_CANCEL,
    PF_BTN_SHORT
} pf_btn_state_t;

pf_btn_hold_t *pf_btn_hold_new(int duration_ms);
void pf_btn_hold_free(pf_btn_hold_t *b);
void pf_btn_hold_reset(pf_btn_hold_t *b);
void pf_btn_hold_set_ms(pf_btn_hold_t *b, int duration_ms);
int pf_btn_hold_active(const pf_btn_hold_t *b);
pf_btn_state_t pf_btn_hold_down(pf_btn_hold_t *b, int64_t t_ms, int x, int y,
                                int rx, int ry, int rw, int rh);
pf_btn_state_t pf_btn_hold_move(pf_btn_hold_t *b, int64_t t_ms, int x, int y);
pf_btn_state_t pf_btn_hold_up(pf_btn_hold_t *b, int64_t t_ms);
pf_btn_state_t pf_btn_hold_poll(pf_btn_hold_t *b, int64_t t_ms);
int pf_btn_hold_fill_px(const pf_btn_hold_t *b, int64_t t_ms);
int pf_btn_hold_permille(const pf_btn_hold_t *b, int64_t t_ms);

/* Soonest of two deadlines. 0 means due now. UINT32_MAX means no deadline. */
uint32_t pf_loop_wait_ms(uint32_t lv_next_ms, uint32_t extra_ms);

/* Main-thread poll cap. Under the 10 s watchdog, so an idle loop still beats.
   UINT32_MAX becomes this cap. Never an unbounded poll. */
enum { PF_POLL_CAP_MS = 1000 };
uint32_t pf_poll_bound_ms(uint32_t wait_ms);

/* Power key. Short = release < 1 s. Dead band = release in [1 s, 1.5 s).
   Long fires at 1.5 s while still held; the later release returns NONE. */
typedef enum {
    PF_PWR_NONE = 0,
    PF_PWR_SHORT,
    PF_PWR_DEAD,
    PF_PWR_LONG
} pf_pwr_action_t;

typedef struct {
    int down;
    int long_fired;
    int64_t t_down;
} pf_power_t;

void pf_power_init(pf_power_t *p);
pf_pwr_action_t pf_power_event(pf_power_t *p, int64_t t_ms, int down);
pf_pwr_action_t pf_power_tick(pf_power_t *p, int64_t t_ms);
/* Ms until the long-press fires, or UINT32_MAX when the key is up. */
uint32_t pf_power_next_ms(const pf_power_t *p, int64_t now_ms);

#endif
