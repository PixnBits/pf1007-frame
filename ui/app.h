#ifndef PF_APP_H
#define PF_APP_H

#include "mt.h"

#include <stddef.h>
#include <stdint.h>

/* Landscape first-boot flow. Screenshots do not use this.
   photo_cli is --photo-dir. NULL resolves config, then /data/photos, at start. */
void pf_app_init(const char *config_dir, const char *photo_cli);
/* Opens the photo directory and picks welcome, slideshow, or 20e.
   A --screen pin does not call this. */
void pf_app_start(void);
/* First flush is B0. The frame seeds touches, then finish loads. */
void pf_app_boot_begin(void);
void pf_app_boot_seed(int64_t t_ms, int id, int x, int y, int down);
void pf_app_boot_finish(void);
/* 1 after leave_splash (01, 11, 20, or 20e). 0 during B0, B1, and B2. */
int pf_app_past_splash(void);
void pf_app_render(void);
/* Call from the main loop. Redraws when an input asked for it. */
void pf_app_idle(void);
/* Stop the photo worker and the photo-directory watch. Joins the worker. */
void pf_app_shutdown(void);
/* prctl(PR_SET_DUMPABLE, 0). Called from pf_app_init. */
void pf_app_harden(void);
/* Volatile wipe of in-RAM secrets. Safe from a signal handler. */
void pf_app_wipe_secrets(void);
/* action: 1 short press, 2 long press (SPEC §13.1). */
void pf_app_power(int action);
/* Monotonic milliseconds since the last touch or key. 0 until one is seen. */
int64_t pf_app_ms_since_input(void);
/* Show one layout by its design name. Unknown names are ignored. */
void pf_app_jump(const char *id);
/* Soonest app deadline in ms. UINT32_MAX means none. 0 means due. */
uint32_t pf_app_next_ms(void);
int pf_app_wake_fd(void);
void pf_app_wake_drain(void);
/* wpa control datagrams. -1 when the fake backend is linked or the socket is down.
   The monitor fd is the ATTACH socket. Commands use pf_app_wpa_fd. */
int pf_app_wpa_fd(void);
int pf_app_wpa_mon_fd(void);
void pf_app_wpa_drain(void);
/* inotify on the user photo directory while defaults are showing. -1 if unused. */
int pf_app_watch_fd(void);
void pf_app_watch_drain(void);
/* Drain inotify, offer new user photos, and mark a return to samples.
   An empty 20e enters the slideshow when the count becomes non-zero.
   A photo already on screen is not replaced. */
void pf_app_sync_library(void);
/* 1 while the test hook is showing the portrait slideshow. The device stays 0
   for R0 and R180, and 1 for R90 and R270. */
int pf_app_touch_portrait(void);
/* 0..3: R0, R90, R180, R270. Gesture mapping uses this, not the portrait flag. */
int pf_app_touch_rot(void);

#if defined(PF_TEST) || defined(PF_DEV_HOOK)
/* Headless slideshow. Call after pf_app_init. Does not open a display. */
void pf_app_test_launch(const char *config_dir, const char *photo_dir,
                        int setup_done, int interval_s, int captions);
/* Jump to a layout by name with the slideshow pump off. Test hook. */
void pf_app_test_open(const char *id);
/* 1 when a photo is up, scratch is freed, and the next deadline is at least 1 s. */
int pf_app_test_quiet(void);
void pf_app_test_close(void);
/* Screen id last chosen by go(). */
const char *pf_app_test_screen(void);
/* Slideshow view right now (chip, caption, bar). Other screens are go(). */
const char *pf_app_test_live(void);
#endif
/* Hook query: live overlay, "10" while the settings hold is up, else go(). */
const char *pf_app_hook_screen(void);
#ifdef PF_DEV_HOOK
struct pf_dev_hook_wifi_row;
int pf_app_hook_wifi_rows(struct pf_dev_hook_wifi_row *out, int cap);
#endif
#if defined(PF_TEST) || defined(PF_DEV_HOOK)
/* Night touch. g_screen stays on the slideshow; live becomes 20d. */
void pf_app_test_night_touch(void);
/* Start a Wi-Fi join as if the password screen had tapped Connect. */
void pf_app_test_join(const char *ssid, const char *password);
/* 1 while the built-in defaults are the photos on screen. */
int pf_app_test_on_samples(void);
/* dir +1 next, -1 previous. The samples-return path runs before the move. */
void pf_app_test_nav(int dir);
/* NULL restores CLOCK_MONOTONIC. The slideshow deadlines use this clock. */
void pf_app_test_set_clock(int64_t (*now_fn)(void));
#endif
/* Same clock pf_app_idle uses. Monotonic unless the test override is set. */
int64_t pf_app_now_ms(void);
/* Logical portrait. Sets LVGL rotation 0 so layout pixels match the panel.
   Does not write the rotation preference. */
void pf_app_set_portrait(int on);
#if defined(PF_TEST) || defined(PF_DEV_HOOK)
#ifdef PF_TEST
/* Same call. Tests built with PF_TEST. Not in the frame binary. */
void pf_app_test_set_portrait(int on);
/* 1 night, 0 day. pf_app_test_launch does not apply prefs.theme. */
void pf_app_test_set_night(int night);
/* Colors slot on the open screen: Auto 0, Room 1, Day 2, Night 3. */
int pf_app_test_theme_slot(void);
#endif
/* 1 when the live render uses the portrait layout for this screen. */
int pf_app_test_layout_portrait(const char *screen);
/* Rotation preference only. Does not rotate the panel or write the file. */
void pf_app_test_set_rotation_pref(int r90);
/* 1 when the live screen disables this control, 0 when it is active, -1 if absent. */
int pf_app_test_control_off(const char *name);
/* Live settings, not the screenshot pin. Done returns to the slideshow.
   page 0 is the first settings page. page 1 is 30p2. g_screen stays
   30-settings; the hook reports 30p2. */
void pf_app_test_open_settings(void);
void pf_app_test_open_settings_page(int page);
void pf_app_test_settings_done(void);
/* Settings-mode source list and Wi-Fi. The flow runner sets these when a
   single-step branch opens 06s or 04 without the earlier navigation. */
void pf_app_test_set_sources_settings(int on);
void pf_app_test_set_from_settings(int on);
/* First-boot Wi-Fi list. Clears the slideshow so the list is the screen. */
void pf_app_test_open_wifi(void);
/* Live label for a widget on the current screen, or the layout string. */
const char *pf_app_test_text(const char *name);
#ifdef PF_TEST
/* Fire on_click for a named element of the current layout. */
void pf_app_test_click_name(const char *name);
/* Remove dialog. keep is 1 when the screen opens. fire returns be_status_t. */
int pf_app_test_keep(void);
void pf_app_test_set_keep(int on);
void pf_app_test_set_src(const char *id);
int pf_app_test_fire_remove(void);
const char *pf_app_test_remove_error(void);
/* 1 when the hit would take LV_STATE_CHECKED: option_on, or the layout
   selected flag when that returns -1. 0 is not selected. -1 is missing. */
int pf_app_test_option_checked(const char *name);
/* 1 when this bar would be drawn: not hidden, and option_on is not 0.
   A -1 from option_on stays shown, which is the underline. -1 if missing
   or not a bar. */
int pf_app_test_option_bar_shown(const char *name);
#endif
/* 1 when hide_cb hides this element. Landscape 30 page 1 hides clockfmt
   while pinned too. Other pinned elements stay shown. */
int pf_app_test_hidden(const char *name);
/* About Wi-Fi address. NULL or "" reads wlan0. Host tests pass 192.0.2.x. */
void pf_app_test_set_ipv4(const char *ip);
/* Production text path for one layout. Does not call go(). portrait is 0 or 1. */
void pf_app_test_select(const char *id, int portrait);
int pf_app_test_el_count(void);
/* 0 and the layout element name. -1 when the index is bad. */
int pf_app_test_el_name(int i, char *buf, size_t n);
/* 1 text, 0 other, -1 bad index. Copies the production string. hidden is hide_cb. */
int pf_app_test_el_text(int i, int *hidden, char *buf, size_t n);
/* Centre-tap the current slide so 20t is the layout, and keep the slideshow on. */
void pf_app_test_raise_bar(void);
/* Bind a layout while the slideshow stays on, so caption lines stay live. */
void pf_app_test_show_layout(const char *id, int portrait);
/* Live Wi-Fi row on the current page. 0 filled, -1 when that slot is empty. */
typedef struct {
    char meta[64];
    int name_color;
    int meta_color;
    int tappable;
    int arrow;
    int check;
} pf_app_wifi_row_t;
int pf_app_test_wifi_row(int slot, pf_app_wifi_row_t *out);
/* Live photo-source row. 0 filled, -1 when that slot is empty. */
typedef struct {
    char status[80];
    char subtitle[96];
    int status_color;
    int icon;
} pf_app_source_row_t;
int pf_app_test_source_row(int slot, pf_app_source_row_t *out);
/* Sets the link and password, opens 06a, and starts the check. */
void pf_app_test_submit_link(const char *url, const char *password);
/* 1 when the worker holds exactly the cache budget, scratch is free, and
   both neighbour slots have a panel plane in the active orientation. */
/* 1 when the worker holds exactly the cache budget, scratch is free, and
   each distinct neighbour has a panel plane in some slot. */
int pf_app_test_cache_bound(void);
#endif
/* 1 while the contact that opened Settings must not reach LVGL, including
   the frame where the last finger lifts. */
int pf_app_consume_pointer(void);
/* Panel-oriented photo, or NULL when the present must rotate the logical flush. */
const uint8_t *pf_app_panel(int *stride);
#if defined(PF_TEST) || defined(PF_DEV_HOOK)
/* Rendition path of the photo the slide says is current. Empty if none. */
const char *pf_app_test_path(void);
/* Widget clicks that reached on_click, including ones ignored() then drops. */
int pf_app_test_clicks(void);
/* 1 when 09 Start is disabled: no user photo is cached yet. */
int pf_app_test_start_off(void);
/* 'pf1007: unhandled …' logs while the slideshow or Settings is showing. */
int pf_app_test_unhandled(void);
/* 1 when the in-RAM share password matches. Does not log the password. */
int pf_app_test_share_pw_is(const char *want);
/* 1 when every byte of the in-RAM share password is zero. */
int pf_app_test_share_pw_clear(void);
/* Re-open the splash on B0 with load not done, so idle assigns B0/B1/B2. */
void pf_app_test_arm_splash(void);
void pf_app_test_disarm_splash(void);
/* Fill share password, Wi-Fi password, and link, including the tails. */
void pf_app_test_plant_secrets(void);
/* 1 when every byte of those three buffers is zero. */
int pf_app_test_secrets_clear(void);
int pf_app_test_wifi_pw_is(const char *want);
void pf_app_test_restore_wifi_pw(void);
#endif

struct pf_backlight;
void pf_app_set_backlight(struct pf_backlight *b);

/* One SYN_REPORT. edges are contact changes since the previous report.
   lx/ly are the primary contact in logical pixels. */
void pf_app_mt_frame(int64_t t_ms, const pf_mt_edge_t *edges, int nedges,
                     int n_down, int primary_down, int lx, int ly);

#endif
