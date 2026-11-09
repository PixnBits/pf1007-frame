#include "screens.h"

#include "qr.h"

#include <stdio.h>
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

void pf_installer_consent1_text(char *buf, size_t cap, const char *sha_short,
    const char *size_text, const char *fw_status)
{
    if (buf == NULL || cap == 0) {
        return;
    }
    buf[0] = 0;
    append(buf, cap, "SCREEN consent-1\n");
    append(buf, cap, "Backup of your frame's original software complete and verified (2 passes, sha256 ");
    append(buf, cap, sha_short ? sha_short : "unknown");
    append(buf, cap, "...), size ");
    append(buf, cap, size_text ? size_text : "?");
    append(buf, cap, ", stored on this SD card (PFBACKUP).\nFIRMWARE ");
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
#include "lvgl.h"
#include "fonts.h"
#include "qr.h"

#include <unistd.h>

#ifdef PF_TARGET_FRAME
#include "src/drivers/display/fb/lv_linux_fbdev.h"
#include "src/drivers/evdev/lv_evdev.h"
#endif

static char g_decision[16];
static int g_hold_ms;
static lv_obj_t *g_hold_btn;

static void add_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
    int x, int y, int w)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0x111111), 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, w);
    lv_obj_set_pos(l, x, y);
}

static void draw_qr(lv_obj_t *parent, int ox, int oy)
{
    PfQr qr;
    int x, y, s;
    if (pf_qr_encode(&qr, (const unsigned char *)PF_INSTALL_URL,
            strlen(PF_INSTALL_URL)) != 0) {
        return;
    }
    s = 4;
    for (y = 0; y < qr.size; y++) {
        for (x = 0; x < qr.size; x++) {
            if (qr.mod[y * PF_QR_MAX + x]) {
                lv_obj_t *p = lv_obj_create(parent);
                lv_obj_set_size(p, s, s);
                lv_obj_set_pos(p, ox + x * s, oy + y * s);
                lv_obj_set_style_bg_color(p, lv_color_hex(0x000000), 0);
                lv_obj_set_style_border_width(p, 0, 0);
                lv_obj_set_style_radius(p, 0, 0);
            }
        }
    }
}

static int setup_disp(void)
{
    lv_init();
#ifdef PF_TARGET_FRAME
    {
        lv_display_t *d = lv_linux_fbdev_create();
        lv_linux_fbdev_set_file(d, "/dev/fb0");
        lv_evdev_create(LV_INDEV_TYPE_POINTER, "/dev/input/event0");
    }
#else
    {
        static uint8_t buf[320 * 240 * 4];
        lv_display_t *d = lv_display_create(320, 240);
        lv_display_set_buffers(d, buf, NULL, sizeof(buf),
            LV_DISPLAY_RENDER_MODE_DIRECT);
    }
#endif
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0xf7f4ee), 0);
    return 0;
}

void pf_installer_draw_text(const char *text)
{
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0xf7f4ee), 0);
    add_label(lv_screen_active(), text, &pf_font_body, 24, 24, 1230);
}

void pf_installer_draw_error(const char *code, const char *what, const char *why,
    const char *need)
{
    char text[4096];
    pf_installer_error_text(text, sizeof(text), code, what, why, need);
    pf_installer_draw_text(text);
    draw_qr(lv_screen_active(), 900, 900);
}

int pf_installer_run_error(const char *code, const char *what, const char *why,
    const char *need)
{
    setup_disp();
    pf_installer_draw_error(code, what, why, need);
    for (;;) {
        lv_timer_handler();
        usleep(33000);
    }
}

static void on_notnow(lv_event_t *e)
{
    (void)e;
    memcpy(g_decision, "notnow", 7);
}

static void on_install_press(lv_event_t *e)
{
    (void)e;
    g_hold_ms = 1;
}

static void on_install_release(lv_event_t *e)
{
    (void)e;
    g_hold_ms = 0;
}

void pf_installer_draw_consent(const char *sha_short, const char *size_text,
    const char *fw_status, const char *question, const char *risk)
{
    char t1[2048], t2[2048];
    lv_obj_t *next, *inst, *nn;
    pf_installer_consent1_text(t1, sizeof(t1), sha_short, size_text, fw_status);
    pf_installer_consent2_text(t2, sizeof(t2), question, risk);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0xf7f4ee), 0);
    add_label(lv_screen_active(), t1, &pf_font_body, 24, 24, 1230);
    next = lv_obj_create(lv_screen_active());
    lv_obj_set_size(next, 200, 80);
    lv_obj_set_pos(next, 40, 680);
    lv_obj_set_clickable(next, true);
    add_label(next, "Next", &pf_font_title_s, 20, 20, 160);
    /* Screen 2 overlays after Next. Tests drive decisions via env. */
    inst = lv_obj_create(lv_screen_active());
    lv_obj_set_size(inst, 240, 80);
    lv_obj_set_pos(inst, 40, 900);
    lv_obj_set_clickable(inst, true);
    add_label(inst, "Install", &pf_font_title_s, 20, 20, 200);
    nn = lv_obj_create(lv_screen_active());
    lv_obj_set_size(nn, 240, 80);
    lv_obj_set_pos(nn, 300, 900);
    lv_obj_set_clickable(nn, true);
    add_label(nn, "Not now", &pf_font_title_s, 20, 20, 200);
    lv_obj_add_event_cb(nn, on_notnow, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(inst, on_install_press, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(inst, on_install_release, LV_EVENT_RELEASED, NULL);
    (void)g_hold_btn;
    g_hold_btn = inst;
    add_label(lv_screen_active(), t2, &pf_font_body, 24, 780, 1230);
    g_decision[0] = 0;
    g_hold_ms = 0;
}

int pf_installer_run_consent(const char *sha_short, const char *size_text,
    const char *fw_status, const char *question, const char *risk,
    char *decision, size_t decision_cap)
{
    setup_disp();
    pf_installer_draw_consent(sha_short, size_text, fw_status, question, risk);
    for (;;) {
        lv_timer_handler();
        if (g_hold_ms > 0) {
            g_hold_ms += 33;
            if (g_hold_ms >= 3000) {
                memcpy(g_decision, "install", 8);
            }
        }
        if (g_decision[0]) {
            if (decision && decision_cap) {
                size_t n = strlen(g_decision);
                if (n >= decision_cap) {
                    n = decision_cap - 1;
                }
                memcpy(decision, g_decision, n);
                decision[n] = 0;
            }
            return 0;
        }
        usleep(33000);
    }
}
#endif
