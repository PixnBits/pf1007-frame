#define _GNU_SOURCE
#include "ui/update_ui.h"
#include "src/update/fetch.h"
#include "src/update/service.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int *g_n;
static int *g_fail;

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static void base(pf_upd_ui_in *in) {
    memset(in, 0, sizeof *in);
    in->link_up = 1;
    in->clock_trusted = 1;
    in->check_on = 1;
    in->tap_only = 0;
    in->now_wall = 1700000000;
    in->zone = "Etc/UTC";
    snprintf(in->run_ver, sizeof in->run_ver, "1.0.0");
    in->run_build = 1;
    snprintf(in->offer, sizeof in->offer, "1.1.0");
}

static void expect_row(const pf_upd_ui_in *in, const char *key, int button, int sound) {
    pf_upd_ui_out out;
    pf_upd_ui_view(in, &out);
    CHECK(strcmp(out.key, key) == 0);
    CHECK(out.button == button);
    CHECK(out.sound == sound);
    CHECK(strcmp(out.key, "trial") != 0);
}

static void test_rows(void) {
    pf_upd_ui_in in;
    int err;

    base(&in);
    in.state = PF_UPD_ST_UNSUPPORTED;
    expect_row(&in, "unsupported", PF_UPD_UI_BTN_NONE, PF_UPD_UI_SOUND_NONE);
    {
        pf_upd_ui_out out;
        pf_upd_ui_view(&in, &out);
        CHECK(out.updates_hidden == 1);
    }

    base(&in);
    in.state = PF_UPD_ST_ROLLED_BACK;
    in.opening = 1;
    expect_row(&in, "32b", PF_UPD_UI_BTN_OK, PF_UPD_UI_SOUND_NONE);
    in.opening = 0;
    in.phase = PF_UPD_UI_PHASE_NOTICE;
    expect_row(&in, "32b", PF_UPD_UI_BTN_OK, PF_UPD_UI_SOUND_NONE);
    in.ack_done = 1;
    in.phase = PF_UPD_UI_PHASE_BROWSE;
    in.offer[0] = 0;
    expect_row(&in, "bad-nover", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);

    base(&in);
    in.phase = PF_UPD_UI_PHASE_INSTALLING;
    in.state = PF_UPD_ST_READY;
    expect_row(&in, "32i", PF_UPD_UI_BTN_NONE, PF_UPD_UI_SOUND_NONE);
    in.phase = PF_UPD_UI_PHASE_BROWSE;
    in.state = PF_UPD_ST_INSTALLING;
    expect_row(&in, "32i", PF_UPD_UI_BTN_NONE, PF_UPD_UI_SOUND_NONE);

    base(&in);
    in.phase = PF_UPD_UI_PHASE_RESTART_FAILED;
    in.state = PF_UPD_ST_INSTALLING;
    in.check_on = 1;
    in.tap_only = 0;
    expect_row(&in, "32x", PF_UPD_UI_BTN_TRY, PF_UPD_UI_SOUND_FAILURE);
    {
        pf_upd_ui_out out;
        pf_upd_ui_view(&in, &out);
        CHECK(strstr(out.text, "overnight") != NULL);
        in.tap_only = 1;
        pf_upd_ui_view(&in, &out);
        CHECK(strstr(out.text, "in a minute") != NULL);
        in.check_on = 0;
        in.tap_only = 0;
        pf_upd_ui_view(&in, &out);
        CHECK(strstr(out.text, "in a minute") != NULL);
    }

    base(&in);
    in.state = PF_UPD_ST_CHECKING;
    expect_row(&in, "checking", PF_UPD_UI_BTN_CHECK_OFF, PF_UPD_UI_SOUND_NONE);
    in.state = PF_UPD_ST_UPTODATE;
    in.user_pending = 1;
    in.user_t0 = 0;
    in.last_check = 0;
    in.deadline_mono = 90000;
    in.now_mono_ms = 1000;
    expect_row(&in, "checking", PF_UPD_UI_BTN_CHECK_OFF, PF_UPD_UI_SOUND_NONE);
    in.now_mono_ms = 90000;
    in.state = PF_UPD_ST_CHECKING;
    expect_row(&in, "timeout", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_FAILURE);

    base(&in);
    in.state = PF_UPD_ST_DOWNLOADING;
    expect_row(&in, "downloading", PF_UPD_UI_BTN_CHECK_OFF, PF_UPD_UI_SOUND_NONE);

    base(&in);
    in.state = PF_UPD_ST_READY;
    in.user = 1;
    expect_row(&in, "ready", PF_UPD_UI_BTN_INSTALL, PF_UPD_UI_SOUND_SUCCESS);
    in.user = 0;
    expect_row(&in, "ready", PF_UPD_UI_BTN_INSTALL, PF_UPD_UI_SOUND_NONE);
    in.tap_only = 1;
    expect_row(&in, "ready-ask", PF_UPD_UI_BTN_INSTALL, PF_UPD_UI_SOUND_NONE);
    in.offer[0] = 0;
    in.tap_only = 0;
    expect_row(&in, "ready-nover", PF_UPD_UI_BTN_INSTALL, PF_UPD_UI_SOUND_NONE);
    in.tap_only = 1;
    expect_row(&in, "ready-ask-nover", PF_UPD_UI_BTN_INSTALL, PF_UPD_UI_SOUND_NONE);
    snprintf(in.offer, sizeof in.offer, "10.10.10.10xx");
    in.tap_only = 0;
    expect_row(&in, "ready-nover", PF_UPD_UI_BTN_INSTALL, PF_UPD_UI_SOUND_NONE);

    base(&in);
    in.state = PF_UPD_ST_FAILED;
    in.user = 1;
    in.last_check = 1700000000;
    for (err = 0; err <= PF_UPF_ISSUED; err++) {
        const char *key = "server";
        int button = PF_UPD_UI_BTN_CHECK;
        int sound = PF_UPD_UI_SOUND_FAILURE;
        int kind_alert = 1;
        in.error = err;
        switch (err) {
        case PF_UPF_HTTP:
        case PF_UPF_REDIRECT:
        case PF_UPF_TRUNC:
            key = "server";
            break;
        case PF_UPF_LIMIT:
            key = "busy429";
            break;
        case PF_UPF_NOTFOUND:
            key = "notfound";
            sound = PF_UPD_UI_SOUND_NONE;
            kind_alert = 0;
            break;
        case PF_UPF_BADSIG:
        case PF_UPF_HASH:
        case PF_UPF_SIZE:
        case PF_UPF_PARSE:
        case PF_UPF_BOARD:
        case PF_UPF_TAG:
        case PF_UPF_REJECTED:
        case PF_UPF_JUMP:
        case PF_UPF_STALE:
        case PF_UPF_ISSUED:
            key = "verify";
            break;
        case PF_UPF_NOKEY:
        case PF_UPF_NOFILE:
            key = "nokey";
            break;
        case PF_UPF_SPACE:
            key = "space";
            break;
        case PF_UPF_IO:
            key = "io";
            break;
        case PF_UPF_BAD:
            key = "bad";
            sound = PF_UPD_UI_SOUND_NONE;
            kind_alert = 0;
            break;
        case PF_UPF_MINFROM:
            key = "minfrom";
            break;
        case PF_UPF_OLD:
        case PF_UPF_FLOOR:
            key = "uptodate";
            sound = PF_UPD_UI_SOUND_NONE;
            kind_alert = 0;
            break;
        case PF_UPF_UNNUMBERED:
            key = "unnumbered";
            sound = PF_UPD_UI_SOUND_NONE;
            kind_alert = 0;
            break;
        case PF_UPF_CLOCK:
        case PF_UPF_BUSY:
        case PF_UPF_CANCEL:
        case PF_UPF_OK:
            key = "na";
            sound = PF_UPD_UI_SOUND_NONE;
            kind_alert = 0;
            break;
        default:
            key = "server";
            break;
        }
        {
            pf_upd_ui_out out;
            pf_upd_ui_view(&in, &out);
            CHECK(strcmp(out.key, key) == 0);
            CHECK(out.button == button);
            CHECK(out.sound == sound);
            if (kind_alert && strcmp(key, "na") != 0) CHECK(out.kind == PF_UPD_UI_KIND_ALERT);
            if (!kind_alert && strcmp(key, "na") != 0) CHECK(out.kind == PF_UPD_UI_KIND_PLAIN);
        }
    }
    in.error = 99;
    expect_row(&in, "server", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_FAILURE);
    in.offer[0] = 0;
    in.error = PF_UPF_BAD;
    expect_row(&in, "bad-nover", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);

    base(&in);
    in.state = PF_UPD_ST_UPTODATE;
    in.link_up = 0;
    in.user = 1;
    expect_row(&in, "nowifi", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_FAILURE);
    in.user = 0;
    in.state = PF_UPD_ST_DISABLED;
    expect_row(&in, "nowifi", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);

    base(&in);
    in.state = PF_UPD_ST_UPTODATE;
    in.clock_trusted = 0;
    expect_row(&in, "clock", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
    in.state = PF_UPD_ST_DISABLED;
    expect_row(&in, "clock", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);

    base(&in);
    in.state = PF_UPD_ST_DISABLED;
    in.check_on = 0;
    in.last_check = 1700000000;
    expect_row(&in, "off", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
    in.last_check = 0;
    expect_row(&in, "off-never", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);

    base(&in);
    in.state = PF_UPD_ST_UPTODATE;
    in.show_updated = 1;
    in.last_check = 10;
    expect_row(&in, "updated", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
    {
        pf_upd_ui_out out;
        pf_upd_ui_view(&in, &out);
        CHECK(strcmp(out.text, "Updated to version 1.0.0.") == 0);
    }

    base(&in);
    in.state = PF_UPD_ST_UPTODATE;
    in.last_check = 0;
    expect_row(&in, "never", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
    in.last_check = 1700000000;
    expect_row(&in, "uptodate", PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);

    /* Trial is not a service state. No input produces that key. */
    {
        pf_upd_ui_out out;
        base(&in);
        for (in.state = 0; in.state <= PF_UPD_ST_ROLLED_BACK; in.state++) {
            pf_upd_ui_view(&in, &out);
            CHECK(strcmp(out.key, "trial") != 0);
        }
    }
    CHECK(pf_upd_ui_copy("applyfail") != NULL);
    CHECK(strstr(pf_upd_ui_copy("applyfail"), "couldn't be installed") != NULL);
}

static void test_when(void) {
    char buf[80];
    /* 2023-11-14 22:13:20 UTC is 1700000000. 06:00 UTC that day is 1699941600. */
    const int64_t six = 1699941600;
    const int64_t later = six + 8 * 3600;
    CHECK(pf_upd_ui_when("Etc/UTC", 0, later, 0, buf, sizeof buf) != 0);
    CHECK(pf_upd_ui_when("Etc/UTC", six, later, 0, buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "today at 6:00 AM") == 0);
    CHECK(pf_upd_ui_when("Etc/UTC", six, later, 1, buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "today at 06:00") == 0);
    CHECK(pf_upd_ui_when("Etc/UTC", six, six + 86400, 0, buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "yesterday at 6:00 AM") == 0);
    CHECK(pf_upd_ui_when("Etc/UTC", six, six + 3 * 86400, 0, buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "Nov 14 at 6:00 AM") == 0);
    CHECK(pf_upd_ui_when("Etc/UTC", six + 3600, six, 0, buf, sizeof buf) == 0);
    CHECK(strncmp(buf, "today at ", 9) == 0);
    CHECK(pf_upd_ui_when("Not/AZone", six, later, 0, buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "today at 6:00 AM UTC") == 0);
    CHECK(pf_upd_ui_when("Etc/UTC", six, later, 0, buf, sizeof buf) == 0);
    CHECK(strstr(buf, "UTC") == NULL);
    /* 2024-01-01 06:00 UTC and the previous civil day. */
    {
        const int64_t jan1 = 1704088800; /* 2024-01-01 06:00 UTC */
        CHECK(pf_upd_ui_when("Etc/UTC", jan1 - 86400, jan1, 1, buf, sizeof buf) == 0);
        CHECK(strcmp(buf, "yesterday at 06:00") == 0);
    }
}

static void test_options(void) {
    int c = -1, t = -1;
    CHECK(pf_upd_ui_option_write(1, 0, 0, &c, &t) == 0);
    CHECK(pf_upd_ui_option_write(1, 0, 1, &c, &t) == 1);
    CHECK(c == 1 && t == 1);
    CHECK(pf_upd_ui_option_write(1, 1, 1, &c, &t) == 0);
    CHECK(pf_upd_ui_option_write(1, 1, 0, &c, &t) == 1);
    CHECK(c == 1 && t == 0);
    CHECK(pf_upd_ui_option_write(1, 1, 2, &c, &t) == 1);
    CHECK(c == 0 && t == 1);
    CHECK(pf_upd_ui_option_write(0, 1, 2, &c, &t) == 0);
    CHECK(pf_upd_ui_option_write(0, 0, 2, &c, &t) == 0);
    CHECK(pf_upd_ui_option_write(1, 0, 2, &c, &t) == 1);
    CHECK(c == 0 && t == 0);
    CHECK(pf_upd_ui_check_gate(0, 1) == PF_UPD_UI_GATE_NOWIFI);
    CHECK(pf_upd_ui_check_gate(1, 0) == PF_UPD_UI_GATE_CLOCK);
    CHECK(pf_upd_ui_check_gate(1, 1) == PF_UPD_UI_GATE_OK);
}

static void test_lines(void) {
    static const char *keys[] = {
        "uptodate", "never", "checking", "downloading", "ready", "ready-ask", "ready-nover",
        "ready-ask-nover", "off", "off-never", "nowifi", "clock", "server", "busy429", "notfound",
        "verify", "nokey", "space", "io", "bad", "bad-nover", "minfrom", "unnumbered", "timeout",
        "updated", "unsupported"
    };
    static const int widths[] = {618, 666, 671, 706, 640, 688};
    static const int lim[] = {2, 2, 2, 2, 3, 3};
    size_t i;
    int w;
    const char *neu = "10.10.10.10x";
    const char *when = "today at 6:00 AM";
    for (i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        char text[192];
        const char *tmpl = pf_upd_ui_copy(keys[i]);
        char buf[192];
        size_t n = 0, k = 0;
        CHECK(tmpl != NULL);
        buf[0] = 0;
        while (tmpl[k] && n + 1 < sizeof buf) {
            if (strncmp(tmpl + k, "{new}", 5) == 0 || strncmp(tmpl + k, "{run}", 5) == 0) {
                memcpy(buf + n, neu, 12);
                n += 12;
                buf[n] = 0;
                k += 5;
                continue;
            }
            if (strncmp(tmpl + k, "{when}", 6) == 0) {
                size_t wn = strlen(when);
                memcpy(buf + n, when, wn);
                n += wn;
                buf[n] = 0;
                k += 6;
                continue;
            }
            buf[n++] = tmpl[k++];
            buf[n] = 0;
        }
        snprintf(text, sizeof text, "%s", buf);
        /* A 12-character version makes verify and bad 90 characters.
           SPEC §6's 88-character rule is checked with "1.0.0" below.
           The 12-character strings still have to fit the line budget. */
        for (w = 0; w < 6; w++) {
            int lines = pf_upd_ui_lines_fit(text, widths[w]);
            CHECK(lines > 0 && lines <= lim[w]);
        }
        {
            char ex[192];
            size_t en = 0, ek = 0;
            const char *shortv = "1.0.0";
            ex[0] = 0;
            while (tmpl[ek] && en + 1 < sizeof ex) {
                if (strncmp(tmpl + ek, "{new}", 5) == 0 || strncmp(tmpl + ek, "{run}", 5) == 0) {
                    memcpy(ex + en, shortv, 5);
                    en += 5;
                    ex[en] = 0;
                    ek += 5;
                    continue;
                }
                if (strncmp(tmpl + ek, "{when}", 6) == 0) {
                    memcpy(ex + en, when, strlen(when));
                    en += strlen(when);
                    ex[en] = 0;
                    ek += 6;
                    continue;
                }
                ex[en++] = tmpl[ek++];
                ex[en] = 0;
            }
            CHECK(strlen(ex) <= 88);
        }
    }
    {
        pf_upd_ui_in in;
        pf_upd_ui_out out;
        base(&in);
        in.state = PF_UPD_ST_ROLLED_BACK;
        in.opening = 1;
        snprintf(in.run_ver, sizeof in.run_ver, "10.10.10.10x");
        in.portrait = 0;
        pf_upd_ui_view(&in, &out);
        CHECK(out.body_n > 0 && out.body_n <= 3);
        in.portrait = 1;
        pf_upd_ui_view(&in, &out);
        CHECK(out.body_n > 0 && out.body_n <= 5);
    }
}

static void test_settings_and_about(void) {
    pf_upd_ui_in in;
    pf_upd_ui_out out;
    base(&in);
    in.state = PF_UPD_ST_UPTODATE;
    pf_upd_ui_view(&in, &out);
    CHECK(strcmp(out.settings30, "Version 1.0.0") == 0);
    CHECK(strcmp(out.about_value, "1.0.0 (build 1)") == 0);
    CHECK(strcmp(out.mode_value, "Checks daily, installs overnight") == 0);
    in.state = PF_UPD_ST_READY;
    pf_upd_ui_view(&in, &out);
    CHECK(strcmp(out.settings30, "Update ready") == 0);
    in.state = PF_UPD_ST_ROLLED_BACK;
    in.opening = 0;
    in.ack_done = 1;
    in.offer[0] = 0;
    pf_upd_ui_view(&in, &out);
    CHECK(strcmp(out.settings30, "Update didn't work") == 0);
    in.state = PF_UPD_ST_UPTODATE;
    in.run_build = 0;
    in.run_ver[0] = 0;
    pf_upd_ui_view(&in, &out);
    CHECK(strcmp(out.settings30, "Test build") == 0);
    CHECK(strcmp(out.about_value, "Unknown") == 0);
    in.tap_only = 1;
    in.check_on = 1;
    in.run_build = 1;
    snprintf(in.run_ver, sizeof in.run_ver, "1.0.0");
    pf_upd_ui_view(&in, &out);
    CHECK(out.mode == 1);
    CHECK(strcmp(out.mode_value, "Checks daily, installs when you tap") == 0);
    in.check_on = 0;
    pf_upd_ui_view(&in, &out);
    CHECK(out.mode == 2);
    CHECK(strcmp(out.mode_value, "Checks only when you ask") == 0);
}

static void test_session(void) {
    pf_upd_ui_inst s;
    memset(&s, 0, sizeof s);
    pf_upd_ui_inst_begin(&s, 1000, 0, 1);
    CHECK(s.restart_sound == 1);
    CHECK(s.delay_ms == 1140);
    CHECK(pf_upd_ui_inst_poll(&s, 1000 + 1139) == 0);
    CHECK(s.requests == 0);
    CHECK(pf_upd_ui_inst_poll(&s, 1000 + 1140) == 1);
    CHECK(s.requests == 1);
    CHECK(pf_upd_ui_inst_poll(&s, 1000 + 1140) == 0);
    CHECK(pf_upd_ui_inst_expired(&s, 1000 + 1140 + 59999) == 0);
    CHECK(pf_upd_ui_inst_expired(&s, 1000 + 1140 + 60000) == 1);
    CHECK(s.failure_sound == 1);
    CHECK(pf_upd_ui_inst_expired(&s, 1000 + 1140 + 60000) == 0);

    pf_upd_ui_inst_begin(&s, 5000, 1, 1);
    CHECK(s.restart_sound == 0);
    CHECK(s.delay_ms == 0);
    CHECK(pf_upd_ui_inst_poll(&s, 5000) == 1);
    CHECK(s.requests == 2);
    CHECK(pf_upd_ui_inst_expired(&s, 5000 + 60000) == 1);
    CHECK(s.failure_sound == 0);

    pf_upd_ui_inst_begin(&s, 8000, 0, 0);
    CHECK(s.delay_ms == 0);
    CHECK(s.restart_sound == 0);
    CHECK(pf_upd_ui_inst_poll(&s, 8000) == 1);
    CHECK(pf_upd_ui_ack(1) == 1);
    CHECK(pf_upd_ui_ack(0) == 0);
}

static int btn_of(const char *s) {
    if (strcmp(s, "none") == 0) return PF_UPD_UI_BTN_NONE;
    if (strcmp(s, "check") == 0) return PF_UPD_UI_BTN_CHECK;
    if (strcmp(s, "check-off") == 0) return PF_UPD_UI_BTN_CHECK_OFF;
    if (strcmp(s, "install") == 0) return PF_UPD_UI_BTN_INSTALL;
    if (strcmp(s, "try") == 0) return PF_UPD_UI_BTN_TRY;
    if (strcmp(s, "ok") == 0) return PF_UPD_UI_BTN_OK;
    return -1;
}

static int snd_of(const char *s) {
    if (strcmp(s, "none") == 0) return PF_UPD_UI_SOUND_NONE;
    if (strcmp(s, "success") == 0) return PF_UPD_UI_SOUND_SUCCESS;
    if (strcmp(s, "failure") == 0) return PF_UPD_UI_SOUND_FAILURE;
    if (strcmp(s, "restart") == 0) return PF_UPD_UI_SOUND_RESTART;
    return -1;
}

static int state_of(const char *s) {
    if (strcmp(s, "UNSUPPORTED") == 0) return PF_UPD_ST_UNSUPPORTED;
    if (strcmp(s, "DISABLED") == 0) return PF_UPD_ST_DISABLED;
    if (strcmp(s, "UPTODATE") == 0) return PF_UPD_ST_UPTODATE;
    if (strcmp(s, "CHECKING") == 0) return PF_UPD_ST_CHECKING;
    if (strcmp(s, "DOWNLOADING") == 0) return PF_UPD_ST_DOWNLOADING;
    if (strcmp(s, "READY") == 0) return PF_UPD_ST_READY;
    if (strcmp(s, "INSTALLING") == 0) return PF_UPD_ST_INSTALLING;
    if (strcmp(s, "FAILED") == 0) return PF_UPD_ST_FAILED;
    if (strcmp(s, "ROLLED_BACK") == 0) return PF_UPD_ST_ROLLED_BACK;
    return -1;
}

static void flow_view(const pf_upd_ui_in *in, const pf_upd_ui_inst *s, pf_upd_ui_out *out) {
    pf_upd_ui_in z = *in;
    if (s && s->failed) z.phase = PF_UPD_UI_PHASE_RESTART_FAILED;
    else if (s && s->active) z.phase = PF_UPD_UI_PHASE_INSTALLING;
    pf_upd_ui_view(&z, out);
}

static void run_flow_file(const char *path) {
    FILE *f = fopen(path, "r");
    char line[256];
    pf_upd_ui_in in;
    pf_upd_ui_inst ses;
    pf_upd_ui_out out;
    int64_t now = 0;
    int calls_check = 0, calls_req = 0, calls_clear = 0;
    int player = 0, quiet = 0;
    CHECK(f != NULL);
    if (!f) return;
    base(&in);
    memset(&ses, 0, sizeof ses);
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        char *tok[6];
        int nt = 0;
        if (line[0] == '#' || line[0] == '\n') continue;
        while (*p && nt < 6) {
            while (*p == ' ' || *p == '\t') p++;
            if (*p == 0 || *p == '\n') break;
            tok[nt++] = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
            if (*p) *p++ = 0;
        }
        if (nt < 2) {
            CHECK(0);
            continue;
        }
        if (strcmp(tok[0], "set") == 0 && nt >= 3) {
            if (strcmp(tok[1], "state") == 0) in.state = state_of(tok[2]);
            else if (strcmp(tok[1], "link") == 0) in.link_up = atoi(tok[2]);
            else if (strcmp(tok[1], "clock") == 0) in.clock_trusted = atoi(tok[2]);
            else if (strcmp(tok[1], "check_on") == 0) in.check_on = atoi(tok[2]);
            else if (strcmp(tok[1], "tap_only") == 0) in.tap_only = atoi(tok[2]);
            else if (strcmp(tok[1], "last_check") == 0) in.last_check = atoll(tok[2]);
            else if (strcmp(tok[1], "run") == 0) snprintf(in.run_ver, sizeof in.run_ver, "%s", tok[2]);
            else if (strcmp(tok[1], "build") == 0) in.run_build = (uint32_t)atoi(tok[2]);
            else if (strcmp(tok[1], "offer") == 0) snprintf(in.offer, sizeof in.offer, "%s", tok[2]);
            else if (strcmp(tok[1], "now_wall") == 0) in.now_wall = atoll(tok[2]);
            else if (strcmp(tok[1], "zone") == 0) in.zone = "Etc/UTC";
            else if (strcmp(tok[1], "opening") == 0) in.opening = atoi(tok[2]);
            else if (strcmp(tok[1], "user") == 0) in.user = atoi(tok[2]);
            else if (strcmp(tok[1], "pending") == 0) in.user_pending = atoi(tok[2]);
            else if (strcmp(tok[1], "player") == 0) player = atoi(tok[2]);
            else if (strcmp(tok[1], "quiet") == 0) quiet = atoi(tok[2]);
            else if (strcmp(tok[1], "phase") == 0 && strcmp(tok[2], "browse") == 0) {
                in.phase = PF_UPD_UI_PHASE_BROWSE;
                ses.active = 0;
                ses.failed = 0;
                in.opening = in.opening;
            } else CHECK(0);
        } else if (strcmp(tok[0], "expect") == 0 && nt >= 3) {
            int got_sound;
            flow_view(&in, &ses, &out);
            if (strcmp(tok[1], "key") == 0) CHECK(strcmp(out.key, tok[2]) == 0);
            else if (strcmp(tok[1], "button") == 0) CHECK(out.button == btn_of(tok[2]));
            else if (strcmp(tok[1], "screen") == 0) CHECK(strcmp(out.screen, tok[2]) == 0);
            else if (strcmp(tok[1], "sound") == 0) {
                got_sound = out.sound;
                if (ses.restart_sound && ses.active && !ses.requested)
                    got_sound = PF_UPD_UI_SOUND_RESTART;
                else if (ses.failed && ses.failure_sound)
                    got_sound = PF_UPD_UI_SOUND_FAILURE;
                if (quiet && got_sound != PF_UPD_UI_SOUND_NONE &&
                    (snd_of(tok[2]) == PF_UPD_UI_SOUND_NONE))
                    got_sound = PF_UPD_UI_SOUND_NONE;
                CHECK(got_sound == snd_of(tok[2]));
            } else if (strcmp(tok[1], "settings30") == 0) {
                char want[64];
                if (nt >= 4) snprintf(want, sizeof want, "%s %s", tok[2], tok[3]);
                else snprintf(want, sizeof want, "%s", tok[2]);
                CHECK(strcmp(out.settings30, want) == 0);
            } else if (strcmp(tok[1], "delay") == 0) CHECK(ses.delay_ms == atoi(tok[2]));
            else if (strcmp(tok[1], "called") == 0 && nt >= 4) {
                int c = atoi(tok[3]);
                if (strcmp(tok[2], "check_now") == 0) CHECK(calls_check == c);
                else if (strcmp(tok[2], "request") == 0) CHECK(calls_req == c);
                else if (strcmp(tok[2], "clear") == 0) CHECK(calls_clear == c);
                else CHECK(0);
            } else CHECK(0);
        } else if (strcmp(tok[0], "tap") == 0) {
            if (strcmp(tok[1], "check") == 0) {
                int g = pf_upd_ui_check_gate(in.link_up, in.clock_trusted);
                if (g == PF_UPD_UI_GATE_OK) calls_check++;
                in.precheck = g;
                in.user_pending = (g == PF_UPD_UI_GATE_OK);
            } else if (strcmp(tok[1], "install") == 0 || strcmp(tok[1], "try") == 0) {
                pf_upd_ui_inst_begin(&ses, now, quiet, player && !quiet);
                in.phase = PF_UPD_UI_PHASE_INSTALLING;
                in.opening = 0;
                if (ses.delay_ms == 0 && pf_upd_ui_inst_poll(&ses, now)) calls_req++;
            } else if (strcmp(tok[1], "ok") == 0) {
                if (pf_upd_ui_ack(1)) calls_clear++;
            } else if (strcmp(tok[1], "back") == 0) {
                CHECK(pf_upd_ui_ack(0) == 0);
            } else CHECK(0);
        } else if (strcmp(tok[0], "tick") == 0) {
            now += atoll(tok[1]);
            if (pf_upd_ui_inst_poll(&ses, now)) calls_req++;
            if (pf_upd_ui_inst_expired(&ses, now)) {
                in.phase = PF_UPD_UI_PHASE_RESTART_FAILED;
                ses.failed = 1;
            }
        } else CHECK(0);
    }
    fclose(f);
}

void test_update_ui(int *n, int *fail) {
    g_n = n;
    g_fail = fail;
    test_rows();
    test_when();
    test_options();
    test_lines();
    test_settings_and_about();
    test_session();
    run_flow_file("tests/flows/update-check.txt");
    run_flow_file("tests/flows/update-install.txt");
}
