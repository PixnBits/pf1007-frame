#include "screens.h"
#include "screens_copy.h"

#include "qr.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void append(char *buf, size_t cap, const char *s)
{
    size_t n = strlen(buf);
    size_t add = strlen(s);
    if (n >= cap) {
        return;
    }
    if (add > cap - 1 - n) {
        add = cap - 1 - n;
    }
    memcpy(buf + n, s, add);
    buf[n + add] = 0;
}

void pf_installer_error_text(char *buf, size_t cap, const char *code,
    const char *what, const char *why, const char *need)
{
    char url[160];
    const char *shown = "E-00";
    if (buf == NULL || cap == 0) {
        return;
    }
    if (pf_err_code_ok(code)) {
        shown = code;
    }
    /* QR title= only when the original code is E-NN or E-NN.MM. */
    pf_err_qr_url(url, sizeof url, code);
    buf[0] = 0;
    append(buf, cap, "SCREEN error\nCODE ");
    append(buf, cap, shown);
    append(buf, cap, "\nWHAT ");
    append(buf, cap, what ? what : "");
    append(buf, cap, "\nWHY ");
    append(buf, cap, why ? why : "");
    if (need && need[0]) {
        append(buf, cap, "\nNEED ");
        append(buf, cap, need);
    }
    append(buf, cap,
        "\nNEXT Your frame's original software has not been changed.\n"
        "1. This screen stays up. The installer does not reboot on its own. "
        "Reboot from the dev-console USB shell with reboot, or hold the power button.\n"
        "2. Remove the SD card. (Without the card the frame starts its original software again, and that software may go online.)\n"
        "3. On a computer, open the drive PFREPORT on the card and copy pf1007-report.txt.\n"
        "The p3 backup is a full eMMC dump. It stays on the SD card and must never be uploaded. Attach only pf1007-report.txt.\n"
        "4. Report the problem at github.com/PixnBits/pf1007-frame/issues/new?template=install-failure.yml and attach that file.\n"
        "URL ");
    append(buf, cap, url);
    append(buf, cap, "\n");
}

static int all_digits(const char *s)
{
    if (!s || !s[0]) {
        return 0;
    }
    for (; *s; s++) {
        if (*s < '0' || *s > '9') {
            return 0;
        }
    }
    return 1;
}

/* Digits that fit in a signed 64-bit byte count. A longer digit string is
 * not a size: strtoull would saturate and fmt_bytes would print that. */
static int size_ok(const char *s)
{
    if (!all_digits(s)) {
        return 0;
    }
    // # mutation-anchor: size-ok
    {
        unsigned long long v;
        char *end;
        if (strlen(s) > 19) {
            return 0;
        }
        errno = 0;
        v = strtoull(s, &end, 10);
        if (end == s || *end != '\0' || errno == ERANGE) {
            return 0;
        }
        if (v > 9223372036854775807ULL) {
            return 0;
        }
    }
    // # mutation-anchor: size-ok-end
    return 1;
}

static void fmt_unit(char *dst, size_t n, unsigned long long b,
    unsigned long long unit, unsigned long long round_add,
    unsigned long long div, const char *name)
{
    unsigned long long tenths = (b + round_add) / div;
    (void)unit;
    snprintf(dst, n, "%llu.%llu %s", tenths / 10ull, tenths % 10ull, name);
}

/* Empty is the word unavailable. A non-digit string is shown as given. */
static void fmt_bytes(char *dst, size_t n, const char *size)
{
    unsigned long long b;
    if (!size || !size[0]) {
        snprintf(dst, n, "unavailable");
        return;
    }
    if (!all_digits(size)) {
        snprintf(dst, n, "%s", size);
        return;
    }
    if (!size_ok(size)) {
        snprintf(dst, n, "unavailable");
        return;
    }
    b = strtoull(size, NULL, 10);
    if (b >= 1000000000ull) {
        fmt_unit(dst, n, b, 1000000000ull, 50000000ull, 100000000ull, "GB");
    } else if (b >= 1000000ull) {
        fmt_unit(dst, n, b, 1000000ull, 50000ull, 100000ull, "MB");
    } else if (b >= 1000ull) {
        fmt_unit(dst, n, b, 1000ull, 50ull, 100ull, "KB");
    } else {
        snprintf(dst, n, "%llu B", b);
    }
}

/* Raw size is the main value. Gzip bytes are a second line. A missing raw
 * count with a gzip size is the compressed line alone, never unavailable. */
static void fmt_size_pair(char *dst, size_t n, const char *raw, const char *gz)
{
    char a[64];
    char b[64];
    if (size_ok(raw)) {
        fmt_bytes(a, sizeof a, raw);
        if (size_ok(gz)) {
            fmt_bytes(b, sizeof b, gz);
            snprintf(dst, n, "%s\n%s compressed on this card", a, b);
            return;
        }
        snprintf(dst, n, "%s", a);
        return;
    }
    if (size_ok(gz)) {
        fmt_bytes(b, sizeof b, gz);
        snprintf(dst, n, "%s compressed on this card", b);
        return;
    }
    fmt_bytes(dst, n, raw);
}

void pf_installer_consent1_text(char *buf, size_t cap, const char *sha_short,
    const char *size_text, const char *gz_text, const char *fw_status)
{
    char sz[160];
    char line[256];
    if (buf == NULL || cap == 0) {
        return;
    }
    (void)sha_short;
    fmt_size_pair(sz, sizeof sz, size_text, gz_text);
    buf[0] = 0;
    append(buf, cap, "SCREEN consent-1\n");
    snprintf(line, sizeof line, "Backup size %s\n", sz);
    append(buf, cap, line);
    snprintf(line, sizeof line, "%s %s\n", pf_copy_c1_row2, pf_copy_c1_path);
    append(buf, cap, line);
    append(buf, cap, "FIRMWARE ");
    append(buf, cap, fw_status ? fw_status : "OK");
    append(buf, cap,
        "\nPRIVACY The backup on this SD card is a full eMMC dump. It stays on the card and must never be uploaded. It may include saved Wi-Fi passwords and account data. Anyone with this card can read it. Keep the card safe.\n"
        "BUTTON Next\n");
}

void pf_installer_consent2_text(char *buf, size_t cap, const char *question,
    const char *risk)
{
    if (buf == NULL || cap == 0) {
        return;
    }
    buf[0] = 0;
    append(buf, cap, "SCREEN consent-2\nQUESTION ");
    append(buf, cap, question ? question : "");
    append(buf, cap, "\nRISK ");
    append(buf, cap, risk ? risk : "Your frame stays recoverable with this SD card if anything goes wrong.");
    append(buf, cap, "\nBUTTON Install\nBUTTON Not now\n");
}

void pf_installer_notnow_text(char *buf, size_t cap)
{
    if (buf == NULL || cap == 0) {
        return;
    }
    buf[0] = 0;
    append(buf, cap,
        "SCREEN notnow\n"
        "Nothing was changed. Turn the frame off; the next time it starts with this card it will ask again.\n");
}

void pf_installer_unavailable_text(char *buf, size_t cap)
{
    if (buf == NULL || cap == 0) {
        return;
    }
    buf[0] = 0;
    append(buf, cap,
        "SCREEN unavailable\n"
        "Install is not available in this build.\n"
        "CODE E-20\n");
}

#ifndef PF_INSTALLER_TEST
#include "fonts.h"
#include "icons_gen.h"
#include "layout_gen.h"
#include "theme.h"
#include "ui_log.h"
#include "lvgl.h"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef PF_TARGET_FRAME
#include "src/drivers/display/fb/lv_linux_fbdev.h"
#include "src/drivers/evdev/lv_evdev.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#endif

enum {
    VIEW_CONSENT2 = 2,
    VIEW_CONFIRM = 3
};

enum {
    SCR_NONE = 0,
    SCR_C1 = 1,
    SCR_C2 = 2,
    SCR_CONFIRM = 3,
    SCR_CHECK = 4,
    SCR_ERR = 5
};

enum {
    CHK_NONE = 0,
    CHK_RUNNING = 1,
    CHK_PASS = 2,
    CHK_FAIL = 3
};

enum {
    BTN_PRIMARY = 0,
    BTN_SECONDARY,
    BTN_DANGER,
    BTN_LOCKED
};

enum {
    QR_PX = 270,
    QR_MOD = 6,
    QR_QUIET = 4
};

static char g_decision[32];
static int g_next;
static int g_unlocked;
static int g_yes_armed;
static int g_click_armed;
static uint32_t g_view_ms;
static int g_disp_ready;
static lv_obj_t *g_yes;
static lv_obj_t *g_pressed_btn;
static lv_timer_t *g_unlock_timer;
/* RGB565 drawing is off in lv_conf. XRGB8888 is the supported opaque format. */
static uint32_t g_qr_px[QR_PX * QR_PX];
static lv_image_dsc_t g_qr_dsc;
static int g_qr_ready;
static char g_qr_code[16];
static int g_scr;
static int g_check_on;
static char g_check_path[384];
static int g_est_min;
static lv_obj_t *g_hint;
static lv_obj_t *g_hint_icon;
static lv_obj_t *g_confirm_body;
static int g_body_variant;
static int g_shown_pct;
static int g_shown_state;
static int g_ptr_down;
static uint32_t g_last_ptr;
static int g_fail_latched;
static uint32_t g_fail_latch_ms;
static char g_fail_code[8];
static int g_yes_reread;
static int g_honor_quiet;
static int g_hint_pct_only;
static int g_hold_present;
static int g_hint_at_present;
static int g_pass_seen;
static uint32_t g_pass_seen_ms;
static lv_timer_t *g_poll_timer;
#ifndef PF_TARGET_FRAME
static void (*g_pump)(int phase);
static int g_host_down;
static int g_host_x;
static int g_host_y;
static void host_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px);
static void host_ptr_read(lv_indev_t *in, lv_indev_data_t *data);
#endif

struct chk_snap {
    int state;
    int phase;
    int pct;
    char hint[24];
    char code[8];
};

static void check_refresh_hint(void);
static void confirm_text_now(char *dst, size_t n);
static void fail_swap(void);
static void yes_take(void);
static void read_status(struct chk_snap *out);
static void note_pointer(void);
static int setup_disp(void);

static uint32_t tick_cb(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000u));
}

static uint32_t C(int id)
{
    return pf_theme_color(id);
}

static void drop_timer(void)
{
    if (g_unlock_timer) {
        lv_timer_delete(g_unlock_timer);
        g_unlock_timer = NULL;
    }
}

static lv_obj_t *scr_new(void)
{
    lv_obj_t *scr;
    pf_theme_set(0);
    scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(C(PF_C_BG)), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(scr, 0, 0);
    lv_obj_set_style_radius(scr, 0, 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_scrollable(scr, false);
    return scr;
}

/* A finger already down belongs to the screen that is going away. */
static void drop_queued_input(void)
{
    // # mutation-anchor: drop-queued-input-empty
    lv_indev_t *in = NULL;
    while ((in = lv_indev_get_next(in)) != NULL) {
        lv_indev_reset(in, NULL);
        lv_indev_wait_release(in);
    }
    // # mutation-anchor: drop-queued-input-empty-end
}

static void view_present(void)
{
    if ((g_scr == SCR_C1 || g_scr == SCR_C2) && g_hint != NULL) {
        g_hint_at_present = 1;
    }
    lv_refr_now(NULL);
    drop_queued_input();
    g_view_ms = lv_tick_get();
}

static void view_load(lv_obj_t *scr)
{
    g_hint = NULL;
    g_hint_icon = NULL;
    g_confirm_body = NULL;
    g_shown_pct = -1;
    g_shown_state = CHK_NONE;
    g_hint_at_present = 0;
    // # mutation-anchor: view-load-press-clear
    g_pressed_btn = NULL;
    // # mutation-anchor: view-load-press-clear-end
    // # mutation-anchor: click-armed-not-reset
    g_click_armed = 0;
    // # mutation-anchor: click-armed-not-reset-end
    drop_queued_input();
    lv_screen_load_anim(scr, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
    lv_obj_invalidate(scr);
    if (g_hold_present) {
        return;
    }
    view_present();
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *para(lv_obj_t *parent, const char *text, const lv_font_t *font,
    uint32_t color, int x, int y, int w, int line_space)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text ? text : "");
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_line_space(l, line_space, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, w);
    lv_obj_set_pos(l, x, y);
    return l;
}

static void rule(lv_obj_t *parent, int x, int y, int w)
{
    lv_obj_t *o = box(parent, x, y, w, 1);
    lv_obj_set_style_bg_color(o, lv_color_hex(C(PF_C_LINE)), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
}

static lv_obj_t *icon_at(lv_obj_t *parent, int id, int size, int x, int y, uint32_t color)
{
    const lv_image_dsc_t *dsc = pf_icon_dsc(id, size, -1);
    lv_obj_t *img;
    if (!dsc) {
        return NULL;
    }
    img = lv_image_create(parent);
    lv_image_set_src(img, dsc);
    lv_obj_set_pos(img, x, y);
    lv_obj_set_style_image_recolor(img, lv_color_hex(color), 0);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_set_clickable(img, false);
    return img;
}

static void header(lv_obj_t *scr, const char *title, const char *step)
{
    if (step && step[0]) {
        lv_obj_t *s = para(scr, step, &pf_font_meta, C(PF_C_TEXT_2), 984, 32, 200, 0);
        lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_RIGHT, 0);
    }
    para(scr, title, &pf_font_title, C(PF_C_TEXT), 96, 110, 860, 0);
    rule(scr, 96, 192, 1088);
}

static void chip(lv_obj_t *scr, const char *code)
{
    /* E-NN.MM is 7 glyphs in pf_font_action (34 px). 168 px keeps a 96 px
     * right margin on 1280. */
    lv_obj_t *b = box(scr, 1016, 24, 168, 64);
    lv_obj_t *l;
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(C(PF_C_TEXT_3)), 0);
    lv_obj_set_style_border_side(b, LV_BORDER_SIDE_FULL, 0);
    lv_obj_set_style_radius(b, 6, 0);
    l = lv_label_create(b);
    lv_label_set_text(l, (code && code[0]) ? code : "E-00");
    lv_obj_set_style_text_font(l, &pf_font_action, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(C(PF_C_TEXT)), 0);
    lv_obj_center(l);
}

static lv_obj_t *btn(lv_obj_t *scr, int kind, const char *text, int x, int y, int w, int h)
{
    lv_obj_t *b = lv_obj_create(scr);
    lv_obj_t *l;
    uint32_t bg;
    uint32_t fg;
    int border = 0;

    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_scrollable(b, false);
    lv_obj_set_click_focusable(b, false);
    if (kind == BTN_PRIMARY) {
        bg = C(PF_C_ACCENT);
        fg = C(PF_C_ON_ACCENT);
    } else if (kind == BTN_DANGER) {
        bg = C(PF_C_HOLD);
        fg = C(PF_C_ON_HOLD);
    } else if (kind == BTN_LOCKED) {
        bg = C(PF_C_SURFACE_2);
        fg = C(PF_C_TEXT_2);
    } else {
        bg = C(PF_C_SURFACE);
        fg = C(PF_C_TEXT);
        border = 2;
    }
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, border, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(C(PF_C_TEXT_3)), 0);
    lv_obj_set_style_border_side(b, LV_BORDER_SIDE_FULL, 0);
    if (kind == BTN_PRIMARY) {
        lv_obj_set_style_bg_color(b, lv_color_hex(C(PF_C_ACCENT_2)), LV_STATE_PRESSED);
    } else if (kind == BTN_DANGER) {
        lv_obj_set_style_bg_color(b, lv_color_hex(C(PF_C_HOLD_2)), LV_STATE_PRESSED);
    } else if (kind != BTN_LOCKED) {
        lv_obj_set_style_bg_color(b, lv_color_hex(C(PF_C_SURFACE_2)), LV_STATE_PRESSED);
        lv_obj_set_style_border_width(b, border, LV_STATE_PRESSED);
        lv_obj_set_style_border_color(b, lv_color_hex(C(PF_C_TEXT_3)), LV_STATE_PRESSED);
    }
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    if (kind == BTN_LOCKED) {
        lv_obj_add_state(b, LV_STATE_DISABLED);
        lv_obj_set_clickable(b, false);
    } else {
        lv_obj_set_clickable(b, true);
        lv_obj_remove_state(b, LV_STATE_FOCUSED);
        lv_obj_remove_state(b, LV_STATE_FOCUS_KEY);
    }
    l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &pf_font_action, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(fg), 0);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *panel(lv_obj_t *scr, int x, int y, int w, int h)
{
    lv_obj_t *p = box(scr, x, y, w, h);
    lv_obj_set_style_bg_color(p, lv_color_hex(C(PF_C_SURFACE)), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(p, 8, 0);
    return p;
}

/* Paint the press before the loop builds the next screen. */
static void on_press_feedback(lv_event_t *e)
{
    g_pressed_btn = lv_event_get_target(e);
    lv_refr_now(NULL);
}

static void flush_press_before_build(void)
{
    if (!g_pressed_btn) {
        return;
    }
    lv_obj_add_state(g_pressed_btn, LV_STATE_PRESSED);
    lv_refr_now(NULL);
    g_pressed_btn = NULL;
}

static unsigned view_elapsed(void)
{
    return (unsigned)lv_tick_elaps(g_view_ms);
}

static void on_next(lv_event_t *e)
{
    (void)e;
    pf_ui_log("click", "button=next", 0);
    g_next = VIEW_CONSENT2;
}

static void on_c2_pressed(lv_event_t *e)
{
    (void)e;
    // # mutation-anchor: arm-guard-500
    g_click_armed = (lv_tick_elaps(g_view_ms) >= 500) ? 1 : 0;
    // # mutation-anchor: arm-guard-500-end
}

static void on_install(lv_event_t *e)
{
    (void)e;
    if (pf_ui_guarded_click("install", g_click_armed, view_elapsed())) {
        g_next = VIEW_CONFIRM;
    }
    g_click_armed = 0;
}

static void on_notnow(lv_event_t *e)
{
    (void)e;
    if (pf_ui_guarded_click("notnow", g_click_armed, view_elapsed())) {
        memcpy(g_decision, "notnow", 7);
        pf_ui_decision("notnow");
    }
    g_click_armed = 0;
}

static void on_back(lv_event_t *e)
{
    (void)e;
    if (pf_ui_guarded_click("back", g_click_armed, view_elapsed())) {
        g_next = VIEW_CONSENT2;
    }
    g_click_armed = 0;
}

static void on_yes_pressed(lv_event_t *e)
{
    on_press_feedback(e);
    pf_ui_yes_hold(g_unlocked);
    // # mutation-anchor: yes-press-always-arms
    g_yes_armed = g_unlocked ? 1 : 0;
    // # mutation-anchor: yes-press-always-arms-end
}

static void on_yes_clicked(lv_event_t *e)
{
    (void)e;
    if (!g_unlocked) {
        (void)pf_ui_yes_click(0, g_yes_armed);
        g_yes_armed = 0;
        return;
    }
    // # mutation-anchor: yes-click-ignores-armed
    if (!g_yes_armed) {
        (void)pf_ui_yes_click(1, 0);
        return;
    }
    // # mutation-anchor: yes-click-ignores-armed-end
    (void)pf_ui_yes_click(1, 1);
    yes_take();
    // # mutation-anchor: armed-not-cleared
    g_yes_armed = 0;
    // # mutation-anchor: armed-not-cleared-end
}

static void unlock_cb(lv_timer_t *t)
{
    lv_obj_t *lab;
    (void)t;
    g_unlock_timer = NULL;
    // # mutation-anchor: unlock-never
    g_unlocked = 1;
    // # mutation-anchor: unlock-never-end
    pf_ui_confirm_lock("unlocked");
    if (!g_yes) {
        return;
    }
    lv_obj_remove_state(g_yes, LV_STATE_DISABLED);
    lv_obj_set_clickable(g_yes, true);
    lv_obj_set_click_focusable(g_yes, false);
    lv_obj_set_style_bg_color(g_yes, lv_color_hex(C(PF_C_HOLD)), 0);
    lv_obj_set_style_bg_color(g_yes, lv_color_hex(C(PF_C_HOLD_2)), LV_STATE_PRESSED);
    lab = lv_obj_get_child(g_yes, 0);
    if (lab) {
        lv_obj_set_style_text_color(lab, lv_color_hex(C(PF_C_ON_HOLD)), 0);
    }
}

static void arm_confirm_timer(void)
{
    pf_ui_confirm_lock("armed");
    drop_timer();
    // # mutation-anchor: confirm-lock-ms
    g_unlock_timer = lv_timer_create(unlock_cb, PF_CONFIRM_LOCK_MS, NULL);
    // # mutation-anchor: confirm-lock-ms-end
    if (!g_unlock_timer) {
        return;
    }
    lv_timer_set_repeat_count(g_unlock_timer, 1);
    lv_timer_set_auto_delete(g_unlock_timer, true);
}

static void qr_build(const char *code)
{
    PfQr qr;
    int x, y, i, j;
    uint32_t dark, white;
    char url[160];

    pf_err_qr_url(url, sizeof url, code);
    if (pf_qr_encode(&qr, (const unsigned char *)url, strlen(url)) != 0) {
        return;
    }
    dark = lv_color_to_u32(lv_color_hex(0x12181E));
    white = lv_color_to_u32(lv_color_hex(0xFFFFFF));
    for (i = 0; i < QR_PX * QR_PX; i++) {
        g_qr_px[i] = white;
    }
    {
        /* Shrink until the quiet zone fits, then center the ink in the box.
         * A top-left paint leaves the caption's center to the right of the code. */
        int mod = QR_MOD;
        int span;
        int origin;
        while (mod > 1 && (qr.size + 2 * QR_QUIET) * mod > QR_PX) {
            mod--;
        }
        span = (qr.size + 2 * QR_QUIET) * mod;
        origin = (span < QR_PX) ? (QR_PX - span) / 2 : 0;
        for (y = 0; y < qr.size; y++) {
            for (x = 0; x < qr.size; x++) {
                if (!qr.mod[y * PF_QR_MAX + x]) {
                    continue;
                }
                for (j = 0; j < mod; j++) {
                    for (i = 0; i < mod; i++) {
                        int px = origin + (QR_QUIET + x) * mod + i;
                        int py = origin + (QR_QUIET + y) * mod + j;
                        if (px >= 0 && py >= 0 && px < QR_PX && py < QR_PX) {
                            g_qr_px[py * QR_PX + px] = dark;
                        }
                    }
                }
            }
        }
    }
    memset(&g_qr_dsc, 0, sizeof g_qr_dsc);
    g_qr_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    g_qr_dsc.header.cf = LV_COLOR_FORMAT_XRGB8888;
    g_qr_dsc.header.w = QR_PX;
    g_qr_dsc.header.h = QR_PX;
    g_qr_dsc.header.stride = QR_PX * (uint32_t)sizeof(uint32_t);
    g_qr_dsc.data_size = (uint32_t)sizeof g_qr_px;
    g_qr_dsc.data = (const uint8_t *)g_qr_px;
    snprintf(g_qr_code, sizeof g_qr_code, "%s",
        pf_err_code_ok(code) ? code : "");
    g_qr_ready = 1;
}

int pf_installer_debug_qr_centered(void)
{
    int x, y;
    int minx = QR_PX;
    int maxx = -1;
    int miny = QR_PX;
    int maxy = -1;
    int left, right, top, bot, dx, dy;
    uint32_t white = lv_color_to_u32(lv_color_hex(0xFFFFFF));

    if (!g_qr_ready) {
        return -1;
    }
    for (y = 0; y < QR_PX; y++) {
        for (x = 0; x < QR_PX; x++) {
            if (g_qr_px[y * QR_PX + x] == white) {
                continue;
            }
            if (x < minx) {
                minx = x;
            }
            if (x > maxx) {
                maxx = x;
            }
            if (y < miny) {
                miny = y;
            }
            if (y > maxy) {
                maxy = y;
            }
        }
    }
    if (maxx < 0) {
        return 0;
    }
    left = minx;
    right = QR_PX - 1 - maxx;
    top = miny;
    bot = QR_PX - 1 - maxy;
    dx = left - right;
    dy = top - bot;
    if (dx < 0) {
        dx = -dx;
    }
    if (dy < 0) {
        dy = -dy;
    }
    return (dx <= 1 && dy <= 1) ? 1 : 0;
}

static void qr_at(lv_obj_t *scr, int x, int y, const char *code)
{
    lv_obj_t *img;
    const char *use = pf_err_code_ok(code) ? code : "";
    if (!g_qr_ready || strcmp(g_qr_code, use) != 0) {
        g_qr_ready = 0;
        qr_build(code);
    }
    if (!g_qr_ready) {
        return;
    }
    img = lv_image_create(scr);
    lv_image_set_src(img, &g_qr_dsc);
    lv_obj_set_pos(img, x, y);
    lv_obj_set_clickable(img, false);
}

static void fmt_fw(char *dst, size_t n, const char *fw)
{
    int num = 0;
    if (!fw || !fw[0] || strcmp(fw, "OK") == 0) {
        snprintf(dst, n, "%s", pf_copy_c1_fw_ok);
        return;
    }
    if (strncmp(fw, "Copied", 6) == 0) {
        snprintf(dst, n, "%s", fw);
        return;
    }
    if (sscanf(fw, "%d", &num) == 1 && num > 0) {
        snprintf(dst, n, "Copied (%d file%s newer than expected; usually fine)",
            num, num == 1 ? "" : "s");
        return;
    }
    snprintf(dst, n, "%s", pf_copy_c1_fw_ok);
}

static void fmt_now(char *dst, size_t n, const char *time_s)
{
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%s", time_s ? time_s : "");
    if (tmp[0] >= 'A' && tmp[0] <= 'Z') {
        tmp[0] = (char)(tmp[0] - 'A' + 'a');
    }
    snprintf(dst, n, "%s \u00b7 %s", pf_copy_now, tmp);
}

static void fmt_what(char *dst, size_t n, const char *code)
{
    const char *fix = NULL;
    const char *what = pf_copy_error_what(code, &fix);
    /* E-32 is after the install. Do not say nothing on the frame was changed. */
    if (code != NULL && strncmp(code, "E-32", 4) == 0
            && (code[4] == 0 || code[4] == '.')) {
        if (fix && fix[0]) {
            snprintf(dst, n, "%s %s", what, fix);
        } else {
            snprintf(dst, n, "%s", what);
        }
        return;
    }
    if (fix && fix[0]) {
        snprintf(dst, n, "%s %s %s", what, fix, pf_copy_error_safe);
    } else {
        snprintf(dst, n, "%s %s", what, pf_copy_error_safe);
    }
}

static int laid_height(lv_obj_t *lbl)
{
    lv_obj_update_layout(lbl);
    return (int)lv_obj_get_height(lbl);
}

void pf_installer_draw_progress(const char *step)
{
    int cur = pf_copy_step_index(step);
    int i;
    char counter[32];
    lv_obj_t *scr;
    lv_obj_t *keep;

    if (cur < 0) {
        cur = 0;
    }
    scr = scr_new();
    snprintf(counter, sizeof counter, "Step %d of %d", cur + 1, pf_copy_step_count());
    header(scr, pf_copy_progress_title, counter);
    for (i = 0; i < pf_copy_step_count(); i++) {
        int y = 193 + i * 72;
        lv_obj_t *row = box(scr, 96, y, 1088, 72);
        lv_obj_t *t;
        int st = (i < cur) ? 0 : (i == cur ? 1 : 2);
        uint32_t ic;
        uint32_t lc;
        uint32_t tc;
        const lv_font_t *lf;
        const lv_font_t *tf;
        char times[96];
        const char *ts;
        int icon_id;

        if (st == 0) {
            icon_id = PF_ICON_CHECK;
            ic = C(PF_C_OK);
            lc = C(PF_C_TEXT_2);
            lf = &pf_font_body;
            tc = C(PF_C_OK);
            tf = &pf_font_meta;
            ts = pf_copy_done_word;
        } else if (st == 1) {
            icon_id = PF_ICON_DOTS;
            ic = C(PF_C_ACCENT);
            lc = C(PF_C_TEXT);
            lf = &pf_font_label;
            tc = C(PF_C_ACCENT);
            tf = &pf_font_action;
            fmt_now(times, sizeof times, pf_copy_step_time(i));
            ts = times;
        } else {
            icon_id = PF_ICON_RING;
            ic = C(PF_C_TEXT_3);
            lc = C(PF_C_TEXT_3);
            lf = &pf_font_body;
            tc = C(PF_C_TEXT_3);
            tf = &pf_font_meta;
            ts = pf_copy_step_time(i);
        }
        icon_at(row, icon_id, 32, 0, 20, ic);
        para(row, pf_copy_step_label(i), lf, lc, 56, 16, 620, 0);
        t = para(row, ts, tf, tc, 0, 0, LV_SIZE_CONTENT, 0);
        lv_obj_align(t, LV_ALIGN_RIGHT_MID, 0, 0);
        rule(row, 0, 71, 1088);
    }
    keep = panel(scr, 96, 588, 1088, 188);
    icon_at(keep, PF_ICON_ALERT, 28, 32, 39, C(PF_C_TEXT));
    para(keep, pf_copy_keep_title, &pf_font_label, C(PF_C_TEXT), 76, 36, 960, 0);
    para(keep, (cur == 4) ? pf_copy_keep_body_extract : pf_copy_keep_body,
        &pf_font_meta, C(PF_C_TEXT_2), 32, 96, 1024, 11);
    view_load(scr);
    {
        char kv[64];
        snprintf(kv, sizeof kv, "step=%s", (step != NULL && step[0] != 0) ? step : "none");
        pf_ui_screen("progress", kv);
    }
}

void pf_installer_draw_text(const char *text)
{
    lv_obj_t *scr = scr_new();
    para(scr, text, &pf_font_body, C(PF_C_TEXT), 96, 112, 1088, 8);
    view_load(scr);
}

void pf_installer_draw_error(const char *code, const char *what, const char *why,
    const char *need)
{
    char body[1024];
    const char *steps[3];
    lv_obj_t *scr;
    lv_obj_t *col;
    int i;
    int y;
    const char *shown;

    (void)why;
    (void)need;
    scr = scr_new();
    shown = pf_err_code_ok(code) ? code : "E-00";
    header(scr, pf_copy_error_title, NULL);
    chip(scr, shown);
    col = box(scr, 96, 220, 770, 1);
    if (what != NULL && (strstr(what, "partly changed") != NULL
            || strstr(what, "eMMC unchanged") != NULL)) {
        snprintf(body, sizeof body, "%s", what);
    } else {
        fmt_what(body, sizeof body, shown);
    }
    y = 0;
    {
        lv_obj_t *lead = para(col, body, &pf_font_lead, C(PF_C_TEXT), 0, y, 770, 11);
        y += laid_height(lead) + 28;
    }
    steps[0] = pf_copy_error_step0;
    steps[1] = pf_copy_error_step1;
    steps[2] = pf_copy_error_step2;
    for (i = 0; i < 3; i++) {
        char num[8];
        lv_obj_t *step;
        int gap = (i + 1 < 3) ? 18 : 0;
        snprintf(num, sizeof num, "%d.", i + 1);
        para(col, num, &pf_font_body, C(PF_C_TEXT), 0, y, 36, 0);
        step = para(col, steps[i], &pf_font_body, C(PF_C_TEXT), 40, y, 730, 9);
        y += laid_height(step) + gap;
    }
    lv_obj_set_height(col, y);
    qr_at(scr, 914, 249, code);
    {
        lv_obj_t *cap = para(scr, pf_copy_qr_caption, &pf_font_meta,
            C(PF_C_TEXT_2), 914, 535, 270, 0);
        lv_obj_set_style_text_align(cap, LV_TEXT_ALIGN_CENTER, 0);
    }
    view_load(scr);
    {
        char kv[64];
        snprintf(kv, sizeof kv, "code=%s", shown);
        pf_ui_screen("error", kv);
    }
    g_scr = SCR_ERR;
}

void pf_installer_draw_consent1(const char *sha_short, const char *size_text,
    const char *gz_text, const char *fw_status)
{
    char size_b[160];
    char fw_b[160];
    const char *names[3];
    const char *vals[3];
    lv_obj_t *scr = scr_new();
    lv_obj_t *left;
    lv_obj_t *priv;
    lv_obj_t *next;
    int i;
    int y;
    int box_h;

    (void)sha_short;
    fmt_size_pair(size_b, sizeof size_b, size_text, gz_text);
    fmt_fw(fw_b, sizeof fw_b, fw_status);
    header(scr, pf_copy_c1_title, NULL);
    left = box(scr, 96, 217, 560, 450);
    icon_at(left, PF_ICON_CHECK, 32, 0, 4, C(PF_C_OK));
    para(left, pf_copy_c1_lead, &pf_font_lead, C(PF_C_TEXT), 48, 4, 500, 11);
    names[0] = pf_copy_c1_row0;
    names[1] = pf_copy_c1_row1;
    names[2] = pf_copy_c1_row2;
    vals[0] = size_b;
    vals[1] = fw_b;
    vals[2] = pf_copy_c1_path;
    /* Rule y 100 puts the first name at screen y 334. Value sits 41 below. */
    y = 100;
    for (i = 0; i < 3; i++) {
        lv_point_t ts;
        int rh;
        int text_h;
        const char *nl = (i == 0) ? strchr(vals[i], '\n') : NULL;
        uint32_t vc = C(PF_C_TEXT);
        lv_text_get_size(&ts, vals[i], &pf_font_body, 0, 6, 520, LV_TEXT_FLAG_NONE);
        text_h = (int)ts.y;
        rh = 58 + text_h;
        if (rh <= 98) {
            rh = 98;
        } else {
            rh += 8;
        }
        rule(left, 0, y, 552);
        para(left, names[i], &pf_font_meta, C(PF_C_TEXT_2), 0, y + 17, 520, 0);
        if (i == 2) {
            vc = C(PF_C_TEXT_2);
        } else if (i == 0 && nl == NULL
            && strstr(vals[i], "compressed on this card") != NULL) {
            vc = C(PF_C_TEXT_2);
        }
        if (nl != NULL) {
            char first[80];
            lv_obj_t *raw_l;
            lv_obj_t *gz_l;
            int pair_h;
            size_t fl = (size_t)(nl - vals[i]);
            if (fl >= sizeof first) {
                fl = sizeof first - 1;
            }
            memcpy(first, vals[i], fl);
            first[fl] = 0;
            raw_l = para(left, first, &pf_font_body, C(PF_C_TEXT), 0, y + 58, 520, 6);
            gz_l = para(left, nl + 1, &pf_font_body, C(PF_C_TEXT_2), 0,
                y + 58 + laid_height(raw_l) + 6, 520, 6);
            pair_h = laid_height(raw_l) + 6 + laid_height(gz_l);
            if (58 + pair_h + 8 > rh) {
                rh = 58 + pair_h + 8;
            }
        } else {
            para(left, vals[i], &pf_font_body, vc, 0, y + 58, 520, 6);
        }
        y += rh;
    }
    rule(left, 0, y, 552);
    box_h = y + 12;
    if (box_h < 450) {
        box_h = 450;
    }
    /* Stay on the 800-tall screen. 217 + box ends at or above 790. */
    if (217 + box_h > 790) {
        box_h = 790 - 217;
    }
    lv_obj_set_height(left, box_h);
    priv = panel(scr, 696, 225, 488, 404);
    icon_at(priv, PF_ICON_ALERT, 28, 32, 36, C(PF_C_TEXT));
    para(priv, pf_copy_c1_priv_title, &pf_font_label, C(PF_C_TEXT), 72, 36, 380, 0);
    para(priv, pf_copy_c1_priv_body, &pf_font_meta, C(PF_C_TEXT_2), 32, 95, 424, 11);
    next = btn(scr, BTN_PRIMARY, pf_copy_c1_next, 904, 680, 280, 96);
    lv_obj_add_event_cb(next, on_press_feedback, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(next, on_next, LV_EVENT_CLICKED, NULL);
    g_hint_at_present = 0;
    g_hold_present = 1;
    view_load(scr);
    g_scr = SCR_C1;
    // # mutation-anchor: check-hint-before-present
    check_refresh_hint();
    g_hold_present = 0;
    view_present();
    // # mutation-anchor: check-hint-before-present-end
    pf_ui_screen("consent-1", NULL);
}

void pf_installer_draw_consent(const char *sha_short, const char *size_text,
    const char *gz_text, const char *fw_status, const char *question,
    const char *risk)
{
    (void)question;
    (void)risk;
    pf_installer_draw_consent1(sha_short, size_text, gz_text, fw_status);
}

void pf_installer_draw_consent2(const char *question, const char *risk)
{
    lv_obj_t *scr = scr_new();
    lv_obj_t *b;
    const char *q = (question && question[0]) ? question : pf_copy_c2_question;
    const char *r = (risk && risk[0]) ? risk : pf_copy_c2_risk;

    header(scr, pf_copy_c2_title, NULL);
    para(scr, q, &pf_font_lead, C(PF_C_TEXT), 96, 230, 1088, 13);
    para(scr, r, &pf_font_body, C(PF_C_TEXT_2), 96, 430, 1088, 11);
    b = btn(scr, BTN_SECONDARY, pf_copy_c2_install, 96, 680, 280, 96);
    lv_obj_add_event_cb(b, on_c2_pressed, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(b, on_press_feedback, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(b, on_install, LV_EVENT_CLICKED, NULL);
    b = btn(scr, BTN_SECONDARY, pf_copy_c2_notnow, 904, 680, 280, 96);
    lv_obj_add_event_cb(b, on_c2_pressed, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(b, on_press_feedback, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(b, on_notnow, LV_EVENT_CLICKED, NULL);
    g_hint_at_present = 0;
    g_hold_present = 1;
    view_load(scr);
    g_scr = SCR_C2;
    check_refresh_hint();
    g_hold_present = 0;
    view_present();
    pf_ui_screen("consent-2", NULL);
}

void pf_installer_draw_confirm(int locked)
{
    lv_obj_t *scr = scr_new();
    lv_obj_t *back;
    lv_obj_t *yes;

    /* A new confirm screen does not keep a timer aimed at the previous Yes. */
    drop_timer();
    // # mutation-anchor: confirm-lock-removed
    g_unlocked = locked ? 0 : 1;
    // # mutation-anchor: confirm-lock-removed-end
    // # mutation-anchor: draw-confirm-armed-reset
    g_yes_armed = 0;
    // # mutation-anchor: draw-confirm-armed-reset-end
    header(scr, pf_copy_confirm_title, NULL);
    {
        char body[640];
        lv_obj_t *lbl;
        g_body_variant = -1;
        g_pass_seen = 0;
        if (g_check_on) {
            confirm_text_now(body, sizeof body);
        } else {
            snprintf(body, sizeof body, "%s", pf_copy_confirm_body);
        }
        lbl = para(scr, body, &pf_font_lead, C(PF_C_TEXT), 96, 230, 1088, 13);
        g_confirm_body = lbl;
    }
    back = btn(scr, BTN_SECONDARY, pf_copy_confirm_back, 96, 680, 334, 96);
    lv_obj_add_event_cb(back, on_c2_pressed, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(back, on_press_feedback, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, NULL);
    yes = btn(scr, locked ? BTN_LOCKED : BTN_DANGER, pf_copy_confirm_yes,
        850, 680, 334, 96);
    lv_obj_add_event_cb(yes, on_yes_pressed, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(yes, on_yes_clicked, LV_EVENT_CLICKED, NULL);
    g_yes = yes;
    {
        lv_obj_t *lbl = g_confirm_body;
        view_load(scr);
        g_confirm_body = lbl;
    }
    g_scr = SCR_CONFIRM;
    pf_ui_screen("confirm", NULL);
}

static void info_screen(const char *title, const char *code, int with_icon,
    const char *body, const char *extra1, const char *extra2)
{
    lv_obj_t *scr = scr_new();
    lv_obj_t *lbl;
    int x = 96;
    int body_w;
    int y;

    header(scr, title, NULL);
    if (code) {
        chip(scr, code);
    }
    if (with_icon) {
        icon_at(scr, PF_ICON_CHECK, 32, 96, 226, C(PF_C_OK));
        x = 144;
    }
    body_w = 1184 - x;
    lbl = para(scr, body, &pf_font_lead, C(PF_C_TEXT), x, 226, body_w, 13);
    y = 226 + laid_height(lbl) + 36;
    if (extra1) {
        lbl = para(scr, extra1, &pf_font_body, C(PF_C_TEXT_2), 96, y, 1088, 11);
        y += laid_height(lbl) + 28;
    }
    if (extra2) {
        para(scr, extra2, &pf_font_body, C(PF_C_TEXT_2), 96, y, 1088, 11);
    }
    view_load(scr);
}

void pf_installer_draw_notnow(void)
{
    info_screen(pf_copy_notnow_title, NULL, 0, pf_copy_notnow_body,
        pf_copy_notnow_later, NULL);
    pf_ui_screen("notnow", NULL);
}

void pf_installer_draw_unavailable(void)
{
    info_screen(pf_copy_unavail_title, "E-20", 0, pf_copy_unavail_body,
        pf_copy_unavail_next, NULL);
    pf_ui_screen("unavailable", NULL);
}

void pf_installer_draw_done(void)
{
    info_screen(pf_copy_done_title, NULL, 1, pf_copy_done_body,
        pf_copy_done_next, pf_copy_done_keep);
    pf_ui_screen("done", NULL);
}

#ifdef PF_TARGET_FRAME
static int find_silead(char *path, size_t n)
{
    DIR *dir;
    struct dirent *de;

    dir = opendir("/dev/input");
    if (!dir) {
        return -1;
    }
    while ((de = readdir(dir)) != NULL) {
        char name[256];
        int fd;
        if (strncmp(de->d_name, "event", 5) != 0) {
            continue;
        }
        snprintf(path, n, "/dev/input/%s", de->d_name);
        fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) {
            continue;
        }
        name[0] = 0;
        if (ioctl(fd, EVIOCGNAME(sizeof name), name) >= 0 && strcmp(name, "silead_ts") == 0) {
            close(fd);
            closedir(dir);
            return 0;
        }
        close(fd);
    }
    closedir(dir);
    return -1;
}
#endif

static int status_path_ok(const char *path)
{
    if (path == NULL || path[0] != '/') {
        return 0;
    }
    if (strstr(path, "..") != NULL) {
        return 0;
    }
    if (strcmp(path, "/tmp") == 0 || strncmp(path, "/tmp/", 5) == 0) {
        return 1;
    }
    if (strcmp(path, "/run") == 0 || strncmp(path, "/run/", 5) == 0) {
        return 1;
    }
    return 0;
}

static int line_value(const char *line, const char *key, char *dst, size_t n)
{
    size_t klen = strlen(key);
    if (strncmp(line, key, klen) != 0 || line[klen] != '=') {
        return -1;
    }
    snprintf(dst, n, "%s", line + klen + 1);
    return 0;
}

static int hint_number(const char *hint, const char *prefix)
{
    const char *p;
    int num = 0;
    size_t n = strlen(prefix);
    if (strncmp(hint, prefix, n) != 0) {
        return -1;
    }
    p = hint + n;
    if (*p < '1' || *p > '9') {
        return -1;
    }
    for (; *p != 0; p++) {
        if (*p < '0' || *p > '9') {
            return -1;
        }
        num = num * 10 + (*p - '0');
        if (num > 999) {
            return -1;
        }
    }
    return num;
}

static void read_status(struct chk_snap *out)
{
    char buf[1800];
    char line[96];
    char tmp[32];
    struct stat st;
    ssize_t nread;
    size_t i;
    size_t start;
    int fd;
    int saw_v = 0;
    int saw_state = 0;
    int saw_phase = 0;
    int saw_pct = 0;
    int saw_hint = 0;
    int saw_t = 0;
    int saw_code = 0;
    long stamp = 0;
    time_t now;
    char hint_text[64];

    memset(out, 0, sizeof *out);
    out->state = CHK_NONE;
    if (!g_check_on || !status_path_ok(g_check_path)) {
        return;
    }
    fd = open(g_check_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return;
    }
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0
        || st.st_size > (off_t)(sizeof buf - 1)) {
        close(fd);
        return;
    }
    nread = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (nread <= 0) {
        return;
    }
    if (memchr(buf, '\0', (size_t)nread) != NULL) {
        return;
    }
    buf[nread] = 0;
    start = 0;
    for (i = 0; i <= (size_t)nread; i++) {
        size_t len;
        if (i < (size_t)nread && buf[i] != '\n') {
            continue;
        }
        len = i - start;
        if (len == 0) {
            start = i + 1;
            continue;
        }
        if (len >= sizeof line) {
            return;
        }
        memcpy(line, buf + start, len);
        line[len] = 0;
        if (line[len - 1] == '\r') {
            line[len - 1] = 0;
        }
        start = i + 1;
        if (line_value(line, "v", tmp, sizeof tmp) == 0) {
            if (strcmp(tmp, "1") != 0) {
                return;
            }
            saw_v = 1;
        } else if (line_value(line, "state", tmp, sizeof tmp) == 0) {
            if (strcmp(tmp, "running") == 0) {
                out->state = CHK_RUNNING;
            } else if (strcmp(tmp, "pass") == 0) {
                out->state = CHK_PASS;
            } else if (strcmp(tmp, "fail") == 0) {
                out->state = CHK_FAIL;
            } else {
                return;
            }
            saw_state = 1;
        } else if (line_value(line, "phase", tmp, sizeof tmp) == 0) {
            if (strcmp(tmp, "1") == 0) {
                out->phase = 1;
            } else if (strcmp(tmp, "2") == 0) {
                out->phase = 2;
            } else {
                return;
            }
            saw_phase = 1;
        } else if (line_value(line, "pct", tmp, sizeof tmp) == 0) {
            char *end = NULL;
            long pct = strtol(tmp, &end, 10);
            if (end == tmp || *end != 0 || pct < 0 || pct > 100) {
                return;
            }
            out->pct = (int)pct;
            saw_pct = 1;
        } else if (line_value(line, "hint", tmp, sizeof tmp) == 0) {
            if (pf_copy_check_hint_text(hint_text, sizeof hint_text, tmp) != 0) {
                return;
            }
            if (strlen(tmp) >= sizeof out->hint) {
                return;
            }
            memcpy(out->hint, tmp, strlen(tmp) + 1);
            saw_hint = 1;
        } else if (line_value(line, "t", tmp, sizeof tmp) == 0) {
            char *end = NULL;
            stamp = strtol(tmp, &end, 10);
            if (end == tmp || *end != 0 || stamp < 0) {
                return;
            }
            saw_t = 1;
        } else if (line_value(line, "code", tmp, sizeof tmp) == 0) {
            if (strcmp(tmp, "E-21") != 0 && strcmp(tmp, "E-22") != 0) {
                return;
            }
            memcpy(out->code, tmp, 5);
            saw_code = 1;
        }
    }
    if (!saw_v || !saw_state || !saw_phase || !saw_pct || !saw_hint || !saw_t) {
        memset(out, 0, sizeof *out);
        out->state = CHK_NONE;
        return;
    }
    if (out->state == CHK_FAIL && !saw_code) {
        memset(out, 0, sizeof *out);
        out->state = CHK_NONE;
        return;
    }
    if (out->state != CHK_FAIL && saw_code) {
        memset(out, 0, sizeof *out);
        out->state = CHK_NONE;
        return;
    }
    now = time(NULL);
    if (stamp > (long)now + 2 || (long)now > stamp + 5) {
        memset(out, 0, sizeof *out);
        out->state = CHK_NONE;
    }
}

static void note_pointer(void)
{
    lv_indev_t *in = NULL;
    int down = 0;
    while ((in = lv_indev_get_next(in)) != NULL) {
        if (lv_indev_get_type(in) != LV_INDEV_TYPE_POINTER) {
            continue;
        }
        if (lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED) {
            down = 1;
        }
    }
#ifndef PF_TARGET_FRAME
    if (g_host_down) {
        down = 1;
    }
#endif
    if (down != g_ptr_down) {
        g_ptr_down = down;
        g_last_ptr = lv_tick_get();
        if (g_last_ptr == 0) {
            g_last_ptr = 1;
        }
    }
}

static int pointer_recent(uint32_t window_ms)
{
    if (g_ptr_down) {
        return 1;
    }
    if (g_last_ptr == 0) {
        return 0;
    }
    return lv_tick_elaps(g_last_ptr) < window_ms;
}

static int quiet_moment(void)
{
    if (!g_honor_quiet) {
        return 1;
    }
    return !pointer_recent(800);
}

static int fail_forced(void)
{
    if (!g_fail_latched) {
        return 0;
    }
    if (!g_honor_quiet) {
        return 1;
    }
    return lv_tick_elaps(g_fail_latch_ms) >= 3000;
}

static int hint_base_x(void)
{
    if (g_scr == SCR_C2) {
        return 408;
    }
    return 96;
}

static void hint_hide(void)
{
    if (g_hint != NULL) {
        lv_obj_set_hidden(g_hint, true);
    }
    if (g_hint_icon != NULL) {
        lv_obj_set_hidden(g_hint_icon, true);
    }
}

static void check_refresh_hint(void)
{
    struct chk_snap s;
    char text[80];
    char kv[64];
    int base;
    int pass;
    int show_pct;
    int text_x;
    int text_w;

    if (!g_check_on || (g_scr != SCR_C1 && g_scr != SCR_C2)) {
        return;
    }
    read_status(&s);
    if (s.state != CHK_RUNNING && s.state != CHK_PASS) {
        if (!pointer_recent(400)) {
            hint_hide();
            g_shown_pct = -1;
            g_shown_state = CHK_NONE;
        }
        return;
    }
    if (pointer_recent(400)) {
        return;
    }
    pass = s.state == CHK_PASS;
    show_pct = pass ? 100 : s.pct;
    if (g_hint_pct_only && show_pct == g_shown_pct && s.state == g_shown_state) {
        return;
    }
    if (pass) {
        snprintf(text, sizeof text, "%s", pf_copy_check_hint_done);
    } else {
        snprintf(text, sizeof text, pf_copy_check_hint_running_fmt, s.pct);
    }
    base = hint_base_x();
    text_x = pass ? base + 40 : base;
    text_w = pass ? 280 : (g_scr == SCR_C2 ? 470 : 760);
    if (g_hint == NULL) {
        g_hint = para(lv_screen_active(), text, &pf_font_meta, C(PF_C_TEXT_2),
            text_x, 716, text_w, 0);
        lv_obj_set_clickable(g_hint, false);
    } else {
        lv_obj_set_pos(g_hint, text_x, 716);
        lv_obj_set_width(g_hint, text_w);
        lv_label_set_text(g_hint, text);
        lv_obj_set_hidden(g_hint, false);
        lv_obj_invalidate(g_hint);
    }
    if (pass) {
        if (g_hint_icon == NULL) {
            g_hint_icon = icon_at(lv_screen_active(), PF_ICON_CHECK, 28, base, 713,
                C(PF_C_OK));
        } else {
            lv_obj_set_pos(g_hint_icon, base, 713);
            lv_obj_set_hidden(g_hint_icon, false);
            lv_obj_invalidate(g_hint_icon);
        }
    } else if (g_hint_icon != NULL) {
        lv_obj_set_hidden(g_hint_icon, true);
    }
    g_shown_pct = show_pct;
    g_shown_state = s.state;
    snprintf(kv, sizeof kv, "pct=%d state=%s", show_pct, pass ? "pass" : "running");
    pf_ui_log("hint", kv, 0);
}

static int variant_of(const struct chk_snap *s, int *minutes)
{
    int n;
    *minutes = g_est_min > 0 ? g_est_min : 1;
    if (s->state == CHK_PASS) {
        return 3;
    }
    if (s->state != CHK_RUNNING) {
        return 0;
    }
    if (strncmp(s->hint, "est:", 4) == 0) {
        n = hint_number(s->hint, "est:");
        if (n > 0) {
            *minutes = n;
        }
        return 0;
    }
    if (strcmp(s->hint, "almost") == 0) {
        return 2;
    }
    n = hint_number(s->hint, "left:");
    if (n > 0) {
        *minutes = n;
    }
    return 1;
}

static void confirm_text_now(char *dst, size_t n)
{
    struct chk_snap s;
    int minutes = 1;
    int variant;
    read_status(&s);
    variant = variant_of(&s, &minutes);
    pf_copy_confirm_variant(dst, n, variant, minutes);
    g_body_variant = variant;
}

static void confirm_maybe_swap(void)
{
    struct chk_snap s;
    char body[640];
    int allow;
    if (g_scr != SCR_CONFIRM || g_confirm_body == NULL || !g_check_on) {
        return;
    }
    if (g_body_variant == 3) {
        return;
    }
    read_status(&s);
    if (s.state != CHK_PASS) {
        g_pass_seen = 0;
        return;
    }
    if (!g_pass_seen) {
        g_pass_seen = 1;
        g_pass_seen_ms = lv_tick_get();
        if (g_pass_seen_ms == 0) {
            g_pass_seen_ms = 1;
        }
    }
    allow = quiet_moment();
    if (!allow && lv_tick_elaps(g_pass_seen_ms) >= 3000) {
        allow = 1;
    }
    if (!allow) {
        return;
    }
    pf_copy_confirm_variant(body, sizeof body, 3, g_est_min > 0 ? g_est_min : 1);
    lv_label_set_text(g_confirm_body, body);
    lv_obj_invalidate(g_confirm_body);
    g_body_variant = 3;
}

static void fail_swap(void)
{
    char code[8];
    if (g_fail_code[0] == 0) {
        snprintf(g_fail_code, sizeof g_fail_code, "E-22");
    }
    snprintf(code, sizeof code, "%s", g_fail_code);
    g_next = 0;
    g_yes_armed = 0;
    g_click_armed = 0;
    pf_installer_draw_error(code, NULL, NULL, NULL);
    g_scr = SCR_ERR;
    snprintf(g_decision, sizeof g_decision, "checkfail %s", code);
}

static void try_quiet_swap(void)
{
    if (!g_fail_latched || g_decision[0] != 0) {
        return;
    }
    if (g_scr == SCR_ERR || g_scr == SCR_CHECK) {
        return;
    }
    if (!quiet_moment() && !fail_forced()) {
        return;
    }
    fail_swap();
}

static void check_poll_once(void)
{
    struct chk_snap s;
    if (!g_check_on || g_scr == SCR_ERR || g_scr == SCR_CHECK) {
        return;
    }
    note_pointer();
    read_status(&s);
    if (s.state == CHK_FAIL && !g_fail_latched) {
        g_fail_latched = 1;
        g_fail_latch_ms = lv_tick_get();
        if (g_fail_latch_ms == 0) {
            g_fail_latch_ms = 1;
        }
        snprintf(g_fail_code, sizeof g_fail_code, "%s", s.code[0] ? s.code : "E-22");
    }
    check_refresh_hint();
    confirm_maybe_swap();
}

static void check_poll_cb(lv_timer_t *t)
{
    (void)t;
    check_poll_once();
}

static void drop_poll(void)
{
    if (g_poll_timer != NULL) {
        lv_timer_delete(g_poll_timer);
        g_poll_timer = NULL;
    }
}

static uint32_t check_poll_period(void)
{
#ifdef PF_TARGET_FRAME
    // # mutation-anchor: check-poll-frame
    return 1000;
    // # mutation-anchor: check-poll-frame-end
#else
    const char *env = getenv("PF_CHECK_POLL_MS");
    char *end = NULL;
    unsigned long v;
    if (env == NULL || env[0] == 0) {
        return 1000;
    }
    errno = 0;
    v = strtoul(env, &end, 10);
    if (errno != 0 || end == env || *end != 0 || v < 10ul || v > 5000ul) {
        return 1000;
    }
    return (uint32_t)v;
#endif
}

static void yes_take(void)
{
    struct chk_snap s;
    char est[16];
    if (!g_check_on || !g_yes_reread) {
        memcpy(g_decision, "install", 8);
        return;
    }
    read_status(&s);
    if (s.state == CHK_FAIL) {
        g_fail_latched = 1;
        snprintf(g_fail_code, sizeof g_fail_code, "%s", s.code[0] ? s.code : "E-22");
        fail_swap();
        return;
    }
    if (s.state == CHK_PASS) {
        memcpy(g_decision, "install", 8);
        return;
    }
    if (s.state == CHK_RUNNING) {
        pf_installer_draw_checking(s.phase == 2 ? "2" : "1", s.pct, s.hint);
        memcpy(g_decision, "install", 8);
        return;
    }
    snprintf(est, sizeof est, "est:%d", g_est_min > 0 ? g_est_min : 1);
    pf_installer_draw_checking("1", 0, est);
    memcpy(g_decision, "install", 8);
}

static void place_right_text(lv_obj_t *label, const char *text, const lv_font_t *font,
    int right, int y)
{
    lv_point_t ts;
    int w;
    lv_text_get_size(&ts, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    w = (int)ts.x;
    if (w < 1) {
        w = 1;
    }
    lv_obj_set_width(label, w);
    lv_obj_set_pos(label, right - w, y);
}

static void check_bar(lv_obj_t *scr, int pct, int ok_green)
{
    /* Child (0, 0) is already inside the border. A further inset leaves
     * track color between the fill and the border's inner edge. */
    const int border = 2;
    const int radius = 6;
    const int tw = 1088;
    const int th = 32;
    int inner_w = tw - border * 2;
    int inner_h = th - border * 2;
    int fw;
    lv_obj_t *track = box(scr, 96, 452, tw, th);
    lv_obj_set_style_bg_color(track, lv_color_hex(C(PF_C_SURFACE_2)), 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(track, radius, 0);
    lv_obj_set_style_border_width(track, border, 0);
    lv_obj_set_style_border_color(track, lv_color_hex(C(PF_C_TEXT_3)), 0);
    lv_obj_set_style_border_side(track, LV_BORDER_SIDE_FULL, 0);
    lv_obj_set_style_clip_corner(track, true, 0);
    if (pct <= 0) {
        return;
    }
    if (pct > 100) {
        pct = 100;
    }
    fw = (pct * inner_w) / 100;
    if (fw < 8) {
        fw = 8;
    }
    if (fw > inner_w) {
        fw = inner_w;
    }
    {
        lv_obj_t *fill = box(track, 0, 0, fw, inner_h);
        lv_obj_set_style_bg_color(fill,
            lv_color_hex(C(ok_green ? PF_C_OK : PF_C_ACCENT)), 0);
        lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(fill, radius - border, 0);
    }
}

void pf_installer_draw_checking(const char *phase, int pct, const char *hint)
{
    int done = phase != NULL && strcmp(phase, "done") == 0;
    int phase2 = phase != NULL && phase[0] == '2';
    int show = pf_copy_check_show_pct(done, pct);
    char hint_text[128];
    char pct_text[16];
    char kv[96];
    lv_obj_t *scr = scr_new();
    lv_obj_t *pct_l;
    uint32_t hint_color = C(done ? PF_C_OK : PF_C_ACCENT);

    if (pf_copy_check_hint_text(hint_text, sizeof hint_text, hint) != 0) {
        snprintf(hint_text, sizeof hint_text, "%s", hint != NULL ? hint : "");
    }
    snprintf(pct_text, sizeof pct_text, "%d%%", show);
    if (done) {
        header(scr, pf_copy_check_ok_title, NULL);
        icon_at(scr, PF_ICON_CHECK, 32, 96, 226, C(PF_C_OK));
        para(scr, pf_copy_check_ok_lead, &pf_font_lead, C(PF_C_TEXT), 144, 226, 1040, 13);
    } else {
        header(scr, pf_copy_check_title, phase2 ? "Step 2 of 2" : "Step 1 of 2");
        para(scr, pf_copy_check_lead, &pf_font_lead, C(PF_C_TEXT), 96, 231, 1088, 13);
        para(scr, phase2 ? pf_copy_check_cap2 : pf_copy_check_cap1,
            &pf_font_label, C(PF_C_TEXT), 96, 403, 900, 0);
        {
            lv_obj_t *note = panel(scr, 96, 588, 1088, 188);
            icon_at(note, PF_ICON_DOTS, 28, 32, 39, C(PF_C_ACCENT));
            para(note, pf_copy_check_panel_title, &pf_font_label, C(PF_C_TEXT),
                76, 36, 960, 0);
            para(note, pf_copy_check_panel_body, &pf_font_meta, C(PF_C_TEXT_2),
                32, 100, 1024, 11);
        }
    }
    pct_l = para(scr, pct_text, &pf_font_title, done ? C(PF_C_OK) : C(PF_C_TEXT),
        900, 396, 280, 0);
    place_right_text(pct_l, pct_text, &pf_font_title, 1184, 396);
    check_bar(scr, show, done);
    para(scr, hint_text, &pf_font_action, hint_color, 96, 523, 1088, 0);
    view_load(scr);
    g_scr = SCR_CHECK;
    snprintf(kv, sizeof kv, "phase=%s pct=%d hint=%s",
        done ? "done" : (phase2 ? "2" : "1"), show,
        hint != NULL ? hint : "");
    pf_ui_screen("checking", kv);
}

int pf_installer_run_checking(const char *phase, int pct, const char *hint)
{
    if (setup_disp() != 0) {
        return 1;
    }
    pf_installer_draw_checking(phase, pct, hint);
    return 0;
}

void pf_installer_set_check_status(const char *path, unsigned long long raw_bytes,
    unsigned long long gz_bytes)
{
    g_est_min = pf_copy_check_est_minutes(raw_bytes, gz_bytes);
    if (path == NULL || !status_path_ok(path)) {
        g_check_on = 0;
        g_check_path[0] = 0;
        return;
    }
    snprintf(g_check_path, sizeof g_check_path, "%s", path);
    g_check_on = 1;
}

static int setup_disp(void)
{
    if (g_disp_ready) {
        return 0;
    }
    pf_ui_log_init();
    lv_init();
    lv_tick_set_cb(tick_cb);
#ifdef PF_TARGET_FRAME
    {
        lv_display_t *d = lv_linux_fbdev_create();
        char path[320];
        lv_indev_t *in;
        if (!d) {
            return -1;
        }
        if (lv_linux_fbdev_set_file(d, "/dev/fb0") != LV_RESULT_OK) {
            return -1;
        }
        /* Physical framebuffer is 800x1280. Rotation 270 is landscape 1280x800. */
        lv_display_set_rotation(d, LV_DISPLAY_ROTATION_270);
        if (find_silead(path, sizeof path) == 0) {
            in = lv_evdev_create(LV_INDEV_TYPE_POINTER, path);
            if (in) {
                lv_evdev_set_calibration(in, 0, 0, 639, 959);
            }
        }
    }
#else
    {
        /* Host tests use the logical landscape canvas directly. */
        static uint8_t buf[1280 * 800 * 4];
        lv_display_t *d = lv_display_create(1280, 800);
        lv_indev_t *in;
        lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
        lv_display_set_buffers(d, buf, NULL, sizeof buf, LV_DISPLAY_RENDER_MODE_FULL);
        lv_display_set_flush_cb(d, host_flush);
        in = lv_indev_create();
        lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(in, host_ptr_read);
    }
#endif
    pf_theme_set(0);
    g_disp_ready = 1;
    return 0;
}

static void copy_decision(char *decision, size_t decision_cap)
{
    size_t n;
    if (!decision || decision_cap == 0) {
        return;
    }
    n = strlen(g_decision);
    if (n >= decision_cap) {
        n = decision_cap - 1;
    }
    memcpy(decision, g_decision, n);
    decision[n] = 0;
}

int pf_installer_run_error(const char *code, const char *what, const char *why,
    const char *need)
{
    if (setup_disp() != 0) {
        return 1;
    }
    pf_installer_draw_error(code, what, why, need);
    for (;;) {
        lv_timer_handler();
        usleep(33000);
    }
}

void pf_installer_draw_install_step(const char *step)
{
    char line[160];
    char body[768];
    const char *use = pf_copy_install_body;

    if (pf_copy_install_line(step, line, sizeof line) == 0 && line[0] != '\0') {
        snprintf(body, sizeof body, "%s\n\n%s", line, pf_copy_install_body);
        use = body;
    }
    info_screen(pf_copy_install_title, NULL, 0, use, pf_copy_install_keep, NULL);
    pf_ui_screen("progress", "step=install");
}

void pf_installer_draw_install(void)
{
    pf_installer_draw_install_step("install");
}

int pf_installer_run_progress(const char *step)
{
    char line[160];

    if (step != NULL && pf_copy_install_line(step, line, sizeof line) == 0) {
        if (setup_disp() != 0) {
            return 1;
        }
        pf_installer_draw_install_step(step);
        return 0;
    }
    if (pf_copy_step_index(step) < 0) {
        return 2;
    }
    if (setup_disp() != 0) {
        return 1;
    }
    pf_installer_draw_progress(step);
    return 0;
}

int pf_installer_run_done(void)
{
    if (setup_disp() != 0) {
        return 1;
    }
    pf_installer_draw_done();
    return 0;
}

int pf_installer_run_notnow(void)
{
    if (setup_disp() != 0) {
        return 1;
    }
    pf_installer_draw_notnow();
    return 0;
}

int pf_installer_run_unavailable(void)
{
    if (setup_disp() != 0) {
        return 1;
    }
    pf_installer_draw_unavailable();
    return 0;
}

int pf_installer_run_consent(const char *sha_short, const char *size_text,
    const char *gz_text, const char *fw_status, const char *question,
    const char *risk, char *decision, size_t decision_cap)
{
    if (setup_disp() != 0) {
        return 1;
    }
    g_decision[0] = 0;
    g_next = 0;
    g_yes_armed = 0;
    g_click_armed = 0;
    g_yes = NULL;
    g_pressed_btn = NULL;
    g_fail_latched = 0;
    g_fail_code[0] = 0;
    g_ptr_down = 0;
    g_last_ptr = 0;
    g_shown_pct = -1;
    g_shown_state = CHK_NONE;
    g_pass_seen = 0;
    drop_timer();
    drop_poll();
    // # mutation-anchor: check-yes-reread
    g_yes_reread = 1;
    // # mutation-anchor: check-yes-reread-end
    // # mutation-anchor: check-honor-quiet
    g_honor_quiet = 1;
    // # mutation-anchor: check-honor-quiet-end
    // # mutation-anchor: check-hint-pct-only
    g_hint_pct_only = 1;
    // # mutation-anchor: check-hint-pct-only-end
    pf_installer_draw_consent1(sha_short, size_text, gz_text, fw_status);
    if (g_check_on) {
        g_poll_timer = lv_timer_create(check_poll_cb, check_poll_period(), NULL);
    }
    for (;;) {
        int n;
#ifndef PF_TARGET_FRAME
        if (g_pump != NULL) {
            g_pump(0);
        }
#endif
        lv_timer_handler();
#ifndef PF_TARGET_FRAME
        if (g_pump != NULL) {
            g_pump(1);
        }
#endif
        note_pointer();
        if (g_yes_reread && g_check_on && strcmp(g_decision, "install") == 0) {
            struct chk_snap s;
            read_status(&s);
            if (s.state == CHK_FAIL) {
                if (!g_fail_latched) {
                    g_fail_latched = 1;
                    g_fail_latch_ms = lv_tick_get();
                    snprintf(g_fail_code, sizeof g_fail_code, "%s",
                        s.code[0] ? s.code : "E-22");
                }
                fail_swap();
            }
        }
        if (g_decision[0]) {
            flush_press_before_build();
            copy_decision(decision, decision_cap);
            drop_timer();
            drop_poll();
            return 0;
        }
        n = g_next;
        if (n) {
            g_next = 0;
            flush_press_before_build();
            drop_timer();
            g_yes = NULL;
            if (n == VIEW_CONSENT2) {
                pf_installer_draw_consent2(question, risk);
            } else if (n == VIEW_CONFIRM) {
                pf_installer_draw_confirm(1);
                arm_confirm_timer();
            }
        }
        try_quiet_swap();
        if (g_decision[0]) {
            flush_press_before_build();
            copy_decision(decision, decision_cap);
            drop_timer();
            drop_poll();
            return 0;
        }
        usleep(33000);
    }
}

const char *pf_installer_debug_decision(void)
{
    return g_decision;
}

int pf_installer_debug_next(void)
{
    return g_next;
}

void pf_installer_debug_reset(void)
{
    g_decision[0] = 0;
    g_next = 0;
    g_click_armed = 0;
    g_yes_armed = 0;
    g_pressed_btn = NULL;
}

void pf_installer_debug_arm_confirm(void)
{
    arm_confirm_timer();
}

int pf_installer_debug_unlocked(void)
{
    return g_unlocked;
}

int pf_installer_debug_yes_armed(void)
{
    return g_yes_armed;
}

int pf_installer_debug_click_armed(void)
{
    return g_click_armed;
}

int pf_installer_debug_press_pending(void)
{
    return g_pressed_btn != NULL;
}

void pf_installer_debug_clear_decision(void)
{
    g_decision[0] = 0;
}

#ifndef PF_TARGET_FRAME
static void host_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
    (void)area;
    (void)px;
    lv_display_flush_ready(disp);
}

static void host_ptr_read(lv_indev_t *in, lv_indev_data_t *data)
{
    (void)in;
    data->point.x = g_host_x;
    data->point.y = g_host_y;
    data->state = g_host_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static int center_of_label(lv_obj_t *obj, const char *label, int *x, int *y)
{
    uint32_t i;
    uint32_t n;
    if (obj == NULL) {
        return 0;
    }
    if (lv_obj_check_type(obj, &lv_label_class)) {
        const char *text = lv_label_get_text(obj);
        if (text != NULL && strcmp(text, label) == 0) {
            lv_area_t a;
            lv_obj_t *parent = lv_obj_get_parent(obj);
            if (parent == NULL) {
                parent = obj;
            }
            lv_obj_get_coords(parent, &a);
            *x = (int)((a.x1 + a.x2) / 2);
            *y = (int)((a.y1 + a.y2) / 2);
            return 1;
        }
    }
    n = lv_obj_get_child_count(obj);
    for (i = 0; i < n; i++) {
        if (center_of_label(lv_obj_get_child(obj, (int32_t)i), label, x, y)) {
            return 1;
        }
    }
    return 0;
}

void pf_installer_set_pump(void (*fn)(int phase))
{
    g_pump = fn;
}

void pf_installer_debug_pointer(int down, int x, int y)
{
    g_host_down = down ? 1 : 0;
    g_host_x = x;
    g_host_y = y;
}

void pf_installer_debug_force_decision(const char *text)
{
    if (text == NULL) {
        g_decision[0] = 0;
        return;
    }
    snprintf(g_decision, sizeof g_decision, "%s", text);
}

int pf_installer_debug_button_center(const char *label, int *x, int *y)
{
    if (label == NULL || x == NULL || y == NULL) {
        return -1;
    }
    if (!center_of_label(lv_screen_active(), label, x, y)) {
        return -1;
    }
    return 0;
}

int pf_installer_debug_hint_at_present(void)
{
    return g_hint_at_present;
}

const char *pf_installer_debug_view(void)
{
    switch (g_scr) {
    case SCR_C1: return "consent-1";
    case SCR_C2: return "consent-2";
    case SCR_CONFIRM: return "confirm";
    case SCR_CHECK: return "checking";
    case SCR_ERR: return "error";
    default: return "other";
    }
}
#endif
#endif
