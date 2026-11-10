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
    if (buf == NULL || cap == 0) {
        return;
    }
    buf[0] = 0;
    append(buf, cap, "SCREEN error\nCODE ");
    append(buf, cap, code ? code : "E-00");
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
        "URL " PF_INSTALL_URL "\n");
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

#include <stdlib.h>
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

static char g_decision[16];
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

static void view_load(lv_obj_t *scr)
{
    // # mutation-anchor: view-load-press-clear
    g_pressed_btn = NULL;
    // # mutation-anchor: view-load-press-clear-end
    // # mutation-anchor: click-armed-not-reset
    g_click_armed = 0;
    // # mutation-anchor: click-armed-not-reset-end
    drop_queued_input();
    lv_screen_load_anim(scr, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
    lv_obj_invalidate(scr);
    lv_refr_now(NULL);
    drop_queued_input();
    g_view_ms = lv_tick_get();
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

static void icon_at(lv_obj_t *parent, int id, int size, int x, int y, uint32_t color)
{
    const lv_image_dsc_t *dsc = pf_icon_dsc(id, size, -1);
    lv_obj_t *img;
    if (!dsc) {
        return;
    }
    img = lv_image_create(parent);
    lv_image_set_src(img, dsc);
    lv_obj_set_pos(img, x, y);
    lv_obj_set_style_image_recolor(img, lv_color_hex(color), 0);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_set_clickable(img, false);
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
    lv_obj_t *b = box(scr, 1080, 24, 104, 64);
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
    memcpy(g_decision, "install", 8);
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

static void qr_build(void)
{
    PfQr qr;
    int x, y, i, j;
    uint32_t dark, white;

    if (pf_qr_encode(&qr, (const unsigned char *)PF_INSTALL_URL,
            strlen(PF_INSTALL_URL)) != 0) {
        return;
    }
    dark = lv_color_to_u32(lv_color_hex(0x12181E));
    white = lv_color_to_u32(lv_color_hex(0xFFFFFF));
    for (i = 0; i < QR_PX * QR_PX; i++) {
        g_qr_px[i] = white;
    }
    for (y = 0; y < qr.size; y++) {
        for (x = 0; x < qr.size; x++) {
            if (!qr.mod[y * PF_QR_MAX + x]) {
                continue;
            }
            for (j = 0; j < QR_MOD; j++) {
                for (i = 0; i < QR_MOD; i++) {
                    int px = (QR_QUIET + x) * QR_MOD + i;
                    int py = (QR_QUIET + y) * QR_MOD + j;
                    if (px >= 0 && py >= 0 && px < QR_PX && py < QR_PX) {
                        g_qr_px[py * QR_PX + px] = dark;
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
    g_qr_ready = 1;
}

static void qr_at(lv_obj_t *scr, int x, int y)
{
    lv_obj_t *img;
    if (!g_qr_ready) {
        qr_build();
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

    (void)what;
    (void)why;
    (void)need;
    scr = scr_new();
    shown = (code && code[0]) ? code : "E-00";
    header(scr, pf_copy_error_title, NULL);
    chip(scr, shown);
    col = box(scr, 96, 220, 770, 1);
    fmt_what(body, sizeof body, code);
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
    qr_at(scr, 914, 249);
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
    view_load(scr);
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
    view_load(scr);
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
    para(scr, pf_copy_confirm_body, &pf_font_lead, C(PF_C_TEXT), 96, 230, 1088, 13);
    back = btn(scr, BTN_SECONDARY, pf_copy_confirm_back, 96, 680, 334, 96);
    lv_obj_add_event_cb(back, on_c2_pressed, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(back, on_press_feedback, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, NULL);
    yes = btn(scr, locked ? BTN_LOCKED : BTN_DANGER, pf_copy_confirm_yes,
        850, 680, 334, 96);
    lv_obj_add_event_cb(yes, on_yes_pressed, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(yes, on_yes_clicked, LV_EVENT_CLICKED, NULL);
    g_yes = yes;
    view_load(scr);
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
        /* Same pixel count as 1280x800. Physical 800x1280 plus rotation 270
         * is the logical 1280x800 canvas. */
        static uint8_t buf[1280 * 800 * 4];
        lv_display_t *d = lv_display_create(800, 1280);
        lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
        lv_display_set_buffers(d, buf, NULL, sizeof buf, LV_DISPLAY_RENDER_MODE_FULL);
        lv_display_set_rotation(d, LV_DISPLAY_ROTATION_270);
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

int pf_installer_run_progress(const char *step)
{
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
    drop_timer();
    pf_installer_draw_consent1(sha_short, size_text, gz_text, fw_status);
    for (;;) {
        int n;
        lv_timer_handler();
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
        if (g_decision[0]) {
            flush_press_before_build();
            copy_decision(decision, decision_cap);
            drop_timer();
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
#endif
