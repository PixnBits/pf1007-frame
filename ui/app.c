#include "app.h"

#include "backend.h"
#include "network.h"
#include "kbd.h"
#include "share_link.h"
#include "source_flow.h"
#include "render.h"
#include "screen_names.h"
#include "backlight.h"
#include "input.h"
#include "mt.h"
#include "slide.h"
#include "show.h"
#include "source_photos.h"
#include "shot.h"
#include "fonts.h"
#include "type.h"
#include "specbits.h"
#include "config.h"
#include "catalog.h"
#include "status.h"
#include "boot.h"
#include "light.h"
#include "accel.h"
#include "priv.h"
#include "reset.h"
#include "wifi_sched.h"
#include "interval_steps.h"
#include "clock_fmt.h"
#include "trace.h"
#include "zone.h"
#include "sun.h"
#include "tz_places.h"
#include "update_ui.h"
#include "src/update/service.h"
#include "src/net/netup.h"

#include "lvgl.h"
#include "src/indev/lv_indev_private.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <sys/inotify.h>
#include <sys/prctl.h>

#ifdef PF_DEV_HOOK
#include "dev_hook.h"
#endif

static void present_now(void);
static int live_hide(const char *name);
static int update_installing_screen(void);
static void fill_wifi_marks(const pf_layout_t *L, pf_render_opts_t *opt);
static void wipe_pw(void);
static int share_flow_screen(const char *id);
static void set_screen(const char *id);
static void colors_on_pick(int slot);
static int colors_sync(int at_render, int resume);

static char g_screen[64] = "01-welcome";
/* Layout id chosen for this paint. go() keeps g_screen on the last screen,
   so a slideshow overlay can paint 20d or 20e while g_screen stays put.
   Points at a string literal or at g_screen. Never at a temporary. */
static const char *g_drawn;
static char g_back[64] = "01-welcome";
static int g_night = 1;
/* Brightness night clamp. Theme 3 does not copy the sun palette into this. */
static int g_bright_night = 1;
static int g_theme_picked;
static int g_colors_theme = -1;
static int g_colors_ready;
static int g_colors_have_pending;
static int g_colors_resume;
static int g_colors_fmt = -1;
static int g_colors_painted = -1;
static int64_t g_colors_idle_at;
static pf_sun_view g_colors_applied;
static pf_sun_view g_colors_pending;
static pf_sun_watch g_colors_watch;
static int g_blank;
static int g_dirty = 1;
/* 1 when the last 09 paint drew Start as enabled. */
static int g_start_ready_drawn;
static int g_show;
static char g_ssid[64] = "";
static char g_password[80] = "home-wifi!";
/* 1 after a reapply-marker failure. go() clears it. */
static int g_apply_fail;
/* Test override for the About Wi-Fi address. Empty reads wlan0. */
static char g_ipv4_override[32];
/* One live string. The renderer copies it before the next text_for. */
static char g_live[640];
static pf_wifi_row_t g_rows[32];
static int g_nrows;
static int g_page;
/* net[N] slots in the layout on screen. 0 until a list is shown. */
static int g_per_page;
static int g_set_page;
static int g_from_settings;
static int g_open_warn;
/* 1 while a saved-row join is the attempt. 04e retry uses the stored key. */
static int g_saved_join;
static be_status_t g_fail_st;
static int g_cert_untrusted;
static int64_t g_show_until;
static int g_link_sent = -1;
static int g_sync_sent = -1;
static int64_t g_menu_deadline;
static int g_menu_from_slide;
static int g_radio_was;
static int g_phase_seen = -1;
static unsigned g_row_stamp;
static char g_wifi_line[192];
static char g_link[257] = "https://";
static char g_share_pw[65];
static char g_src_id[64];
static char g_check_label[64];
#define SRC_UI_CAP 8
static be_source_t g_src_rows[SRC_UI_CAP];
static be_source_status_t g_src_st[SRC_UI_CAP];
static int g_src_n;
static int g_focus; /* 0 share link, 1 share password */
static int g_keep = 1;
static char g_remove_err[96];
static int g_sources_settings;
static int g_detail_sync;
static int g_erase;
enum { ACT_NONE = 0, ACT_BUSY = 1, ACT_FAIL = 2 };
enum { KIND_NONE = 0, KIND_RESTART = 1, KIND_OFF = 2, KIND_RESET = 3, KIND_ROLLBACK = 4 };
static int g_act;
static int g_kind;
static int g_rollback;
static int g_reset_saved;
static int64_t g_idle_at;
static char g_fail_title[64];
static char g_fail_body[160];
static be_status_t g_pending;
static int g_wait;
static int g_clock_hold;
static int64_t g_clock_from;
static int g_night_note;
static int64_t g_until;
static int64_t g_opened;
/* Settings 2 min idle. Separate from g_opened so a finger-down does not
   re-arm ignored()'s 300 ms screen-open window. */
static int64_t g_settings_idle_at;
static char g_mask[256];
static int g_show_slide;
static pf_slide_t *g_slide;
static pf_show_t *g_photos;
static char g_photo_resolved[512];
static int g_started;
static pf_gesture_t g_gest;
/* Set when this contact already navigated. The LVGL click is the same lift. */
static int g_slide_gest;
static pf_hold_t *g_hold;
static pf_backlight_t *g_bl;
static pf_splash_t *g_splash;
static int g_splash_panel;
static int g_splash_hx, g_splash_hy, g_splash_hf;
static pf_wifi_sched_t *g_wifi;
static pf_light_t *g_light;
static int g_light_live;
static int g_light_pct = -1;
static int64_t g_light_due;
static int g_splashing;
static int g_boot_began;
static int g_boot_finished;
static int g_boot_loaded;
static int g_boot_ready;
static int g_boot_recovery;
static int g_quick_armed;
static int g_using_defaults;
static int g_samples_return;
static char g_about_space[80];
static char g_about_saved[80];
static int g_quick_cleared;
static int g_setup_done;
static int64_t g_defaults_check;
static int g_watch_fd = -1;
static int g_watch_pending;
static int g_portrait;
/* 0..3. R0 and R180 are landscape. R90 and R270 are portrait.
   fixed=R90 in orientation.txt is the kickstand pose, which is R270. */
static int g_rot;
static uint64_t g_accel_seen;
/* time.txt. Default is the product zone until the user picks another. */
static char g_zone[64] = "America/Phoenix";
static int g_format_24;
static int g_time_loaded;
static int g_orient_r90;
static int g_orient_auto;
static pf_accel_cls_t g_accel_cls;
/* 38 opened from 08 (setup) rather than from 33. */
static int g_night_from_setup;
/* 37 list page. 0 is the seven suggested zones, 1 is the second page. */
static int g_tz_page;
/* time.txt is read again when the directory or the file bytes change.
   format=12h and format=24h are the same length, so size is not enough. */
static char g_time_dir[256];
static char g_time_bytes[256];
static int g_time_have;
static int64_t (*g_now_override)(void);
static pf_kbd_t g_kbd;
static pf_kbd_bounce_t g_bounce;
static pf_bksp_t g_bksp;
static pf_btn_hold_t *g_btn;
static char g_hold_name[32];
static char g_hold_note[40];
static int64_t g_hold_note_until;
static int g_pin;
static int g_mt_down;
static int g_review;
static int g_hold_on;
/* Slideshow drew the live hold panel. The same-photo shortcut must not
   leave that 600x152 rect up after the hold hides. */
static int g_slide_hold_drew;
/* A finger that was still down when Settings timed out. Its lift is not a tap. */
static int g_need_release;
/* Armed only by a Settings return. go() also runs for first launch, and a
   gesture in that same millisecond is a real tap. The 300 ms screen-change
   ignore still covers widget clicks through ignored(). */
static int g_gest_ignore;
/* The two-finger hold is still down when Settings opens. Its lift must not
   click the row under those fingers, or the slideshow zone that is still
   press-locked. 1 while the contact remains, 2 on the all-up frame, which
   is also consumed. drop_leaving_press makes that release not a click. */
static int g_swallow;
/* Set when a two-finger hold starts. The lift, including the finger that
   stays down through the 150 ms drop window, is not a zone tap. */
static int g_hold_owns;
static int g_hold_fill;
static int g_hold_px;
static int g_hold_py;
static const pf_layout_t *g_L;
static lv_timer_t *g_ui_timer;
static char g_last_tap[64];
static int64_t g_last_tap_ms;
static char g_preview[8];
static const pf_el_t *g_preview_el;
static char g_held_key[64];
static be_prefs_t g_prefs;
static int g_prefs_ok;
static struct {
    int active;
    int dir;
    int repeats;
    int64_t next;
} g_step;

static int64_t clock_ms(clockid_t clk) {
    struct timespec ts;
    clock_gettime(clk, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int64_t now_ms(void) {
    if (g_now_override) return g_now_override();
    return clock_ms(CLOCK_MONOTONIC);
}

int64_t pf_app_now_ms(void) { return now_ms(); }

static pf_wifi_scr_t wifi_class(const char *id) {
    if (!id) return PF_WIFI_OTHER;
    if (strcmp(id, "01-welcome") == 0) return PF_WIFI_01;
    if (strcmp(id, "02-wifi-list") == 0 || strcmp(id, "02-wifi-list-scanning") == 0 ||
        strcmp(id, "02-wifi-list-looking") == 0)
        return PF_WIFI_02;
    if (strcmp(id, "02e-wifi-none") == 0) return PF_WIFI_02E;
    if (strcmp(id, "36-settings-wifi") == 0) return PF_WIFI_36;
    if (strcmp(id, "04-wifi-connecting") == 0) return PF_WIFI_04;
    return PF_WIFI_OTHER;
}

static void go(const char *id);
static void enter_slideshow(void);
static void cancel_recovery(void);
static void do_restart(void);
static void do_poweroff(void);
static void do_reset(void);
static void do_rollback(void);

static void wifi_note(void) {
    if (!g_wifi || g_pin || g_splashing) return;
    pf_wifi_sched_set_screen(g_wifi, now_ms(), wifi_class(g_screen), g_blank);
}

static int wifi_list_live(void) {
    pf_wifi_scr_t c;
    if (g_pin) return 0;
    c = wifi_class(g_screen);
    return c == PF_WIFI_02 || c == PF_WIFI_36;
}

#ifdef PF_DEV_HOOK
/* One visible WPA2 row. Older cached SSIDs stay out of the list. */
static void keep_secured_row(void) {
    char want[64];
    int sec = 0, hidden = 1, rows = 0, i, w = 0;
    if (pf_dev_fault_wifi() != PF_DEV_WIFI_SECURED) return;
    if (!pf_dev_fault_wifi_scan(want, sizeof want, &sec, &hidden, &rows)) return;
    if (rows != 1 || hidden || sec != BE_SEC_WPA2 || !want[0]) return;
    for (i = 0; i < g_nrows; i++) {
        if (strcmp(g_rows[i].ssid, want) != 0) continue;
        if (w != i) g_rows[w] = g_rows[i];
        g_rows[w].sec = BE_SEC_WPA2;
        g_rows[w].disabled = 0;
        g_rows[w].reason[0] = 0;
        g_rows[w].stale = 0;
        if (g_rows[w].dbm >= 0) g_rows[w].dbm = -50;
        g_rows[w].level = pf_wifi_level(g_rows[w].dbm);
        w = 1;
        break;
    }
    if (w == 0) {
        memset(&g_rows[0], 0, sizeof g_rows[0]);
        snprintf(g_rows[0].ssid, sizeof g_rows[0].ssid, "%s", want);
        g_rows[0].sec = BE_SEC_WPA2;
        g_rows[0].dbm = -50;
        g_rows[0].level = pf_wifi_level(-50);
        w = 1;
    }
    g_nrows = 1;
}
#endif

static int layout_slot_count(const pf_layout_t *L);
static void adopt_rows_per_page(const pf_layout_t *L);
static int rows_per_page(void);
static int wifi_pages(void);
static const char *layout_id(const char *id);
static int use_portrait_layout(const char *screen);

/* The list that will be drawn, not the layout g_L last painted. A hook
   query or a tap can run while g_L is still another screen. */
static const pf_layout_t *wifi_target_layout(void) {
    if (!wifi_list_live()) return NULL;
    return pf_layout_get(layout_id(g_screen), use_portrait_layout(g_screen) ? 1 : 0);
}

static void wifi_rows_load(void) {
    int pages;
    g_nrows = 0;
    if (!g_wifi || g_pin) return;
    g_nrows = pf_wifi_sched_rows(g_wifi, g_rows, 32);
    if (g_nrows < 0) g_nrows = 0;
    if (g_nrows > 32) g_nrows = 32;
#ifdef PF_DEV_HOOK
    keep_secured_row();
#endif
    /* Page size follows that list layout, then the page index is clamped. */
    adopt_rows_per_page(wifi_target_layout());
    if (g_page < 0) g_page = 0;
    pages = g_nrows > 0 ? wifi_pages() : 1;
    if (g_page >= pages) g_page = pages - 1;
}

static int wifi_pages(void) {
    int per;
    if (g_nrows <= 0) return 1;
    per = rows_per_page();
    if (per < 1) per = 1;
    return (g_nrows + per - 1) / per;
}

static const pf_wifi_row_t *row_at(int slot) {
    int per, i;
    if (slot < 0) return NULL;
    /* rows_per_page may rewrite g_page. Read the page after it returns. */
    per = rows_per_page();
    i = g_page * per + slot;
    if (i < 0 || i >= g_nrows) return NULL;
    return &g_rows[i];
}

/* net[N] or net[N].suffix. -1 when it is not a row name. */
static int net_slot(const char *name) {
    if (!name || strncmp(name, "net[", 4) != 0) return -1;
    if (name[4] < '0' || name[4] > '9' || name[5] != ']') return -1;
    return name[4] - '0';
}

/* Distinct net[N] slots in this layout. That is the page size (SPEC §4.3). */
static int layout_slot_count(const pf_layout_t *L) {
    int mask = 0;
    int i, n = 0;
    if (!L) return 0;
    for (i = 0; i < L->n; i++) {
        int s = net_slot(pf_str(L->els[i].name));
        if (s >= 0 && s < 8) mask |= 1 << s;
    }
    for (i = 0; i < 8; i++) if (mask & (1 << i)) n++;
    return n;
}

static int layout_has_slot(const pf_layout_t *L, int slot) {
    int i;
    if (!L || slot < 0) return 0;
    for (i = 0; i < L->n; i++) {
        if (net_slot(pf_str(L->els[i].name)) == slot) return 1;
    }
    return 0;
}

/* SPEC §4.4: only rows-per-page changes. Keep the first visible row.
   This writes g_page. Callers read g_page after it returns. */
static void adopt_rows_per_page(const pf_layout_t *L) {
    int n = layout_slot_count(L);
    int first;
    if (n < 1) return;
    if (g_per_page > 0 && n != g_per_page) {
        first = g_page * g_per_page;
        if (g_nrows > 0 && first >= g_nrows) first = g_nrows - 1;
        if (first < 0) first = 0;
        g_page = first / n;
    }
    g_per_page = n;
}

static int rows_per_page(void) {
    const pf_layout_t *L = wifi_target_layout();
    int n = layout_slot_count(L);
    if (n > 0) {
        adopt_rows_per_page(L);
        return g_per_page;
    }
    return g_per_page > 0 ? g_per_page : 4;
}

static int row_connected(const pf_wifi_row_t *r) {
    if (!r || !r->ssid[0]) return 0;
    return be_wifi_joined(r->ssid);
}

/* Saved in wifi.conf and not associated. The label is Saved.
   The row stays tappable. A tap joins with the stored credentials. */
static int row_saved(const pf_wifi_row_t *r) {
    if (!r || !r->ssid[0]) return 0;
    if (row_connected(r)) return 0;
    return be_wifi_saved(r->ssid);
}

/* Connected follows the association. Saved is the file, not the link.
   Grey is WPA3-only (and any other disabled row). */
static const char *row_meta_text(const pf_wifi_row_t *r) {
    if (!r) return "";
    if (row_connected(r)) return "Connected";
    if (row_saved(r)) return "Saved";
    if (r->disabled) {
        if (r->reason[0]) return r->reason;
        if (r->sec == BE_SEC_WPA3) return "Not supported yet";
        return "Not supported";
    }
    if (r->sec == BE_SEC_OPEN) return "Open: not private";
    return "Secured";
}

static void row_colors(const pf_wifi_row_t *r, int *name_c, int *meta_c) {
    if (!r || r->disabled || r->stale) {
        if (name_c) *name_c = PF_C_TEXT_3;
        if (meta_c) *meta_c = PF_C_TEXT_3;
        return;
    }
    if (name_c) *name_c = PF_C_TEXT;
    if (!meta_c) return;
    if (row_connected(r)) *meta_c = PF_C_OK;
    else if (r->sec == BE_SEC_OPEN) *meta_c = PF_C_ERR;
    else *meta_c = PF_C_TEXT_2;
}

static unsigned wifi_stamp(void) {
    pf_wifi_row_t rows[32];
    int n, i;
    unsigned h;
    if (!g_wifi) return 0;
    n = pf_wifi_sched_rows(g_wifi, rows, 32);
    if (n < 0) n = 0;
    if (n > 32) n = 32;
    h = (unsigned)n * 131u + (unsigned)g_page;
    for (i = 0; i < n; i++) {
        h = h * 33u + (unsigned)rows[i].dbm + (unsigned)rows[i].level * 17u +
            (unsigned)rows[i].stale * 3u + (unsigned)rows[i].disabled * 5u +
            (unsigned)(unsigned char)rows[i].ssid[0];
    }
    {
        int on = 0;
        char ssid[64];
        ssid[0] = 0;
        if (be_wifi_status(&on, ssid, sizeof ssid) == BE_OK)
            h = h * 33u + (unsigned)on * 9u + (unsigned)ssid[0] + (unsigned)strlen(ssid);
    }
    return h;
}

static void back_wifi(void);

static void open_wifi_list(void) {
    const char *id = "02-wifi-list";
    g_page = 0;
    g_open_warn = 0;
    be_wifi_refresh();
    if (g_wifi && !g_pin) {
        pf_wifi_sched_set_screen(g_wifi, now_ms(), PF_WIFI_02, g_blank);
        if (pf_wifi_sched_radio_error(g_wifi)) id = "02e-wifi-none";
        else id = pf_wifi_sched_list_screen(g_wifi);
    }
    go(id);
}

static void arm_connect_screen(int64_t now) {
    g_wait = 1;
    g_open_warn = 0;
    if (be_wifi_connect_busy()) g_until = now + 70000;
    else g_until = now + 400;
    g_phase_seen = be_wifi_connect_phase();
    go("04-wifi-connecting");
}

static void begin_connect(const char *password) {
    int64_t now = now_ms();
    g_saved_join = 0;
    if (g_ssid[0] && (be_wifi_joined(g_ssid) || be_wifi_saved(g_ssid))) {
        g_open_warn = 0;
        g_wait = 0;
        back_wifi();
        return;
    }
    be_wifi_pump(now);
    pf_sntp_clear_denied();
    g_pending = be_wifi_connect(g_ssid, password ? password : "");
    arm_connect_screen(now);
}

/* Stored credentials. Does not open the password screen and does not
   replace the saved psk. The connected SSID is not a join. */
static void begin_saved_connect(void) {
    int64_t now = now_ms();
    g_saved_join = 1;
    if (!g_ssid[0] || be_wifi_joined(g_ssid)) {
        g_saved_join = 0;
        g_open_warn = 0;
        g_wait = 0;
        back_wifi();
        return;
    }
    be_wifi_pump(now);
    pf_sntp_clear_denied();
    g_pending = be_wifi_connect_saved(g_ssid);
    arm_connect_screen(now);
}

static void back_wifi(void) {
    g_open_warn = 0;
    g_wait = 0;
    if (g_from_settings) go("36-settings-wifi");
    else open_wifi_list();
}

static void show_samples(void);
static int take_samples_on_nav(void);

static void bl_percent(int pct) {
    int level = -1;
    if (g_bl) {
        pf_backlight_set_percent(g_bl, pct);
        level = pf_backlight_get_level(g_bl);
    }
    fprintf(stderr, "pf1007: backlight request %d%% level %d\n", pct, level);
}

static int brightness_pref(void) {
    be_prefs_t p;
    if (be_prefs_get(&p) != BE_OK) return 0;
    return p.brightness;
}

static void push_light(int pct) {
    if (pct == g_light_pct) return;
    g_light_pct = pct;
    bl_percent(pct);
}

/* Sample about once a second. Fixed levels do not use the sensor percent.
   Blank keeps the filter warm and does not write the backlight. */
static void light_pump(int64_t now) {
    int sensor;
    if (!g_light_live) return;
    if (g_light) {
        pf_light_set_night(g_light, g_bright_night);
        sensor = pf_light_sample(g_light, now);
    } else {
        sensor = g_bright_night ? 35 : 80;
    }
    if (g_blank) return;
    push_light(pf_light_level_percent(brightness_pref(), sensor));
}

static void light_refresh_at(int64_t now) {
    if (!g_light_live) return;
    light_pump(now);
    g_light_due = now + 1000;
}

static void apply_ready_light(int setup_like) {
    int64_t now;
    if (!g_boot_ready) {
        if (g_bl) pf_backlight_set_cap_percent(g_bl, 40);
        bl_percent(40);
        return;
    }
    if (g_bl) pf_backlight_set_cap_percent(g_bl, 100);
    if (setup_like) {
        g_light_live = 0;
        g_light_pct = -1;
        bl_percent(70);
        return;
    }
    g_light_live = 1;
    now = now_ms();
    light_refresh_at(now);
}

static void connect_failed(be_status_t st) {
    g_wait = 0;
    g_fail_st = st;
    if (st == BE_APPLY) {
        go("02e-wifi-none");
        g_apply_fail = 1;
        return;
    }
    go("04e-wifi-wrong-password");
}

static void go(const char *id) {
    char next[64];
    g_apply_fail = 0;
    /* Cancel and the power-menu close pass g_back. Copy it before the
       back-screen update, or the destination becomes the screen we are on. */
    snprintf(next, sizeof next, "%s", id ? id : "");
    /* Snapshot the screen we are leaving before set_screen replaces it. */
    snprintf(g_back, sizeof g_back, "%s", g_screen);
    set_screen(next[0] ? next : "01-welcome");
    g_dirty = 1;
    g_opened = now_ms();
    g_settings_idle_at = g_opened;
    g_colors_idle_at = g_opened;
    /* A later screen change is not the Settings return. return_to_slideshow
       arms the gesture ignore again after this go(). */
    g_gest_ignore = 0;
    g_pin = 0;
    g_review = 0;
    g_preview[0] = 0;
    g_preview_el = NULL;
    g_held_key[0] = 0;
    if (strcmp(id, "06a-synology-form") == 0 ||
        strcmp(id, "06av-synology-link-invalid") == 0 ||
        strcmp(id, "06aw-synology-wrong-password") == 0)
        g_focus = 0;
    pf_kbd_init(&g_kbd);
    pf_bksp_up(&g_bksp);
    /* Photo screens are not the Settings sources visit. A stale flag kept
       the 2-minute clock on the slideshow, and a past deadline made
       next_ms stay 0 so the UI thread spun. */
    if (strncmp(g_screen, "20", 2) == 0)
        g_sources_settings = 0;
    fprintf(stderr, "pf1007: screen %s\n", g_screen);
    wifi_note();
    g_act = ACT_NONE;
    g_kind = KIND_NONE;
    g_rollback = 0;
    g_reset_saved = 0;
    g_fail_title[0] = 0;
    g_fail_body[0] = 0;
    g_idle_at = g_opened;
    if (strcmp(g_screen, "11-recovery-confirm") == 0) g_erase = 0;
}

static const char *bullets(int n) {
    int i, o = 0;
    if (n < 0) n = 0;
    if (n > 64) n = 64;
    for (i = 0; i < n; i++) {
        g_mask[o++] = (char)0xE2;
        g_mask[o++] = (char)0x80;
        g_mask[o++] = (char)0xA2;
    }
    g_mask[o] = 0;
    return g_mask;
}

static void backspace(char *dst) {
    size_t n = strlen(dst);
    if (n) dst[n - 1] = 0;
}

static int form_screen(void) {
    return strcmp(g_screen, "06a-synology-form") == 0 ||
           strcmp(g_screen, "06av-synology-link-invalid") == 0 ||
           strcmp(g_screen, "06aw-synology-wrong-password") == 0;
}

static char *focus_buf(void) {
    if (strcmp(g_screen, "03-wifi-password") == 0) return g_password;
    if (strcmp(g_screen, "06kp-synology-password") == 0) return g_share_pw;
    if (strcmp(g_screen, "06k-synology-keyboard") == 0) return g_link;
    if (g_focus == 1) return g_share_pw;
    return g_link;
}

static size_t focus_cap(void) {
    if (strcmp(g_screen, "03-wifi-password") == 0) return sizeof g_password;
    if (strcmp(g_screen, "06kp-synology-password") == 0) return sizeof g_share_pw;
    return sizeof g_link;
}

static int keyboard_screen(void) {
    return strcmp(g_screen, "03-wifi-password") == 0 ||
           strcmp(g_screen, "03n-network-name") == 0 ||
           strcmp(g_screen, "06k-synology-keyboard") == 0 ||
           strcmp(g_screen, "06kp-synology-password") == 0;
}

/* Placeholder screens (mockups pending, R13): 02o, 03n, 06z, and 11v borrow
   the nearest shipped layout. 37 borrows the Wi-Fi list. 38 borrows
   preferences. The screen id stays the spec id. */
static const char *layout_id(const char *id) {
    if (!id) return id;
    if (strcmp(id, "02o-open-network") == 0) return "04e-wifi-wrong-password";
    if (strcmp(id, "03n-network-name") == 0) return "03-wifi-password";
    if (strcmp(id, "06z-clock-unset") == 0) return "06tm-clock-closed";
    /* Placeholder: previous-version confirm uses 11's footer. */
    if (strcmp(id, "11v-previous-version") == 0) return "11-recovery-confirm";
    if (strncmp(id, "37", 2) == 0) return "02-wifi-list";
    if (strncmp(id, "38", 2) == 0) return "08-preferences";
    return id;
}

static int open_net_screen(void) {
    return strcmp(g_screen, "02o-open-network") == 0 ||
           (strcmp(g_screen, "04e-wifi-wrong-password") == 0 && g_open_warn);
}

static int wifi_fail_screen(void) {
    return strcmp(g_screen, "04e-wifi-wrong-password") == 0 ||
           strcmp(g_screen, "02o-open-network") == 0;
}

static int source_rows_screen(void) {
    return strcmp(g_screen, "05-sources") == 0 ||
           strcmp(g_screen, "05b-sources-problem") == 0 ||
           strcmp(g_screen, "05s-settings-photo-sources") == 0 ||
           strcmp(g_screen, "05y-settings-sources-syncing") == 0;
}

static int source_live_screen(void) {
    if (source_rows_screen()) return 1;
    if (strncmp(g_screen, "07", 2) == 0) return 1;
    if (strcmp(g_screen, "09-done") == 0) return 1;
    if (strcmp(g_screen, "30-settings") == 0) return 1;
    if (strcmp(g_screen, "05e-sources-empty") == 0) return 1;
    return 0;
}

static void load_sources_ui(void) {
    int i;
    int n = 0;
    if (be_sources_list(g_src_rows, SRC_UI_CAP, &n) != BE_OK) n = 0;
    if (n < 0) n = 0;
    if (n > SRC_UI_CAP) n = SRC_UI_CAP;
    g_src_n = n;
    for (i = 0; i < g_src_n; i++) {
        if (be_source_status(g_src_rows[i].id, &g_src_st[i]) != BE_OK) {
            memset(&g_src_st[i], 0, sizeof g_src_st[i]);
            g_src_st[i].progress_permille = -1;
        }
    }
}

static int src_index(const char *name, int *idx) {
    int v = 0;
    const char *p;
    if (!name || strncmp(name, "src[", 4) != 0) return 0;
    p = name + 4;
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        p++;
    }
    if (*p != ']') return 0;
    if (idx) *idx = v;
    return 1;
}

static int any_syncing(void) {
    be_source_t list[8];
    int n = 0, i;
    if (be_sources_list(list, 8, &n) != BE_OK) return 0;
    for (i = 0; i < n; i++) {
        be_source_status_t st;
        if (be_source_status(list[i].id, &st) == BE_OK && st.sync == BE_SYNC_SYNCING) return 1;
    }
    return 0;
}

static int any_problem_source(void) {
    be_source_t list[8];
    int n = 0, i;
    if (be_sources_list(list, 8, &n) != BE_OK) return 0;
    for (i = 0; i < n; i++) {
        be_source_status_t st;
        if (be_source_status(list[i].id, &st) == BE_OK && st.sync == BE_SYNC_PROBLEM) return 1;
    }
    return 0;
}

static const char *sources_home(void) {
    int n = 0;
    be_sources_list(NULL, 0, &n);
    if (n <= 0) return "05e-sources-empty";
    /* Settings used to stay on 05s. A problem row is 05b from either entry. */
    if (any_problem_source()) return "05b-sources-problem";
    return pf_source_list_screen(g_sources_settings, any_syncing());
}

static int share_flow_screen(const char *id) {
    if (!id) return 0;
    return strcmp(id, "06a-synology-form") == 0 ||
           strcmp(id, "06k-synology-keyboard") == 0 ||
           strcmp(id, "06kp-synology-password") == 0 ||
           strcmp(id, "06c-synology-checking") == 0 ||
           strcmp(id, "06e-source-unreachable") == 0 ||
           strcmp(id, "06x-link-expired") == 0 ||
           strcmp(id, "06r-relay-down") == 0 ||
           strcmp(id, "06f-certificate-invalid") == 0 ||
           strcmp(id, "06w-no-wifi") == 0 ||
           strcmp(id, "06av-synology-link-invalid") == 0 ||
           strcmp(id, "06aw-synology-wrong-password") == 0 ||
           strcmp(id, "06tm-clock-closed") == 0 ||
           strcmp(id, "06z-clock-unset") == 0 ||
           strcmp(id, "06t-synology-trust") == 0;
}

static void wipe_pw(void) {
    explicit_bzero(g_share_pw, sizeof g_share_pw);
}

/* id is a literal, or g_screen after set_screen has copied into it. */
static void mark_drawn(const char *id) {
    g_drawn = (id && id[0]) ? id : g_screen;
}

/* Slideshow overlays consult the painted id. Every other live string
   still keys on g_screen, which matches this once set_screen has run. */
static int drawn_is(const char *id) {
    const char *d = (g_drawn && g_drawn[0]) ? g_drawn : g_screen;
    return id && d && strcmp(d, id) == 0;
}

/* Every screen assignment comes through here. id may alias g_screen.
   Leaving the share flow wipes the share password. Other go() side effects
   stay in go(). */
static int remove_dialog_screen(const char *id) {
    return id && (strcmp(id, "07c-remove-confirm") == 0 ||
                  strcmp(id, "07h-remove-holding") == 0 ||
                  strcmp(id, "07l-remove-last-source") == 0);
}

static void set_screen(const char *id) {
    char next[64];
    snprintf(next, sizeof next, "%s", (id && id[0]) ? id : "01-welcome");
    int entering = remove_dialog_screen(next) && !remove_dialog_screen(g_screen);
    if (share_flow_screen(g_screen) && !share_flow_screen(next))
        wipe_pw();
    snprintf(g_screen, sizeof g_screen, "%s", next);
    mark_drawn(g_screen);
    if (entering) { /* keep on each time the dialog opens, not on 07c->07h */
        g_keep = 1;
        g_remove_err[0] = 0;
    }
}

static void reset_link_draft(void) {
    snprintf(g_link, sizeof g_link, "https://");
    wipe_pw();
    g_focus = 0;
    g_show = 0;
    g_show_until = 0;
    g_check_label[0] = 0;
}

static void open_link_keyboard(void) {
    g_focus = 0;
    g_show = 0;
    g_show_until = 0;
    go("06k-synology-keyboard");
    pf_kbd_set_url(&g_kbd, 1);
}

static void open_pw_keyboard(void) {
    g_focus = 1;
    g_show = 0;
    g_show_until = 0;
    go("06kp-synology-password");
}

static void open_detail(void) {
    be_source_status_t st;
    g_detail_sync = BE_SYNC_READY;
    if (g_src_id[0] && be_source_status(g_src_id, &st) == BE_OK) g_detail_sync = (int)st.sync;
    go(pf_source_detail_screen(g_detail_sync));
}

int pf_clock_ready(void);

/* `fault clock not_set` means NTP has not answered. The frame wall clock is
   already past the epoch, so pf_clock_ready() alone would open 06tm. */
static int clock_blocked(void) {
#ifdef PF_DEV_HOOK
    if (pf_dev_fault_clock_closed()) return 1;
#endif
    return !pf_clock_ready();
}

static void note_link_reject(pf_link_status_t fmt) {
    const char *name = "not_share_link";
    if (fmt == PF_LINK_GOFILE) name = "gofile";
    else if (fmt == PF_LINK_NOT_SUPPORTED) name = "not_supported";
    fprintf(stderr, "pf1007: source result=%s host=-\n", name);
}

static void finish_link_check(be_link_result_t result) {
    /* Clock still unset: stay on 06c. A sticky poll must not re-enter here
       or the 30 s wait never ends. Outcome 06tm stays for a clock that is
       already set; the unit tests call that path directly. */
    if (result == BE_LINK_CLOCK && clock_blocked()) {
        g_wait = 0;
        g_cert_untrusted = 0;
        if (!g_clock_hold) {
            g_clock_hold = 1;
            g_clock_from = now_ms();
        }
        if (strcmp(g_screen, "06c-synology-checking") != 0)
            go("06c-synology-checking");
        return;
    }
    g_clock_hold = 0;
    g_wait = 0;
    g_cert_untrusted = 0;
    if (result == BE_LINK_OK) {
        if (be_source_add(g_link, g_share_pw) == BE_OK) {
            /* 06s is outside the share flow, so go() wipes after the write. */
            go("06s-synology-added");
        } else {
            go("06e-source-unreachable");
        }
        return;
    }
    if (result == BE_LINK_SELFSIGNED) g_cert_untrusted = 1;
    /* A failed check stays in the flow. Edit details still has the password. */
    go(pf_source_outcome_screen((int)result));
}

static void start_link_check(void) {
    pf_share_link_t link;
    pf_link_status_t fmt;
    be_status_t st;
    g_clock_hold = 0;
    if (pf_action_is_off(g_screen, 0, g_link)) return;
    fmt = pf_share_link_normalize(g_link, &link);
    if (fmt != PF_LINK_OK) {
        note_link_reject(fmt);
        go("06av-synology-link-invalid");
        return;
    }
    snprintf(g_check_label, sizeof g_check_label, "%s", link.qc_id);
    st = be_source_check_link(g_link, g_share_pw);
    if (st != BE_OK) {
        go("06e-source-unreachable");
        return;
    }
    g_wait = 1;
    g_until = now_ms();
    go("06c-synology-checking");
}

static int ignored(const char *name, int key) {
    int64_t t = now_ms();
    if (t - g_opened < 300) return 1;
    if (!key && name && g_last_tap[0] && strcmp(name, g_last_tap) == 0 && t - g_last_tap_ms < 250)
        return 1;
    return 0;
}

static void note_tap(const char *name) {
    snprintf(g_last_tap, sizeof g_last_tap, "%s", name ? name : "");
    g_last_tap_ms = now_ms();
}

static void pointer_xy(int *x, int *y) {
    lv_indev_t *in = lv_indev_get_next(NULL);
    lv_indev_t *pick = in;
    lv_point_t p;
    /* The hook indev is created after the touch indev and is therefore
       first. A button hold must follow the pointer that is still down. */
    while (in) {
        if (in->type == LV_INDEV_TYPE_POINTER &&
            lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED) {
            pick = in;
            break;
        }
        in = lv_indev_get_next(in);
    }
    p.x = 0;
    p.y = 0;
    if (pick) lv_indev_get_point(pick, &p);
    if (x) *x = p.x;
    if (y) *y = p.y;
}

static void arm_ui_timer(void) {
    if (g_ui_timer) lv_timer_resume(g_ui_timer);
}

static const char *key_id(const char *name, char *id, size_t n) {
    const char *p;
    const char *dot;
    size_t len;
    if (!name || strncmp(name, "key.", 4) != 0) return NULL;
    p = name + 4;
    dot = strstr(p, ".label");
    if (dot && dot[6] == 0) {
        len = (size_t)(dot - p);
    } else {
        len = strlen(p);
    }
    if (len == 0 || len + 1 > n) return NULL;
    memcpy(id, p, len);
    id[len] = 0;
    return id;
}

static int night_screen(void) {
    return strncmp(g_screen, "38", 2) == 0;
}

static int tz_screen(void) {
    return strncmp(g_screen, "37", 2) == 0;
}

/* IANA-style token: letters, digits, underscore, plus, slash, hyphen.
   No leading slash and no "..". 63 characters fit g_zone including the NUL. */
static int zone_token_ok(const char *s) {
    size_t n = 0;
    if (!s || !s[0]) return 0;
    if (s[0] == '/') return 0;
    if (strstr(s, "..")) return 0;
    for (; s[n]; n++) {
        char c = s[n];
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') || c == '_' || c == '+' || c == '/' || c == '-';
        if (!ok || n >= 63) return 0;
    }
    return n > 0;
}

/* Zone and format live in time.txt. Memory defaults are the spec example
   until the user changes them, so a missing file does not rewrite config. */
static void load_time_file(void) {
    char buf[256];
    char *p;
    const char *dir = pf_config_dir();
    int rd;
    if (!dir) dir = "";
    rd = pf_config_read("time.txt", buf, sizeof buf, NULL);
    if (g_time_loaded && strcmp(g_time_dir, dir) == 0) {
        if (rd != 0) {
            if (!g_time_have) return;
        } else if (strcmp(g_time_bytes, buf) == 0) {
            return;
        }
    }
    g_time_loaded = 1;
    snprintf(g_time_dir, sizeof g_time_dir, "%s", dir);
    g_time_have = rd == 0;
    snprintf(g_time_bytes, sizeof g_time_bytes, "%s", rd == 0 ? buf : "");
    snprintf(g_zone, sizeof g_zone, "America/Phoenix");
    g_format_24 = 0;
    if (rd != 0) return;
    p = buf;
    while (*p) {
        char *nl = strchr(p, '\n');
        size_t n;
        if (nl) *nl = 0;
        n = strlen(p);
        if (n && p[n - 1] == '\r') p[n - 1] = 0;
        if (strncmp(p, "zone=", 5) == 0 && zone_token_ok(p + 5))
            snprintf(g_zone, sizeof g_zone, "%s", p + 5);
        else if (strncmp(p, "format=", 7) == 0)
            g_format_24 = strcmp(p + 7, "24h") == 0;
        if (!nl) break;
        p = nl + 1;
    }
}

static void save_time_file(void) {
    char buf[160];
    int n;
    load_time_file();
    n = snprintf(buf, sizeof buf, "zone=%s\nformat=%s\n",
                 g_zone, g_format_24 ? "24h" : "12h");
    if (n > 0 && (size_t)n < sizeof buf)
        pf_config_write("time.txt", buf, (size_t)n, 0);
}

/* Landscape and Portrait clear enabled. Automatic keeps fixed= and the panel.
   Settings 30 and 34 follow this choice, not the slideshow panel (asan pages
   the landscape list while the panel is portrait). While automatic is on
   they follow the panel instead, so the chrome matches the glass.
   fixed=R0 and fixed=R90 name the setting. fixed=R90's transform is the
   kickstand portrait (R270, LV_DISPLAY_ROTATION_180), not clockwise R90. */
static void write_orient_file(int enabled, int r90) {
    char buf[64];
    int n;
    g_orient_auto = enabled ? 1 : 0;
    g_orient_r90 = r90 ? 1 : 0;
    n = snprintf(buf, sizeof buf, "enabled=%d\nfixed=%s\n",
                 g_orient_auto, g_orient_r90 ? "R90" : "R0");
    if (n > 0 && (size_t)n < sizeof buf)
        pf_config_write("orientation.txt", buf, (size_t)n, 0);
}

static int pose_portrait(int rot) {
    return rot == PF_ROT_R90 || rot == PF_ROT_R270;
}

static lv_display_rotation_t lv_rot_for(int rot) {
    if (rot == PF_ROT_R90) return LV_DISPLAY_ROTATION_0;
    if (rot == PF_ROT_R180) return LV_DISPLAY_ROTATION_90;
    if (rot == PF_ROT_R270) return LV_DISPLAY_ROTATION_180;
    return LV_DISPLAY_ROTATION_270;
}

/* R0 and R180 share the landscape photo. R90 and R270 share the portrait
   photo. A 180 flip of that panel happens at present time. */
static void apply_rot(int rot) {
    lv_display_t *disp;
    int prev = g_rot;
    if (rot < PF_ROT_R0 || rot > PF_ROT_R270) rot = PF_ROT_R0;
    g_rot = rot;
    g_portrait = pose_portrait(rot);
    disp = lv_display_get_default();
    if (disp) lv_display_set_rotation(disp, lv_rot_for(rot));
    if (g_photos) pf_show_set_portrait(g_photos, g_portrait);
    if (g_rot != prev) g_dirty = 1;
}

static void orient_cls_reset(void) {
    pf_accel_cls_init(&g_accel_cls, g_rot);
    g_accel_seen = 0;
}

static void write_orient(int r90) {
    write_orient_file(0, r90);
    /* Token 0 stays on pf_app_set_portrait so the shipping binary keeps
       that symbol. Token 1 is the kickstand portrait, R270. */
    if (g_orient_r90) apply_rot(PF_ROT_R270);
    else pf_app_set_portrait(0);
    pf_accel_set_watch(0);
    orient_cls_reset();
    g_dirty = 1;
}

static void choose_auto(void) {
    write_orient_file(1, g_orient_r90);
    /* Start from the pose already on the glass, including R270 after
       fixed Portrait, so the same accel reading does not flip. */
    orient_cls_reset();
    pf_accel_set_watch(1);
    g_dirty = 1;
}

static int settings_list_portrait(void) {
    if (g_orient_auto) return g_portrait ? 1 : 0;
    return g_orient_r90 ? 1 : 0;
}

/* Missing or empty file clears automatic and leaves the panel. Both keys
   are required. Applied after the splash and at test launch, not for --screen. */
static void load_orient(int apply_panel) {
    char buf[256];
    char *p;
    int saw_en = 0, saw_fx = 0;
    int en = 0, r90 = 0;
    g_orient_auto = 0;
    if (pf_config_read("orientation.txt", buf, sizeof buf, NULL) != 0) return;
    if (!buf[0]) return;
    p = buf;
    while (*p) {
        char *nl = strchr(p, '\n');
        size_t n;
        if (nl) *nl = 0;
        n = strlen(p);
        if (n && p[n - 1] == '\r') p[n - 1] = 0;
        if (strcmp(p, "enabled=0") == 0) {
            en = 0;
            saw_en = 1;
        } else if (strcmp(p, "enabled=1") == 0) {
            en = 1;
            saw_en = 1;
        } else if (strcmp(p, "fixed=R0") == 0) {
            r90 = 0;
            saw_fx = 1;
        } else if (strcmp(p, "fixed=R90") == 0) {
            r90 = 1;
            saw_fx = 1;
        }
        if (!nl) break;
        p = nl + 1;
    }
    if (!saw_en || !saw_fx) return;
    g_orient_auto = en;
    g_orient_r90 = r90;
    pf_accel_set_watch(en);
    if (!apply_panel) return;
    if (r90) apply_rot(PF_ROT_R270);
    else pf_app_set_portrait(0);
    orient_cls_reset();
}

static int sleep_equal(const be_prefs_t *p) {
    int off = p ? p->sleep_off_min : 22 * 60;
    int on = p ? p->sleep_on_min : 7 * 60;
    off %= 24 * 60;
    on %= 24 * 60;
    if (off < 0) off += 24 * 60;
    if (on < 0) on += 24 * 60;
    return off == on;
}

static const char *night_id_for(int from_setup, int equal) {
    if (equal) return "38e-night-equal";
    if (g_format_24) return "38h-night-24h";
    if (from_setup) return "38u-night-setup";
    return "38-night-time";
}

/* Stepping stays on the night family via set_screen so the open window,
   the busy state, and rollback are left alone. The first open uses go(). */
static void show_night(int from_setup) {
    be_prefs_t p;
    int equal = 0;
    const char *id;
    g_night_from_setup = from_setup ? 1 : 0;
    if (be_prefs_get(&p) == BE_OK) equal = sleep_equal(&p);
    id = night_id_for(g_night_from_setup, equal);
    if (night_screen()) {
        set_screen(id);
        fprintf(stderr, "pf1007: screen %s\n", g_screen);
    } else {
        go(id);
    }
    g_dirty = 1;
}

static void step_sleep(int dir) {
    be_prefs_t p;
    int off;
    if (be_prefs_get(&p) != BE_OK) return;
    off = p.sleep_off_min + (dir > 0 ? 15 : -15);
    off %= 24 * 60;
    if (off < 0) off += 24 * 60;
    p.sleep_off_min = off;
    be_prefs_set(&p);
    show_night(g_night_from_setup);
}

static void set_format(int h24) {
    load_time_file();
    h24 = h24 ? 1 : 0;
    if (g_format_24 == h24) return;
    g_format_24 = h24;
    save_time_file();
    g_dirty = 1;
}

static const char *zone_short(const char *zone) {
    if (!zone || !zone[0]) return "";
    if (strcmp(zone, "Europe/Berlin") == 0) return "Berlin";
    if (strcmp(zone, "America/Los_Angeles") == 0) return "Pacific Time";
    if (strcmp(zone, "America/New_York") == 0) return "Eastern Time";
    if (strcmp(zone, "America/Chicago") == 0) return "Central Time";
    if (strcmp(zone, "America/Denver") == 0) return "Mountain Time";
    if (strcmp(zone, "America/Phoenix") == 0) return "Arizona";
    if (strcmp(zone, "America/Anchorage") == 0) return "Alaska";
    if (strcmp(zone, "Pacific/Honolulu") == 0) return "Hawaii";
    if (strcmp(zone, "America/Detroit") == 0) return "Detroit";
    if (strcmp(zone, "Etc/UTC") == 0) return "UTC";
    return zone;
}

static const char *tz_zone(int page, int slot) {
    if (page <= 0) {
        if (slot == 0) return "America/Los_Angeles";
        if (slot == 1) return "America/New_York";
        if (slot == 2) return "America/Chicago";
        if (slot == 3) return "America/Denver";
    } else {
        if (slot == 0) return "America/Phoenix";
        if (slot == 1) return "America/Anchorage";
        if (slot == 2) return "Pacific/Honolulu";
    }
    return NULL;
}

static const char *tz_label(int page, int slot) {
    const char *z = tz_zone(page, slot);
    return z ? zone_short(z) : NULL;
}

static void select_zone(const char *zone) {
    if (!zone || !zone[0]) return;
    load_time_file();
    snprintf(g_zone, sizeof g_zone, "%s", zone);
    save_time_file();
    g_set_page = 1;
    g_tz_page = 0;
    go("30-settings");
}

/* Wi-Fi row widgets are the time-zone list. Handle them before the join path. */
static int tz_click(const char *name) {
    if (!tz_screen() || !name) return 0;
    if (strcmp(name, "page.next") == 0 || strcmp(name, "page.prev") == 0) {
        if (strcmp(name, "page.next") == 0 && strcmp(g_screen, "37-time-zone") == 0) {
            g_tz_page = 1;
            set_screen("37p2-time-zone");
            g_dirty = 1;
        } else if (strcmp(name, "page.prev") == 0 &&
                   strcmp(g_screen, "37p2-time-zone") == 0) {
            g_tz_page = 0;
            set_screen("37-time-zone");
            g_dirty = 1;
        }
        return 1;
    }
    if (strcmp(name, "scan") == 0 || strcmp(name, "rescan") == 0) return 1;
    if (strcmp(name, "type-name") == 0) {
        if (strcmp(g_screen, "37r-time-regions") == 0) {
            select_zone("Etc/UTC");
            return 1;
        }
        if (strcmp(g_screen, "37-time-zone") == 0 ||
            strcmp(g_screen, "37p2-time-zone") == 0) {
            go("37r-time-regions");
            return 1;
        }
        return 1;
    }
    if (strncmp(name, "net[", 4) == 0 && name[5] == ']' && name[6] == 0) {
        int slot = name[4] - '0';
        if (strcmp(g_screen, "37c-time-cities") == 0) {
            select_zone("America/Detroit");
            return 1;
        }
        if (strcmp(g_screen, "37r-time-regions") == 0) {
            go("37c-time-cities");
            return 1;
        }
        if (strcmp(g_screen, "37-time-zone") == 0 ||
            strcmp(g_screen, "37p2-time-zone") == 0) {
            int page = strcmp(g_screen, "37p2-time-zone") == 0 ? 1 : 0;
            const char *z = tz_zone(page, slot);
            if (z) select_zone(z);
            return 1;
        }
        return 1;
    }
    return 0;
}

static void step_interval(int dir) {
    be_prefs_t p;
    int i, n;
    if (night_screen()) {
        step_sleep(dir);
        return;
    }
    if (be_prefs_get(&p) != BE_OK) return;
    i = pf_interval_index(p.interval_s);
    n = pf_interval_count();
    if (dir < 0 && i > 0) i--;
    if (dir > 0 && i < n - 1) i++;
    p.interval_s = pf_interval_at(i);
    be_prefs_set(&p);
    if (g_slide) pf_slide_set_interval(g_slide, p.interval_s);
    g_dirty = 1;
}

static int hold_ms_for(const char *name) {
    if (!name) return 0;
    if (strcmp(name, "rec.reset") == 0) {
        if (g_rollback || (g_act == ACT_FAIL && g_reset_saved)) return 2000;
        return 3000;
    }
    if (strcmp(name, "dlg.remove") == 0 || strcmp(name, "pm.off") == 0 ||
        strcmp(name, "rr.off") == 0)
        return 2000;
    return 0;
}

static be_status_t commit_remove(void) {
    be_status_t st;
    int n = 0;
    if (!g_src_id[0]) {
        fprintf(stderr, "pf1007: remove refused, no source selected\n");
        snprintf(g_remove_err, sizeof g_remove_err, "Select a source before removing it.");
        return BE_BAD_INPUT;
    }
    st = be_source_drop(g_src_id, g_keep);
    if (st == BE_LIMIT) {
        fprintf(stderr, "pf1007: remove stopped, photo list is full\n");
        snprintf(g_remove_err, sizeof g_remove_err, "Too many photos to remove.");
        return st;
    }
    if (st != BE_OK) {
        snprintf(g_remove_err, sizeof g_remove_err, "The source was not removed.");
        return st;
    }
    g_remove_err[0] = 0;
    g_src_id[0] = 0;
    g_keep = 1;
    be_sources_list(NULL, 0, &n);
    go(pf_source_after_remove(n, g_sources_settings));
    return BE_OK;
}

static void fire_hold(void) {
    char name[32];
    snprintf(name, sizeof name, "%s", g_hold_name);
    pf_btn_hold_reset(g_btn);
    g_hold_name[0] = 0;
    if (strcmp(name, "dlg.remove") == 0) {
        commit_remove();
    } else if (strcmp(name, "rec.reset") == 0) {
        if (g_rollback) do_rollback();
        else do_reset();
    } else if (strcmp(name, "pm.off") == 0 || strcmp(name, "rr.off") == 0) {
        do_poweroff();
    }
}

static void end_hold(pf_btn_state_t st) {
    if (st == PF_BTN_FIRED) {
        fire_hold();
        g_dirty = 1;
        return;
    }
    if (st == PF_BTN_SHORT) {
        note_tap(g_hold_name);
        snprintf(g_hold_note, sizeof g_hold_note, "%s.label", g_hold_name);
        g_hold_note_until = now_ms() + 2000;
    }
    if (st == PF_BTN_SHORT || st == PF_BTN_CANCEL || st == PF_BTN_DONE) {
        if (g_btn) pf_btn_hold_reset(g_btn);
        g_hold_name[0] = 0;
        g_dirty = 1;
        return;
    }
    if (st == PF_BTN_ACTIVE) {
        /* A full redraw is already queued. Otherwise only the new columns. */
        if (!g_dirty && g_btn)
            pf_render_btn_fill(pf_btn_hold_fill_px(g_btn, now_ms()));
        return;
    }
}

static void do_action_key(const char *id) {
    if (strcmp(id, "Connect") == 0) {
        if (pf_action_is_off(g_screen, g_focus, g_password)) return;
        begin_connect(g_password);
        return;
    }
    if (strcmp(id, "Next") == 0) {
        /* A bad link is 06av only when Connect runs the check. Next returns
           to the form with the text kept. */
        if (pf_action_is_off(g_screen, 0, g_link)) return;
        go("06a-synology-form");
        return;
    }
    if (strcmp(id, "Done") == 0) {
        go("06a-synology-form");
        return;
    }
}

static void on_key_down(const pf_el_t *el) {
    char id[32];
    char ch[8];
    const char *name = pf_str(el->name);
    if (!key_id(name, id, sizeof id)) return;
    if (ignored(name, 1)) return;
    /* A rebuild deletes the key. The next PRESSED on the same key must not
       commit again, or the press fill never stays down. */
    if (g_held_key[0] && strcmp(g_held_key, name) == 0) return;
    snprintf(g_held_key, sizeof g_held_key, "%s", name);
    if (strcmp(id, "shift") == 0) {
        pf_kbd_shift(&g_kbd, now_ms());
        g_dirty = 1;
        return;
    }
    if (strcmp(id, "symbols") == 0) {
        pf_kbd_symbols(&g_kbd);
        g_dirty = 1;
        return;
    }
    if (strcmp(id, "letters") == 0 || strcmp(id, "letters.r4") == 0) {
        pf_kbd_letters(&g_kbd);
        g_dirty = 1;
        return;
    }
    if (strcmp(id, "backspace") == 0) {
        if (!pf_kbd_bounce_ok(&g_bounce, name, now_ms())) return;
        backspace(focus_buf());
        pf_bksp_down(&g_bksp, now_ms());
        arm_ui_timer();
        g_dirty = 1;
        return;
    }
    if (strcmp(id, "Connect") == 0 || strcmp(id, "Next") == 0 || strcmp(id, "Done") == 0) {
        if (!pf_kbd_bounce_ok(&g_bounce, name, now_ms())) return;
        do_action_key(id);
        return;
    }
    if (!pf_kbd_bounce_ok(&g_bounce, name, now_ms())) return;
    if (strcmp(id, "space") == 0 && pf_kbd_layer(&g_kbd) == PF_KBD_SYMBOLS && el->w > 200) {
        int px, py;
        const char *face;
        pointer_xy(&px, &py);
        face = pf_kbd_wide_space(&g_kbd, el->x, el->w, px);
        if (!face || !face[0]) return;
        ch[0] = face[0];
        ch[1] = 0;
    } else if (!pf_kbd_commit_text(&g_kbd, id, ch, sizeof ch)) {
        return;
    }
    if (pf_field_put(focus_buf(), focus_cap(), pf_field_max_len(g_screen, g_focus), ch) <= 0)
        return;
    snprintf(g_preview, sizeof g_preview, "%s", ch[0] == ' ' && ch[1] == 0 ? "space" : ch);
    g_preview_el = el;
    g_dirty = 1;
}

static void on_press(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    int ms;
    int x, y;
    (void)ud;
    if (g_blank || !name || g_act == ACT_BUSY) return;
    if (update_installing_screen()) return;
    if (strcmp(g_screen, "11-recovery-confirm") == 0) g_idle_at = now_ms();
    if (el->kind == PF_EL_KEY) {
        on_key_down(el);
        return;
    }
    ms = hold_ms_for(name);
    if (ms && g_btn) {
        /* A second contact on the same control is not a long-press. */
        if (g_mt_down >= 2) return;
        if (pf_btn_hold_active(g_btn) && strcmp(name, g_hold_name) == 0) return;
        if (ignored(name, 0)) return;
        pf_btn_hold_reset(g_btn);
        pf_btn_hold_set_ms(g_btn, ms);
        snprintf(g_hold_name, sizeof g_hold_name, "%s", name);
        pointer_xy(&x, &y);
        pf_btn_hold_down(g_btn, now_ms(), x, y, el->x, el->y, el->w, el->h);
        arm_ui_timer();
        g_dirty = 1;
        return;
    }
    if (strcmp(name, "interval.minus") == 0 || strcmp(name, "interval.plus") == 0) {
        if (g_step.active) return;
        if (ignored(name, 0)) return;
        g_step.active = 1;
        g_step.dir = strcmp(name, "interval.minus") == 0 ? -1 : 1;
        g_step.repeats = 0;
        g_step.next = now_ms() + 400;
        arm_ui_timer();
    }
}

static void on_release(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    (void)ud;
    if (!name) return;
    if (update_installing_screen()) return;
    if (el->kind == PF_EL_KEY) {
        g_preview[0] = 0;
        g_preview_el = NULL;
        g_held_key[0] = 0;
        pf_bksp_up(&g_bksp);
        g_dirty = 1;
        return;
    }
    if (hold_ms_for(name) && g_btn && strcmp(name, g_hold_name) == 0) {
        pf_btn_state_t st = pf_btn_hold_up(g_btn, now_ms());
        /* up() already returns FIRED. poll() would downgrade that to DONE. */
        if (st != PF_BTN_FIRED) st = pf_btn_hold_poll(g_btn, now_ms());
        end_hold(st);
        return;
    }
    if (g_step.active && (strcmp(name, "interval.minus") == 0 || strcmp(name, "interval.plus") == 0)) {
        if (g_step.repeats == 0) step_interval(g_step.dir);
        g_step.active = 0;
    }
}

static void on_cancel(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    int x, y;
    (void)ud;
    if (!name) return;
    if (update_installing_screen()) return;
    if (el->kind == PF_EL_KEY) {
        g_preview[0] = 0;
        g_preview_el = NULL;
        g_held_key[0] = 0;
        pf_bksp_up(&g_bksp);
        g_dirty = 1;
        return;
    }
    if (hold_ms_for(name) && g_btn) {
        pointer_xy(&x, &y);
        end_hold(pf_btn_hold_move(g_btn, now_ms(), x, y));
        return;
    }
    g_step.active = 0;
}

static void ui_timer_cb(lv_timer_t *tm) {
    int64_t t = now_ms();
    int busy = 0;
    int x, y;
    (void)tm;
    if (g_btn && pf_btn_hold_active(g_btn)) {
        pf_btn_state_t st;
        if (g_mt_down >= 2) {
            end_hold(PF_BTN_CANCEL);
        } else {
            pointer_xy(&x, &y);
            st = pf_btn_hold_move(g_btn, t, x, y);
            if (st == PF_BTN_ACTIVE) st = pf_btn_hold_poll(g_btn, t);
            end_hold(st);
        }
        if (pf_btn_hold_active(g_btn)) busy = 1;
    }
    if (g_bksp.down) {
        int n = pf_bksp_poll(&g_bksp, t);
        if (n > 0) {
            while (n-- > 0) backspace(focus_buf());
            g_dirty = 1;
        }
        if (g_bksp.down) busy = 1;
    }
    if (g_step.active) {
        if (t >= g_step.next) {
            step_interval(g_step.dir);
            g_step.repeats++;
            g_step.next = t + 150;
        }
        busy = 1;
    }
    if (!busy && g_ui_timer) lv_timer_pause(g_ui_timer);
}

static int settings_screen(void) {
    return strcmp(g_screen, "30-settings") == 0 ||
           strcmp(g_screen, "31-settings-slideshow") == 0 ||
           strcmp(g_screen, "32-settings-about") == 0 ||
           strcmp(g_screen, "32b-update-rolled-back") == 0 ||
           strcmp(g_screen, "32x-update-restart-failed") == 0;
}

/* 33, 34, and 35 reuse 08's option names. They stay out of settings_screen()
   so those clicks are not swallowed here. The 2 min clock still covers them. */
static int settings_tree(void) {
    if (settings_screen()) return 1;
    if (g_sources_settings) return 1;
    /* 38 from setup is not the settings clock. A 2 min wait must not
       jump first-boot preferences onto the slideshow. */
    if (strncmp(g_screen, "37", 2) == 0) return 1;
    if (strncmp(g_screen, "38", 2) == 0 && !g_night_from_setup) return 1;
    return strcmp(g_screen, "33-settings-screen") == 0 ||
           strcmp(g_screen, "34-settings-rotation") == 0 ||
           strcmp(g_screen, "35-settings-restart-reset") == 0 ||
           strcmp(g_screen, "36-settings-wifi") == 0;
}

/* Screenshots and the simulator do not link src/net/clock.c. The frame
   and asan binaries do, and that strong pf_clock_now wins, including
   the test hook. Both read CLOCK_REALTIME when the hook is off. */
__attribute__((weak)) time_t pf_clock_now(void) {
    return time(NULL);
}

/* Screenshots do not link src/net/clock.c. The frame's strong symbol wins. */
__attribute__((weak)) int pf_clock_ready(void) {
    return 1;
}

/* Screenshots do not link src/net/clock.c. The frame's strong symbols win.
   Trust stays off until NTP; a screenshot never treats the clock as set. */
__attribute__((weak)) int pf_clock_trusted(void) { return 0; }

__attribute__((weak)) int64_t pf_mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

#ifdef PF_TEST
__attribute__((weak)) void pf_clock_test_set_trusted(int on) { (void)on; }
#endif

/* Screenshots and the simulator do not link backend/network.c. */
__attribute__((weak)) void pf_sntp_block(int on) { (void)on; }
__attribute__((weak)) void pf_sntp_clear_denied(void) {}
__attribute__((weak)) int pf_sntp_denied(void) { return 0; }

/* 20s from synology.state. Wi-Fi stays on pf_slide_set_link with sync_ok 1. */
static int live_sync_chip(void) {
    pf_sync_file_t f;
    char path[512];
    const char *dir = pf_config_dir();
    time_t now;
#ifdef PF_DEV_HOOK
    {
        int forced = pf_dev_fault_sync_problem();
        if (forced >= 0) return forced;
    }
#endif
    if (!dir || !dir[0]) return 0;
    snprintf(path, sizeof path, "%s/synology.state", dir);
    now = pf_clock_now();
    if (pf_sync_file_load(path, now, &f) != 0) return 0;
    return pf_status_chip_problem(&f, 0, now);
}

/* Touches that reach a handler the screen does not own. The slideshow and
   Settings tests fail if this moves, so a leftover zone click cannot hide. */
static int g_unhandled;
static int g_clicks;

static void note_unhandled(void) {
    if (g_show_slide || settings_screen()) g_unhandled++;
}

static int finger_down_now(void) {
    lv_indev_t *in = lv_indev_get_next(NULL);
    while (in) {
        if (lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED) return 1;
        in = lv_indev_get_next(in);
    }
    return 0;
}

static void enter_slideshow(void) {
    g_show_slide = 1;
    if (g_slide) {
        pf_slide_resume(g_slide, now_ms());
        /* Leaving Settings re-shows 20p for 10 s while the show stays paused. */
        pf_slide_pause_wake(g_slide, now_ms());
    }
    if (g_photos && pf_show_count(g_photos) > 0) go(pf_show_screen(g_photos, now_ms()));
    else go("20e-no-photos-yet");
}

/* Every path back from Settings. First launch and setup-done stay on
   enter_slideshow: they have no hold, no bar, and no queued step to drop.
   consume_contact is the timeout while a finger is still down. Done's
   release was already delivered before this click. */
static void return_to_slideshow(int consume_contact) {
    int need_samples = 0;
    int64_t now;
    /* Already on the slideshow this does not go() again. Clear the sources
       visit here too, or the timeout keeps firing on a deadline in the past. */
    g_sources_settings = 0;
    if (g_hold) pf_hold_reset(g_hold);
    g_hold_on = 0;
    g_hold_owns = 0;
    pf_gesture_init(&g_gest);
    g_slide_gest = 0;
    g_need_release = consume_contact ? 1 : 0;
    now = now_ms();
    /* Interval, caption, and a removed photo are decided here, with the
       runN2 reset. First launch does not come through this function. */
    if (g_slide) need_samples = pf_slide_return_clean(g_slide, now);
    if (need_samples) show_samples();
    if (!g_show_slide) enter_slideshow();
    /* A fresh sample show arms its interval from this return, not from a
       later catch-up tick. show_samples already entered the slideshow. */
    if (need_samples && g_using_defaults && g_slide && !pf_slide_paused(g_slide))
        pf_slide_tick(g_slide, now_ms());
    g_gest_ignore = 1;
    g_set_page = 0;
}

/* Cancel, short press, Back, and the 30 s deadline. A slideshow visit
   returns through §15. Any other screen uses the screen that opened 12. */
static void close_power_menu(void) {
    int from_slide = g_menu_from_slide;
    g_menu_deadline = 0;
    g_menu_from_slide = 0;
    if (from_slide) {
        return_to_slideshow(0);
        return;
    }
    go(g_back[0] ? g_back : "01-welcome");
}

/* About & updates. The mapper in update_ui.c owns the copy. This block
   only reads the service, paints, and sends the taps. */
static int g_run_loaded;
static char g_run_ver[40];
static uint32_t g_run_build;
static pf_update_status_t g_upd_st;
static pf_upd_settings g_upd_set = {1, 0};
static pf_upd_ui_out g_upd_view;
static pf_upd_ui_inst g_upd_inst;
static int g_upd_user;
static int g_upd_pending;
static int g_upd_saw_check;
static int64_t g_upd_t0;
static int64_t g_upd_deadline;
static int64_t g_upd_result_until;
static int g_upd_precheck;
static int g_upd_opening;
static int g_upd_ack_done;
static int g_upd_show_updated;
static int g_upd_latch_seen;
static int64_t g_upd_latch_check;
static int64_t g_upd_read_at;
static int g_upd_sound_sent;
static int g_upd_portrait;
static pf_el_t g_upd_els[96];
static pf_layout_t g_upd_layout;

static int update_screen_is(const char *id) {
    return id && strcmp(g_screen, id) == 0;
}

static int update_installing_screen(void) {
    return update_screen_is("32i-update-installing");
}

static int update_on_screen(void) {
    return update_screen_is("32-settings-about") ||
           update_screen_is("32b-update-rolled-back") ||
           update_screen_is("32i-update-installing") ||
           update_screen_is("32x-update-restart-failed");
}

static int update_phase_now(void) {
    if (update_installing_screen()) return PF_UPD_UI_PHASE_INSTALLING;
    if (update_screen_is("32x-update-restart-failed")) return PF_UPD_UI_PHASE_RESTART_FAILED;
    if (update_screen_is("32b-update-rolled-back")) return PF_UPD_UI_PHASE_NOTICE;
    return PF_UPD_UI_PHASE_BROWSE;
}

static void update_portrait_if_layout(void) {
    const char *id;
    if (!g_L) return;
    id = pf_str(g_L->id);
    if (!id || strcmp(id, g_screen) != 0) return;
    g_upd_portrait = g_L->portrait ? 1 : 0;
}

static void update_load_running(void) {
    if (g_run_loaded) return;
    g_run_loaded = 1;
    g_run_ver[0] = 0;
    g_run_build = 0;
    if (pf_update_running(g_run_ver, sizeof g_run_ver, &g_run_build) != 0) {
        g_run_ver[0] = 0;
        g_run_build = 0;
    }
}

static int update_ended(const pf_update_status_t *st) {
    if (!st) return 1;
    if (st->state == PF_UPD_ST_READY || st->state == PF_UPD_ST_FAILED ||
        st->state == PF_UPD_ST_DOWNLOADING)
        return 1;
    if (st->last_check != g_upd_t0) return 1;
    /* Up to date can come back with the same last_check. That still ends
       a check once CHECKING was seen. The tap itself is not that. */
    if (g_upd_saw_check && st->state != PF_UPD_ST_CHECKING) return 1;
    return 0;
}

static void update_read_inputs(int force) {
    int64_t now;
    pf_update_status_t st;
    update_load_running();
    load_time_file();
    now = now_ms();
    if (!force && g_upd_read_at > 0 && now >= g_upd_read_at && now - g_upd_read_at < 500)
        return;
    g_upd_read_at = now;
    if (pf_update_status(&st) != 0) memset(&st, 0, sizeof st);
    g_upd_st = st;
    if (pf_update_settings_get(&g_upd_set) != 0) {
        g_upd_set.check_on = 1;
        g_upd_set.tap_only = 0;
    }
    if (st.state != PF_UPD_ST_ROLLED_BACK) g_upd_ack_done = 0;
    if (g_upd_show_updated) {
        if (!g_upd_latch_seen) {
            g_upd_latch_seen = 1;
            g_upd_latch_check = st.last_check;
        } else if (st.last_check != g_upd_latch_check) {
            g_upd_show_updated = 0;
        }
    }
    if (g_upd_pending && st.state == PF_UPD_ST_CHECKING) g_upd_saw_check = 1;
    if (g_upd_pending && update_ended(&st)) {
        g_upd_pending = 0;
        g_upd_user = 1;
        g_upd_precheck = PF_UPD_UI_GATE_OK;
        /* The 2 min timer may already have fired. Leave the result up
           for 5 s, then the idle return can leave. */
        g_upd_result_until = now + 5000;
    }
}

static void update_ensure(void) {
    pf_upd_ui_in in;
    memset(&in, 0, sizeof in);
    update_load_running();
    load_time_file();
    in.state = g_upd_st.state;
    snprintf(in.offer, sizeof in.offer, "%s", g_upd_st.version);
    in.last_check = g_upd_st.last_check;
    in.error = g_upd_st.error;
    in.link_up = pf_net_link_up();
    in.clock_trusted = pf_clock_trusted();
    in.check_on = g_upd_set.check_on;
    in.tap_only = g_upd_set.tap_only;
    snprintf(in.run_ver, sizeof in.run_ver, "%s", g_run_ver);
    in.run_build = g_run_build;
    in.show_updated = g_upd_show_updated;
    in.user = g_upd_user;
    in.user_pending = g_upd_pending;
    in.user_t0 = g_upd_t0;
    in.now_mono_ms = now_ms();
    in.deadline_mono = g_upd_deadline;
    in.phase = update_phase_now();
    in.opening = g_upd_opening;
    in.ack_done = g_upd_ack_done;
    in.precheck = g_upd_precheck;
    in.format_24 = g_format_24;
    in.now_wall = (int64_t)pf_clock_now();
    in.zone = g_zone;
    in.portrait = g_upd_portrait;
    pf_upd_ui_view(&in, &g_upd_view);
}

static void update_refresh(void) {
    update_portrait_if_layout();
    update_read_inputs(0);
    update_ensure();
}

static int update_name_is(const char *name, const char *base) {
    size_t n;
    if (!name || !base) return 0;
    n = strlen(base);
    if (strncmp(name, base, n) != 0) return 0;
    return name[n] == 0 || name[n] == '.';
}

static int update_mode_index(const char *name) {
    if (!name || strncmp(name, "update.mode[", 12) != 0) return -1;
    if (name[12] < '0' || name[12] > '2' || name[13] != ']') return -1;
    if (name[14] != 0 && name[14] != '.') return -1;
    return name[12] - '0';
}

static int update_body_slot(const char *name) {
    const char *p;
    if (!name) return -1;
    p = strstr(name, "msg.body");
    if (!p) return -1;
    p += 8;
    if (*p == 0) return 0;
    if (*p == '[' && p[1] >= '0' && p[1] <= '4' && p[2] == ']') return p[1] - '0';
    return -1;
}

static void update_on_mode(int tapped) {
    pf_upd_settings cur, next;
    int check_on, tap_only;
    if (pf_update_settings_get(&cur) != 0) {
        cur.check_on = 1;
        cur.tap_only = 0;
    }
    if (!pf_upd_ui_option_write(cur.check_on, cur.tap_only, tapped, &check_on, &tap_only))
        return;
    next.check_on = check_on;
    next.tap_only = tap_only;
    if (pf_update_settings_set(&next) != 0) {
        fprintf(stderr, "pf1007: update setting was not saved\n");
        return;
    }
    if (pf_update_settings_get(&g_upd_set) != 0) {
        g_upd_set.check_on = 1;
        g_upd_set.tap_only = 0;
    }
    update_ensure();
    g_dirty = 1;
}

static void update_on_check(void) {
    int gate;
    if (g_upd_view.button != PF_UPD_UI_BTN_CHECK) return;
    g_upd_user = 1;
    g_upd_sound_sent = 0;
    g_upd_saw_check = 0;
    g_upd_result_until = 0;
    update_read_inputs(1);
    gate = pf_upd_ui_check_gate(pf_net_link_up(), pf_clock_trusted());
    if (gate != PF_UPD_UI_GATE_OK) {
        g_upd_precheck = gate;
        g_upd_pending = 0;
        update_ensure();
        g_dirty = 1;
        return;
    }
    g_upd_t0 = g_upd_st.last_check;
    g_upd_pending = 1;
    g_upd_deadline = now_ms() + PF_UPD_UI_CHECK_MS;
    g_upd_precheck = PF_UPD_UI_GATE_OK;
    pf_update_check_now();
    update_read_inputs(1);
    update_ensure();
    g_dirty = 1;
}

static void update_on_install(void) {
    int played;
    if (update_screen_is("32x-update-restart-failed")) {
        /* Try again. The button stays a hit on this screen. */
    } else if (update_screen_is("32-settings-about") &&
               g_upd_view.button == PF_UPD_UI_BTN_INSTALL) {
        /* Install and restart. */
    } else {
        return;
    }
    go("32i-update-installing");
    present_now();
    played = pf_sound_play("restart") == 0;
    pf_upd_ui_inst_begin(&g_upd_inst, now_ms(), 0, played);
}

static void update_on_ack(void) {
    if (!update_screen_is("32b-update-rolled-back")) return;
    if (!pf_upd_ui_ack(1)) return;
    if (pf_update_clear_rollback() == 0) {
        g_upd_ack_done = 1;
        g_upd_opening = 0;
        update_read_inputs(1);
        go("32-settings-about");
        return;
    }
    fprintf(stderr, "pf1007: rollback ack failed\n");
}

static void open_about(void) {
    g_upd_user = 0;
    g_upd_pending = 0;
    g_upd_saw_check = 0;
    g_upd_result_until = 0;
    g_upd_precheck = PF_UPD_UI_GATE_OK;
    g_upd_sound_sent = 0;
    g_upd_opening = 1;
    update_read_inputs(1);
    update_ensure();
    if (g_upd_st.state == PF_UPD_ST_INSTALLING) {
        g_upd_opening = 0;
        memset(&g_upd_inst, 0, sizeof g_upd_inst);
        go("32i-update-installing");
        return;
    }
    if (g_upd_st.state == PF_UPD_ST_ROLLED_BACK && !g_upd_ack_done) {
        go("32b-update-rolled-back");
        return;
    }
    g_upd_opening = 0;
    go("32-settings-about");
}

static void update_play_edge(void) {
    int sound;
    if (!update_screen_is("32-settings-about")) {
        g_upd_sound_sent = 0;
        return;
    }
    sound = g_upd_view.sound;
    if (sound == PF_UPD_UI_SOUND_NONE) {
        g_upd_sound_sent = 0;
        return;
    }
    if (g_upd_sound_sent == sound) return;
    g_upd_sound_sent = sound;
    if (sound == PF_UPD_UI_SOUND_SUCCESS) pf_sound_play("success");
    else if (sound == PF_UPD_UI_SOUND_FAILURE) pf_sound_play("failure");
}

static void update_pump(void) {
    pf_upd_ui_out prev;
    int force;
    int64_t now;
    if (g_pin || !update_on_screen()) {
        g_upd_sound_sent = 0;
        return;
    }
    now = now_ms();
    if (update_installing_screen()) {
        if (pf_upd_ui_inst_poll(&g_upd_inst, now)) pf_update_request_install();
        if (pf_upd_ui_inst_expired(&g_upd_inst, now)) {
            if (g_upd_inst.failure_sound) pf_sound_play("failure");
            go("32x-update-restart-failed");
            return;
        }
    }
    force = (g_upd_read_at == 0 || now < g_upd_read_at || now - g_upd_read_at >= 500);
    if (g_upd_pending && g_upd_deadline > 0 && now >= g_upd_deadline) force = 1;
    if (force) update_read_inputs(1);
    update_portrait_if_layout();
    prev = g_upd_view;
    update_ensure();
    if ((update_screen_is("32-settings-about") ||
         update_screen_is("32b-update-rolled-back")) &&
        g_upd_st.state == PF_UPD_ST_INSTALLING) {
        memset(&g_upd_inst, 0, sizeof g_upd_inst);
        go("32i-update-installing");
        return;
    }
    if (memcmp(&prev, &g_upd_view, sizeof prev) != 0) g_dirty = 1;
    update_play_edge();
}

static int update_hide(const char *name) {
    const pf_upd_ui_out *v = &g_upd_view;
    if (!name) return 0;
    if (v->updates_hidden) {
        if (strncmp(name, "update.mode", 11) == 0) return 1;
        if (strncmp(name, "update.check", 12) == 0) return 1;
        if (strncmp(name, "update.install", 14) == 0) return 1;
    }
    if (strncmp(name, "update.status.busy", 18) == 0)
        return v->kind != PF_UPD_UI_KIND_BUSY;
    if (strncmp(name, "update.status.icon", 18) == 0)
        return v->kind != PF_UPD_UI_KIND_ALERT;
    if (strncmp(name, "update.status[1]", 16) == 0) return v->lines < 2;
    if (strncmp(name, "update.status[2]", 16) == 0) return v->lines < 3;
    if (strcmp(name, "update.check") == 0) return v->button != PF_UPD_UI_BTN_CHECK;
    if (strncmp(name, "update.check", 12) == 0) {
        if (v->button == PF_UPD_UI_BTN_CHECK || v->button == PF_UPD_UI_BTN_CHECK_OFF) return 0;
        return 1;
    }
    if (strncmp(name, "update.install", 14) == 0)
        return v->button != PF_UPD_UI_BTN_INSTALL;
    return 0;
}

static const char *update_status_line(const char *name) {
    int i;
    if (!name || strncmp(name, "update.status[", 14) != 0) return NULL;
    if (name[14] < '0' || name[14] > '2' || name[15] != ']' || name[16] != 0) return NULL;
    i = name[14] - '0';
    if (i < g_upd_view.lines) return g_upd_view.line[i];
    return "";
}

static const char *update_about_text(const char *name) {
    const char *line;
    if (!name) return NULL;
    if (strcmp(name, "about[0].value") == 0) return g_upd_view.about_value;
    if (strncmp(name, "about[1]", 8) == 0) return "";
    if (strcmp(name, "update.mode.value") == 0) return g_upd_view.mode_value;
    line = update_status_line(name);
    if (line) return line;
    if (strcmp(name, "update.check.label") == 0 || strcmp(name, "update.install.label") == 0)
        return g_upd_view.button_label;
    return NULL;
}

static const char *update_notice_text(const char *name) {
    int bi;
    if (!name || strcmp(g_upd_view.screen, g_screen) != 0) return NULL;
    if (strcmp(name, "title") == 0) return g_upd_view.title;
    if (strcmp(name, "msg.title") == 0 || strcmp(name, "msg.title[0]") == 0)
        return g_upd_view.headline;
    bi = update_body_slot(name);
    if (bi >= 0) {
        if (bi < g_upd_view.body_n) return g_upd_view.body[bi];
        return "";
    }
    if (strcmp(name, "update.install.label") == 0 || strcmp(name, "update.ack.label") == 0)
        return g_upd_view.button_label;
    return NULL;
}

static void update_place_text(pf_el_t *el, int x, int y, int w) {
    int base;
    if (!el) return;
    base = (int)el->at_y - (int)el->y;
    if (base < 16 || base > 40) base = 23;
    el->x = (int16_t)x;
    el->y = (int16_t)y;
    el->w = (int16_t)w;
    if (el->anchor) {
        el->at_x = (int16_t)x;
        el->at_y = (int16_t)(y + base);
    }
}

static const pf_layout_t *update_layout_live(const pf_layout_t *src) {
    int i;
    if (!src || !update_screen_is("32-settings-about")) return src;
    if (src->n <= 0 || src->n > (int)(sizeof g_upd_els / sizeof g_upd_els[0])) return src;
    memcpy(g_upd_els, src->els, (size_t)src->n * sizeof g_upd_els[0]);
    g_upd_layout = *src;
    g_upd_layout.els = g_upd_els;
    g_upd_portrait = src->portrait ? 1 : 0;
    update_read_inputs(0);
    update_ensure();
    for (i = 0; i < src->n; i++) {
        const char *name = pf_str(g_upd_els[i].name);
        int x = 0, y = 0, w = 0;
        if (!name) continue;
        if (strcmp(name, "update.status[0]") == 0 || strcmp(name, "update.status[1]") == 0 ||
            strcmp(name, "update.status[2]") == 0) {
            pf_upd_ui_status_geom(g_upd_portrait, g_upd_view.kind, g_upd_view.lines,
                                  g_upd_view.button, g_upd_view.updates_hidden,
                                  name[14] - '0', &x, &y, &w);
            update_place_text(&g_upd_els[i], x, y, w);
        } else if (strcmp(name, "update.status.busy") == 0 ||
                   strcmp(name, "update.status.icon") == 0) {
            pf_upd_ui_mark_geom(g_upd_portrait, g_upd_view.kind, g_upd_view.lines, &x, &y);
            g_upd_els[i].x = (int16_t)x;
            g_upd_els[i].y = (int16_t)y;
        }
    }
    return &g_upd_layout;
}

static int update_parse_u32(const char *s, uint32_t *out) {
    uint32_t v = 0;
    int any = 0;
    if (!s || !out) return -1;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') {
        uint32_t d = (uint32_t)(*s - '0');
        if (v > (0xffffffffu - d) / 10u) return -1;
        v = v * 10u + d;
        any = 1;
        s++;
    }
    if (*s == '\n' || *s == '\r') s++;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    if (*s || !any) return -1;
    *out = v;
    return 0;
}

static void update_remember_build(void) {
    char buf[64];
    char line[32];
    size_t n = 0;
    uint32_t old = 0;
    int nwrite;
    update_load_running();
    if (pf_config_read("ui/last_build", buf, sizeof buf, &n) == 0 && n < sizeof buf) {
        buf[n] = 0;
        if (update_parse_u32(buf, &old) == 0 && g_run_build > old) g_upd_show_updated = 1;
    }
    nwrite = snprintf(line, sizeof line, "%u\n", (unsigned)g_run_build);
    if (nwrite > 0) pf_config_write("ui/last_build", line, (size_t)nwrite, 0);
}

static void on_settings_click(const char *name) {
    be_prefs_t p;
    g_settings_idle_at = now_ms();
    if (strcmp(g_screen, "30-settings") == 0 && strcmp(name, "done") == 0) {
        return_to_slideshow(0);
        return;
    }
    if (strcmp(g_screen, "30-settings") == 0 &&
        (strcmp(name, "page.next") == 0 || strcmp(name, "page.prev") == 0)) {
        if (strcmp(name, "page.next") == 0 && g_set_page < 1) g_set_page++;
        if (strcmp(name, "page.prev") == 0 && g_set_page > 0) g_set_page--;
        g_dirty = 1;
        return;
    }
    if (strcmp(g_screen, "30-settings") == 0 && strncmp(name, "clockfmt", 8) == 0) {
        if (strcmp(name, "clockfmt[0]") == 0) set_format(0);
        else if (strcmp(name, "clockfmt[1]") == 0) set_format(1);
        return;
    }
    if (strcmp(g_screen, "30-settings") == 0 && strcmp(name, "set.timezone") == 0) {
        g_tz_page = 0;
        go("37-time-zone");
        return;
    }
    /* Landscape page 2 keeps About and Restart on the first two rows and
       uses the next two for time zone and clock format.
       The portrait list (no pager) is the rotation preference, or the panel
       while automatic is on. The asan suite sets g_portrait without choosing
       rotation, and still pages. */
    if (strcmp(g_screen, "30-settings") == 0 && g_set_page > 0 && !settings_list_portrait()) {
        if (strcmp(name, "set.sources") == 0) { open_about(); return; }
        if (strcmp(name, "set.wifi") == 0) { go("35-settings-restart-reset"); return; }
        if (strcmp(name, "set.slideshow") == 0) {
            g_tz_page = 0;
            go("37-time-zone");
            return;
        }
    }
    if (strcmp(name, "set.slideshow") == 0) { go("31-settings-slideshow"); return; }
    if (strcmp(name, "set.about") == 0) { open_about(); return; }
    if (strcmp(name, "set.screen") == 0) { go("33-settings-screen"); return; }
    if (strcmp(name, "set.rotation") == 0) { go("34-settings-rotation"); return; }
    if (strcmp(name, "set.power") == 0) { go("35-settings-restart-reset"); return; }
    if (strcmp(name, "set.wifi") == 0) {
        g_from_settings = 1;
        g_page = 0;
        g_open_warn = 0;
        be_wifi_refresh();
        go("36-settings-wifi");
        return;
    }
    if (strcmp(name, "set.sources") == 0) {
        g_sources_settings = 1;
        go(sources_home());
        return;
    }
    if (strcmp(name, "back") == 0) { go("30-settings"); return; }
    if (strcmp(g_screen, "31-settings-slideshow") == 0) {
        if (strcmp(name, "interval.minus") == 0 || strcmp(name, "interval.plus") == 0) return;
        be_prefs_get(&p);
        if (strcmp(name, "shuffle[0]") == 0) p.shuffle = 1;
        else if (strcmp(name, "shuffle[1]") == 0) p.shuffle = 0;
        else if (strcmp(name, "captions[0]") == 0) p.captions = 0;
        else if (strcmp(name, "captions[1]") == 0) p.captions = 1;
        else if (strcmp(name, "captions[2]") == 0) p.captions = 2;
        else {
            fprintf(stderr, "pf1007: unhandled %s on %s\n", name, g_screen);
            note_unhandled();
            return;
        }
        be_prefs_set(&p);
        if (g_slide) {
            pf_slide_set_interval(g_slide, p.interval_s);
            pf_slide_set_captions(g_slide, p.captions);
        }
        g_dirty = 1;
        return;
    }
    if (strcmp(g_screen, "32-settings-about") == 0) {
        int mode = update_mode_index(name);
        if (mode >= 0) {
            update_on_mode(mode);
            return;
        }
        if (update_name_is(name, "update.check")) {
            update_on_check();
            return;
        }
        if (update_name_is(name, "update.install")) {
            update_on_install();
            return;
        }
    }
    if (strcmp(g_screen, "32x-update-restart-failed") == 0 &&
        update_name_is(name, "update.install")) {
        update_on_install();
        return;
    }
    if (strcmp(g_screen, "32b-update-rolled-back") == 0 &&
        update_name_is(name, "update.ack")) {
        update_on_ack();
        return;
    }
    if (strncmp(name, "set.", 4) == 0 || strncmp(name, "update.", 7) == 0) {
        fprintf(stderr, "pf1007: %s is not opened from here\n", name);
        return;
    }
    fprintf(stderr, "pf1007: unhandled %s on %s\n", name, g_screen);
    note_unhandled();
}

static void on_slide_click(const char *name) {
    int64_t t = now_ms();
#ifdef PF_DEV_HOOK
    /* fault clock night: a touch shows 20d and does not open the day bar. */
    if (pf_dev_fault_clock_night()) {
        g_night_note = 1;
        g_dirty = 1;
        return;
    }
#endif
    /* The gesture already acted on this lift. A second zone click is the
       press object, which is the centre when a swipe started there. */
    if (g_slide_gest) {
        g_slide_gest = 0;
        return;
    }
    if (!g_photos) return;
    if ((strcmp(name, "zone.prev") == 0 || strcmp(name, "zone.next") == 0 ||
         strcmp(name, "tap.prev") == 0 || strcmp(name, "tap.next") == 0) &&
        take_samples_on_nav())
        return;
    if (strcmp(name, "zone.prev") == 0) pf_show_tap(g_photos, t, 10, 10);
    else if (strcmp(name, "zone.next") == 0)
        pf_show_tap(g_photos, t, g_portrait ? 700 : 1000, 10);
    else if (strcmp(name, "zone.centre") == 0)
        pf_show_tap(g_photos, t, g_portrait ? 400 : 640, 10);
    else if (strcmp(name, "tap.prev") == 0) {
        PF_TRACE(pf_trace_gesture("bar", "prev"));
        pf_show_button(g_photos, t, -1);
    } else if (strcmp(name, "tap.next") == 0) {
        PF_TRACE(pf_trace_gesture("bar", "next"));
        pf_show_button(g_photos, t, 1);
    } else if (strcmp(name, "tap.pause") == 0) {
        PF_TRACE(pf_trace_gesture("bar", "pause"));
        const char *before = pf_show_screen(g_photos, t);
        pf_show_button(g_photos, t, 0);
        /* The bar stays up. Swap the glyph in the 120x112 control. A full
           redraw would paint the layout's pause icon again. */
        if (before && g_slide && pf_slide_bar_up(g_slide, t) &&
            strcmp(before, pf_show_screen(g_photos, t)) == 0) {
            pf_render_pause_play(pf_slide_paused(g_slide));
            g_dirty = 0;
            return;
        }
    } else {
        fprintf(stderr, "pf1007: unhandled %s on slideshow\n", name);
        note_unhandled();
    }
    g_dirty = 1;
    present_now();
}

static const char *busy_title(void) {
    if (g_kind == KIND_OFF) return "Turning off\xe2\x80\xa6";
    if (g_kind == KIND_RESET) return "Resetting\xe2\x80\xa6";
    return "Restarting\xe2\x80\xa6";
}

static void show_busy(int kind) {
    g_kind = kind;
    g_act = ACT_BUSY;
    g_fail_title[0] = 0;
    g_fail_body[0] = 0;
    g_dirty = 1;
    present_now();
}

static void show_fail(const char *title, const char *body) {
    snprintf(g_fail_title, sizeof g_fail_title, "%s", title ? title : "");
    snprintf(g_fail_body, sizeof g_fail_body, "%s", body ? body : "");
    g_act = ACT_FAIL;
    g_idle_at = now_ms();
    g_dirty = 1;
    present_now();
}

static void do_restart(void) {
    if (g_act == ACT_BUSY) return;
    show_busy(KIND_RESTART);
    fprintf(stderr, "pf1007: restart\n");
    sync();
    if (pf_priv_request(PF_PRIV_REBOOT, NULL) != 0) {
        fprintf(stderr, "pf1007: reboot failed\n");
        show_fail("Couldn't restart", "Nothing was changed.");
    }
}

static void do_poweroff(void) {
    if (g_act == ACT_BUSY) return;
    show_busy(KIND_OFF);
    fprintf(stderr, "pf1007: power off\n");
    sync();
    if (pf_priv_request(PF_PRIV_POWEROFF, NULL) != 0) {
        fprintf(stderr, "pf1007: poweroff failed\n");
        show_fail("Couldn't turn off", "Nothing was changed.");
    }
}

static void do_reset(void) {
    int rc;
    if (g_act == ACT_BUSY) return;
    if (g_reset_saved) {
        show_busy(KIND_RESTART);
        fprintf(stderr, "pf1007: restart\n");
        sync();
        if (pf_priv_request(PF_PRIV_REBOOT, NULL) != 0) {
            fprintf(stderr, "pf1007: reboot failed\n");
            show_fail("Couldn't reset", "The reset is saved. The frame did not restart.");
        }
        return;
    }
    show_busy(KIND_RESET);
    fprintf(stderr, "pf1007: factory reset\n");
    rc = pf_reset_run(g_erase);
    if (rc != 0 && !pf_reset_config_saved()) {
        fprintf(stderr, "pf1007: factory reset failed\n");
        show_fail("Couldn't reset", "Nothing was changed.");
        return;
    }
    g_reset_saved = 1;
    g_setup_done = 0;
    sync();
    if (pf_priv_request(PF_PRIV_REBOOT, NULL) != 0) {
        fprintf(stderr, "pf1007: reboot failed\n");
        show_fail("Couldn't reset", "The reset is saved. The frame did not restart.");
    }
}

static void do_rollback(void) {
    char slot[8];
    if (g_act == ACT_BUSY) return;
    if (!pf_reset_other_slot(slot, sizeof slot)) {
        fprintf(stderr, "pf1007: rollback failed\n");
        show_fail("Couldn't go back", "Nothing was changed.");
        return;
    }
    show_busy(KIND_ROLLBACK);
    fprintf(stderr, "pf1007: rollback\n");
    if (pf_priv_request(PF_PRIV_ROLLBACK, slot) != 0) {
        fprintf(stderr, "pf1007: rollback failed\n");
        show_fail("Couldn't go back", "Nothing was changed.");
    }
}

/* Cancel on 11. A rollback confirm returns to the reset form. A splash
   opening continues a normal boot. Settings returns to the screen that
   opened 11. After the new config is durable, the landing is first boot. */
static void cancel_recovery(void) {
    int saved = g_reset_saved;
    int splash;
    const char *dest;
    if (g_rollback) {
        g_rollback = 0;
        g_act = ACT_NONE;
        g_fail_title[0] = 0;
        g_fail_body[0] = 0;
        g_idle_at = now_ms();
        g_dirty = 1;
        return;
    }
    g_rollback = 0;
    if (saved) {
        g_setup_done = 0;
        g_show_slide = 0;
        go("01-welcome");
        return;
    }
    splash = strncmp(g_back, "B0", 2) == 0 || strncmp(g_back, "B1", 2) == 0 ||
             strncmp(g_back, "B2", 2) == 0 || !g_back[0];
    if (splash) {
        int photos = g_photos && pf_show_count(g_photos) > 0;
        dest = pf_boot_landing(0, g_setup_done, photos);
        if (g_setup_done && photos) {
            enter_slideshow();
            return;
        }
        if (g_setup_done) {
            g_show_slide = 1;
            go("20e-no-photos-yet");
            return;
        }
        go(dest);
        return;
    }
    go(g_back[0] ? g_back : "01-welcome");
}

/* User photos count first, including an open user show. Built-in defaults
   count only when there is no user photo, so Start is not stuck off. */
static int user_photo_cached(void) {
    if (pf_dir_has_photos(g_photo_resolved)) return 1;
    if (g_photos && pf_show_count(g_photos) > 0 && !g_using_defaults) return 1;
    if (g_using_defaults && g_photos && pf_show_count(g_photos) > 0) return 1;
    return pf_dir_has_photos(pf_defaults_dir());
}

static int start_el(const char *name) {
    return name && (strcmp(name, "start") == 0 || strncmp(name, "start.", 6) == 0);
}

static void on_click(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    (void)ud;
    if (g_blank || !name || g_act == ACT_BUSY) return;
    if (update_installing_screen()) return;
    g_colors_idle_at = now_ms();
    if (strcmp(g_screen, "11-recovery-confirm") == 0) g_idle_at = now_ms();
    g_clicks++;
    if (el->kind == PF_EL_KEY || hold_ms_for(name)) return;
    if (ignored(name, 0)) return;
    /* Before note_tap, so a disabled Start does not arm the same-name lock. */
    if (strcmp(name, "start") == 0 && strcmp(g_screen, "09-done") == 0 &&
        !user_photo_cached())
        return;
    /* Doing it before ignored() made every click fall inside the open window. */
    if (settings_tree()) g_settings_idle_at = now_ms();
    note_tap(name);
    if (settings_screen()) {
        on_settings_click(name);
        return;
    }
    if (g_show_slide) {
        on_slide_click(name);
        return;
    }
    if (strcmp(name, "start") == 0) {
        if (strcmp(g_screen, "09-done") == 0) {
            int user_show = g_photos && !g_using_defaults && pf_show_count(g_photos) > 0;
            be_setup_done();
            g_setup_done = 1;
            /* No user photo: open the built-in defaults. show_samples enters
               the slideshow itself. A missing defaults dir leaves that to
               enter_slideshow, which lands on 20e. */
            if (!pf_dir_has_photos(g_photo_resolved) && !user_show)
                show_samples();
            if (!g_show_slide) enter_slideshow();
            apply_ready_light(0);
            return;
        }
        g_from_settings = 0;
        open_wifi_list();
        return;
    }
    if (strcmp(name, "back") == 0) {
        if (strcmp(g_screen, "36-settings-wifi") == 0) {
            g_from_settings = 0;
            go("30-settings");
        } else if (strcmp(g_screen, "02-wifi-list") == 0 || strcmp(g_screen, "02-wifi-list-scanning") == 0 ||
            strcmp(g_screen, "02-wifi-list-looking") == 0 ||
            strcmp(g_screen, "02e-wifi-none") == 0)
            go("01-welcome");
        else if (strcmp(g_screen, "03-wifi-password") == 0 ||
                 strcmp(g_screen, "03n-network-name") == 0 ||
                 strcmp(g_screen, "02o-open-network") == 0) back_wifi();
        else if (strcmp(g_screen, "04e-wifi-wrong-password") == 0) back_wifi();
        else if (strcmp(g_screen, "05-sources") == 0 || strcmp(g_screen, "05b-sources-problem") == 0 ||
                 strcmp(g_screen, "05e-sources-empty") == 0) {
            if (g_sources_settings) {
                g_sources_settings = 0;
                go("30-settings");
            } else {
                open_wifi_list();
            }
        }
        else if (strcmp(g_screen, "05m-nas-code-mismatch") == 0) go(sources_home());
        else if (strcmp(g_screen, "05s-settings-photo-sources") == 0 ||
                 strcmp(g_screen, "05y-settings-sources-syncing") == 0) {
            g_sources_settings = 0;
            go("30-settings");
        }
        else if (form_screen()) go(sources_home());
        else if (strcmp(g_screen, "06k-synology-keyboard") == 0 ||
                 strcmp(g_screen, "06kp-synology-password") == 0)
            go("06a-synology-form");
        else if (strcmp(g_screen, "06t-synology-trust") == 0) {
            be_source_check_cancel();
            wipe_pw();
            go("06a-synology-form");
        } else if (strcmp(g_screen, "06e-source-unreachable") == 0 ||
                   strcmp(g_screen, "06x-link-expired") == 0 ||
                   strcmp(g_screen, "06r-relay-down") == 0 ||
                   strcmp(g_screen, "06w-no-wifi") == 0 ||
                   strcmp(g_screen, "06tm-clock-closed") == 0 ||
                   strcmp(g_screen, "06z-clock-unset") == 0)
            go("06a-synology-form");
        else if (strcmp(g_screen, "06f-certificate-invalid") == 0) go(sources_home());
        else if (strcmp(g_screen, "07-source-detail") == 0 ||
                 strcmp(g_screen, "07y-source-detail-syncing") == 0 ||
                 strcmp(g_screen, "07z-source-storage-full") == 0)
            go(sources_home());
        else if (strcmp(g_screen, "07c-remove-confirm") == 0 ||
                 strcmp(g_screen, "07h-remove-holding") == 0 ||
                 strcmp(g_screen, "07l-remove-last-source") == 0)
            open_detail();
        else if (strncmp(g_screen, "08", 2) == 0) go("05-sources");
        else if (strcmp(g_screen, "09-done") == 0) go("08-preferences");
        else if (strcmp(g_screen, "12-power-menu") == 0) close_power_menu();
        else if (strcmp(g_screen, "37c-time-cities") == 0)
            go("37r-time-regions");
        else if (strcmp(g_screen, "37r-time-regions") == 0)
            go("37-time-zone");
        else if (strncmp(g_screen, "37", 2) == 0) {
            g_set_page = 1;
            go("30-settings");
        }
        else if (strncmp(g_screen, "38", 2) == 0) {
            if (g_night_from_setup) go("08-preferences");
            else go("33-settings-screen");
        }
        else if (strcmp(g_screen, "33-settings-screen") == 0 ||
                 strcmp(g_screen, "34-settings-rotation") == 0 ||
                 strcmp(g_screen, "35-settings-restart-reset") == 0)
            go("30-settings");
        return;
    }
    if (strcmp(name, "cancel") == 0) {
        if (strcmp(g_screen, "06c-synology-checking") == 0) {
            be_source_check_cancel();
            g_wait = 0;
            g_clock_hold = 0;
            /* Cancel keeps the link and the password. */
            go("06a-synology-form");
            return;
        }
        be_wifi_pump(now_ms());
        be_wifi_cancel();
        back_wifi();
        return;
    }
    if (tz_click(name)) return;
    if (strncmp(name, "net[", 4) == 0) {
        int slot = net_slot(name);
        const pf_wifi_row_t *r;
        const char *st;
        if (slot < 0 || name[6] != 0) return;
        r = row_at(slot);
        if (!r) st = "missing skip";
        else if (r->disabled) st = "disabled skip";
        else if (row_connected(r)) st = "connected skip";
        else if (row_saved(r)) st = "saved";
        else if (r->sec == BE_SEC_OPEN) st = "open";
        else st = "new";
        /* Row state only. The SSID, its hex, and the stored key stay out. */
        fprintf(stderr, "pf1007: wifi tap row state=%s\n", st);
        if (!r || r->disabled || row_connected(r)) return;
        g_fail_st = BE_OK;
        g_show = 0;
        g_show_until = 0;
        g_password[0] = 0;
        snprintf(g_ssid, sizeof g_ssid, "%s", r->ssid);
        if (row_saved(r)) {
            g_open_warn = 0;
            begin_saved_connect();
            return;
        }
        if (r->sec == BE_SEC_OPEN) {
            g_open_warn = 1;
            go("02o-open-network");
            return;
        }
        g_open_warn = 0;
        go("03-wifi-password");
        return;
    }
    if (strcmp(name, "scan") == 0 || strcmp(name, "rescan") == 0) {
        if (g_wifi && !pf_wifi_sched_scan_enabled(g_wifi)) return;
        if (g_wifi) pf_wifi_sched_scan_again(g_wifi, now_ms());
        fprintf(stderr, "pf1007: scan again\n");
        g_page = 0;
        if (strcmp(g_screen, "36-settings-wifi") == 0) {
            g_dirty = 1;
            return;
        }
        go("02-wifi-list-scanning");
        return;
    }
    if (strcmp(name, "page.next") == 0 || strcmp(name, "page.prev") == 0) {
        int pages;
        if (g_wifi) pf_wifi_sched_page_change(g_wifi, now_ms());
        pages = wifi_pages();
        if (strcmp(name, "page.next") == 0 && g_page + 1 < pages) g_page++;
        if (strcmp(name, "page.prev") == 0 && g_page > 0) g_page--;
        g_dirty = 1;
        return;
    }
    if (strcmp(name, "type-name") == 0) {
        g_open_warn = 0;
        go("03n-network-name");
        return;
    }
    if (strcmp(name, "show") == 0) {
        g_show = !g_show;
        g_show_until = g_show ? now_ms() + 5000 : 0;
        g_dirty = 1;
        return;
    }
    if (strcmp(name, "continue") == 0) {
        if (night_screen()) {
            if (strcmp(g_screen, "38e-night-equal") == 0) return;
            go(g_night_from_setup ? "08-preferences" : "33-settings-screen");
            return;
        }
        if (strcmp(g_screen, "04s-wifi-connected") == 0) {
            if (g_from_settings) {
                be_wifi_refresh();
                go("36-settings-wifi");
            }
            else {
                g_sources_settings = 0;
                go("05-sources");
            }
        }
        else if (strcmp(g_screen, "06s-synology-added") == 0) go(sources_home());
        else if (strncmp(g_screen, "05", 2) == 0) {
            if (!g_sources_settings) go("08-preferences");
        }
        else {
            be_prefs_t p;
            if (be_prefs_get(&p) == BE_OK) {
                /* 08 preselects Auto and writes it only if the user never tapped. */
                if (strncmp(g_screen, "08", 2) == 0) {
                    if (!g_theme_picked) p.theme = 3;
                } else {
                    p.theme = g_night ? 2 : 1;
                }
                be_prefs_set(&p);
            }
            go("09-done");
        }
        return;
    }
    if (strcmp(name, "retry") == 0) {
        if (strcmp(g_screen, "06e-source-unreachable") == 0 ||
            strcmp(g_screen, "06z-clock-unset") == 0 ||
            strcmp(g_screen, "06tm-clock-closed") == 0 ||
            strcmp(g_screen, "06r-relay-down") == 0 ||
            strcmp(g_screen, "06f-certificate-invalid") == 0 ||
            strcmp(g_screen, "06w-no-wifi") == 0) {
            start_link_check();
        }
        else if (strcmp(g_screen, "04e-wifi-wrong-password") == 0 && g_saved_join)
            begin_saved_connect();
        else if (strcmp(g_screen, "02o-open-network") == 0 ||
                 (strcmp(g_screen, "04e-wifi-wrong-password") == 0 && g_open_warn))
            begin_connect("");
        else if (strcmp(g_screen, "04e-wifi-wrong-password") == 0 &&
                 (g_fail_st == BE_UNREACHABLE || pf_sntp_denied()))
            begin_connect(g_password);
        else go("03-wifi-password");
        return;
    }
    if (strcmp(name, "other-net") == 0) { back_wifi(); return; }
    if (strncmp(name, "src[", 4) == 0 && name[strlen(name) - 1] == ']') {
        be_source_t list[8];
        int n = 0;
        int slot = -1;
        if (!src_index(name, &slot)) return;
        if (be_sources_list(list, 8, &n) != BE_OK || slot >= n) return;
        snprintf(g_src_id, sizeof g_src_id, "%s", list[slot].id);
        open_detail();
        return;
    }
    if (strcmp(name, "add") == 0) {
        reset_link_draft();
        go(pf_source_add_screen());
        return;
    }
    if (strcmp(name, "link") == 0 && (form_screen() || strcmp(g_screen, "06k-synology-keyboard") == 0)) {
        open_link_keyboard();
        return;
    }
    if (strcmp(name, "password") == 0 && form_screen()) {
        open_pw_keyboard();
        return;
    }
    if (strcmp(name, "connect") == 0 && form_screen()) {
        start_link_check();
        return;
    }
    if (strcmp(name, "trust") == 0 || strncmp(name, "trust.", 6) == 0) return;
    if (strcmp(name, "no-match") == 0) {
        be_source_check_cancel();
        go("06a-synology-form");
        return;
    }
    if (strcmp(name, "edit") == 0) { go("06a-synology-form"); return; }
    if (strcmp(name, "skip") == 0 && strncmp(g_screen, "06", 2) == 0) {
        be_source_check_cancel();
        go(sources_home());
        return;
    }
    if (strcmp(name, "wifi") == 0 && strcmp(g_screen, "06w-no-wifi") == 0) {
        if (g_sources_settings || g_from_settings) {
            be_wifi_refresh();
            go("36-settings-wifi");
        } else open_wifi_list();
        return;
    }
    if (strcmp(name, "helper-changed") == 0 || strncmp(name, "helper-changed.", 15) == 0) {
        be_link_facts_t facts;
        memset(&facts, 0, sizeof facts);
        facts.photos = -1;
        be_source_link_facts(&facts);
        if (!facts.presented[0] || !facts.pinned[0]) return;
        go(sources_home());
        return;
    }
    if (strcmp(name, "back-sources") == 0) {
        go(sources_home());
        return;
    }
    if (strcmp(name, "done") == 0 && strncmp(g_screen, "07", 2) == 0) {
        go(sources_home());
        return;
    }
    if (strcmp(name, "remove") == 0) {
        int n = 0;
        be_sources_list(NULL, 0, &n);
        go(pf_source_remove_screen(n));
        return;
    }
    if (strcmp(name, "check") == 0) {
        fprintf(stderr, "pf1007: check %d\n", (int)be_source_check(g_src_id));
        return;
    }
    if (strcmp(name, "dlg.keep") == 0) { g_keep = !g_keep; g_dirty = 1; return; }
    if (strcmp(name, "dlg.cancel") == 0) { open_detail(); return; }
    if (strcmp(name, "skip") == 0) { go("09-done"); return; }
    if (strcmp(name, "sleep.change") == 0) {
        show_night(strncmp(g_screen, "08", 2) == 0);
        return;
    }
    if (strncmp(name, "theme[", 6) == 0 && name[6] >= '0' && name[6] <= '9' && name[7] == ']') {
        int idx = name[6] - '0';
        if (idx > 3) return;
        colors_on_pick(idx);
        return;
    }
    if (strcmp(name, "done") == 0) {
        if (night_screen()) {
            if (strcmp(g_screen, "38e-night-equal") == 0) return;
            go(g_night_from_setup ? "08-preferences" : "33-settings-screen");
            return;
        }
        go("08-preferences");
        return;
    }
    if (strcmp(name, "sound.test") == 0) {
        fprintf(stderr, "pf1007: sound test is not implemented\n");
        return;
    }
    if (strcmp(name, "pm.settings") == 0) {
        g_menu_deadline = 0;
        g_menu_from_slide = 0;
        g_sources_settings = 0;
        g_set_page = 0;
        g_show_slide = 0;
        go("30-settings");
        return;
    }
    if (strcmp(name, "pm.restart") == 0 || strcmp(name, "rr.restart") == 0) {
        do_restart();
        return;
    }
    if (strcmp(name, "pm.cancel") == 0) {
        close_power_menu();
        return;
    }
    if (strcmp(name, "rr.reset") == 0) {
        g_show_slide = 0;
        go("11-recovery-confirm");
        return;
    }
    if (strcmp(name, "rec.cancel") == 0) {
        cancel_recovery();
        return;
    }
    if (strcmp(name, "rec.prev") == 0) {
        char slot[8];
        if (strcmp(g_screen, "11-recovery-confirm") != 0) return;
        if (g_rollback) return;
        if (!pf_reset_other_slot(slot, sizeof slot)) return;
        g_rollback = 1;
        g_idle_at = now_ms();
        g_dirty = 1;
        return;
    }
    if (strcmp(name, "rec.erase") == 0) {
        if (g_rollback) return;
        g_erase = !g_erase;
        g_dirty = 1;
        return;
    }
    if (strncmp(name, "interval.", 9) == 0 || strncmp(name, "shuffle[", 8) == 0 ||
        strncmp(name, "sleep.mode[", 11) == 0 || strncmp(name, "brightness[", 11) == 0 ||
        strncmp(name, "sound.", 6) == 0) {
        be_prefs_t p;
        if (strcmp(name, "interval.minus") == 0 || strcmp(name, "interval.plus") == 0) return;
        be_prefs_get(&p);
        if (strcmp(name, "shuffle[0]") == 0) p.shuffle = 1;
        if (strcmp(name, "shuffle[1]") == 0) p.shuffle = 0;
        if (g_slide && (strcmp(name, "shuffle[0]") == 0 || strcmp(name, "shuffle[1]") == 0))
            pf_slide_set_shuffle(g_slide, p.shuffle);
        if (strcmp(name, "sleep.mode[0]") == 0) {
            p.sleep_scheduled = 1;
            be_prefs_set(&p);
            g_dirty = 1;
            if (strcmp(g_screen, "08n-preferences-never") == 0) go("08-preferences");
            return;
        }
        if (strcmp(name, "sleep.mode[1]") == 0) {
            p.sleep_scheduled = 0;
            be_prefs_set(&p);
            g_dirty = 1;
            if (strncmp(g_screen, "08", 2) == 0) go("08n-preferences-never");
            return;
        }
        if (night_screen() && strncmp(name, "brightness[", 11) == 0 && name[12] == ']') {
            p.dark_off = name[11] == '0' ? 1 : 0;
            be_prefs_set(&p);
            g_dirty = 1;
            return;
        }
        if (strcmp(name, "brightness[0]") == 0) p.brightness = 0;
        if (strcmp(name, "brightness[1]") == 0) p.brightness = 1;
        if (strcmp(name, "brightness[2]") == 0) p.brightness = 2;
        if (strcmp(name, "brightness[3]") == 0) p.brightness = 3;
        be_prefs_set(&p);
        g_dirty = 1;
        if (g_light_live && strncmp(name, "brightness[", 11) == 0)
            light_refresh_at(now_ms());
        return;
    }
    if (strcmp(g_screen, "34-settings-rotation") == 0 && strncmp(name, "rot[", 4) == 0) {
        if (name[4] == '0') {
            if (pf_accel_present()) choose_auto();
        } else if (name[4] == '1') write_orient(0);
        else if (name[4] == '2') write_orient(1);
        return;
    }
    /* The URL and password fields are hits. A tap means the field is already
       the one being typed. It is not a key, and it does not rebuild the screen. */
    if (strcmp(name, "field") == 0 &&
        (keyboard_screen() || strcmp(g_screen, "03-wifi-password-symbols") == 0))
        return;
    fprintf(stderr, "pf1007: unhandled %s on %s\n", name, g_screen);
    note_unhandled();
}

static void load_prefs(void) {
    g_prefs_ok = be_prefs_get(&g_prefs) == BE_OK;
}

/* Auto follows the sun. Room is the old light-sensor theme and stays 0. */
static int colors_trusted(void) {
    if (!pf_clock_trusted()) return 0;
#ifdef PF_DEV_HOOK
    if (pf_dev_fault_clock_closed()) return 0;
#endif
    return 1;
}

static int colors_to_local(void *ud, time_t utc, struct tm *out) {
    return pf_zone_local(ud ? (const char *)ud : "", utc, out, NULL);
}

static int colors_to_utc(void *ud, const struct tm *local, time_t *utc) {
    return pf_zone_utc(ud ? (const char *)ud : "", local, utc);
}

static int theme_slot_of(int stored) {
    if (stored == 3) return 0;
    if (stored == 1) return 2;
    if (stored == 2) return 3;
    return 1;
}

static int theme_stored_of(int slot) {
    if (slot == 0) return 3;
    if (slot == 2) return 1;
    if (slot == 3) return 2;
    return 0;
}

static int theme_stored_now(void) {
    int stored = g_prefs_ok ? g_prefs.theme : 0;
    if (stored < 0 || stored > 3) stored = 0;
    return stored;
}

/* First-boot 08 shows Auto before anything is written. A restart still sees 0. */
static int colors_preview_auto(void) {
    return !g_theme_picked && !g_setup_done && theme_stored_now() == 0 &&
           strncmp(g_screen, "08", 2) == 0;
}

static int colors_effective_theme(void) {
    if (colors_preview_auto()) return 3;
    return theme_stored_now();
}

static int theme_display_slot(void) {
    if (colors_preview_auto()) return 0;
    return theme_slot_of(theme_stored_now());
}

static int colors_where(void) {
    if (strncmp(g_screen, "08", 2) == 0) return PF_SUN_WHERE_SETUP;
    if (g_night_from_setup && strncmp(g_screen, "38", 2) == 0) return PF_SUN_WHERE_SETUP;
    if (settings_tree()) return PF_SUN_WHERE_SETTINGS;
    return PF_SUN_WHERE_SLIDE;
}

static int colors_idle_ms(int64_t t) {
    int64_t d;
    if (g_colors_idle_at <= 0 || t < g_colors_idle_at) return 0;
    d = t - g_colors_idle_at;
    if (d > 600000) d = 600000;
    return (int)d;
}

static void colors_query(pf_sun_query *q, int theme) {
    const pf_tz_place *place;
    memset(q, 0, sizeof *q);
    load_time_file();
    place = pf_tz_lookup(g_zone);
    q->theme = theme;
    q->trusted = colors_trusted();
    q->have_place = place ? 1 : 0;
    q->kind_none = (place && place->kind_none) ? 1 : 0;
    if (place) {
        q->lat = place->lat;
        q->lon = place->lon;
        q->city = place->city;
    }
    q->now = pf_clock_now();
    q->format_24 = g_format_24;
    q->to_local = colors_to_local;
    q->to_utc = colors_to_utc;
    q->ud = g_zone;
}

/* 1 when the applied line or, if touch_palette, the palette changed.
   Theme 0/1/2 from a tick pass touch_palette 0 so g_night stays put. */
static int colors_commit(const pf_sun_view *v, int theme, int touch_palette) {
    int night_before = g_night;
    int old_on = g_colors_applied.line_on;
    char old_line[160];
    int changed;
    snprintf(old_line, sizeof old_line, "%s", g_colors_applied.line);
    if (touch_palette) {
        if (theme == 3) g_night = v->night ? 1 : 0;
        else if (theme == 1) g_night = 0;
        else g_night = 1;
        g_bright_night = (theme == 3 || theme == 1) ? 0 : 1;
    }
    g_colors_applied = *v;
    g_colors_theme = theme;
    g_colors_fmt = v->format_24 ? 1 : 0;
    g_colors_have_pending = 0;
    changed = (touch_palette && g_night != night_before) || old_on != v->line_on ||
              (v->line_on && strcmp(old_line, v->line) != 0);
    return changed;
}

static int colors_due(int theme, time_t now) {
    if (theme != 3 || !colors_trusted()) return 0;
    if (!g_colors_have_pending && g_colors_applied.armed &&
        g_colors_applied.switch_utc <= now)
        return 1;
    if (g_colors_have_pending && g_colors_pending.armed &&
        g_colors_pending.switch_utc <= now)
        return 1;
    return 0;
}

static void colors_on_pick(int slot) {
    be_prefs_t p;
    pf_sun_query q;
    pf_sun_view v;
    int theme = theme_stored_of(slot);
    int stored;
    g_theme_picked = 1;
    if (be_prefs_get(&p) != BE_OK) memset(&p, 0, sizeof p);
    /* Already stored: do not rewrite prefs. The 08 preview shows Auto while
       the file still says 0, so tapping Auto (3) still writes. */
    stored = p.theme;
    if (stored < 0 || stored > 3) stored = 0;
    if (stored != theme) {
        p.theme = theme;
        be_prefs_set(&p);
    }
    load_prefs();
    colors_query(&q, theme);
    pf_sun_compute(&q, &v);
    colors_commit(&v, theme, 1);
    g_colors_ready = 1;
    pf_sun_watch_commit(&g_colors_watch, q.now, pf_mono_ms(), g_zone, q.trusted,
                        v.midnight_utc, v.have_midnight);
    g_dirty = 1;
    if (g_light_live) light_refresh_at(now_ms());
}

/* Returns 1 when the palette night changed. Callers skip the photo shortcut.
   A new effective theme or zone applies on this call. A later sunrise or
   sunset on Setup or Settings still waits for 30 s with no touch. */
static int colors_sync(int at_render, int resume) {
    pf_sun_query q;
    pf_sun_view v;
    int theme, stored, manual, want, resume_now;
    int theme_changed, zone_changed;
    int night_before = g_night;
    time_t now;
    if (g_pin) return 0;
    resume_now = resume || g_colors_resume;
    g_colors_resume = 0;
    load_prefs();
    load_time_file();
    stored = theme_stored_now();
    theme = colors_effective_theme();
    if (g_colors_fmt >= 0 && g_colors_fmt != (g_format_24 ? 1 : 0)) {
        char before[160];
        int on_before = g_colors_applied.line_on;
        snprintf(before, sizeof before, "%s", g_colors_applied.line);
        pf_sun_reformat(&g_colors_applied, g_format_24);
        if (g_colors_have_pending) pf_sun_reformat(&g_colors_pending, g_format_24);
        g_colors_fmt = g_format_24 ? 1 : 0;
        if (!at_render && (on_before != g_colors_applied.line_on ||
                           strcmp(before, g_colors_applied.line) != 0))
            g_dirty = 1;
    }
    now = pf_clock_now();
    /* Captured before the watch commit below replaces the previous zone. */
    theme_changed = theme != g_colors_theme;
    zone_changed = g_colors_watch.inited && strcmp(g_colors_watch.zone, g_zone) != 0;
    want = pf_sun_should_recompute(&g_colors_watch, now, pf_mono_ms(), g_zone,
                                   colors_trusted(), resume_now) ||
           theme_changed || colors_due(theme, now);
    if (!want && g_colors_have_pending) {
        if (pf_sun_apply_ok(colors_where(), colors_idle_ms(now_ms()), g_blank,
                            at_render, 0)) {
            if (colors_commit(&g_colors_pending, theme, theme == 3)) {
                if (!at_render) g_dirty = 1;
                if (theme == 3 && g_light_live) light_refresh_at(now_ms());
            }
        }
        return g_night != night_before;
    }
    if (!want) return g_night != night_before;
    colors_query(&q, theme);
    pf_sun_compute(&q, &v);
    pf_sun_watch_commit(&g_colors_watch, q.now, pf_mono_ms(), g_zone, q.trusted,
                        v.midnight_utc, v.have_midnight);
    /* The 30 s idle rule is only an automatic sunrise or sunset. Entering
       the 08 preview, a tap, or a zone change is not one of those. */
    manual = !g_colors_ready || theme_changed || zone_changed;
    g_colors_ready = 1;
    if (theme != 3) {
        /* Dropping the 08 Auto preview restores Room's night palette. */
        int touch = (g_colors_theme == 3 && !g_theme_picked && stored == 0) ? 1 : 0;
        if (colors_commit(&v, theme, touch) && !at_render) g_dirty = 1;
        return g_night != night_before;
    }
    if (manual || !q.trusted ||
        pf_sun_apply_ok(colors_where(), colors_idle_ms(now_ms()), g_blank,
                        at_render, manual)) {
        if (colors_commit(&v, theme, 1)) {
            if (!at_render) g_dirty = 1;
            if (g_light_live) light_refresh_at(now_ms());
        }
    } else {
        g_colors_pending = v;
        g_colors_have_pending = 1;
        g_colors_theme = theme;
    }
    return g_night != night_before;
}

static int group_of(const char *name, char *group, size_t n, int *idx) {
    const char *br;
    size_t len;
    int v = 0;
    if (!name || !group || !idx) return 0;
    br = strrchr(name, '[');
    if (!br || br == name || br[1] < '0' || br[1] > '9') return 0;
    len = (size_t)(br - name);
    if (len + 1 > n) return 0;
    memcpy(group, name, len);
    group[len] = 0;
    br++;
    while (*br >= '0' && *br <= '9') {
        v = v * 10 + (*br - '0');
        br++;
    }
    *idx = v;
    return 1;
}

static int layout_selected(const char *group) {
    int i;
    char g[64];
    int idx;
    if (!g_L || !group) return -1;
    for (i = 0; i < g_L->n; i++) {
        const char *name;
        if (!(g_L->els[i].flags & PF_F_SELECTED)) continue;
        name = pf_str(g_L->els[i].name);
        if (!group_of(name, g, sizeof g, &idx)) continue;
        if (strcmp(g, group) == 0) return idx;
    }
    return -1;
}

static int live_option(const char *group) {
    if (!group) return -1;
    if (strcmp(group, "update.mode") == 0) {
        update_refresh();
        return g_upd_view.mode;
    }
    if (strcmp(group, "rot") == 0) {
        if (g_orient_auto) return 0;
        return g_orient_r90 ? 2 : 1;
    }
    if (strcmp(group, "clockfmt") == 0) {
        load_time_file();
        return g_format_24 ? 1 : 0;
    }
    if (!g_prefs_ok) return -1;
    if (strcmp(group, "shuffle") == 0) return g_prefs.shuffle ? 0 : 1;
    if (strcmp(group, "brightness") == 0) return g_prefs.brightness;
    if (strcmp(group, "theme") == 0) return theme_display_slot();
    if (strcmp(group, "sleep.mode") == 0) return g_prefs.sleep_scheduled ? 0 : 1;
    if (strcmp(group, "captions") == 0) return g_prefs.captions;
    return -1;
}

static int at_step_end(int dir) {
    if (!g_prefs_ok) return 0;
    return pf_interval_at_end(g_prefs.interval_s, dir);
}

static int hold_permille_cb(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    (void)ud;
    if (!g_btn || !pf_btn_hold_active(g_btn) || !name || strcmp(name, g_hold_name) != 0)
        return -1;
    return pf_btn_hold_permille(g_btn, now_ms());
}

static int box_checked_cb(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    (void)ud;
    if (!name) return -1;
    if (strncmp(name, "dlg.keep", 8) == 0) return g_keep ? 1 : 0;
    if (strncmp(name, "rec.erase", 9) == 0) return g_erase ? 1 : 0;
    return -1;
}

static int option_on_cb(const pf_el_t *el, void *ud) {
    char group[64];
    int idx, live, lay;
    const char *name = pf_str(el->name);
    (void)ud;
    if (!group_of(name, group, sizeof group, &idx)) return -1;
    live = live_option(group);
    if (live < 0) return -1;
    lay = layout_selected(group);
    /* Other groups keep the layout art when the live index matches it.
       update.mode draws a bar under every option, so -1 underlines the
       ones that are not selected. */
    if (live == lay && strcmp(group, "update.mode") != 0) return -1;
    return idx == live ? 1 : 0;
}

static int hit_off_cb(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    (void)ud;
    if (!name) return 0;
    /* Night off-time wraps. The interval ends must not swallow those steppers. */
    if (!night_screen() && strcmp(name, "interval.minus") == 0) return at_step_end(-1);
    if (!night_screen() && strcmp(name, "interval.plus") == 0) return at_step_end(1);
    if (strcmp(name, "sleep.change") == 0) {
        load_prefs();
        if (g_prefs_ok && !g_prefs.sleep_scheduled) return 1;
    }
    if (strcmp(g_screen, "38e-night-equal") == 0 &&
        (strcmp(name, "continue") == 0 || strcmp(name, "done") == 0))
        return 1;
    if (strcmp(g_screen, "34-settings-rotation") == 0 && strcmp(name, "rot[0]") == 0)
        return pf_accel_present() ? 0 : 1;
    if (wifi_list_live()) {
        int slot = net_slot(name);
        if (slot >= 0 && name[6] == 0) {
            const pf_wifi_row_t *r = row_at(slot);
            /* Connected stays a hit so the handler can log and return.
               Disabled and empty slots are not hits. */
            if (!r || r->disabled) return 1;
        }
        if (strcmp(name, "page.prev") == 0 && g_page <= 0) return 1;
        if (strcmp(name, "page.next") == 0) {
            int pages = wifi_pages();
            if (g_page + 1 >= pages) return 1;
        }
        if (strcmp(name, "type-name") == 0 && g_wifi && pf_wifi_sched_radio_error(g_wifi))
            return 1;
    }
    if (strcmp(g_screen, "02e-wifi-none") == 0 && strcmp(name, "type-name") == 0 &&
        g_wifi && pf_wifi_sched_radio_error(g_wifi))
        return 1;
    if (strcmp(g_screen, "30-settings") == 0) {
        if (strcmp(name, "page.prev") == 0 && g_set_page <= 0) return 1;
        if (strcmp(name, "page.next") == 0 && g_set_page >= 1) return 1;
    }
    return 0;
}

static int named_prefix(const char *name, const char *prefix) {
    size_t n = strlen(prefix);
    return strncmp(name, prefix, n) == 0;
}

static int power_hide(const char *name) {
    int on11 = strcmp(g_screen, "11-recovery-confirm") == 0;
    int on12 = strcmp(g_screen, "12-power-menu") == 0;
    int on35 = strcmp(g_screen, "35-settings-restart-reset") == 0;
    if (g_rollback && on11) {
        if (named_prefix(name, "rec.erase")) return 1;
        if (named_prefix(name, "rec.note")) return 1;
        if (named_prefix(name, "rec.prev")) return 1;
        if (named_prefix(name, "rec.timeout")) return 1;
    } else if (on11) {
        char slot[8];
        if (!pf_reset_other_slot(slot, sizeof slot) && named_prefix(name, "rec.prev"))
            return 1;
    }
    if (g_act == ACT_NONE || (!on11 && !on12 && !on35)) return 0;
    if (strcmp(name, "title") == 0 || strcmp(name, "step") == 0 || strcmp(name, "title-rule") == 0)
        return 0;
    if (g_act == ACT_BUSY) return 1;
    if (strcmp(name, "pm.note[0]") == 0 || strcmp(name, "rec.body[0]") == 0 ||
        strcmp(name, "rr.note[0]") == 0)
        return 0;
    if (named_prefix(name, "pm.cancel") || named_prefix(name, "rec.cancel")) return 0;
    if (on35 && (strcmp(name, "back") == 0 || named_prefix(name, "back."))) return 0;
    if (g_reset_saved && named_prefix(name, "rec.reset")) return 0;
    return 1;
}

static int hide_cb(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    int slot;
    const pf_wifi_row_t *r;
    (void)ud;
    if (!name) return 0;
    /* Clock format shares the landscape Screen & colors row. Hide it on
       page 1 even while pinned. The screenshot picture uses pf_shot_hides
       because it never calls hide_cb. Portrait and landscape page 2 show it. */
    if (strcmp(g_screen, "30-settings") == 0) {
        int p2 = g_set_page > 0 && !settings_list_portrait();
        if (named_prefix(name, "clockfmt")) {
            if (settings_list_portrait()) return 0;
            return p2 ? 0 : 1;
        }
        if (!g_pin && p2) {
            if (named_prefix(name, "set.rotation")) return 1;
            if (strcmp(name, "set.screen") == 0 ||
                strcmp(name, "set.screen.label") == 0 ||
                strcmp(name, "set.screen.value") == 0 ||
                strcmp(name, "set.screen.chev") == 0 ||
                strcmp(name, "set.screen.rule") == 0)
                return 1;
        }
    }
    if (g_pin) return 0;
    if (strcmp(name, "theme.value") == 0 && !g_colors_applied.line_on) return 1;
    /* Screenshots stay pinned and keep the unavailable note. */
    if (strcmp(g_screen, "34-settings-rotation") == 0 &&
        strncmp(name, "rot.note", 8) == 0 && pf_accel_present())
        return 1;
    if (power_hide(name)) return 1;
    if (live_hide(name)) return 1;
    if (strcmp(g_screen, "02e-wifi-none") == 0 && g_wifi && pf_wifi_sched_radio_error(g_wifi)) {
        if (strcmp(name, "type-name") == 0 || strncmp(name, "type-name.", 10) == 0) return 1;
    }
    if (source_rows_screen() || strcmp(g_screen, "09-done") == 0 ||
        (g_sources_settings && strcmp(g_screen, "05e-sources-empty") == 0)) {
        int slot = -1;
        if (src_index(name, &slot) && slot >= g_src_n) return 1;
        if (strcmp(g_screen, "09-done") == 0 && strncmp(name, "conn[", 5) == 0 &&
            name[5] >= '0' && name[5] <= '9' && name[6] == ']') {
            int c = name[5] - '0';
            /* No source: keep conn[1] and say the built-in photos will be used. */
            if (c == 2 && g_src_n < 2) return 1;
        }
        if (g_sources_settings && strcmp(g_screen, "05e-sources-empty") == 0 &&
            (strcmp(name, "continue") == 0 || strncmp(name, "continue.", 9) == 0))
            return 1;
    }
    if (!wifi_list_live()) return 0;
    slot = net_slot(name);
    if (slot < 0) return 0;
    r = row_at(slot);
    if (!r) return 1;
    if (strstr(name, ".chev") && (r->disabled || row_connected(r))) return 1;
    if (strstr(name, ".check") && !row_connected(r)) return 1;
    return 0;
}

static int icon_level_cb(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    int slot;
    const pf_wifi_row_t *r;
    (void)ud;
    if (!name || !wifi_list_live()) return -1;
    slot = net_slot(name);
    if (slot < 0 || !strstr(name, ".icon")) return -1;
    r = row_at(slot);
    if (!r) return -1;
    if (r->level < 0) return 0;
    if (r->level > 3) return 3;
    return r->level;
}

static int source_sync_color(be_sync_t sync) {
    if (sync == BE_SYNC_CHECKING || sync == BE_SYNC_SYNCING) return PF_C_ACCENT;
    if (sync == BE_SYNC_PROBLEM || sync == BE_SYNC_FULL) return PF_C_ERR;
    return PF_C_OK;
}

static int icon_id_cb(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    int phase, idx;
    (void)ud;
    if (g_pin || !name) return -1;
    if (source_rows_screen() && strstr(name, ".status-icon")) {
        int slot = -1;
        if (src_index(name, &slot) && slot >= 0 && slot < g_src_n) {
            be_sync_t sync = g_src_st[slot].sync;
            if (sync == BE_SYNC_CHECKING || sync == BE_SYNC_SYNCING) return PF_ICON_DOTS;
            if (sync == BE_SYNC_READY) return PF_ICON_CHECK;
        }
    }
    if (strcmp(g_screen, "04-wifi-connecting") != 0) return -1;
    phase = be_wifi_connect_phase();
    if (phase < 0) return -1;
    if (strncmp(name, "steps[", 6) != 0 || !strstr(name, ".icon")) return -1;
    if (name[6] < '0' || name[6] > '2') return -1;
    idx = name[6] - '0';
    if (idx < phase) return PF_ICON_CHECK;
    if (idx == phase) return PF_ICON_DOTS;
    return PF_ICON_RING;
}

static int text_color_cb(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    int slot;
    const pf_wifi_row_t *r;
    int name_c, meta_c;
    (void)ud;
    if (!name || g_pin) return -1;
    if (strcmp(g_screen, "32-settings-about") == 0 &&
        strncmp(name, "update.check", 12) == 0 && strstr(name, ".label")) {
        update_refresh();
        if (g_upd_view.button == PF_UPD_UI_BTN_CHECK_OFF) return PF_C_TEXT_3;
    }
    if (strcmp(g_screen, "05e-sources-empty") == 0 &&
        strcmp(name, "continue.label") == 0)
        return PF_C_TEXT_2;
    if (source_rows_screen() && strstr(name, ".status") && !strstr(name, "icon")) {
        slot = -1;
        if (src_index(name, &slot) && slot >= 0 && slot < g_src_n)
            return source_sync_color(g_src_st[slot].sync);
    }
    if (!wifi_list_live()) return -1;
    slot = net_slot(name);
    if (slot < 0) return -1;
    if (!strstr(name, ".name") && !strstr(name, ".meta")) return -1;
    r = row_at(slot);
    if (!r) return -1;
    row_colors(r, &name_c, &meta_c);
    return strstr(name, ".name") ? name_c : meta_c;
}

static int icon_color_cb(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    (void)ud;
    if (!name) return -1;
    if (!night_screen() &&
        (strcmp(name, "interval.minus.ring") == 0 || strcmp(name, "interval.minus.icon") == 0) &&
        at_step_end(-1))
        return PF_C_TEXT_3;
    if (!night_screen() &&
        (strcmp(name, "interval.plus.ring") == 0 || strcmp(name, "interval.plus.icon") == 0) &&
        at_step_end(1))
        return PF_C_TEXT_3;
    if (!g_pin && source_rows_screen() && strstr(name, ".status-icon")) {
        int slot = -1;
        if (src_index(name, &slot) && slot >= 0 && slot < g_src_n)
            return source_sync_color(g_src_st[slot].sync);
    }
    if (wifi_list_live()) {
        int slot;
        if (strcmp(name, "page.prev.icon") == 0)
            return g_page > 0 ? PF_C_ACCENT : PF_C_TEXT_3;
        if (strcmp(name, "page.next.icon") == 0) {
            int pages = wifi_pages();
            return (g_page + 1 >= pages) ? PF_C_TEXT_3 : PF_C_ACCENT;
        }
        slot = net_slot(name);
        if (slot >= 0) {
            const pf_wifi_row_t *r = row_at(slot);
            int off = strstr(name, ".icon-off") != NULL;
            int is_icon = !off && strstr(name, ".icon") != NULL;
            int is_chev = strstr(name, ".chev") != NULL;
            int is_check = strstr(name, ".check") != NULL;
            if (off || is_icon || is_chev || is_check) {
                if (!r || r->disabled || r->stale) return PF_C_TEXT_3;
                if (is_check && row_connected(r)) return PF_C_OK;
                if (is_icon) return PF_C_TEXT_2;
                return PF_C_TEXT_3;
            }
        }
    }
    if (!g_pin && strcmp(g_screen, "04-wifi-connecting") == 0 &&
        strncmp(name, "steps[", 6) == 0 && strstr(name, ".icon")) {
        int phase = be_wifi_connect_phase();
        int idx;
        if (phase >= 0 && name[6] >= '0' && name[6] <= '2') {
            idx = name[6] - '0';
            if (idx < phase) return PF_C_OK;
            if (idx == phase) return PF_C_ACCENT;
            return PF_C_TEXT_3;
        }
    }
    if (strcmp(g_screen, "30-settings") == 0) {
        if (strcmp(name, "page.prev.icon") == 0)
            return g_set_page > 0 ? PF_C_ACCENT : PF_C_TEXT_3;
        if (strcmp(name, "page.next.icon") == 0)
            return g_set_page >= 1 ? PF_C_TEXT_3 : PF_C_ACCENT;
    }
    return -1;
}

static int action_off_cb(const pf_el_t *el, void *ud) {
    const char *name;
    const char *text;
    (void)ud;
    /* Before pf_action_is_off. That helper returns 0 on 09, which would
       leave Start filled as a primary button. */
    name = pf_str(el->name);
    if (strcmp(g_screen, "09-done") == 0 && start_el(name))
        return user_photo_cached() ? 0 : 1;
    text = form_screen() ? g_link : focus_buf();
    if (!pf_action_is_off(g_screen, form_screen() ? 0 : g_focus, text)) return 0;
    if (el->kind == PF_EL_KEY && el->variant == PF_VAR_ACT) return 1;
    if (!name) return 0;
    if (strstr(name, "key.Connect") || strstr(name, "key.Next")) return 1;
    if (strcmp(name, "connect") == 0 || strncmp(name, "connect.", 8) == 0) return 1;
    return 0;
}

static int caption_line_of(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "caption.line[0].0") == 0 || strcmp(name, "caption.line[0]") == 0 ||
        strcmp(name, "tap.album") == 0)
        return 0;
    if (strcmp(name, "caption.line[0].1") == 0 || strcmp(name, "caption.line[1]") == 0)
        return 1;
    if (strcmp(name, "tap.meta") == 0) return 2;
    return -1;
}

/* A stored album of "synology" is the old generic label, not a share name. */
static int album_hidden_name(const char *album) {
    return !album || !album[0] || strcmp(album, "synology") == 0;
}

static const char *caption_text_for(const char *name) {
    static char cap[160];
    int line;
    int id;
    const char *album;
    if (g_pin) return NULL;
    line = caption_line_of(name);
    if (line < 0) return NULL;
    cap[0] = 0;
    if (!g_show_slide || !g_slide) return cap;
    id = pf_slide_shown(g_slide);
    album = pf_slide_album_at(g_slide, id);
    if (pf_slide_is_sample(g_slide, id) || (album && strcmp(album, "pf1007-defaults") == 0)) {
        if (line == 0) return "Sample photo";
        return cap;
    }
    if (line == 0) {
        if (album_hidden_name(album)) return cap;
        snprintf(cap, sizeof cap, "%s", album);
        return cap;
    }
    if (line == 1) {
        pf_slide_caption_line(g_slide, id, 1, cap, sizeof cap);
        return cap;
    }
    {
        char date[64];
        date[0] = 0;
        pf_slide_caption_line(g_slide, id, 1, date, sizeof date);
        if (album_hidden_name(album)) album = "";
        if (date[0] && album[0])
            snprintf(cap, sizeof cap, "%s \xc2\xb7 %s", date, album);
        else if (date[0])
            snprintf(cap, sizeof cap, "%s", date);
        else if (album[0])
            snprintf(cap, sizeof cap, "%s", album);
    }
    return cap;
}

static void load_facts(be_link_facts_t *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->photos = -1;
    be_source_link_facts(out);
}

static int usage_failed(void) {
    int n = 0;
    uint64_t saved_b = 0, free_b = 0, total_b = 0;
    if (pf_saved_usage(g_photo_resolved, pf_defaults_dir(), &n, &saved_b, &free_b, &total_b) != 0)
        return 1;
    if (pf_about_format(n, saved_b, free_b, total_b, g_about_saved, sizeof g_about_saved,
                        g_about_space, sizeof g_about_space) != 0)
        return 1;
    return 0;
}

/* 20e is not a source-list screen, so read the backend instead of g_src_n. */
static int progress_known(void) {
    be_source_t list[8];
    int n = 0, i;
    if (be_sources_list(list, 8, &n) != BE_OK) return 0;
    for (i = 0; i < n; i++) {
        be_source_status_t st;
        if (be_source_status(list[i].id, &st) == BE_OK && st.progress_count[0]) return 1;
    }
    return 0;
}

static int presented_shown(void) {
    be_link_facts_t f;
    load_facts(&f);
    return f.presented[0] != 0;
}

static int codes_shown(void) {
    be_link_facts_t f;
    load_facts(&f);
    return f.presented[0] && f.pinned[0];
}

/* Hide Designer rows before the Wi-Fi list's early return. */
static int live_hide(const char *name) {
    const char *cap;
    if (!name) return 0;
    cap = caption_text_for(name);
    if (cap && !cap[0]) return 1;
    if (strcmp(g_screen, "32-settings-about") == 0) {
        update_refresh();
        if (strncmp(name, "about[1]", 8) == 0) return 1;
        if (strncmp(name, "update.", 7) == 0) return update_hide(name);
        if (usage_failed() &&
            (strncmp(name, "about[3]", 8) == 0 || strncmp(name, "about[4]", 8) == 0))
            return 1;
    }
    if (strcmp(g_screen, "09-done") == 0 && !progress_known()) {
        if (strcmp(name, "progress") == 0 || strcmp(name, "progress.count") == 0 ||
            strcmp(name, "progress.label") == 0)
            return 1;
    }
    if (drawn_is("20e-no-photos-yet") && strcmp(name, "empty.count") == 0 &&
        !progress_known())
        return 1;
    if (strcmp(g_screen, "06t-synology-trust") == 0 && !presented_shown()) {
        if (strcmp(name, "code") == 0 || strcmp(name, "code[0]") == 0 ||
            strcmp(name, "code[1]") == 0)
            return 1;
        if (strcmp(name, "trust") == 0 || strncmp(name, "trust.", 6) == 0) return 1;
    }
    if (strcmp(g_screen, "05m-nas-code-mismatch") == 0 && !codes_shown()) {
        if (strcmp(name, "codes[0].code") == 0 || strcmp(name, "codes[1].code") == 0) return 1;
        if (strncmp(name, "helper-changed", 14) == 0) return 1;
    }
    return 0;
}

static const char *swap_home(const char *layout_text) {
    const char *p;
    size_t head, tail, ns, cap;
    if (!layout_text) return NULL;
    if (!g_ssid[0] && strstr(layout_text, "Smith Home")) {
        if (strstr(layout_text, "Password for")) return "Password";
        if (strstr(layout_text, "Connecting to")) return "Connecting\xe2\x80\xa6";
        if (strstr(layout_text, "Connected to")) return "Connected";
        if (strstr(layout_text, "didn't accept") || strstr(layout_text, "didn\xe2\x80\x99t accept"))
            return "The password didn't work. Check it and try again.";
        if (strstr(layout_text, "For ") && strstr(layout_text, "case-sensitive"))
            return "Passwords are case-sensitive.";
        return "";
    }
    p = strstr(layout_text, "Smith Home");
    if (!p) return NULL;
    head = (size_t)(p - layout_text);
    tail = strlen(p + 10);
    ns = strlen(g_ssid);
    cap = sizeof g_wifi_line - 1;
    if (head > cap) head = cap;
    memcpy(g_wifi_line, layout_text, head);
    if (head + ns > cap) ns = cap - head;
    memcpy(g_wifi_line + head, g_ssid, ns);
    if (head + ns + tail > cap) tail = cap - (head + ns);
    memcpy(g_wifi_line + head + ns, p + 10, tail);
    g_wifi_line[head + ns + tail] = 0;
    return g_wifi_line;
}

static const char *fail_body(int line) {
    if (g_open_warn) {
        if (line == 0) return "This network has no password. Anyone nearby could see what";
        if (line == 1) return "the frame downloads. Photos are still sent encrypted.";
        return "";
    }
    if (g_fail_st == BE_NOT_FOUND) {
        if (line == 0) return "The frame can't see that network anymore.";
        if (line == 1) return "Move closer, or choose another one.";
        return "";
    }
    if (g_fail_st == BE_ERR) {
        if (line == 0) return "The frame couldn't finish joining that network.";
        if (line == 1) return "Check the signal, then try again.";
        return "";
    }
    if (g_fail_st == BE_UNREACHABLE && pf_sntp_denied()) {
        if (line == 0) return "The frame can reach Wi-Fi but not the internet.";
        if (line == 1) return "Check that the internet works on another device.";
        return "";
    }
    if (g_fail_st == BE_UNREACHABLE) {
        if (line == 0) return "The router didn't give the frame an address.";
        if (line == 1) return "Restart the router, then try again.";
        return "";
    }
    if (g_fail_st == BE_SETUP) {
        if (line == 0) return "The frame couldn't finish setting up Wi-Fi.";
        if (line == 1) return "Try again in a moment.";
        return "";
    }
    if (g_fail_st == BE_OTHER_NETWORK) {
        char other[64];
        const char *which = "another";
        if (line != 0) return "";
        other[0] = 0;
        if (be_wifi_last_mismatch(other, sizeof other) == 0 && other[0])
            which = other;
        snprintf(g_wifi_line, sizeof g_wifi_line,
                 "The frame connected to a different network (%s), not \xe2\x80\x9c%s\xe2\x80\x9d.",
                 which, g_ssid);
        return g_wifi_line;
    }
    return NULL;
}

static const char *signal_word(void) {
    int on = 0;
    int i;
    char ssid[64];
    ssid[0] = 0;
    if (be_wifi_status(&on, ssid, sizeof ssid) != BE_OK || !on || !ssid[0]) return NULL;
    for (i = 0; i < g_nrows; i++) {
        int lv;
        if (strcmp(g_rows[i].ssid, ssid) != 0 || g_rows[i].dbm >= 0) continue;
        lv = g_rows[i].level;
        if (lv < 0) lv = pf_wifi_level(g_rows[i].dbm);
        if (lv > 3) lv = 3;
        if (lv == 3) return "strong";
        if (lv == 2) return "good";
        if (lv == 1) return "fair";
        return "weak";
    }
    return NULL;
}

static const char *connected_next_line(void) {
    static char line[192];
    const char *sig = signal_word();
    int clock = pf_clock_ready();
    if (sig && clock)
        snprintf(line, sizeof line,
                 "Signal: %s. Clock set. Next, the frame checks your photo sources.", sig);
    else if (sig)
        snprintf(line, sizeof line,
                 "Signal: %s. Next, the frame checks your photo sources.", sig);
    else if (clock)
        snprintf(line, sizeof line, "Clock set. Next, the frame checks your photo sources.");
    else
        snprintf(line, sizeof line, "Next, the frame checks your photo sources.");
    return line;
}

static const char *wifi_text(const char *name, const char *layout_text) {
    int slot;
    const pf_wifi_row_t *r;
    const char *body;
    if (g_pin || !name) return NULL;
    if (strcmp(g_screen, "30-settings") == 0 && strcmp(name, "set.wifi.value") == 0) {
        int on = 0;
        char ssid[64];
        ssid[0] = 0;
        if (be_wifi_status(&on, ssid, sizeof ssid) == BE_OK && on && ssid[0])
            snprintf(g_wifi_line, sizeof g_wifi_line, "%s", ssid);
        else
            snprintf(g_wifi_line, sizeof g_wifi_line, "Not connected");
        return g_wifi_line;
    }
    if (strcmp(g_screen, "02e-wifi-none") == 0 && g_apply_fail) {
        if (strcmp(name, "msg.title") == 0) return "Couldn't apply Wi-Fi settings";
        if (strcmp(name, "msg.body[0]") == 0)
            return "The frame couldn't apply the Wi-Fi settings. Try again in a moment.";
        if (strcmp(name, "msg.body[1]") == 0 || strcmp(name, "msg.body[2]") == 0) return "";
    }
    if (strcmp(g_screen, "02e-wifi-none") == 0 && g_wifi && pf_wifi_sched_radio_error(g_wifi)) {
        if (strcmp(name, "msg.title") == 0) return "Wi-Fi isn't working";
        if (strcmp(name, "msg.body[0]") == 0)
            return "Try unplugging the frame for 10 seconds and plugging it back in.";
        if (strcmp(name, "msg.body[1]") == 0)
            return "If this keeps happening, call your helper.";
        if (strcmp(name, "msg.body[2]") == 0) return "";
    }
    if (wifi_list_live()) {
        slot = net_slot(name);
        if (slot >= 0 && strstr(name, ".name")) {
            r = row_at(slot);
            return r ? r->ssid : "";
        }
        if (slot >= 0 && strstr(name, ".meta")) {
            r = row_at(slot);
            if (!r) return "";
            return row_meta_text(r);
        }
        if (strcmp(name, "page") == 0) {
            int pages = wifi_pages();
            snprintf(g_wifi_line, sizeof g_wifi_line, "%d of %d", g_page + 1, pages);
            return g_wifi_line;
        }
    }
    if (wifi_fail_screen()) {
        if (open_net_screen() && strcmp(name, "title") == 0) return "No password on this network";
        if (open_net_screen() && strcmp(name, "msg.title") == 0) return "";
        if (open_net_screen() && strcmp(name, "retry.label") == 0) return "Use it anyway";
        if (g_fail_st == BE_UNREACHABLE && pf_sntp_denied() && strcmp(name, "title") == 0)
            return "Can't set the clock";
        if (g_fail_st == BE_UNREACHABLE && pf_sntp_denied() && strcmp(name, "msg.title") == 0)
            return "";
        if (g_fail_st == BE_UNREACHABLE && strcmp(name, "title") == 0)
            return "Connected, but no address";
        if (g_fail_st == BE_UNREACHABLE && strcmp(name, "msg.title") == 0) return "";
        if (g_fail_st == BE_NOT_FOUND && strcmp(name, "msg.title") == 0)
            return "That network isn't here";
        if (g_fail_st == BE_ERR && strcmp(name, "msg.title") == 0)
            return "The network didn't answer";
        if (g_fail_st == BE_SETUP && strcmp(name, "title") == 0)
            return "Couldn’t set up Wi-Fi";
        if (g_fail_st == BE_SETUP && strcmp(name, "msg.title") == 0) return "";
        if (g_fail_st == BE_OTHER_NETWORK && strcmp(name, "title") == 0)
            return "Connected to a different network";
        if (g_fail_st == BE_OTHER_NETWORK && strcmp(name, "msg.title") == 0)
            return "";
        if (strcmp(name, "msg.body[0]") == 0) {
            body = fail_body(0);
            if (body) return body;
        }
        if (strcmp(name, "msg.body[1]") == 0) {
            body = fail_body(1);
            if (body) return body;
        }
        if (strcmp(name, "msg.body[2]") == 0) {
            body = fail_body(2);
            if (body) return body;
        }
    }
    if (strcmp(g_screen, "04s-wifi-connected") == 0 && layout_text) {
        if (strstr(layout_text, "Signal:")) return connected_next_line();
        if (strcmp(layout_text, "sources.") == 0 || strstr(layout_text, "your photo sources"))
            return "";
    }
    if (strcmp(g_screen, "03-wifi-password") == 0 ||
        strcmp(g_screen, "03n-network-name") == 0 ||
        strcmp(g_screen, "04-wifi-connecting") == 0 ||
        strcmp(g_screen, "04s-wifi-connected") == 0 ||
        wifi_fail_screen())
        return swap_home(layout_text);
    return NULL;
}

/* Right-ellipsis so a long share link keeps the code visible. */
static const char *fit_end(const char *s, int maxw, int style) {
    static char buf[384];
    const lv_font_t *font;
    int n, lo, hi, best;
    if (!s) s = "";
    font = pf_font_for_style(style);
    if (!font || maxw < 1) return s;
    if (pf_type_width_px(font, s) <= maxw) return s;
    n = (int)strlen(s);
    lo = 0;
    hi = n;
    best = n;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int w;
        size_t tail = (size_t)(n - mid);
        if (tail + 4 >= sizeof buf) {
            lo = mid + 1;
            continue;
        }
        buf[0] = (char)0xE2;
        buf[1] = (char)0x80;
        buf[2] = (char)0xA6;
        memcpy(buf + 3, s + mid, tail + 1);
        w = pf_type_width_px(font, buf);
        if (w <= maxw) {
            best = mid;
            hi = mid - 1;
        } else {
            lo = mid + 1;
        }
    }
    buf[0] = (char)0xE2;
    buf[1] = (char)0x80;
    buf[2] = (char)0xA6;
    if (best > n) best = n;
    memcpy(buf + 3, s + best, (size_t)(n - best) + 1);
    return buf;
}

static const char *link_shown(const pf_el_t *el) {
    const char *s = g_link;
    if (strncmp(s, "https://", 8) == 0) s += 8;
    if (!s[0]) return "";
    return fit_end(s, el->w, (int)el->style);
}

static int detail_index(void) {
    int i;
    for (i = 0; i < g_src_n; i++) {
        if (g_src_id[0] && strcmp(g_src_rows[i].id, g_src_id) == 0) return i;
    }
    return g_src_n > 0 ? 0 : -1;
}

static const char *pw_line(const be_source_status_t *st) {
    return (st && st->has_password) ? "Saved (hidden)" : "None";
}

static const char *source_copy(const char *name) {
    static char line[160];
    int idx;
    int slot;
    if (!name || !source_live_screen()) return NULL;
    if (source_rows_screen()) {
        slot = -1;
        if (src_index(name, &slot) && slot >= 0 && slot < g_src_n) {
            if (strstr(name, ".name")) return g_src_rows[slot].title;
            if (strstr(name, ".sub")) {
                if (strcmp(g_screen, "05b-sources-problem") == 0 &&
                    strcmp(g_src_st[slot].subtitle, "Problem") == 0)
                    return "Certificate isn't valid";
                return g_src_st[slot].subtitle;
            }
            if (strstr(name, ".status") && !strstr(name, "icon"))
                return g_src_st[slot].status_line;
        }
    }
    if (strcmp(g_screen, "09-done") == 0) {
        int i;
        if (strcmp(name, "conn[0].value") == 0) {
            int on = 0;
            char ssid[64];
            ssid[0] = 0;
            if (be_wifi_status(&on, ssid, sizeof ssid) == BE_OK && on && ssid[0]) {
                snprintf(line, sizeof line, "%s", ssid);
                return line;
            }
            return "Not connected";
        }
        if (g_src_n < 1 && strcmp(name, "conn[1].label") == 0) return "Photos";
        if (g_src_n < 1 && strcmp(name, "conn[1].value") == 0)
            return "Built-in default photos";
        if (strcmp(name, "conn[1].value") == 0 && g_src_n >= 1) return g_src_rows[0].host;
        if (strcmp(name, "conn[2].value") == 0 && g_src_n >= 2) return g_src_rows[1].host;
        if (strcmp(name, "conn[3].value") == 0) return "0.pool.ntp.org";
        if (strcmp(name, "progress.count") == 0) {
            for (i = 0; i < g_src_n; i++) {
                if (g_src_st[i].progress_count[0]) return g_src_st[i].progress_count;
            }
            return "";
        }
    }
    if (strcmp(g_screen, "30-settings") == 0 && strcmp(name, "set.sources.value") == 0) {
        snprintf(line, sizeof line, "%d source%s", g_src_n, g_src_n == 1 ? "" : "s");
        return line;
    }
    if (strcmp(g_screen, "05e-sources-empty") == 0) {
        if (strcmp(name, "msg.body[0]") == 0)
            return "Built-in default photos will be used.";
        if (strcmp(name, "msg.body[1]") == 0) return "";
    }
    if (strncmp(g_screen, "07", 2) != 0) return NULL;
    if (remove_dialog_screen(g_screen) && !g_src_id[0]) {
        if (strcmp(name, "dlg.title") == 0 || strcmp(name, "dlg.title[0]") == 0)
            return "Remove this source?";
        if (strcmp(name, "dlg.title[1]") == 0) return "";
        if (strcmp(name, "dlg.body[0]") == 0) return g_remove_err[0] ? g_remove_err : NULL;
        if (strcmp(name, "dlg.body[1]") == 0) return g_remove_err[0] ? "" : NULL;
    }
    if (remove_dialog_screen(g_screen) && g_remove_err[0]) {
        if (strcmp(name, "dlg.body[0]") == 0) return g_remove_err;
        if (strcmp(name, "dlg.body[1]") == 0) return "";
    }
    idx = detail_index();
    if (strcmp(name, "title") == 0 && idx >= 0) return g_src_rows[idx].title;
    if ((strcmp(g_screen, "07c-remove-confirm") == 0 ||
         strcmp(g_screen, "07h-remove-holding") == 0 ||
         strcmp(g_screen, "07l-remove-last-source") == 0) &&
        (strcmp(name, "dlg.title") == 0 || strcmp(name, "dlg.title[0]") == 0)) {
        const char *title = idx >= 0 ? g_src_rows[idx].title : "";
        if (!title[0]) return "Remove this source?";
        snprintf(line, sizeof line, "Remove \xe2\x80\x9c%s\xe2\x80\x9d?", title);
        return line;
    }
    if ((strcmp(g_screen, "07c-remove-confirm") == 0 ||
         strcmp(g_screen, "07h-remove-holding") == 0 ||
         strcmp(g_screen, "07l-remove-last-source") == 0) &&
        strcmp(name, "dlg.title[1]") == 0)
        return "";
    if (idx < 0) return NULL;
    if (strcmp(g_screen, "07z-source-storage-full") == 0) {
        if (strcmp(name, "info[0].value") == 0) return "Synology shared album";
        if (strcmp(name, "info[1].value") == 0) return g_src_st[idx].link_tail;
        if (strcmp(name, "info[2].value") == 0) {
            if (g_src_st[idx].photos_line[0]) return g_src_st[idx].photos_line;
            return "The frame is full";
        }
        if (strcmp(name, "info[3].value") == 0) {
            if (g_src_st[idx].detail[0]) return g_src_st[idx].detail;
            return g_src_st[idx].status_line;
        }
        return NULL;
    }
    if (strcmp(g_screen, "07-source-detail") == 0 ||
        strcmp(g_screen, "07y-source-detail-syncing") == 0) {
        int syncing = strcmp(g_screen, "07y-source-detail-syncing") == 0;
        if (strcmp(name, "info[0].value") == 0) return "Synology shared album";
        if (strcmp(name, "info[1].value") == 0) return g_src_st[idx].link_tail;
        if (strcmp(name, "info[2].value") == 0) return pw_line(&g_src_st[idx]);
        if (strcmp(name, "info[3].value") == 0) return g_src_st[idx].cert;
        if (syncing && strcmp(name, "info[4].value") == 0) return "First copy still running";
        if (syncing && strcmp(name, "info[5].value") == 0) {
            if (g_src_st[idx].copy_line[0]) return g_src_st[idx].copy_line;
            return g_src_st[idx].status_line;
        }
        if (!syncing && strcmp(name, "info[4].value") == 0) return g_src_st[idx].status_line;
    }
    return NULL;
}

static void clock_hm(int mins, char *buf, size_t n) {
    load_time_file();
    pf_clock_fmt_mins(mins, g_format_24, buf, n);
}

static const char *sleep_window_text(const be_prefs_t *p) {
    static char buf[64];
    char a[24], b[24];
    int off = 22 * 60;
    int on = 7 * 60;
    if (p) {
        off = p->sleep_off_min;
        on = p->sleep_on_min;
    }
    clock_hm(off, a, sizeof a);
    clock_hm(on, b, sizeof b);
    snprintf(buf, sizeof buf, "%s \xe2\x80\x93 %s", a, b);
    return buf;
}

static const char *screen_value_text(void) {
    static char buf[64];
    const char *theme = "Auto";
    be_prefs_t p;
    if (be_prefs_get(&p) != BE_OK) return NULL;
    if (p.theme == 3) theme = "Auto";
    else if (p.theme == 1) theme = "Day";
    else if (p.theme == 2) theme = "Night";
    else theme = "Room light";
    if (p.dark_off) snprintf(buf, sizeof buf, "%s, off at night", theme);
    else snprintf(buf, sizeof buf, "%s", theme);
    return buf;
}

/* Landscape Settings is two pages of the same five slots. Page 2 borrows
   the first three and shows Clock format in the fourth. The screenshot path
   never calls text_for; pf_shot_hides drops clockfmt on that landscape picture. */
static const char *settings_live_text(const char *name) {
    static char page[16];
    static char slide[96];
    const char *lbl;
    const char *screen;
    if (!name || strcmp(g_screen, "30-settings") != 0) return NULL;
    if (strcmp(name, "page") == 0) {
        snprintf(page, sizeof page, "%d of 2", g_set_page + 1);
        return page;
    }
    if (strcmp(name, "set.about.value") == 0) {
        update_refresh();
        return g_upd_view.settings30;
    }
    if (strcmp(name, "set.timezone.value") == 0) {
        load_time_file();
        return zone_short(g_zone);
    }
    /* Page 2 only while the landscape list is showing. Portrait rotation
       uses the nine-row layout and keeps page-1 wording. */
    if (g_set_page > 0 && !settings_list_portrait()) {
        load_time_file();
        if (strcmp(name, "set.sources.label") == 0) return "About & updates";
        if (strcmp(name, "set.sources.value") == 0) {
            update_refresh();
            return g_upd_view.settings30;
        }
        if (strcmp(name, "set.wifi.label") == 0) return "Restart or reset";
        if (strcmp(name, "set.wifi.value") == 0) return "";
        if (strcmp(name, "set.slideshow.label") == 0) return "Time zone";
        if (strcmp(name, "set.slideshow.value") == 0) return zone_short(g_zone);
    }
    if (g_set_page == 0 && strcmp(name, "set.screen.value") == 0) {
        screen = screen_value_text();
        if (screen) return screen;
    }
    if (g_set_page == 0 && strcmp(name, "set.rotation.value") == 0) {
        if (g_orient_auto) return "Automatic";
        return g_orient_r90 ? "Portrait" : "Landscape";
    }
    if (strcmp(name, "set.slideshow.value") == 0 && g_prefs_ok) {
        lbl = pf_interval_label(pf_interval_index(g_prefs.interval_s));
        if (strncmp(lbl, "1 ", 2) == 0) lbl += 2;
        if (g_prefs.shuffle)
            snprintf(slide, sizeof slide, "Every %s, shuffled", lbl);
        else
            snprintf(slide, sizeof slide, "Every %s", lbl);
        return slide;
    }
    return NULL;
}

/* 37 borrows the Wi-Fi list. 38 borrows preferences. Labels stay the spec copy. */
static const char *borrowed_text(const char *name) {
    int page, slot;
    if (!name) return NULL;
    if (night_screen()) {
        if (strcmp(name, "title") == 0) return "Night time";
        if (strcmp(name, "step") == 0 && !g_night_from_setup) return "";
        return NULL;
    }
    if (!tz_screen()) return NULL;
    load_time_file();
    if (strcmp(name, "title") == 0) {
        if (strcmp(g_screen, "37r-time-regions") == 0) return "Other time zones";
        if (strcmp(g_screen, "37c-time-cities") == 0) return "United States";
        return "Time zone";
    }
    if (strcmp(name, "page") == 0) {
        if (strcmp(g_screen, "37p2-time-zone") == 0) return "2 of 2";
        if (strcmp(g_screen, "37-time-zone") == 0) return "1 of 2";
        return NULL;
    }
    if (strcmp(name, "type-name.label") == 0) {
        if (strcmp(g_screen, "37r-time-regions") == 0) return "UTC";
        if (strcmp(g_screen, "37-time-zone") == 0 || strcmp(g_screen, "37p2-time-zone") == 0)
            return zone_short(g_zone);
        return NULL;
    }
    if (strcmp(name, "scan.label") == 0) return "";
    if (strncmp(name, "net[", 4) == 0 && strstr(name, ".meta")) return "";
    page = strcmp(g_screen, "37p2-time-zone") == 0 ? 1 : 0;
    for (slot = 0; slot < 4; slot++) {
        char key[32];
        const char *lab = NULL;
        snprintf(key, sizeof key, "net[%d].name", slot);
        if (strcmp(name, key) != 0) continue;
        if (strcmp(g_screen, "37c-time-cities") == 0)
            lab = slot == 0 ? "Detroit" : "";
        else if (strcmp(g_screen, "37r-time-regions") == 0)
            lab = slot == 0 ? "United States" : "";
        else if (strcmp(g_screen, "37-time-zone") == 0 ||
                 strcmp(g_screen, "37p2-time-zone") == 0)
            lab = tz_label(page, slot);
        return lab ? lab : "";
    }
    /* net[4] and net[5] are Designer examples. 37 only fills the first four. */
    if (strncmp(name, "net[", 4) == 0) return "";
    return NULL;
}

static int body_index(const char *name) {
    const char *p;
    if (!name) return -1;
    p = strstr(name, "msg.body");
    if (!p) return -1;
    p += 8;
    if (*p == 0) return 0;
    if (*p == '[' && p[1] >= '0' && p[1] <= '9') return p[1] - '0';
    return -1;
}

static void comma_int(int n, char *out, size_t cap) {
    char tmp[16];
    int i, len, j = 0;
    if (!out || cap == 0) return;
    if (n < 0) n = 0;
    snprintf(tmp, sizeof tmp, "%d", n);
    len = (int)strlen(tmp);
    for (i = 0; i < len && (size_t)j + 2 < cap; i++) {
        if (i > 0 && (len - i) % 3 == 0) out[j++] = ',';
        out[j++] = tmp[i];
    }
    out[j] = 0;
}

static const char *fact_host(const be_link_facts_t *f) {
    if (f && f->host[0]) return f->host;
    if (g_check_label[0]) return g_check_label;
    return "";
}

static void added_body(char *out, size_t n, int photos) {
    char num[24];
    int mins;
    if (!out || n == 0) return;
    if (photos < 0) {
        snprintf(out, n,
                 "The frame copies them in the background. Photos already on the frame keep showing meanwhile.");
        return;
    }
    if (photos == 0) {
        snprintf(out, n,
                 "No photos in this album. Photos already on the frame keep showing meanwhile.");
        return;
    }
    mins = (photos + 21) / 43;
    if (mins < 1) mins = 1;
    comma_int(photos, num, sizeof num);
    if (mins == 1)
        snprintf(out, n,
                 "%s photo%s. The frame copies them in the background, which takes about 1 minute. "
                 "Photos already on the frame keep showing meanwhile.",
                 num, photos == 1 ? "" : "s");
    else
        snprintf(out, n,
                 "%s photo%s. The frame copies them in the background, which takes about %d minutes. "
                 "Photos already on the frame keep showing meanwhile.",
                 num, photos == 1 ? "" : "s", mins);
}

static const char *added_title(const char *album, const char *host) {
    if (album && album[0] && host && host[0])
        snprintf(g_live, sizeof g_live, "\xe2\x80\x9c%s\xe2\x80\x9d on %s", album, host);
    else if (album && album[0])
        snprintf(g_live, sizeof g_live, "%s", album);
    else if (host && host[0])
        snprintf(g_live, sizeof g_live, "Added on %s", host);
    else
        snprintf(g_live, sizeof g_live, "Source added");
    return g_live;
}

static void split_code(const char *full, char *a, size_t an, char *b, size_t bn) {
    const char *sp = NULL;
    size_t n, left;
    if (a && an) a[0] = 0;
    if (b && bn) b[0] = 0;
    if (!full) full = "";
    n = strlen(full);
    if (n > 0 && a && b) {
        const char *p = full + n / 2;
        const char *l = p;
        const char *r = p;
        while (l > full && *l != ' ') l--;
        while (*r && *r != ' ') r++;
        if (*l == ' ') sp = l;
        else if (*r == ' ') sp = r;
    }
    if (!sp || !a || !b) {
        if (a && an) snprintf(a, an, "%s", full);
        return;
    }
    left = (size_t)(sp - full);
    if (left >= an) left = an - 1;
    memcpy(a, full, left);
    a[left] = 0;
    snprintf(b, bn, "%s", sp + 1);
}

static int wlan0_ipv4(char *out, size_t n) {
    struct ifaddrs *list = NULL;
    struct ifaddrs *ifa;
    if (!out || n == 0) return -1;
    out[0] = 0;
    if (g_ipv4_override[0]) {
        snprintf(out, n, "%s", g_ipv4_override);
        return 0;
    }
    if (getifaddrs(&list) != 0) return -1;
    for (ifa = list; ifa; ifa = ifa->ifa_next) {
        struct sockaddr_in *in;
        if (!ifa->ifa_addr || !ifa->ifa_name) continue;
        if (strcmp(ifa->ifa_name, "wlan0") != 0) continue;
        if (ifa->ifa_addr->sa_family != AF_INET) continue;
        in = (struct sockaddr_in *)ifa->ifa_addr;
        if (!inet_ntop(AF_INET, &in->sin_addr, out, (socklen_t)n)) continue;
        freeifaddrs(list);
        return out[0] ? 0 : -1;
    }
    freeifaddrs(list);
    return -1;
}

static const char *about_wifi_value(void) {
    int on = 0;
    char ssid[64];
    char ip[32];
    ssid[0] = 0;
    if (be_wifi_status(&on, ssid, sizeof ssid) == BE_OK && on && ssid[0]) {
        if (wlan0_ipv4(ip, sizeof ip) == 0 && ip[0])
            snprintf(g_live, sizeof g_live, "%s, %s", ssid, ip);
        else
            snprintf(g_live, sizeof g_live, "%s", ssid);
        return g_live;
    }
    return "Not connected";
}

static const char *about_sync_value(void) {
    char path[512];
    pf_sync_file_t f;
    struct tm lt;
    static const char *mon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int utc_label = 0;
    const char *suffix;
    snprintf(path, sizeof path, "%s/synology.state", pf_config_dir());
    if (pf_sync_file_load(path, time(NULL), &f) != 0 || f.last_ok <= 0) return "Never";
    load_time_file();
    if (pf_zone_local(g_zone, f.last_ok, &lt, &utc_label) != 0 || lt.tm_mon < 0 || lt.tm_mon > 11)
        return "Never";
    suffix = utc_label ? " UTC" : "";
    {
        char hm[24];
        pf_clock_fmt(lt.tm_hour, lt.tm_min, g_format_24, hm, sizeof hm);
        snprintf(g_live, sizeof g_live, "%s %d, %d, %s%s", mon[lt.tm_mon], lt.tm_mday,
                 lt.tm_year + 1900, hm, suffix);
    }
    return g_live;
}

static int copy_progress(char *out, size_t n) {
    be_source_t list[8];
    int nsrc = 0, i;
    if (!out || n == 0) return 0;
    out[0] = 0;
    if (be_sources_list(list, 8, &nsrc) != BE_OK) return 0;
    for (i = 0; i < nsrc; i++) {
        be_source_status_t st;
        if (be_source_status(list[i].id, &st) == BE_OK && st.progress_count[0]) {
            snprintf(out, n, "%s", st.progress_count);
            return 1;
        }
    }
    return 0;
}

static int copy_photos_line(char *out, size_t n) {
    be_source_t list[8];
    int nsrc = 0, i;
    if (!out || n == 0) return 0;
    out[0] = 0;
    if (be_sources_list(list, 8, &nsrc) != BE_OK) return 0;
    for (i = 0; i < nsrc; i++) {
        be_source_status_t st;
        if (be_source_status(list[i].id, &st) == BE_OK && st.photos_line[0]) {
            snprintf(out, n, "%s", st.photos_line);
            return 1;
        }
    }
    return 0;
}

static const char *full_note(void) {
    char line[96];
    char tok[32];
    size_t i = 0;
    if (!copy_photos_line(line, sizeof line)) {
        snprintf(g_live, sizeof g_live,
                 "The photos already here keep showing. To make room, remove another source, "
                 "or ask your helper to put fewer photos in the album.");
        return g_live;
    }
    while (line[i] && line[i] != ' ' && i + 1 < sizeof tok) {
        tok[i] = line[i];
        i++;
    }
    tok[i] = 0;
    if (!tok[0]) {
        snprintf(g_live, sizeof g_live,
                 "The photos already here keep showing. To make room, remove another source, "
                 "or ask your helper to put fewer photos in the album.");
        return g_live;
    }
    snprintf(g_live, sizeof g_live,
             "The %s photos already here keep showing. To make room, remove another source, "
             "or ask your helper to put fewer photos in the album.",
             tok);
    return g_live;
}

static const char *trust_sentence(const char *host) {
    if (host && host[0])
        snprintf(g_live, sizeof g_live,
                 "\xe2\x80\x9c%s\xe2\x80\x9d uses its own security certificate. Check that this code "
                 "matches the one your helper has. If it doesn't, don't continue.",
                 host);
    else
        snprintf(g_live, sizeof g_live,
                 "This NAS uses its own security certificate. Check that this code matches the one "
                 "your helper has. If it doesn't, don't continue.");
    return g_live;
}

static const char *mismatch_sentence(const be_link_facts_t *f, const char *host) {
    if (!f || !f->presented[0] || !f->pinned[0]) {
        snprintf(g_live, sizeof g_live,
                 "The frame couldn't read the security code, so it won't use this NAS.");
        return g_live;
    }
    if (host && host[0])
        snprintf(g_live, sizeof g_live,
                 "\xe2\x80\x9c%s\xe2\x80\x9d uses its own security certificate, and its code is not the "
                 "one your helper saved. To be safe, the frame won't use this NAS.",
                 host);
    else
        snprintf(g_live, sizeof g_live,
                 "The NAS uses its own security certificate, and its code is not the one your helper "
                 "saved. To be safe, the frame won't use this NAS.");
    return g_live;
}

static int layout_has(const char *layout, const char *tok) {
    return layout && tok && strstr(layout, tok) != NULL;
}

/* Designer example strings. Only the layout fallthrough is checked.
   A real override may contain a name the user actually joined. */
static int layout_banned(const char *s) {
    static const char *tok[] = {
        "Smith Home", "smithphotos", "smithcabin", "Lake Tahoe", "Nguyen-WPA3",
        "NETGEAR-42", "Garcia_Family", "xfinitywifi", "1,284", "1.4.2", "slot A",
        "slot B", "192.168.1.42", "9:12 AM", "6:00 AM", "3F2A", "12 of 48",
        "12 of 212", "1,180", "July 2024", "Xk4pR2mQe", "10:41 PM", "5.1 GB",
        "7.3 GB", "3.2 GB", "340 of"
    };
    size_t i;
    if (!s || !s[0]) return 0;
    for (i = 0; i < sizeof tok / sizeof tok[0]; i++) {
        if (strstr(s, tok[i])) return 1;
    }
    return 0;
}

static const char *live_screen_text(const char *name, const char *layout) {
    be_link_facts_t facts;
    const char *host;
    int bi;
    if (g_pin || !name) return NULL;
    load_facts(&facts);
    host = fact_host(&facts);

    if (strcmp(g_screen, "32-settings-about") == 0) {
        const char *upd;
        update_refresh();
        upd = update_about_text(name);
        if (upd) return upd;
        if (strcmp(name, "about[2].value") == 0) return about_wifi_value();
        if (strcmp(name, "about[5].value") == 0) return about_sync_value();
    }
    if (strcmp(g_screen, "32i-update-installing") == 0 ||
        strcmp(g_screen, "32x-update-restart-failed") == 0 ||
        strcmp(g_screen, "32b-update-rolled-back") == 0) {
        const char *upd;
        update_refresh();
        upd = update_notice_text(name);
        if (upd) return upd;
    }
    if (strcmp(g_screen, "06s-synology-added") == 0) {
        bi = body_index(name);
        if (bi > 0) return "";
        if (bi == 0 || layout_has(layout, "1,284")) {
            added_body(g_live, sizeof g_live, facts.photos);
            return g_live;
        }
        if (layout_has(layout, "meanwhile") || layout_has(layout, "30 minutes") ||
            layout_has(layout, "keep showing"))
            return "";
        if (layout_has(layout, "Lake Tahoe") || layout_has(layout, "smithphotos"))
            return added_title(facts.album, host);
    }
    if (strcmp(g_screen, "06t-synology-trust") == 0) {
        if (strcmp(name, "code") == 0) {
            snprintf(g_live, sizeof g_live, "%s", facts.presented);
            return g_live;
        }
        if (strcmp(name, "code[0]") == 0 || strcmp(name, "code[1]") == 0) {
            char a[96], b[96];
            split_code(facts.presented, a, sizeof a, b, sizeof b);
            snprintf(g_live, sizeof g_live, "%s", name[5] == '0' ? a : b);
            return g_live;
        }
        if (strcmp(name, "endpoint") == 0 || layout_has(layout, "Connects to")) {
            if (!host[0]) return "";
            snprintf(g_live, sizeof g_live, "Connects to %s", host);
            return g_live;
        }
        bi = body_index(name);
        if (bi > 0) return "";
        if (bi == 0 || layout_has(layout, "smithphotos")) return trust_sentence(host);
    }
    if (strcmp(g_screen, "05m-nas-code-mismatch") == 0) {
        if (strcmp(name, "codes[0].code") == 0) {
            snprintf(g_live, sizeof g_live, "%s", facts.pinned);
            return g_live;
        }
        if (strcmp(name, "codes[1].code") == 0) {
            snprintf(g_live, sizeof g_live, "%s", facts.presented);
            return g_live;
        }
        bi = body_index(name);
        if (bi > 0) return "";
        if (bi == 0 || layout_has(layout, "smithphotos") || strcmp(name, "body[0]") == 0)
            return mismatch_sentence(&facts, host);
    }
    if (strcmp(g_screen, "06e-source-unreachable") == 0) {
        if (strcmp(name, "msg.title") == 0 || strcmp(name, "msg.title[0]") == 0 ||
            (layout_has(layout, "smithphotos") &&
             (layout_has(layout, "didn\xe2\x80\x99t answer") || layout_has(layout, "didn't answer")))) {
            if (host[0])
                snprintf(g_live, sizeof g_live, "\xe2\x80\x9c%s\xe2\x80\x9d didn\xe2\x80\x99t answer", host);
            else
                snprintf(g_live, sizeof g_live, "The NAS didn\xe2\x80\x99t answer");
            return g_live;
        }
    }
    if (strcmp(g_screen, "06x-link-expired") == 0 ||
        strcmp(g_screen, "06r-relay-down") == 0 ||
        (strcmp(g_screen, "06f-certificate-invalid") == 0 && !g_cert_untrusted)) {
        const char *who;
        bi = body_index(name);
        if (bi > 0) return "";
        if (bi == 0 || layout_has(layout, "smithphotos") || layout_has(layout, "Xk4p")) {
            if (strcmp(g_screen, "06x-link-expired") == 0) {
                who = host[0] ? host : "The photo source";
                snprintf(g_live, sizeof g_live,
                         "%s answered, but the link is wrong, was removed, or has expired. "
                         "Ask your helper for a new link, then type it again. Nothing was saved.",
                         who);
            } else if (strcmp(g_screen, "06r-relay-down") == 0) {
                who = host[0] ? host : "the photo source";
                snprintf(g_live, sizeof g_live,
                         "The frame reaches %s through Synology QuickConnect, and that service "
                         "isn't answering right now. It is usually back within an hour. "
                         "Nothing was saved.",
                         who);
            } else {
                who = host[0] ? host : "The NAS";
                snprintf(g_live, sizeof g_live,
                         "%s sent a certificate that has expired, is for another name, or isn't "
                         "trusted. To keep your photos private, the frame won't connect. Ask your "
                         "helper to check the NAS.",
                         who);
            }
            return g_live;
        }
    }
    if (strcmp(g_screen, "06c-synology-checking") == 0 && strcmp(name, "msg.title") == 0 &&
        layout_has(layout, "smithphotos")) {
        if (host[0])
            snprintf(g_live, sizeof g_live, "Contacting \xe2\x80\x9c%s\xe2\x80\x9d", host);
        else
            snprintf(g_live, sizeof g_live, "Contacting the photo source");
        return g_live;
    }
    if (strcmp(g_screen, "06av-synology-link-invalid") == 0 &&
        (layout_has(layout, "smithphotos") || layout_has(layout, "Xk4p")))
        return "<name>.quickconnect.to/mo/sharing/";
    if (drawn_is("20d-dark-off-note") &&
        (strcmp(name, "note.title") == 0 || layout_has(layout, "screen is off"))) {
        be_prefs_t p;
        char hm[24];
        if (be_prefs_get(&p) != BE_OK) return "The screen is off";
        clock_hm(p.sleep_on_min, hm, sizeof hm);
        snprintf(g_live, sizeof g_live, "The screen is off until %s", hm);
        return g_live;
    }
    if (drawn_is("20e-no-photos-yet") && strcmp(name, "empty.count") == 0) {
        if (!copy_progress(g_live, sizeof g_live)) g_live[0] = 0;
        return g_live;
    }
    if (strcmp(g_screen, "07z-source-storage-full") == 0) {
        if (strcmp(name, "info[2].value") == 0) {
            if (copy_photos_line(g_live, sizeof g_live)) return g_live;
            return "The frame is full";
        }
        if (strncmp(name, "note", 4) == 0) {
            if (strcmp(name, "note") == 0 || strcmp(name, "note[0]") == 0) return full_note();
            if (name[4] == '[') return "";
        }
    }
    return NULL;
}

static const char *text_for(const pf_el_t *el, const char *layout_text, void *ud) {
    const char *name = pf_str(el->name);
    const char *cap;
    const char *set;
    const char *wifi;
    (void)ud;
    if (name && strcmp(name, "theme.value") == 0) {
        if (!g_colors_applied.line_on) return "";
        return g_colors_applied.line;
    }
    cap = caption_text_for(name);
    if (cap) return cap;
    set = settings_live_text(name);
    if (set) return set;
    set = borrowed_text(name);
    if (set) return set;
    wifi = wifi_text(name, layout_text);
    if (wifi) return wifi;
    if (!g_pin && strcmp(g_screen, "32-settings-about") == 0 && name &&
        (strcmp(name, "about[3].value") == 0 || strcmp(name, "about[4].value") == 0)) {
        int n = 0;
        uint64_t saved_b = 0, free_b = 0, total_b = 0;
        if (pf_saved_usage(g_photo_resolved, pf_defaults_dir(), &n, &saved_b, &free_b, &total_b) != 0)
            return "";
        if (pf_about_format(n, saved_b, free_b, total_b, g_about_saved, sizeof g_about_saved,
                            g_about_space, sizeof g_about_space) != 0)
            return "";
        if (strcmp(name, "about[3].value") == 0) return g_about_space;
        return g_about_saved;
    }
    if (g_show_slide && g_slide && strcmp(name, "status.line[0]") == 0 &&
        pf_slide_view(g_slide, now_ms()) == PF_VIEW_FAIL)
        return "Can't show some photos";
    if (name && strcmp(g_screen, "03-wifi-password") == 0 && strcmp(name, "field.value") == 0)
        return g_show ? g_password : bullets((int)strlen(g_password));
    if (name && strcmp(g_screen, "06k-synology-keyboard") == 0 && strcmp(name, "field.value") == 0)
        return g_link;
    if (name && strcmp(g_screen, "06kp-synology-password") == 0 && strcmp(name, "field.value") == 0)
        return g_show ? g_share_pw : bullets((int)strlen(g_share_pw));
    if (name && form_screen() && strcmp(name, "link.value") == 0)
        return link_shown(el);
    if (name && form_screen() && strcmp(name, "password.value") == 0)
        return bullets((int)strlen(g_share_pw));
    if (name && g_cert_untrusted && strcmp(g_screen, "06f-certificate-invalid") == 0) {
        if (strcmp(name, "msg.title") == 0) return "This certificate is not trusted";
        if (strcmp(name, "msg.body[0]") == 0) return "Nothing was saved.";
        if (strcmp(name, "msg.body[1]") == 0 || strcmp(name, "msg.body[2]") == 0 ||
            strcmp(name, "msg.body[3]") == 0)
            return "";
    }
    if (name && strcmp(g_screen, "06c-synology-checking") == 0 &&
        strcmp(name, "msg.title") == 0 && g_check_label[0]) {
        static char contacting[96];
        snprintf(contacting, sizeof contacting, "Contacting \xe2\x80\x9c%s\xe2\x80\x9d", g_check_label);
        return contacting;
    }
    if (name) {
        const char *live = source_copy(name);
        if (live) return live;
    }
    if (keyboard_screen() && strncmp(name, "key.", 4) == 0 && strstr(name, ".label")) {
        char id[32];
        const char *face;
        if (key_id(name, id, sizeof id) && strcmp(id, "space") == 0 &&
            pf_kbd_layer(&g_kbd) == PF_KBD_SYMBOLS && g_L) {
            int i;
            for (i = 0; i < g_L->n; i++) {
                if (strcmp(pf_str(g_L->els[i].name), "key.space") == 0 && g_L->els[i].w > 200)
                    return "";
            }
        }
        if (key_id(name, id, sizeof id) && strcmp(id, "space") != 0 &&
            (face = pf_kbd_face(&g_kbd, id)) &&
            (!layout_text || strcmp(face, layout_text) != 0))
            return face;
    }
    if (name && strcmp(name, "sleep.value") == 0 &&
        (strncmp(g_screen, "08", 2) == 0 ||
         strcmp(g_screen, "33-settings-screen") == 0 || night_screen())) {
        be_prefs_t p;
        if (be_prefs_get(&p) == BE_OK) {
            if (!p.sleep_scheduled) return "Never: the screen stays on";
            return sleep_window_text(&p);
        }
    }
    if (strcmp(name, "interval.value") == 0 && g_prefs_ok) {
        const char *lbl = pf_interval_label(pf_interval_index(g_prefs.interval_s));
        if (!layout_text || strcmp(lbl, layout_text) != 0) return lbl;
    }
    /* 11v is the previous-version placeholder (same footer as 11). The
       in-place rollback on 11 keeps the same copy. */
    if (!g_pin && g_act == ACT_NONE &&
        (strcmp(g_screen, "11v-previous-version") == 0 ||
         (g_rollback && strcmp(g_screen, "11-recovery-confirm") == 0))) {
        if (strcmp(name, "title") == 0) return "Go back to the previous version?";
        if (strcmp(name, "rec.body[0]") == 0)
            return "Use this if the frame stopped working after an update. Your photos, sources and settings stay.";
        if (strcmp(name, "rec.body[1]") == 0) return "";
        if (strcmp(name, "rec.reset.label") == 0) return "Hold to go back";
    }
    if (!g_pin && g_act == ACT_BUSY && strcmp(name, "title") == 0) return busy_title();
    if (!g_pin && g_act == ACT_FAIL) {
        if (strcmp(name, "title") == 0) return g_fail_title;
        if (strcmp(name, "pm.note[0]") == 0 || strcmp(name, "rec.body[0]") == 0 ||
            strcmp(name, "rr.note[0]") == 0)
            return g_fail_body;
        if (strcmp(name, "pm.note[1]") == 0 || strcmp(name, "rec.body[1]") == 0 ||
            strcmp(name, "rr.note[1]") == 0)
            return "";
        if (g_reset_saved && strcmp(name, "rec.reset.label") == 0) return "Hold to restart";
    }
    if (strcmp(name, "rec.note[0]") == 0 || strcmp(name, "rec.note[1]") == 0) {
        int line = name[9] == '1' ? 1 : 0;
        int portrait = g_L && g_L->portrait;
        const char *note = pf_erase_note(portrait, line, g_erase);
        if (note) return note;
    }
    if (g_hold_note[0] && g_hold_note_until > now_ms() && strcmp(name, g_hold_note) == 0)
        return "Keep holding…";
    {
        const char *live = live_screen_text(name, layout_text);
        if (live) return live;
    }
    /* Layout fallthrough only. A real override above is left as the user set it. */
    if (!g_pin && layout_banned(layout_text)) return "";
    return NULL;
}

static int pointer_is_down(void) {
    lv_indev_t *in = lv_indev_get_next(NULL);
    while (in) {
        if (in->type == LV_INDEV_TYPE_POINTER &&
            lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED)
            return 1;
        in = lv_indev_get_next(in);
    }
    return 0;
}

/* lv_screen_load does not delete the previous screen, so the slideshow
   zone stays press-locked. The lift would be CLICKED on that zone and
   dispatched under the new screen name. Drop only a pointer that is still
   down. A one-finger hook hold does press the hook pointer. A two-finger
   hold does not. Arming every pointer
   makes the next tap's press a no-op and its release only clears the flag. */
static void drop_leaving_press(void) {
    lv_indev_t *in = lv_indev_get_next(NULL);
    while (in) {
        if (in->type == LV_INDEV_TYPE_POINTER &&
            lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED) {
            in->wait_until_release = 1;
            in->pointer.act_obj = NULL;
            in->pointer.last_pressed = NULL;
            in->pointer.last_hovered = NULL;
            in->pointer.pressed = 0;
            in->pointer.scroll_obj = NULL;
        }
        in = lv_indev_get_next(in);
    }
}

static void rearm_press(void) {
    lv_indev_t *in;
    /* A rebuild while this contact is still down must not arm a new press. */
    if (g_swallow) {
        drop_leaving_press();
        return;
    }
    in = lv_indev_get_next(NULL);
    while (in) {
        if (in->wait_until_release && lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED)
            in->wait_until_release = 0;
        in = lv_indev_get_next(in);
    }
}

static uint32_t sooner_ms(uint32_t wait, int64_t when, int64_t now) {
    int64_t d;
    if (when <= 0) return wait;
    d = when - now;
    if (d <= 0) return 0;
    if (d > (int64_t)UINT32_MAX) return wait;
    if ((uint32_t)d < wait) return (uint32_t)d;
    return wait;
}

void pf_app_set_backlight(pf_backlight_t *b) { g_bl = b; }

static void open_settings_from_hold(void) {
    /* DONE stays set until reset, same as a consumed cancel. The next
       finger-down would open Settings again for the rest of the process. */
    g_hold_on = 0;
    g_hold_owns = 0;
    if (g_hold) pf_hold_reset(g_hold);
    pf_gesture_init(&g_gest);
    g_slide_gest = 0;
    g_show_slide = 0;
    /* A finger still on the glass must not click the row it lands on.
       A hook hold is already up: swallowing the next tap eats Done. */
    g_swallow = pointer_is_down() ? 1 : 0;
    g_set_page = 0;
    go("30-settings");
    /* Before the next indev read. g_swallow's synthetic release is otherwise
       the zone click, and rearm_press would clear the drop on the rebuild. */
    if (g_swallow) drop_leaving_press();
}

int pf_app_consume_pointer(void) {
    int on = g_swallow != 0;
    if (g_swallow == 2) g_swallow = 0;
    return on;
}

/* Logical canvas after rotation. SPEC §3.15 centres the 600×152 panel on it. */
static void logical_canvas(int *w, int *h) {
    lv_display_t *d = lv_display_get_default();
    int lw = 0, lh = 0;
    if (d) {
        lw = (int)lv_display_get_horizontal_resolution(d);
        lh = (int)lv_display_get_vertical_resolution(d);
    }
    if (lw < 1 || lh < 1) {
        lw = g_portrait ? 800 : 1280;
        lh = g_portrait ? 1280 : 800;
    }
    if (w) *w = lw;
    if (h) *h = lh;
}

static void hold_place(void) {
    int cx, cy, w, h;
    pf_hold_centroid(g_hold, &cx, &cy);
    logical_canvas(&w, &h);
    g_hold_px = pf_hold_panel_x(w);
    g_hold_py = pf_hold_panel_y(cy, h);
    g_hold_on = 1;
}

/* Render in this turn. lv_refr_now inside the layout (or the photo swap)
   starts the flush before the loop returns to poll. Neighbour prefetch
   starts only after that present. */
static void present_now(void) {
    if (!g_dirty) return;
    if (g_photos && !g_blank) pf_show_presented(g_photos, now_ms());
    pf_app_render();
    if (g_photos && g_show_slide && !g_blank && !g_pin)
        pf_show_arm_prefetch(g_photos, now_ms());
}

static void hold_tick(int64_t t_ms, int allow_partial) {
    int px;
    if (!pf_hold_is_active(g_hold)) return;
    px = pf_hold_fill_px(536, t_ms - pf_hold_t0(g_hold), 3000);
    g_hold_fill = px;
    if (allow_partial && !g_dirty) pf_render_hold_fill(px);
}

static void note_input(void);

void pf_app_mt_frame(int64_t t_ms, const pf_mt_edge_t *edges, int nedges,
                     int n_down, int primary_down, int lx, int ly) {
    int i;
    note_input();
    /* on_click resets the 2 min timer only for a named control. A finger
       on blank space is still a touch. Do not stamp g_opened: that is the
       300 ms screen-open debounce, and a normal tap's lift would be dropped. */
    if (settings_tree() && (n_down > 0 || primary_down))
        g_settings_idle_at = now_ms();
    int was;
    int cancelled = 0;
    pf_gest_kind_t kind;
    g_mt_down = n_down;
    if (g_splashing && g_splash) {
        for (i = 0; i < nedges; i++)
            pf_splash_fingers(g_splash, t_ms, edges[i].id, edges[i].x, edges[i].y, edges[i].down);
        /* Idle decides a full redraw (panel appears or moves) or a fill strip. */
        return;
    }
    if (g_wifi) pf_wifi_sched_set_finger(g_wifi, t_ms, n_down > 0);
    if (g_swallow && n_down == 0 && !primary_down) g_swallow = 2;
#ifdef PF_DEV_HOOK
    /* fault clock night: a touch shows 20d and does not open the day bar. */
    if (pf_dev_fault_clock_night() && g_show_slide && !g_blank) {
        g_night_note = 1;
        g_dirty = 1;
        present_now();
        return;
    }
#endif
    if (!g_show_slide || g_blank || !g_photos || !g_hold) return;
    /* The touch that left Settings is not a slideshow gesture. A contact
       that is still down (the 2 min timeout) is consumed through its lift.
       go() armed the usual 300 ms screen-change ignore. */
    if (g_need_release) {
        if (n_down > 0 || primary_down) return;
        g_need_release = 0;
        return;
    }
    /* After Settings only. A tap in the same millisecond as first launch
       is still a tap. Widget clicks keep ignored()'s 300 ms on every go(). */
    if (g_gest_ignore) {
        if (t_ms - g_opened < 300) return;
        g_gest_ignore = 0;
    }
    /* The hold still accounts for a finger inside the drop window, so this
       lift never reaches the gesture tracker. LVGL would click the zone. */
    if (g_hold_owns && n_down == 0 && !primary_down) {
        g_hold_owns = 0;
        g_slide_gest = 1;
        pf_gesture_init(&g_gest);
    }
    was = pf_hold_is_active(g_hold);
    for (i = 0; i < nedges; i++) {
        pf_hold_state_t hs = pf_hold_event(g_hold, t_ms, edges[i].id, edges[i].x,
                                            edges[i].y, edges[i].down);
        if (hs == PF_HOLD_DONE) {
            if (g_slide) pf_slide_finger(g_slide, t_ms, -1);
            open_settings_from_hold();
            if (g_dirty) present_now();
            return;
        }
        if (hs == PF_HOLD_CANCEL) cancelled = 1;
    }
    if (pf_hold_is_active(g_hold)) {
        if (!was) {
            if (g_slide) pf_slide_finger(g_slide, t_ms, -1);
            hold_place();
            g_hold_fill = pf_hold_fill_px(536, 0, 3000);
            g_dirty = 1;
            /* This contact belongs to the hold. A later lift is not a tap. */
            g_hold_owns = 1;
            pf_gesture_init(&g_gest);
        } else {
            hold_tick(t_ms, 1);
        }
        if (g_dirty) present_now();
        return;
    }
    if (cancelled || (was && !pf_hold_is_active(g_hold))) {
        /* The helper keeps cancel set, so every later tap would report
           CANCEL and rebuild the screen on finger-down. Reset it. A tap
           that never showed the hold panel must not repaint. */
        int showed = g_hold_on || was;
        g_hold_on = 0;
        pf_hold_reset(g_hold);
        if (showed) g_dirty = 1;
    }
    /* A new contact has not been classified yet. Finger-down on a band that
       is still up restarts the 8 s and keeps it up until this finger lifts.
       The lift applies one action from that latched state. */
    {
        int was_tracking = g_gest.tracking;
        if (primary_down && !was_tracking) {
            const char *before = NULL;
            g_slide_gest = 0;
            if (g_photos) before = pf_show_screen(g_photos, t_ms);
            if (g_slide && pf_slide_paused(g_slide)) pf_slide_pause_wake(g_slide, t_ms);
            if (g_slide) pf_slide_finger(g_slide, t_ms, 1);
            /* A waking touch re-shows 20p. An ordinary press does not flush. */
            if (before && g_photos && strcmp(before, pf_show_screen(g_photos, t_ms)) != 0)
                g_dirty = 1;
        }
        kind = pf_gesture_pointer(&g_gest, t_ms, lx, ly, primary_down, n_down);
        if (!primary_down && was_tracking) {
            const char *before_scr = pf_show_screen(g_photos, t_ms);
            char before_path[512];
            int before_shown = g_slide ? pf_slide_shown(g_slide) : -1;
            const char *bp = (g_slide && before_shown >= 0)
                                 ? pf_slide_path(g_slide, before_shown, g_portrait) : "";
            int owned = 0;
            snprintf(before_path, sizeof before_path, "%s", bp ? bp : "");
            if (kind == PF_GEST_SWIPE_NEXT || kind == PF_GEST_SWIPE_PREV) {
                owned = 1;
                PF_TRACE(pf_trace_gesture("swipe",
                                          kind == PF_GEST_SWIPE_NEXT ? "next" : "prev"));
                if (!take_samples_on_nav())
                    pf_show_go(g_photos, t_ms, kind == PF_GEST_SWIPE_NEXT ? 1 : -1);
            } else if (kind == PF_GEST_TAP) {
                int w = g_portrait ? 800 : 1280;
                int bottom = (g_slide && pf_slide_bar_up(g_slide, t_ms))
                                 ? (g_portrait ? 910 : 558) : -1;
                pf_zone_t z = pf_zone_at(w, bottom, lx, ly);
                /* Photo zones are this path. The band's own buttons are the
                   widget click, once. A lift that is not a tap owns the click
                   so a long press is not a second action. A tap in the band
                   is not a zone gesture: the button click emits kind=bar. */
                if (z == PF_ZONE_PREV || z == PF_ZONE_CENTRE || z == PF_ZONE_NEXT) {
                    const char *zn = (z == PF_ZONE_PREV) ? "prev"
                                     : (z == PF_ZONE_CENTRE) ? "centre" : "next";
                    owned = 1;
                    PF_TRACE(pf_trace_gesture("tap", zn));
                    if (!((z == PF_ZONE_PREV || z == PF_ZONE_NEXT) && take_samples_on_nav()))
                        pf_show_tap(g_photos, t_ms, lx, ly);
                }
            } else {
                owned = 1;
                PF_TRACE(pf_trace_gesture(kind == PF_GEST_CANCEL ? "cancel" : "none", NULL));
            }
            g_slide_gest = owned;
            if (g_slide) pf_slide_finger(g_slide, t_ms, 0);
            /* A long press, a cancelled second finger, or a dropped tap
               does not change pixels. The release must not flush. A hold
               panel that just hid already set g_dirty. */
            {
                const char *after = pf_show_screen(g_photos, t_ms);
                const char *ap = "";
                int shown = g_slide ? pf_slide_shown(g_slide) : -1;
                int changed = 0;
                if (!before_scr || !after || strcmp(before_scr, after) != 0) changed = 1;
                if (shown != before_shown) changed = 1;
                if (g_slide && shown >= 0) ap = pf_slide_path(g_slide, shown, g_portrait);
                if (!ap) ap = "";
                if (strcmp(before_path, ap) != 0) changed = 1;
                if (changed) g_dirty = 1;
            }
        }
    }
    if (g_dirty) present_now();
}

static void volatile_wipe(void *p, size_t n) {
    volatile unsigned char *b = (volatile unsigned char *)p;
    size_t i;
    if (!b) return;
    for (i = 0; i < n; i++) b[i] = 0;
}

void pf_app_harden(void) {
    prctl(PR_SET_DUMPABLE, 0);
}

void pf_app_wipe_secrets(void) {
    volatile_wipe(g_share_pw, sizeof g_share_pw);
    volatile_wipe(g_password, sizeof g_password);
    volatile_wipe(g_link, sizeof g_link);
    be_wifi_wipe_secrets();
}

void pf_app_init(const char *config_dir, const char *photo_cli) {
    pf_app_harden();
    be_init(config_dir);
    g_hold = pf_hold_new(3000, 150, 40);
    g_btn = pf_btn_hold_new(2000);
    pf_kbd_init(&g_kbd);
    pf_gesture_init(&g_gest);
    g_wifi = pf_wifi_sched_new();
#ifdef PF_TARGET_FRAME
    g_light = pf_light_sysfs(NULL);
    if (!g_light) g_light = pf_light_fake();
#else
    g_light = pf_light_fake();
#endif
    g_splash = pf_splash_new();
    g_photo_resolved[0] = 0;
    if (photo_cli && photo_cli[0]) pf_shot_use_dir(photo_cli);
    if (pf_config_resolve_photo_dir(photo_cli, g_photo_resolved, sizeof g_photo_resolved) != 0)
        snprintf(g_photo_resolved, sizeof g_photo_resolved, "%s", pf_photo_dir_default());
    pf_reset_set_photo_dir(g_photo_resolved);
    g_ui_timer = lv_timer_create(ui_timer_cb, 50, NULL);
    if (g_ui_timer) lv_timer_pause(g_ui_timer);
    pf_accel_reader_start();
    g_dirty = 1;
    g_opened = now_ms();
    g_settings_idle_at = g_opened;
    /* Welcome is already showing. go() is what normally arms the passive scan. */
    wifi_note();
}

static void watch_close(void) {
    if (g_watch_fd >= 0) close(g_watch_fd);
    g_watch_fd = -1;
    g_watch_pending = 0;
}

static void watch_user_dir(void) {
    uint32_t mask = IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_MOVED_FROM;
    watch_close();
    if (!g_photo_resolved[0]) return;
    g_watch_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (g_watch_fd < 0) return;
    if (inotify_add_watch(g_watch_fd, g_photo_resolved, mask) < 0) {
        close(g_watch_fd);
        g_watch_fd = -1;
    }
}

static void bind_slide_prefs(void) {
    be_prefs_t prefs;
    if (be_prefs_get(&prefs) == BE_OK && g_slide) {
        pf_slide_set_interval(g_slide, prefs.interval_s);
        pf_slide_set_captions(g_slide, prefs.captions);
        pf_slide_set_shuffle(g_slide, prefs.shuffle);
    }
}

static void open_user_or_defaults(int setup) {
    int origin = 0;
    g_photos = pf_show_open(g_photo_resolved, NULL);
    g_using_defaults = 0;
    if (pf_show_pick(setup, g_photo_resolved, pf_defaults_dir(), &origin) == 1 && origin == 2) {
        pf_source_photos_bind_show(NULL);
        pf_show_close(g_photos);
        g_photos = pf_show_open(pf_defaults_dir(), NULL);
        g_using_defaults = 1;
        if (g_photos) pf_show_set_samples(g_photos, 1);
    }
    if (g_photos) pf_show_set_portrait(g_photos, g_portrait);
    if (g_photos) pf_show_defer_present(g_photos, 1);
    g_slide = g_photos ? pf_show_slide(g_photos) : NULL;
    g_link_sent = -1;
    g_sync_sent = -1;
    bind_slide_prefs();
    g_samples_return = 0;
    watch_user_dir();
    pf_source_photos_bind_show(g_photos);
}

static void show_samples(void) {
    if (pf_dir_has_photos(g_photo_resolved) || !pf_dir_has_photos(pf_defaults_dir())) {
        g_samples_return = 0;
        return;
    }
    if (g_photos) {
        pf_source_photos_bind_show(NULL);
        pf_show_close(g_photos);
    }
    g_photos = pf_show_open(pf_defaults_dir(), NULL);
    g_using_defaults = 1;
    g_samples_return = 0;
    if (g_photos) pf_show_set_samples(g_photos, 1);
    if (g_photos) pf_show_set_portrait(g_photos, g_portrait);
    if (g_photos) pf_show_defer_present(g_photos, 1);
    g_slide = g_photos ? pf_show_slide(g_photos) : NULL;
    g_link_sent = -1;
    g_sync_sent = -1;
    bind_slide_prefs();
    watch_user_dir();
    pf_source_photos_bind_show(g_photos);
    enter_slideshow();
}

static int take_samples_on_nav(void) {
    if (!g_samples_return || g_pin) return 0;
    if (pf_dir_has_photos(g_photo_resolved)) {
        g_samples_return = 0;
        return 0;
    }
    show_samples();
    return 1;
}

static void leave_splash(void) {
    g_splashing = 0;
    g_splash_panel = 0;
    g_boot_ready = 1;
    g_started = 1;
    load_orient(1);
    if (g_boot_recovery) {
        g_show_slide = 0;
        go(pf_boot_landing(1, g_setup_done, g_photos && pf_show_count(g_photos) > 0));
        apply_ready_light(1);
        return;
    }
    if (g_setup_done && g_photos && pf_show_count(g_photos) > 0) {
        enter_slideshow();
        apply_ready_light(0);
        return;
    }
    if (g_setup_done) {
        g_show_slide = 1;
        go("20e-no-photos-yet");
        apply_ready_light(0);
        return;
    }
    go("01-welcome");
    apply_ready_light(1);
}

int pf_app_past_splash(void) {
    return g_boot_ready && !g_splashing;
}

/* Past the splash and out of first-boot setup. The installer is a
   separate binary, so it never reaches this. */
int pf_app_update_idle(void) {
    return pf_app_past_splash() && g_setup_done;
}

static int64_t g_input_mono;
static int g_input_seen;

static void note_input(void) {
    __atomic_store_n(&g_input_mono, pf_mono_ms(), __ATOMIC_RELAXED);
    __atomic_store_n(&g_input_seen, 1, __ATOMIC_RELEASE);
}

int64_t pf_app_ms_since_input(void) {
    int64_t now, then;
    if (!__atomic_load_n(&g_input_seen, __ATOMIC_ACQUIRE)) {
        now = pf_mono_ms();
        __atomic_store_n(&g_input_mono, now, __ATOMIC_RELAXED);
        __atomic_store_n(&g_input_seen, 1, __ATOMIC_RELEASE);
        return 0;
    }
    now = pf_mono_ms();
    then = __atomic_load_n(&g_input_mono, __ATOMIC_RELAXED);
    if (now < then) return 0;
    return now - then;
}

void pf_app_boot_begin(void) {
    const pf_layout_t *L;
    pf_render_opts_t opt;
    if (g_pin || g_boot_began) return;
    g_boot_began = 1;
    g_splashing = 1;
    set_screen("B0-boot-image");
    L = pf_layout_get("B0-boot-image", 0);
    if (!L) {
        fprintf(stderr, "pf1007: missing B0 layout\n");
    } else {
        memset(&opt, 0, sizeof opt);
        opt.night = 1;
        pf_render_layout(L, &opt);
        g_dirty = 0;
    }
    if (g_bl) pf_backlight_set_cap_percent(g_bl, 40);
    bl_percent(40);
    if (g_splash) pf_splash_begin(g_splash, now_ms());
    /* Splash stays landscape. orientation.txt is applied in leave_splash. */
    if (pf_boot_quick_begin(pf_boot_upgrade_available(), clock_ms(CLOCK_REALTIME)))
        g_boot_recovery = 1;
    /* upgrade_available=1 does not increment, so it must not clear either. */
    if (!pf_boot_upgrade_available()) g_quick_armed = 1;
}

void pf_app_boot_seed(int64_t t_ms, int id, int x, int y, int down) {
    note_input();
    if (g_splash) pf_splash_fingers(g_splash, t_ms, id, x, y, down);
}

#ifdef PF_DEV_HOOK
static void sync_boothold(void) {
    if (g_splash) pf_splash_set_boothold(g_splash, pf_dev_boot_hold());
}
#endif

void pf_app_boot_finish(void) {
    be_prefs_t prefs;
    int setup = 0;
    if (g_pin || g_boot_finished) return;
    g_boot_finished = 1;
    /* A power cut during erase leaves the marker. Finish before setup_done is read.
       Resume logs its own failure. A missing marker is not a failure. */
    pf_reset_resume();
    if (be_prefs_get(&prefs) == BE_OK) {
        setup = prefs.setup_done;
        if (prefs.theme == 1) {
            g_night = 0;
            g_bright_night = 0;
        } else if (prefs.theme == 2) {
            g_night = 1;
            g_bright_night = 1;
        } else if (prefs.theme == 3) {
            g_night = 0;
            g_bright_night = 0;
        } else {
            g_night = 1;
            g_bright_night = 1;
        }
    }
    g_setup_done = setup;
    open_user_or_defaults(setup);
    g_boot_loaded = 1;
    colors_sync(0, 0);
    if (!g_splash) {
        leave_splash();
        update_remember_build();
        return;
    }
#ifdef PF_DEV_HOOK
    sync_boothold();
#endif
    pf_splash_tick(g_splash, now_ms(), clock_ms(CLOCK_BOOTTIME), 1);
    if (pf_splash_phase(g_splash) == PF_SPLASH_RECOVERY) g_boot_recovery = 1;
    if (pf_splash_phase(g_splash) == PF_SPLASH_DONE ||
        pf_splash_phase(g_splash) == PF_SPLASH_RECOVERY)
        leave_splash();
    update_remember_build();
}

void pf_app_start(void) {
    if (g_started || g_pin) return;
    pf_app_boot_begin();
    pf_app_boot_finish();
}

void pf_app_jump(const char *id) {
    const char *real = id;
    int review = 0;
    if (!id) return;
    if (strcmp(id, "03-wifi-password-upper") == 0) {
        real = "03-wifi-password";
        review = 1;
    } else if (strcmp(id, "03-wifi-password-caps") == 0) {
        real = "03-wifi-password";
        review = 2;
    }
    if (pf_screen_find(real) < 0) return;
    set_screen(real);
    g_review = review;
    g_pin = 1;
    g_show_slide = strncmp(id, "20", 2) == 0;
    g_blank = 0;
    g_preview[0] = 0;
    g_preview_el = NULL;
    g_held_key[0] = 0;
    pf_kbd_init(&g_kbd);
    pf_bksp_up(&g_bksp);
    g_dirty = 1;
    g_opened = now_ms();
    g_settings_idle_at = g_opened;
}

uint32_t pf_app_next_ms(void) {
    int64_t t = now_ms();
    uint32_t w = UINT32_MAX;
    /* One pending redraw must not wait out the interval. Render clears it. */
    if (g_dirty) return 0;
    /* ~4/s only while Automatic is on and the accelerometer is present. */
    if (!g_pin && g_orient_auto && pf_accel_present())
        w = sooner_ms(w, t + 250, t);
    if (g_wait && strcmp(g_screen, "04-wifi-connecting") == 0)
        w = sooner_ms(w, g_until, t);
    if (g_act != ACT_BUSY && strcmp(g_screen, "12-power-menu") == 0 && g_menu_deadline > 0)
        w = sooner_ms(w, g_menu_deadline, t);
    if (strcmp(g_screen, "11-recovery-confirm") == 0 && g_act != ACT_BUSY)
        w = sooner_ms(w, g_idle_at + 60000, t);
    if (settings_tree())
        w = sooner_ms(w, g_settings_idle_at + 120000, t);
    if (!g_pin && update_on_screen()) {
        w = sooner_ms(w, t + 500, t);
        if (update_installing_screen() && g_upd_inst.active) {
            if (!g_upd_inst.requested)
                w = sooner_ms(w, g_upd_inst.begin_mono + g_upd_inst.delay_ms, t);
            else
                w = sooner_ms(w, g_upd_inst.request_mono + PF_UPD_UI_INSTALL_MS, t);
        }
        if (g_upd_pending && g_upd_deadline > 0)
            w = sooner_ms(w, g_upd_deadline, t);
    }
    if (g_show_until > 0)
        w = sooner_ms(w, g_show_until, t);
    if (!g_pin && g_wifi) {
        pf_wifi_scr_t c = wifi_class(g_screen);
        if (c == PF_WIFI_01 || c == PF_WIFI_02 || c == PF_WIFI_02E || c == PF_WIFI_36)
            w = sooner_ms(w, t + 1000, t);
        w = pf_loop_wait_ms(w, be_wifi_next_ms(t));
    }
    if (g_hold_note_until > 0)
        w = sooner_ms(w, g_hold_note_until, t);
    if (g_show_slide && g_photos && !g_pin)
        w = pf_loop_wait_ms(w, pf_show_next_ms(g_photos, t));
    if (g_hold_on && pf_hold_is_active(g_hold))
        w = sooner_ms(w, t + 50, t);
    if (g_splashing && g_splash)
        w = pf_loop_wait_ms(w, pf_splash_next_ms(g_splash, t, clock_ms(CLOCK_BOOTTIME)));
    /* Sun switch only while Auto is showing and the clock is trusted.
       A due switch wakes once so idle can fold it in. After that the
       pending view's future switch is the deadline, not the one just passed. */
    if (!g_pin && g_colors_theme == 3 && colors_trusted()) {
        time_t wall = pf_clock_now();
        const pf_sun_view *sv = g_colors_have_pending ? &g_colors_pending : &g_colors_applied;
        if (!g_colors_have_pending && g_colors_applied.armed &&
            g_colors_applied.switch_utc <= wall)
            return 0;
        if (sv->armed && sv->switch_utc > wall) {
            long long sec = (long long)sv->switch_utc - (long long)wall;
            if (sec > 0 && sec < 86400LL * 40)
                w = sooner_ms(w, t + sec * 1000, t);
        }
        if (sv->have_midnight && sv->midnight_utc > wall) {
            long long sec = (long long)sv->midnight_utc - (long long)wall;
            if (sec > 0 && sec < 86400LL * 40)
                w = sooner_ms(w, t + sec * 1000, t);
        }
        if (g_colors_have_pending && !g_blank)
            w = sooner_ms(w, g_colors_idle_at + 30000, t);
    }
    /* The light sample is not a deadline. Poll is already capped at 1 s.
       A shorter wait here keeps pf_app_test_quiet false. */
    return w;
}

int pf_app_watch_fd(void) { return g_watch_fd; }

void pf_app_watch_drain(void) {
    char buf[4096];
    if (g_watch_fd < 0) return;
    while (read(g_watch_fd, buf, sizeof buf) > 0) g_watch_pending = 1;
}

/* Offer new files before a tap is interpreted. No 1 s poll. A tap is a
   natural wake. 20e enters the slideshow when the first photo is adopted. */
void pf_app_sync_library(void) {
    int64_t t = now_ms();
    int due = 0;
    int before = 0;
    if (g_pin || !g_boot_ready || g_splashing || !g_photo_resolved[0]) return;
    pf_app_watch_drain();
    if (g_defaults_check == 0 || g_watch_pending || g_watch_fd < 0) due = 1;
    if (!due) return;
    g_defaults_check = t;
    g_watch_pending = 0;
    before = g_photos ? pf_show_count(g_photos) : 0;
    if (g_photos) pf_show_sync(g_photos, g_photo_resolved);
    if (g_photos && pf_dir_has_photos(g_photo_resolved))
        pf_show_offer(g_photos, g_photo_resolved);
    if (!g_using_defaults && g_show_slide) {
        if (!pf_dir_has_photos(g_photo_resolved) && pf_dir_has_photos(pf_defaults_dir()))
            g_samples_return = 1;
        else
            g_samples_return = 0;
    }
    if (before == 0 && g_photos && pf_show_count(g_photos) > 0 &&
        g_show_slide && strcmp(g_screen, "20e-no-photos-yet") == 0)
        enter_slideshow();
    else if (strcmp(g_screen, "09-done") == 0 &&
             user_photo_cached() != g_start_ready_drawn)
        g_dirty = 1;
}

int pf_app_touch_portrait(void) { return g_portrait; }

int pf_app_touch_rot(void) { return g_rot; }

/* Portrait layout for the screen about to be drawn. Settings 30 and 34
   follow the rotation preference, not the panel flag: asan pages the
   landscape list while the panel is portrait. While automatic is on they
   follow the panel. Wi-Fi lists follow the canvas, or the pager is drawn
   past the right edge. */
static int use_portrait_layout(const char *screen) {
    pf_wifi_scr_t c;
    if (!screen) return 0;
    if (settings_list_portrait() &&
        (strcmp(screen, "30-settings") == 0 ||
         strcmp(screen, "34-settings-rotation") == 0))
        return 1;
    if (!g_portrait) return 0;
    c = wifi_class(screen);
    return c == PF_WIFI_02 || c == PF_WIFI_36;
}

int pf_app_wake_fd(void) {
    return pf_show_notify_fd(g_photos);
}

void pf_app_wake_drain(void) {
    pf_show_drain(g_photos);
}

int pf_app_wpa_fd(void) { return be_wifi_fd(); }
int pf_app_wpa_mon_fd(void) { return be_wifi_mon_fd(); }

void pf_app_wpa_drain(void) { be_wifi_pump(now_ms()); }

static int live_photo(const pf_el_t *el, int portrait, pf_photo_frame_t *out, void *ud) {
    const uint8_t *px;
    int w, h, st;
    (void)portrait;
    (void)ud;
    if (!el || !out || !el->placeholder) return -1;
    if (pf_show_frame(g_photos, &px, &w, &h, &st) != 0) return -1;
    out->px = px;
    out->w = w;
    out->h = h;
    out->stride = st;
    return 0;
}

void pf_app_render(void) {
    const pf_layout_t *L;
    pf_render_opts_t opt;
    int night_moved;
    g_dirty = 0;
    if (!g_pin) colors_sync(1, 0);
    night_moved = g_night != g_colors_painted;
    if (!night_moved && !g_blank && !g_splashing && !g_pin && g_show_slide && g_photos) {
        const char *id = pf_show_screen(g_photos, now_ms());
        const uint8_t *px;
        int w, h, st;
        /* Same slideshow, same bitmap size. The source may be another slot.
           Retarget and invalidate once. Any other screen builds the layout. */
        if (pf_show_frame(g_photos, &px, &w, &h, &st) == 0) {
            const pf_layout_t *chip;
            int drop_hold = g_slide_hold_drew && !g_hold_on;
            if (drop_hold) g_slide_hold_drew = 0;
            if (!drop_hold && id && strcmp(id, "20-slideshow") == 0 &&
                !g_hold_on && !g_night_note &&
                pf_render_same_photo(px, w, h, st))
                return;
            chip = id ? pf_layout_get(id, g_portrait) : NULL;
            /* A two-finger hold paints its own panel. The chip shortcut
               would leave that panel up, or skip drawing it. The night
               note is its own layout; the chip would skip it. */
            if (!drop_hold && !g_hold_on && !g_night_note && chip &&
                pf_render_room_chip(chip, px, w, h)) {
                g_L = chip;
                mark_drawn(id);
                return;
            }
        }
    }
    if (g_blank) {
        mark_drawn(g_screen);
        pf_render_blank(1280, 800);
        return;
    }
    if (g_splashing) {
        int hx = 0, hy = 0, hf = 0;
        mark_drawn(g_screen);
        L = pf_layout_get(layout_id(g_screen), 0);
        g_L = L;
        if (!L) {
            fprintf(stderr, "pf1007: missing layout %s\n", g_screen);
            return;
        }
        memset(&opt, 0, sizeof opt);
        opt.night = 1;
        opt.dots_live = 1;
        if (g_splash && pf_splash_hold_live(g_splash)) {
            int sw = 1280, sh = 800;
            logical_canvas(&sw, &sh);
            pf_splash_hold_geom(g_splash, now_ms(), sw, sh, &hx, &hy, &hf);
            opt.hold_live = 1;
            opt.hold_x = hx;
            opt.hold_y = hy;
            opt.hold_fill_px = hf;
            opt.hold_title = "Keep holding for recovery";
        }
        pf_render_layout(L, &opt);
        g_splash_panel = opt.hold_live ? 1 : 0;
        g_splash_hx = hx;
        g_splash_hy = hy;
        g_splash_hf = hf;
        return;
    }
    if (g_pin) {
        mark_drawn(g_screen);
        L = pf_layout_get(layout_id(g_screen), 0);
        g_L = L;
        if (!L) {
            fprintf(stderr, "pf1007: missing layout %s\n", g_screen);
            return;
        }
        pf_shot_opts(&opt, 1);
        opt.review_case = g_review;
        if (g_review == 2) opt.shift_filled = 1;
        /* A pinned 08 still accepts taps. Leave the layout paint alone:
           --match compares this render to the screenshot, which has no live
           strings. Other pinned screens stay inert. */
        if (strncmp(g_screen, "08", 2) == 0) {
            opt.on_click = on_click;
            opt.on_press = on_press;
            opt.on_release = on_release;
            opt.on_cancel = on_cancel;
        }
        pf_render_layout(L, &opt);
        return;
    }
    if (g_show_slide && g_photos) {
        const char *sid = g_night_note ? "20d-dark-off-note" : pf_show_screen(g_photos, now_ms());
        mark_drawn(sid);
        L = pf_layout_get(sid, g_portrait);
    } else if (keyboard_screen() && pf_kbd_layer(&g_kbd) == PF_KBD_SYMBOLS &&
             strcmp(g_screen, "03-wifi-password") == 0) {
        mark_drawn("03-wifi-password-symbols");
        L = pf_layout_get("03-wifi-password-symbols", 0);
    } else {
        /* 30 and 34 use the portrait layout after Portrait is chosen, or
           while automatic is holding the panel in portrait. g_portrait
           alone is the slideshow panel orientation.
           Wi-Fi lists follow the logical canvas: their landscape pager
           sits past x 800. Live text keeps the logical id (37 stays 37,
           not the 02 list it aliases). */
        mark_drawn(g_screen);
        L = pf_layout_get(layout_id(g_screen), use_portrait_layout(g_screen) ? 1 : 0);
    }
    if (strcmp(g_screen, "32-settings-about") == 0)
        L = update_layout_live(L);
    g_L = L;
    if (!L) {
        fprintf(stderr, "pf1007: missing layout %s\n", g_screen);
        return;
    }
    load_prefs();
    if (wifi_list_live()) wifi_rows_load();
    if (source_live_screen()) load_sources_ui();
    memset(&opt, 0, sizeof opt);
    opt.night = g_night;
    opt.text_for = text_for;
    opt.on_click = on_click;
    opt.on_press = on_press;
    opt.on_release = on_release;
    opt.on_cancel = on_cancel;
    opt.hold_permille = hold_permille_cb;
    opt.box_checked = box_checked_cb;
    opt.option_on = option_on_cb;
    opt.hit_off = hit_off_cb;
    opt.icon_color = icon_color_cb;
    opt.action_off = action_off_cb;
    opt.hide_el = hide_cb;
    opt.icon_level = icon_level_cb;
    opt.icon_id = icon_id_cb;
    opt.text_color = text_color_cb;
    if (g_show_slide) opt.photo_for = live_photo;
    if (g_show_slide && g_slide && pf_slide_paused(g_slide)) opt.pause_is_play = 1;
    opt.dots_live = 1;
    if (g_hold_on && pf_hold_is_active(g_hold)) {
        opt.hold_live = 1;
        opt.hold_x = g_hold_px;
        opt.hold_y = g_hold_py;
        opt.hold_fill_px = g_hold_fill;
        if (g_show_slide) g_slide_hold_drew = 1;
    }
    if (keyboard_screen()) {
        opt.live_keys = 1;
        opt.caret_live = 1;
        opt.shift_filled = pf_kbd_layer(&g_kbd) == PF_KBD_CAPS;
        opt.symbols = pf_kbd_layer(&g_kbd) == PF_KBD_SYMBOLS;
        if (g_preview[0] && g_preview_el) {
            int cx = g_preview_el->x;
            int cw = g_preview_el->w;
            const char *nm = pf_str(g_preview_el->name);
            opt.preview = g_preview;
            if (opt.symbols && nm && strcmp(nm, "key.space") == 0 && g_preview_el->w > 200) {
                int px, py;
                pointer_xy(&px, &py);
                pf_kbd_zone_rect(g_preview_el->x, g_preview_el->w, px, &cx, &cw);
                opt.press_x = cx;
                opt.press_y = g_preview_el->y;
                opt.press_w = cw;
                opt.press_h = g_preview_el->h;
            }
            pf_kbd_preview_rect(cx, g_preview_el->y, cw,
                                &opt.preview_x, &opt.preview_y,
                                &opt.preview_w, &opt.preview_h);
        }
    }
    if (wifi_list_live()) fill_wifi_marks(L, &opt);
    if (strcmp(g_screen, "09-done") == 0) {
        int si;
        for (si = 0; si < g_src_n; si++) {
            if (g_src_st[si].progress_permille >= 0) {
                opt.progress_override = 1;
                opt.progress_permille = g_src_st[si].progress_permille;
                break;
            }
        }
    }
    /* Unchanged chrome: retarget the text, bars, caret, and preview.
       A new screen, theme, or photo still builds the layout. */
    if (!pf_render_patch(L, &opt))
        pf_render_layout(L, &opt);
    g_colors_painted = g_night;
    rearm_press();
    g_start_ready_drawn = (strcmp(g_screen, "09-done") == 0 && user_photo_cached()) ? 1 : 0;
}

static const pf_el_t *layout_named(const pf_layout_t *L, const char *name) {
    int i;
    if (!L || !name) return NULL;
    for (i = 0; i < L->n; i++) {
        const char *n = pf_str(L->els[i].name);
        if (n && strcmp(n, name) == 0) return &L->els[i];
    }
    return NULL;
}

/* A live row needs a chevron or a check even when that slot's sample omitted it.
   Pitch comes from two chevrons in the layout (104 px on both orientations). */
static void fill_wifi_marks(const pf_layout_t *L, pf_render_opts_t *opt) {
    int i;
    int chev_slot = -1, check_slot = -1;
    int chev_x = 0, chev_y = 0, chev_w = 32, chev_h = 32;
    int check_x = 0, check_y = 0, check_w = 32, check_h = 32;
    int pitch = 104;
    int pitched = 0;
    if (!opt) return;
    opt->wifi_mark_n = 0;
    if (!L) return;
    for (i = 0; i < L->n; i++) {
        const char *n = pf_str(L->els[i].name);
        int slot;
        if (!n) continue;
        slot = net_slot(n);
        if (slot < 0) continue;
        if (strstr(n, ".chev")) {
            if (chev_slot < 0) {
                chev_slot = slot;
                chev_x = L->els[i].x;
                chev_y = L->els[i].y;
                chev_w = L->els[i].w;
                chev_h = L->els[i].h;
            } else if (!pitched && slot != chev_slot) {
                int dy = L->els[i].y - chev_y;
                int ds = slot - chev_slot;
                if (ds != 0 && dy / ds > 0) {
                    pitch = dy / ds;
                    pitched = 1;
                }
            }
        } else if (strstr(n, ".check") && check_slot < 0) {
            check_slot = slot;
            check_x = L->els[i].x;
            check_y = L->els[i].y;
            check_w = L->els[i].w;
            check_h = L->els[i].h;
        }
    }
    if (chev_slot < 0 && check_slot < 0) return;
    /* Only slots this layout has. A later page's row, pitched past the
       last slot, lands on the pager and draws a second chevron. */
    for (i = 0; i < 8 && opt->wifi_mark_n < 8; i++) {
        const pf_wifi_row_t *r;
        if (!layout_has_slot(L, i)) continue;
        r = row_at(i);
        int want_check, want_chev;
        char buf[32];
        int x, y, w, h, icon, color;
        const pf_el_t *have;
        if (!r) continue;
        want_check = row_connected(r);
        want_chev = !r->disabled && !want_check;
        snprintf(buf, sizeof buf, "net[%d].chev", i);
        have = layout_named(L, buf);
        if (want_chev && !have) {
            if (chev_slot >= 0) {
                x = chev_x;
                y = chev_y + (i - chev_slot) * pitch;
                w = chev_w;
                h = chev_h;
            } else {
                x = check_x + 4;
                y = check_y + (i - check_slot) * pitch;
                w = check_w;
                h = check_h;
            }
            icon = PF_ICON_CHEV;
            color = PF_C_TEXT_3;
        } else if (want_check) {
            snprintf(buf, sizeof buf, "net[%d].check", i);
            if (layout_named(L, buf)) continue;
            if (check_slot >= 0) {
                x = check_x;
                y = check_y + (i - check_slot) * pitch;
                w = check_w;
                h = check_h;
            } else if (chev_slot >= 0) {
                x = chev_x - 4;
                y = chev_y + (i - chev_slot) * pitch;
                w = chev_w;
                h = chev_h;
            } else {
                continue;
            }
            icon = PF_ICON_CHECK;
            color = PF_C_OK;
        } else {
            continue;
        }
        {
            int k = opt->wifi_mark_n++;
            opt->wifi_mark[k].x = (int16_t)x;
            opt->wifi_mark[k].y = (int16_t)y;
            opt->wifi_mark[k].w = (int16_t)w;
            opt->wifi_mark[k].h = (int16_t)h;
            opt->wifi_mark[k].icon = (uint8_t)icon;
            opt->wifi_mark[k].color = (uint8_t)color;
        }
    }
}

/* First appearance or a move is a full redraw. A fill change is the strip. */
static void splash_hold_sync(void) {
    int hx = 0, hy = 0, hf = 0;
    if (!g_splashing || !g_splash) return;
    if (!pf_splash_hold_live(g_splash)) {
        if (g_splash_panel) {
            g_splash_panel = 0;
            g_dirty = 1;
        }
        return;
    }
    {
        int sw = 1280, sh = 800;
        logical_canvas(&sw, &sh);
        pf_splash_hold_geom(g_splash, now_ms(), sw, sh, &hx, &hy, &hf);
    }
    if (!g_splash_panel || g_dirty || hx != g_splash_hx || hy != g_splash_hy) {
        g_splash_hx = hx;
        g_splash_hy = hy;
        g_splash_hf = hf;
        g_splash_panel = 1;
        g_dirty = 1;
        return;
    }
    if (hf != g_splash_hf) {
        g_splash_hf = hf;
        pf_render_hold_fill(hf);
    }
}

/* Settings, setup, and keyboards stay put. A finger, a hold, splash,
   blank, or a slideshow screen that lacks both layouts does too. The
   candidate is dropped so blocked time is not counted as stable. */
static int orient_blocked(void) {
    const char *id;
    if (update_installing_screen()) return 1;
    if (g_pin || g_blank || g_splashing || !g_boot_ready || !g_setup_done) return 1;
    if (keyboard_screen() || strcmp(g_screen, "03-wifi-password-symbols") == 0) return 1;
    if (finger_down_now() || g_mt_down > 0 || g_hold_on || g_hold_owns) return 1;
    if (g_btn && pf_btn_hold_active(g_btn)) return 1;
    if (!g_show_slide || !g_photos) return 1;
    id = g_night_note ? "20d-dark-off-note" : pf_show_screen(g_photos, now_ms());
    if (!id || !pf_layout_get(id, 0) || !pf_layout_get(id, 1)) return 1;
    return 0;
}

static void accel_poll(int64_t t) {
    pf_accel_sample_t s;
    if (g_pin || !g_orient_auto) return;
#ifdef PF_TEST
    pf_accel_test_kick(t);
#endif
    /* Same seq is not fed again. Inside the freshness limit it keeps
       the candidate. Past the limit it cancels, and a sample that is
       already that old is not fed. A missing or failed sample cancels
       too. The limit is 2000 ms, or 2.5 times this read, and at most
       30 s. A 1 Hz read is about 6 s, so the 6.8 s until the next
       sample stays inside it. */
    if (!pf_accel_present() || pf_accel_latest(&s) != 0 || !s.ok) {
        pf_accel_cls_cancel(&g_accel_cls);
        return;
    }
    {
        int64_t limit = pf_accel_gap_limit(s.read_ms);
        if (s.seq == g_accel_seen) {
            if (t < s.ts_ms || t - s.ts_ms > limit)
                pf_accel_cls_cancel(&g_accel_cls);
            return;
        }
        g_accel_seen = s.seq;
        if (t < s.ts_ms || t - s.ts_ms > limit) {
            pf_accel_cls_cancel(&g_accel_cls);
            return;
        }
    }
    pf_accel_cls_set_read_ms(&g_accel_cls, s.read_ms);
    if (pf_accel_cls_feed(&g_accel_cls, s.x, s.y, s.z, s.ts_ms, orient_blocked())) {
        apply_rot(g_accel_cls.pose);
        g_dirty = 1;
    }
}

/* About stays up while a check is in flight, for at most 3 min from the
   tap, and for 5 s after a result arrives once the 2 min timer has fired. */
static int settings_check_hold(int64_t t) {
    int64_t start;
    if (!update_screen_is("32-settings-about")) return 0;
    if (g_upd_pending && g_upd_deadline >= (int64_t)PF_UPD_UI_CHECK_MS) {
        start = g_upd_deadline - (int64_t)PF_UPD_UI_CHECK_MS;
        if (t - start < 180000) return 1;
    }
    if (g_upd_result_until > t) return 1;
    return 0;
}

void pf_app_idle(void) {
    int64_t t = now_ms();
    lv_indev_t *in;
    /* The device and sim loops flush inside lv_timer_handler, then idle.
       The 10 s sample chip starts from that present, not from the copy. */
    if (g_photos) pf_show_presented(g_photos, t);
    int down = 0;
    if (!g_pin) be_wifi_pump(t);
    if (!g_pin && g_wait && strcmp(g_screen, "04-wifi-connecting") == 0) {
        be_status_t st = BE_ERR;
        int phase = be_wifi_connect_phase();
        if (phase != g_phase_seen) {
            g_phase_seen = phase;
            g_dirty = 1;
        }
        if (be_wifi_connect_take(&st)) {
            g_wait = 0;
            if (st == BE_OK) {
                if (g_wifi) pf_wifi_sched_connect_ok(g_wifi);
                go("04s-wifi-connected");
            } else {
                connect_failed(st);
            }
        } else if (be_wifi_connect_busy()) {
            if (t >= g_until) {
                be_wifi_cancel();
                connect_failed(BE_ERR);
            }
        } else if (t >= g_until) {
            if (g_pending == BE_OK) {
                g_wait = 0;
                if (g_wifi) pf_wifi_sched_connect_ok(g_wifi);
                go("04s-wifi-connected");
            } else {
                connect_failed(g_pending);
            }
        }
    }
    if (!g_pin && g_wait && strcmp(g_screen, "06c-synology-checking") == 0 && !g_clock_hold) {
        be_link_result_t result = BE_LINK_NONE;
        if (be_source_check_poll(t, &result)) finish_link_check(result);
    }
    if (g_clock_hold && strcmp(g_screen, "06c-synology-checking") == 0) {
        if (!clock_blocked()) {
            g_clock_hold = 0;
            start_link_check();
        } else if (t - g_clock_from >= 30000) {
            g_clock_hold = 0;
            go("06z-clock-unset");
        }
    }
    /* Settings join: 04s shows for 2 s, then returns to 36 with no Continue. */
    if (!g_pin && g_from_settings &&
        strcmp(g_screen, "04s-wifi-connected") == 0 && t - g_opened >= 2000)
        go("36-settings-wifi");
    if (!g_pin && !g_splashing && any_problem_source() &&
        (strcmp(g_screen, "05-sources") == 0 ||
         strcmp(g_screen, "05s-settings-photo-sources") == 0))
        go("05b-sources-problem");
    if (g_show && g_show_until && t >= g_show_until) {
        g_show = 0;
        g_show_until = 0;
        g_dirty = 1;
    }
    if (g_splashing && g_splash) {
        int64_t boot = clock_ms(CLOCK_BOOTTIME);
        pf_splash_phase_t ph;
        const char *id;
#ifdef PF_DEV_HOOK
        sync_boothold();
#endif
        pf_splash_tick(g_splash, t, boot, g_boot_loaded);
        ph = pf_splash_phase(g_splash);
        if (ph == PF_SPLASH_RECOVERY) g_boot_recovery = 1;
        if (ph == PF_SPLASH_DONE || ph == PF_SPLASH_RECOVERY) leave_splash();
        else {
            id = pf_splash_screen(g_splash);
            if (id && strcmp(g_screen, id) != 0) {
                set_screen(id);
                g_dirty = 1;
            }
            splash_hold_sync();
        }
    }
    {
        int64_t boot_up = clock_ms(CLOCK_BOOTTIME);
        if (pf_boot_quick_clear_due(g_quick_armed, g_quick_cleared, boot_up)) {
            pf_boot_quick_clear();
            g_quick_cleared = 1;
        }
    }
    if (g_wifi && !g_pin && !g_splashing) {
        int radio = be_wifi_radio_down();
        pf_wifi_scr_t wc = wifi_class(g_screen);
        pf_wifi_sched_tick(g_wifi, t);
        if (g_radio_was && !radio &&
            (wc == PF_WIFI_01 || wc == PF_WIFI_02 || wc == PF_WIFI_02E || wc == PF_WIFI_36))
            pf_wifi_sched_scan_again(g_wifi, t);
        g_radio_was = radio;
        /* A scan that lands between press and release must not replace the
           object LVGL will click. The list is applied on the idle after lift. */
        if (!finger_down_now()) {
            if (!g_blank && (wc == PF_WIFI_02 || wc == PF_WIFI_02E)) {
                if (pf_wifi_sched_radio_error(g_wifi)) {
                    if (strcmp(g_screen, "02e-wifi-none") != 0) go("02e-wifi-none");
                } else if (!g_apply_fail) {
                    /* Apply failure reuses 02e. A healthy radio must not
                       replace that screen with the network list. */
                    const char *id = pf_wifi_sched_list_screen(g_wifi);
                    if (id && strcmp(g_screen, id) != 0) go(id);
                }
            }
            if (wc == PF_WIFI_02 || wc == PF_WIFI_36) {
                unsigned stamp = wifi_stamp();
                if (stamp != g_row_stamp) {
                    g_row_stamp = stamp;
                    g_dirty = 1;
                }
            }
        }
        if (be_wifi_drives_link() && g_slide) {
            int up = be_wifi_link_up() ? 1 : 0;
            int problem = live_sync_chip();
            if (g_link_sent != up) {
                pf_slide_set_link(g_slide, up, 1, t);
                g_link_sent = up;
            }
            if (g_sync_sent != problem) {
                pf_slide_sync_problem(g_slide, problem, t);
                g_sync_sent = problem;
            }
        }
    }
    /* Once at entry, on an inotify wake, or on each natural wake when
       inotify could not be opened. No 1 s poll: that pulled next_ms
       under the photo interval. A touch drains this before the gesture. */
    if (!g_pin && g_boot_ready && !g_splashing && g_photo_resolved[0])
        pf_app_sync_library();
    if (g_samples_return && g_show_slide && !g_pin && g_slide && pf_slide_auto_due(g_slide, t))
        show_samples();
    if (g_act != ACT_BUSY && strcmp(g_screen, "12-power-menu") == 0 &&
        g_menu_deadline > 0 && t >= g_menu_deadline)
        close_power_menu();
    if (g_act != ACT_BUSY && strcmp(g_screen, "11-recovery-confirm") == 0 &&
        g_idle_at > 0 && t - g_idle_at >= 60000)
        cancel_recovery();
    if (g_hold_note_until && t >= g_hold_note_until) {
        g_hold_note_until = 0;
        g_hold_note[0] = 0;
        g_dirty = 1;
    }
    in = lv_indev_get_next(NULL);
    while (in) {
        if (lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED) down = 1;
        in = lv_indev_get_next(in);
    }
    if (!down && (g_preview[0] || g_held_key[0])) {
        g_preview[0] = 0;
        g_preview_el = NULL;
        g_held_key[0] = 0;
        pf_bksp_up(&g_bksp);
        g_dirty = 1;
    }
    if (g_hold_on && g_hold) {
        pf_hold_state_t hs = pf_hold_poll(g_hold, t);
        if (hs == PF_HOLD_DONE) open_settings_from_hold();
        else if (hs == PF_HOLD_CANCEL) {
            g_hold_on = 0;
            pf_hold_reset(g_hold);
            g_dirty = 1;
        } else hold_tick(t, 1);
    }
    if (g_show_slide && !g_pin && g_photos) {
        if (pf_show_pump(g_photos, t)) g_dirty = 1;
        if (g_using_defaults && g_slide && pf_slide_count(g_slide) > 0 &&
            !pf_slide_any_sample(g_slide)) {
            g_using_defaults = 0;
            watch_user_dir();
        }
    }
    if (!g_pin) update_pump();
    if (settings_tree() && t - g_settings_idle_at > 120000 && !settings_check_hold(t))
        return_to_slideshow(finger_down_now());
    accel_poll(t);
    /* Once a second from this pump. Not a next_ms deadline: see pf_app_next_ms. */
    if (g_light_live && (g_light_due <= 0 || t >= g_light_due))
        light_refresh_at(t);
    if (!g_pin) colors_sync(0, 0);
    if (g_dirty) {
        pf_app_render();
        if (g_photos && g_show_slide && !g_pin)
            pf_show_arm_prefetch(g_photos, now_ms());
    }
}

void pf_app_power(int action) {
    note_input();
    if (g_act == ACT_BUSY) return;
    if (action == 2) {
        if (g_blank) {
            g_blank = 0;
            g_colors_resume = 1;
            g_dirty = 1;
            if (g_bl) pf_backlight_unblank(g_bl);
            fprintf(stderr, "pf1007: screen blank 0\n");
        }
        if (strcmp(g_screen, "12-power-menu") != 0) {
            int from_slide = g_show_slide;
            g_show_slide = 0;
            go("12-power-menu");
            g_menu_from_slide = from_slide;
            /* Paint before catalog sync or the next timer. The 30 s starts
               when 12 is shown, not when the hold was noticed. */
            present_now();
            g_menu_deadline = now_ms() + 30000;
        } else {
            fprintf(stderr, "pf1007: power menu already open\n");
        }
        return;
    }
    if (action == 1) {
        if (strcmp(g_screen, "12-power-menu") == 0) {
            close_power_menu();
            return;
        }
        g_blank = !g_blank;
        if (!g_blank) g_colors_resume = 1;
        g_dirty = 1;
        if (g_bl) {
            if (g_blank) pf_backlight_blank(g_bl);
            else pf_backlight_unblank(g_bl);
        }
        if (!g_blank && g_show_slide && g_slide) {
            pf_slide_resume(g_slide, now_ms());
            pf_slide_pause_wake(g_slide, now_ms());
        }
        wifi_note();
        fprintf(stderr, "pf1007: screen blank %d\n", g_blank);
    }
}

static const char *live_screen(void) {
    if (g_night_note && g_show_slide) return "20d-dark-off-note";
    if (g_show_slide && g_photos) return pf_show_screen(g_photos, now_ms());
    return g_screen;
}

#if defined(PF_TEST) || defined(PF_DEV_HOOK)
void pf_app_test_launch(const char *config_dir, const char *photo_dir,
                        int setup_done, int interval_s, int captions) {
    be_prefs_t prefs;
    if (g_photos) {
        pf_source_photos_bind_show(NULL);
        pf_show_close(g_photos);
        g_photos = NULL;
        g_slide = NULL;
    }
    watch_close();
    be_init(config_dir);
    memset(&prefs, 0, sizeof prefs);
    if (be_prefs_get(&prefs) != BE_OK) memset(&prefs, 0, sizeof prefs);
    prefs.setup_done = setup_done ? 1 : 0;
    if (interval_s < 1) interval_s = 1;
    prefs.interval_s = interval_s;
    if (captions < 0) captions = 0;
    if (captions > 2) captions = 2;
    prefs.captions = captions;
    be_prefs_set(&prefs);
    g_pin = 0;
    g_splashing = 0;
    g_boot_ready = 1;
    g_boot_began = 1;
    g_boot_finished = 1;
    g_show_slide = 0;
    g_using_defaults = 0;
    g_samples_return = 0;
    g_defaults_check = 0;
    pf_gesture_init(&g_gest);
    g_blank = 0;
    g_hold_on = 0;
    g_setup_done = prefs.setup_done;
    pf_accel_reader_start();
    load_orient(1);
    g_theme_picked = 0;
    g_colors_ready = 0;
    g_colors_theme = -1;
    g_colors_have_pending = 0;
    g_colors_resume = 0;
    g_colors_fmt = -1;
    memset(&g_colors_applied, 0, sizeof g_colors_applied);
    memset(&g_colors_pending, 0, sizeof g_colors_pending);
    memset(&g_colors_watch, 0, sizeof g_colors_watch);
    g_bright_night = g_night ? 1 : 0;
    if (photo_dir && photo_dir[0])
        snprintf(g_photo_resolved, sizeof g_photo_resolved, "%s", photo_dir);
    pf_reset_set_photo_dir(g_photo_resolved);
    open_user_or_defaults(g_setup_done);
    if (g_setup_done && g_photos && pf_show_count(g_photos) > 0) enter_slideshow();
    else if (g_setup_done) {
        g_show_slide = 1;
        go("20e-no-photos-yet");
    } else {
        g_show_slide = 0;
        go("01-welcome");
    }
    g_menu_deadline = 0;
    g_menu_from_slide = 0;
    g_dirty = 1;
}
#endif

void pf_app_shutdown(void) {
    pf_accel_reader_stop();
    pf_source_photos_bind_show(NULL);
    if (g_photos) {
        pf_show_close(g_photos);
        g_photos = NULL;
        g_slide = NULL;
    }
    watch_close();
}

#if defined(PF_TEST) || defined(PF_DEV_HOOK)
void pf_app_test_close(void) {
    pf_accel_reader_stop();
    pf_source_photos_bind_show(NULL);
    if (g_photos) {
        pf_show_close(g_photos);
        g_photos = NULL;
        g_slide = NULL;
    }
    watch_close();
    g_show_slide = 0;
    g_using_defaults = 0;
    g_samples_return = 0;
    g_hold_owns = 0;
    g_swallow = 0;
    g_need_release = 0;
    g_gest_ignore = 0;
}

const char *pf_app_test_screen(void) { return g_screen; }

const char *pf_app_test_live(void) { return live_screen(); }
#endif

const char *pf_app_hook_screen(void) {
    if (g_hold_on && g_hold && pf_hold_is_active(g_hold)) return "10";
    if (g_night_note) return "20d-dark-off-note";
    /* g_screen stays 30-settings. Page 2 is reported only while landscape. */
    if (strcmp(g_screen, "30-settings") == 0 && g_set_page > 0 && !settings_list_portrait())
        return "30p2";
    return live_screen();
}

#ifdef PF_DEV_HOOK
int pf_app_hook_wifi_rows(struct pf_dev_hook_wifi_row *out, int cap) {
    int i, n = 0;
    if (!wifi_list_live()) return 0;
    wifi_rows_load();
    if (!out || cap <= 0) return 0;
    for (i = 0; i < g_nrows && n < cap; i++) {
        if (!g_rows[i].ssid[0]) continue;
        snprintf(out[n].ssid, sizeof out[n].ssid, "%s", g_rows[i].ssid);
        out[n].sec = g_rows[i].sec != BE_SEC_OPEN;
        n++;
    }
    return n;
}
#endif

#if defined(PF_TEST) || defined(PF_DEV_HOOK)
void pf_app_test_night_touch(void) {
    g_night_note = 1;
    g_dirty = 1;
}

void pf_app_test_join(const char *ssid, const char *password) {
    if (ssid && ssid[0]) snprintf(g_ssid, sizeof g_ssid, "%s", ssid);
    snprintf(g_password, sizeof g_password, "%s", password ? password : "");
    begin_connect(g_password);
}

int pf_app_test_on_samples(void) { return g_using_defaults; }

void pf_app_test_nav(int dir) {
    int64_t t = now_ms();
    if (!g_show_slide || !g_photos || dir == 0) return;
    if (take_samples_on_nav()) {
        g_dirty = 1;
        return;
    }
    pf_show_go(g_photos, t, dir > 0 ? 1 : -1);
    g_dirty = 1;
}

void pf_app_test_set_clock(int64_t (*now_fn)(void)) { g_now_override = now_fn; }

static int alias_open(const char *id) {
    return id && (strcmp(id, "02o-open-network") == 0 ||
                  strcmp(id, "03n-network-name") == 0 ||
                  strcmp(id, "06z-clock-unset") == 0 ||
                  strcmp(id, "11v-previous-version") == 0 ||
                  strncmp(id, "37", 2) == 0 ||
                  strncmp(id, "38", 2) == 0);
}

void pf_app_test_open(const char *id) {
    if (!id || (pf_screen_find(id) < 0 && !alias_open(id))) return;
    g_pin = 0;
    g_show_slide = 0;
    g_blank = 0;
    go(id);
}

void pf_app_test_submit_link(const char *url, const char *password) {
    if (!url) url = "";
    if (!password) password = "";
    snprintf(g_link, sizeof g_link, "%s", url);
    snprintf(g_share_pw, sizeof g_share_pw, "%s", password);
    g_pin = 0;
    g_show_slide = 0;
    go("06a-synology-form");
    start_link_check();
}

void pf_app_test_open_settings(void) {
    pf_app_test_open_settings_page(0);
}

void pf_app_test_open_settings_page(int page) {
    g_pin = 0;
    g_show_slide = 0;
    g_set_page = page > 0 ? 1 : 0;
    g_opened = now_ms();
    g_settings_idle_at = g_opened;
    g_colors_idle_at = g_opened;
    set_screen("30-settings");
    g_dirty = 1;
}

void pf_app_test_set_sources_settings(int on) {
    g_sources_settings = on ? 1 : 0;
}

void pf_app_test_set_from_settings(int on) {
    g_from_settings = on ? 1 : 0;
}

void pf_app_test_open_wifi(void) {
    g_pin = 0;
    g_show_slide = 0;
    g_from_settings = 0;
    open_wifi_list();
}

int pf_app_test_wifi_row(int slot, pf_app_wifi_row_t *out) {
    const pf_wifi_row_t *r;
    int name_c = 0, meta_c = 0;
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (!wifi_list_live()) return -1;
    wifi_rows_load();
    r = row_at(slot);
    if (!r) return -1;
    snprintf(out->meta, sizeof out->meta, "%s", row_meta_text(r));
    row_colors(r, &name_c, &meta_c);
    out->name_color = name_c;
    out->meta_color = meta_c;
    out->tappable = (r->disabled || row_connected(r)) ? 0 : 1;
    out->check = row_connected(r) ? 1 : 0;
    out->arrow = (!r->disabled && !row_connected(r)) ? 1 : 0;
    return 0;
}

int pf_app_test_source_row(int slot, pf_app_source_row_t *out) {
    be_sync_t sync;
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (!source_rows_screen()) return -1;
    load_sources_ui();
    if (slot < 0 || slot >= g_src_n) return -1;
    sync = g_src_st[slot].sync;
    snprintf(out->status, sizeof out->status, "%s", g_src_st[slot].status_line);
    snprintf(out->subtitle, sizeof out->subtitle, "%s", g_src_st[slot].subtitle);
    out->status_color = source_sync_color(sync);
    if (sync == BE_SYNC_CHECKING || sync == BE_SYNC_SYNCING) out->icon = PF_ICON_DOTS;
    else if (sync == BE_SYNC_READY) out->icon = PF_ICON_CHECK;
    else out->icon = -1;
    return 0;
}

int pf_app_test_hidden(const char *name) {
    int i;
    if (!g_L || !name) return 0;
    for (i = 0; i < g_L->n; i++) {
        const char *n = pf_str(g_L->els[i].name);
        if (!n || strcmp(n, name) != 0) continue;
        return hide_cb(&g_L->els[i], NULL) ? 1 : 0;
    }
    return 0;
}

#ifdef PF_TEST
int pf_app_test_option_checked(const char *name) {
    int i;
    if (!g_L || !name) return -1;
    for (i = 0; i < g_L->n; i++) {
        const char *n = pf_str(g_L->els[i].name);
        int on;
        if (!n || strcmp(n, name) != 0) continue;
        on = option_on_cb(&g_L->els[i], NULL);
        if (on < 0) on = (g_L->els[i].flags & PF_F_SELECTED) ? 1 : 0;
        return on ? 1 : 0;
    }
    return -1;
}

int pf_app_test_option_bar_shown(const char *name) {
    int i;
    if (!g_L || !name) return -1;
    for (i = 0; i < g_L->n; i++) {
        const char *n = pf_str(g_L->els[i].name);
        int on;
        if (!n || strcmp(n, name) != 0) continue;
        if (g_L->els[i].kind != PF_EL_BAR) return -1;
        if (hide_cb(&g_L->els[i], NULL)) return 0;
        on = option_on_cb(&g_L->els[i], NULL);
        return on != 0 ? 1 : 0;
    }
    return -1;
}

int pf_app_test_keep(void) { return g_keep ? 1 : 0; }

void pf_app_test_set_keep(int on) { g_keep = on ? 1 : 0; }

void pf_app_test_set_src(const char *id) {
    if (!id) id = "";
    snprintf(g_src_id, sizeof g_src_id, "%s", id);
}

int pf_app_test_fire_remove(void) { return (int)commit_remove(); }

const char *pf_app_test_remove_error(void) { return g_remove_err; }

void pf_app_test_click_name(const char *name) {
    int i;
    if (!g_L || !name) return;
    for (i = 0; i < g_L->n; i++) {
        const char *n = pf_str(g_L->els[i].name);
        if (!n || strcmp(n, name) != 0) continue;
        on_click(&g_L->els[i], NULL);
        return;
    }
}
#endif

const char *pf_app_test_text(const char *name) {
    int i;
    if (!g_L || !name) return NULL;
    for (i = 0; i < g_L->n; i++) {
        const char *n = pf_str(g_L->els[i].name);
        const char *layout_text;
        const char *live;
        if (!n || strcmp(n, name) != 0) continue;
        layout_text = pf_str(g_L->els[i].text);
        live = text_for(&g_L->els[i], layout_text, NULL);
        return live ? live : layout_text;
    }
    return NULL;
}

void pf_app_test_set_ipv4(const char *ip) {
    if (!ip) ip = "";
    snprintf(g_ipv4_override, sizeof g_ipv4_override, "%s", ip);
}

void pf_app_test_select(const char *id, int portrait) {
    if (!id || !id[0]) return;
    g_pin = 0;
    g_show_slide = 0;
    g_night_note = 0;
    g_portrait = portrait ? 1 : 0;
    g_rot = g_portrait ? PF_ROT_R90 : PF_ROT_R0;
    set_screen(id);
    g_prefs_ok = be_prefs_get(&g_prefs) == BE_OK;
    g_L = pf_layout_get(layout_id(id), g_portrait);
    if (wifi_list_live()) wifi_rows_load();
    if (source_live_screen()) load_sources_ui();
}

int pf_app_test_el_count(void) {
    return g_L ? g_L->n : 0;
}

int pf_app_test_el_name(int i, char *buf, size_t n) {
    const char *name;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    if (!g_L || i < 0 || i >= g_L->n) return -1;
    name = pf_str(g_L->els[i].name);
    if (!name) return -1;
    snprintf(buf, n, "%s", name);
    return 0;
}

int pf_app_test_el_text(int i, int *hidden, char *buf, size_t n) {
    const pf_el_t *el;
    const char *layout_text;
    const char *live;
    if (hidden) *hidden = 1;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    if (!g_L || i < 0 || i >= g_L->n) return -1;
    el = &g_L->els[i];
    if (el->kind != PF_EL_TEXT) return 0;
    if (hidden) *hidden = hide_cb(el, NULL) ? 1 : 0;
    layout_text = pf_str(el->text);
    live = text_for(el, layout_text, NULL);
    snprintf(buf, n, "%s", live ? live : (layout_text ? layout_text : ""));
    return 1;
}

void pf_app_test_raise_bar(void) {
    const char *id;
    int x;
    if (!g_slide) return;
    g_show_slide = 1;
    g_pin = 0;
    g_night_note = 0;
    x = g_portrait ? 400 : 640;
    pf_slide_zone_tap(g_slide, now_ms(), x, 200);
    id = pf_slide_screen(g_slide, now_ms());
    if (id && id[0]) set_screen(id);
    g_L = pf_layout_get(g_screen, g_portrait ? 1 : 0);
}

void pf_app_test_show_layout(const char *id, int portrait) {
    g_pin = 0;
    g_show_slide = 1;
    g_night_note = 0;
    g_portrait = portrait ? 1 : 0;
    g_rot = g_portrait ? PF_ROT_R90 : PF_ROT_R0;
    if (id && id[0]) set_screen(id);
    g_L = pf_layout_get(layout_id(g_screen), g_portrait);
}

void pf_app_test_settings_done(void) {
    return_to_slideshow(0);
}

int pf_app_test_cache_bound(void) {
    return pf_show_cache_bound(g_photos);
}
#endif

const uint8_t *pf_app_panel(int *stride) {
    const uint8_t *px = NULL;
    int w = 0, h = 0, st = 0;
    if (!g_show_slide || !g_photos) return NULL;
    if (pf_show_panel(g_photos, &px, &w, &h, &st) != 0) return NULL;
    if (stride) *stride = st;
    return px;
}

void pf_app_set_portrait(int on) {
    /* Logical portrait is clockwise R90 (rotation 0). Fixed Portrait in
       orientation.txt is the other portrait and does not call this with 1. */
    apply_rot(on ? PF_ROT_R90 : PF_ROT_R0);
    if (g_photos) g_dirty = 1;
}

#if defined(PF_TEST) || defined(PF_DEV_HOOK)
int pf_app_test_layout_portrait(const char *screen) {
    return use_portrait_layout(screen);
}

void pf_app_test_set_rotation_pref(int r90) {
    g_orient_r90 = r90 ? 1 : 0;
    g_dirty = 1;
}

int pf_app_test_control_off(const char *name) {
    int i;
    if (!g_L || !name) return -1;
    for (i = 0; i < g_L->n; i++) {
        const char *n = pf_str(g_L->els[i].name);
        if (!n || strcmp(n, name) != 0) continue;
        return hit_off_cb(&g_L->els[i], NULL) ? 1 : 0;
    }
    return -1;
}

#ifdef PF_TEST
void pf_app_test_set_portrait(int on) { pf_app_set_portrait(on); }

void pf_app_test_set_night(int night) {
    g_night = night ? 1 : 0;
    g_bright_night = g_night;
}

int pf_app_test_theme_slot(void) {
    load_prefs();
    return live_option("theme");
}
#endif

const char *pf_app_test_path(void) {
    if (!g_slide) return "";
    return pf_slide_path(g_slide, pf_slide_shown(g_slide), g_portrait);
}

int pf_app_test_clicks(void) { return g_clicks; }

int pf_app_test_start_off(void) {
    return strcmp(g_screen, "09-done") == 0 && !user_photo_cached();
}

int pf_app_test_unhandled(void) { return g_unhandled; }

int pf_app_test_share_pw_is(const char *want) {
    if (!want) return 0;
    return strcmp(g_share_pw, want) == 0;
}

int pf_app_test_share_pw_clear(void) {
    size_t i;
    for (i = 0; i < sizeof g_share_pw; i++) {
        if (g_share_pw[i]) return 0;
    }
    return 1;
}

void pf_app_test_arm_splash(void) {
    if (!g_splash) g_splash = pf_splash_new();
    if (g_splash) pf_splash_begin(g_splash, now_ms());
    g_splashing = 1;
    g_boot_loaded = 0;
}

void pf_app_test_disarm_splash(void) {
    g_splashing = 0;
    g_splash_panel = 0;
    g_boot_loaded = 1;
    g_boot_ready = 1;
}

void pf_app_test_plant_secrets(void) {
    memset(g_share_pw, 'S', sizeof g_share_pw);
    memset(g_password, 'W', sizeof g_password);
    memset(g_link, 'L', sizeof g_link);
}

int pf_app_test_secrets_clear(void) {
    size_t i;
    for (i = 0; i < sizeof g_share_pw; i++)
        if ((unsigned char)g_share_pw[i] != 0) return 0;
    for (i = 0; i < sizeof g_password; i++)
        if ((unsigned char)g_password[i] != 0) return 0;
    for (i = 0; i < sizeof g_link; i++)
        if ((unsigned char)g_link[i] != 0) return 0;
    return 1;
}

int pf_app_test_wifi_pw_is(const char *want) {
    if (!want) return 0;
    return strcmp(g_password, want) == 0;
}

void pf_app_test_restore_wifi_pw(void) {
    snprintf(g_password, sizeof g_password, "%s", "home-wifi!");
    snprintf(g_link, sizeof g_link, "%s", "https://");
}

int pf_app_test_quiet(void) {
    const uint8_t *px;
    int w, h, st;
    if (g_dirty || g_pin || g_splashing || !g_show_slide || !g_photos) return 0;
    if (pf_show_loading(g_photos, now_ms())) return 0;
    if (pf_show_frame(g_photos, &px, &w, &h, &st) != 0) return 0;
    if (pf_show_scratch_held(g_photos)) return 0;
    /* Requested, but the worker has not taken scratch yet. Settling in
       that gap makes the next swipe miss the neighbour cache. */
    if (pf_show_inflight(g_photos)) return 0;
    if (pf_app_next_ms() < 1000) return 0;
    return 1;
}
#endif
