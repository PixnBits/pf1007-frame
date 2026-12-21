#include "update_ui.h"

#include "clock_fmt.h"
#include "zone.h"
#include "src/update/fetch.h"
#include "src/update/service.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

/* Source Sans meta 32 px advances, pixels. SPEC §6's 13.7 average is wider
   than this face, so a 12-character version still fits the line budget. */
enum {
    W_L_ICON = 618,
    W_L_PLAIN = 666,
    W_L_INSTALL = 671,
    W_L_DISABLED = 706,
    W_P_ICON = 640,
    W_P_PLAIN = 688
};

static const char *k_mon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                               "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

static const struct {
    const char *key;
    const char *text;
} k_copy[] = {
    {"uptodate", "Up to date. Last checked {when}."},
    {"never", "Not checked yet."},
    {"checking", "Checking for updates"},
    {"downloading", "Downloading an update. You can keep using the frame."},
    {"ready", "Version {new} is ready. It installs overnight, or now if you tap Install."},
    {"ready-ask", "Version {new} is ready. It installs when you tap Install."},
    {"ready-nover", "An update is ready. It installs overnight, or now if you tap Install."},
    {"ready-ask-nover", "An update is ready. It installs when you tap Install."},
    {"off", "Automatic updates are off. Last checked {when}."},
    {"off-never", "Automatic updates are off. Not checked yet."},
    {"nowifi", "No Wi-Fi connection. Connect to Wi-Fi to check for updates."},
    {"clock", "Waiting for the clock to be set. The frame checks once it knows the time."},
    {"server", "Couldn't reach the update server. The frame tries again later."},
    {"busy429", "The update server is busy. The frame tries again later."},
    {"notfound", "No updates have been published yet."},
    {"verify", "This update couldn't be verified, so it wasn't installed. The frame stays on {run}."},
    {"nokey", "This frame can't verify updates. A recovery card fixes this."},
    {"space", "Not enough free space for this update. The frame tries again later."},
    {"io", "Couldn't save the update. The frame tries again later."},
    {"bad", "Version {new} is skipped because it didn't work here. A fixed version will install."},
    {"bad-nover", "The newest version is skipped because it didn't work here. A fixed version will install."},
    {"minfrom", "This update can't install on {run}. A recovery card can update the frame."},
    {"unnumbered", "This test build doesn't take updates."},
    {"timeout", "Couldn't check right now. The frame tries again later."},
    {"applyfail", "The update couldn't be installed. The frame stays on {run} and tries again later."},
    {"updated", "Updated to version {run}."},
    {"trial", "Finishing the update. This takes a few minutes."},
    {"unsupported", "Updates work once the frame runs from its own storage, not from an SD card."},
};

const char *pf_upd_ui_copy(const char *key) {
    size_t i;
    if (!key) return NULL;
    for (i = 0; i < sizeof k_copy / sizeof k_copy[0]; i++) {
        if (strcmp(k_copy[i].key, key) == 0) return k_copy[i].text;
    }
    return NULL;
}

static int leap(int y) { return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0); }

static void prev_civil(int *y, int *m, int *d) {
    static const int md[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int dim;
    if (*d > 1) {
        (*d)--;
        return;
    }
    if (*m > 1) {
        (*m)--;
        dim = md[*m];
        if (*m == 2 && leap(*y)) dim = 29;
        *d = dim;
        return;
    }
    (*y)--;
    *m = 12;
    *d = 31;
}

int pf_upd_ui_when(const char *zone, int64_t last, int64_t now, int format_24, char *buf, size_t n) {
    struct tm lt, nt;
    int utc_l = 0, utc_n = 0;
    int y, m, d;
    char hm[24];
    const char *day;
    const char *suffix;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    if (last <= 0) return -1;
    if (pf_zone_local(zone, (time_t)last, &lt, &utc_l) != 0) return -1;
    if (now < 0) now = 0;
    if (pf_zone_local(zone, (time_t)now, &nt, &utc_n) != 0) return -1;
    pf_clock_fmt(lt.tm_hour, lt.tm_min, format_24, hm, sizeof hm);
    suffix = utc_l ? " UTC" : "";
    y = nt.tm_year + 1900;
    m = nt.tm_mon + 1;
    d = nt.tm_mday;
    if (last > now) {
        day = "today";
    } else if (lt.tm_year == nt.tm_year && lt.tm_mon == nt.tm_mon && lt.tm_mday == nt.tm_mday) {
        day = "today";
    } else {
        prev_civil(&y, &m, &d);
        if (lt.tm_year + 1900 == y && lt.tm_mon + 1 == m && lt.tm_mday == d)
            day = "yesterday";
        else {
            if (lt.tm_mon < 0 || lt.tm_mon > 11) return -1;
            snprintf(buf, n, "%s %d at %s%s", k_mon[lt.tm_mon], lt.tm_mday, hm, suffix);
            return 0;
        }
    }
    snprintf(buf, n, "%s at %s%s", day, hm, suffix);
    return 0;
}

static void put_tok(char *dst, size_t n, size_t *used, const char *s) {
    size_t k;
    if (!s) s = "";
    k = strlen(s);
    if (*used >= n) return;
    if (k >= n - *used) k = n - *used - 1;
    memcpy(dst + *used, s, k);
    *used += k;
    dst[*used] = 0;
}

static void fill_tmpl(char *dst, size_t n, const char *tmpl, const char *neu, const char *run,
                      const char *when) {
    size_t i = 0, used = 0;
    if (!dst || n == 0) return;
    dst[0] = 0;
    if (!tmpl) return;
    while (tmpl[i] && used + 1 < n) {
        if (tmpl[i] == '{') {
            if (strncmp(tmpl + i, "{new}", 5) == 0) {
                put_tok(dst, n, &used, neu);
                i += 5;
                continue;
            }
            if (strncmp(tmpl + i, "{run}", 5) == 0) {
                put_tok(dst, n, &used, run);
                i += 5;
                continue;
            }
            if (strncmp(tmpl + i, "{when}", 6) == 0) {
                put_tok(dst, n, &used, when);
                i += 6;
                continue;
            }
        }
        dst[used++] = tmpl[i++];
        dst[used] = 0;
    }
}

/* ASCII 32..126 advances from ui/fonts/pf_font_meta.c (adv_w rounded to px). */
static const uint8_t k_adv[95] = {
    6,  9,  14, 16, 16, 26, 20, 8,  10, 10, 13, 16, 8,  10, 8,  11,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 8,  8,  16, 16, 16, 14,
    27, 17, 19, 18, 20, 17, 16, 20, 21, 8,  15, 19, 16, 23, 21, 21,
    18, 21, 18, 17, 17, 21, 17, 25, 16, 15, 17, 10, 11, 10, 16, 16,
    17, 16, 18, 15, 18, 16, 9,  16, 17, 8,  8,  16, 8,  27, 18, 17,
    18, 18, 11, 13, 11, 17, 15, 23, 14, 15, 14, 10, 8,  10, 16};

static int glyph_px(unsigned char c) {
    if (c < 32 || c > 126) return 14;
    return k_adv[c - 32];
}

/* End of the next line, exclusive. Breaks on a space when one fits. */
static const char *fit_end(const char *p, int width_px) {
    const char *q = p;
    const char *last = NULL;
    int w = 0;
    if (width_px < 8) width_px = 8;
    while (*q) {
        int gw = glyph_px((unsigned char)*q);
        if (*q == ' ' && w > 0) last = q;
        if (w + gw > width_px) {
            if (last && last > p) return last;
            if (q == p) return p + 1;
            return q;
        }
        w += gw;
        q++;
    }
    return q;
}

int pf_upd_ui_lines_fit(const char *text, int width_px) {
    const char *p;
    int lines = 0;
    if (!text || !text[0]) return 0;
    p = text;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        p = fit_end(p, width_px);
        while (*p == ' ') p++;
        lines++;
        if (lines > 12) break;
    }
    return lines;
}

static int wrap_into(const char *text, int width_px, char *dst, int stride, int cap) {
    int nlines = 0;
    const char *p;
    if (!text || stride < 2 || cap < 1) return 0;
    p = text;
    while (*p && nlines < cap) {
        const char *q;
        size_t len;
        char *slot = dst + nlines * stride;
        while (*p == ' ') p++;
        if (!*p) break;
        q = fit_end(p, width_px);
        len = (size_t)(q - p);
        if (len > (size_t)(stride - 1)) len = (size_t)(stride - 1);
        memcpy(slot, p, len);
        slot[len] = 0;
        nlines++;
        p = q;
        while (*p == ' ') p++;
    }
    return nlines;
}

static int offer_nover(const char *offer) {
    size_t n;
    if (!offer || !offer[0]) return 1;
    n = strlen(offer);
    return n > PF_UPD_UI_VER_MAX;
}

static int selected_mode(int check_on, int tap_only) {
    if (!check_on) return 2;
    return tap_only ? 1 : 0;
}

int pf_upd_ui_option_write(int check_on, int tap_only, int tapped, int *out_check, int *out_tap) {
    int sel;
    if (!out_check || !out_tap) return 0;
    if (tapped < 0 || tapped > 2) return 0;
    if (check_on != 0 && check_on != 1) check_on = 1;
    if (tap_only != 0 && tap_only != 1) tap_only = 0;
    sel = selected_mode(check_on, tap_only);
    if (tapped == sel) return 0;
    if (tapped == 0) {
        *out_check = 1;
        *out_tap = 0;
    } else if (tapped == 1) {
        *out_check = 1;
        *out_tap = 1;
    } else {
        *out_check = 0;
        *out_tap = tap_only ? 1 : 0;
    }
    return 1;
}

int pf_upd_ui_check_gate(int link_up, int clock_trusted) {
    if (!link_up) return PF_UPD_UI_GATE_NOWIFI;
    if (!clock_trusted) return PF_UPD_UI_GATE_CLOCK;
    return PF_UPD_UI_GATE_OK;
}

static int check_ended(const pf_upd_ui_in *in) {
    if (!in) return 1;
    if (in->state == PF_UPD_ST_READY || in->state == PF_UPD_ST_FAILED ||
        in->state == PF_UPD_ST_DOWNLOADING)
        return 1;
    if (in->last_check != in->user_t0) return 1;
    return 0;
}

static int timed_out(const pf_upd_ui_in *in) {
    if (!in || !in->user_pending) return 0;
    if (in->deadline_mono <= 0) return 0;
    if (in->now_mono_ms < in->deadline_mono) return 0;
    return !check_ended(in);
}

static const char *fail_key(const pf_upd_ui_in *in, int *kind, int *sound_alert) {
    int err = in ? in->error : 0;
    *kind = PF_UPD_UI_KIND_ALERT;
    *sound_alert = 1;
    switch (err) {
    case PF_UPF_HTTP:
    case PF_UPF_REDIRECT:
    case PF_UPF_TRUNC:
        return "server";
    case PF_UPF_LIMIT:
        return "busy429";
    case PF_UPF_NOTFOUND:
        *kind = PF_UPD_UI_KIND_PLAIN;
        *sound_alert = 0;
        return "notfound";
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
        return "verify";
    case PF_UPF_NOKEY:
    case PF_UPF_NOFILE:
        return "nokey";
    case PF_UPF_SPACE:
        return "space";
    case PF_UPF_IO:
        return "io";
    case PF_UPF_BAD:
        *kind = PF_UPD_UI_KIND_PLAIN;
        *sound_alert = 0;
        return offer_nover(in->offer) ? "bad-nover" : "bad";
    case PF_UPF_MINFROM:
        return "minfrom";
    case PF_UPF_OLD:
    case PF_UPF_FLOOR:
        *kind = PF_UPD_UI_KIND_PLAIN;
        *sound_alert = 0;
        return "uptodate";
    case PF_UPF_UNNUMBERED:
        *kind = PF_UPD_UI_KIND_PLAIN;
        *sound_alert = 0;
        return "unnumbered";
    case PF_UPF_CLOCK:
    case PF_UPF_BUSY:
    case PF_UPF_CANCEL:
    case PF_UPF_OK:
        *kind = PF_UPD_UI_KIND_PLAIN;
        *sound_alert = 0;
        return "na";
    default:
        return "server";
    }
}

static int status_width(const pf_upd_ui_in *in, int kind, int button) {
    if (in && in->portrait) return (kind == PF_UPD_UI_KIND_PLAIN) ? W_P_PLAIN : W_P_ICON;
    if (kind == PF_UPD_UI_KIND_BUSY || kind == PF_UPD_UI_KIND_ALERT) return W_L_ICON;
    if (button == PF_UPD_UI_BTN_INSTALL) return W_L_INSTALL;
    if (button == PF_UPD_UI_BTN_CHECK_OFF) return W_L_DISABLED;
    return W_L_PLAIN;
}

static void set_button(pf_upd_ui_out *out, int button) {
    out->button = button;
    out->button_label[0] = 0;
    if (button == PF_UPD_UI_BTN_CHECK || button == PF_UPD_UI_BTN_CHECK_OFF)
        snprintf(out->button_label, sizeof out->button_label, "Check for updates");
    else if (button == PF_UPD_UI_BTN_INSTALL)
        snprintf(out->button_label, sizeof out->button_label, "Install and restart");
    else if (button == PF_UPD_UI_BTN_TRY)
        snprintf(out->button_label, sizeof out->button_label, "Try again");
    else if (button == PF_UPD_UI_BTN_OK)
        snprintf(out->button_label, sizeof out->button_label, "OK");
}

static void set_mode(const pf_upd_ui_in *in, pf_upd_ui_out *out) {
    out->mode = selected_mode(in->check_on, in->tap_only);
    if (out->mode == 0)
        snprintf(out->mode_value, sizeof out->mode_value, "Checks daily, installs overnight");
    else if (out->mode == 1)
        snprintf(out->mode_value, sizeof out->mode_value, "Checks daily, installs when you tap");
    else
        snprintf(out->mode_value, sizeof out->mode_value, "Checks only when you ask");
}

static void set_about(const pf_upd_ui_in *in, pf_upd_ui_out *out) {
    if (!in->run_ver[0]) {
        snprintf(out->about_value, sizeof out->about_value, "Unknown");
        return;
    }
    snprintf(out->about_value, sizeof out->about_value, "%s (build %u)", in->run_ver,
             (unsigned)in->run_build);
}

static void set_settings30(const pf_upd_ui_in *in, pf_upd_ui_out *out) {
    if (in->state == PF_UPD_ST_READY) {
        snprintf(out->settings30, sizeof out->settings30, "Update ready");
        return;
    }
    if (in->state == PF_UPD_ST_ROLLED_BACK) {
        snprintf(out->settings30, sizeof out->settings30, "Update didn't work");
        return;
    }
    if (in->run_build == 0 || !in->run_ver[0]) {
        snprintf(out->settings30, sizeof out->settings30, "Test build");
        return;
    }
    snprintf(out->settings30, sizeof out->settings30, "Version %s", in->run_ver);
}

static void apply_key(const pf_upd_ui_in *in, pf_upd_ui_out *out, const char *key, int kind,
                      int button, int sound) {
    char when[64];
    const char *tmpl;
    int width;
    when[0] = 0;
    if (in->last_check > 0)
        pf_upd_ui_when(in->zone, in->last_check, in->now_wall, in->format_24, when, sizeof when);
    tmpl = pf_upd_ui_copy(key);
    snprintf(out->key, sizeof out->key, "%s", key ? key : "");
    fill_tmpl(out->text, sizeof out->text, tmpl ? tmpl : "", in->offer, in->run_ver, when);
    out->kind = kind;
    set_button(out, button);
    out->sound = sound;
    width = status_width(in, kind, button);
    if (out->updates_hidden) width = in->portrait ? W_P_PLAIN : 1021;
    out->lines = wrap_into(out->text, width, &out->line[0][0], 96, 3);
}

static void fill_notice(const pf_upd_ui_in *in, pf_upd_ui_out *out, const char *screen,
                        const char *title, const char *headline, const char *body, int button,
                        int sound) {
    int width = (in && in->portrait) ? 688 : 1088;
    snprintf(out->screen, sizeof out->screen, "%s", screen);
    snprintf(out->title, sizeof out->title, "%s", title ? title : "");
    snprintf(out->headline, sizeof out->headline, "%s", headline ? headline : "");
    snprintf(out->text, sizeof out->text, "%s", body ? body : "");
    out->body_n = wrap_into(out->text, width, &out->body[0][0], 120, 5);
    set_button(out, button);
    out->sound = sound;
    out->lines = 0;
    out->line[0][0] = 0;
}

static void screen_32(pf_upd_ui_out *out) {
    snprintf(out->screen, sizeof out->screen, "32-settings-about");
}

static int quiet_rows(const pf_upd_ui_in *in, pf_upd_ui_out *out) {
    int kind = PF_UPD_UI_KIND_PLAIN;
    int alert = 0;
    const char *key;
    int sound = PF_UPD_UI_SOUND_NONE;
    if (in->precheck == PF_UPD_UI_GATE_NOWIFI) {
        sound = in->user ? PF_UPD_UI_SOUND_FAILURE : PF_UPD_UI_SOUND_NONE;
        apply_key(in, out, "nowifi", PF_UPD_UI_KIND_ALERT, PF_UPD_UI_BTN_CHECK, sound);
        return 1;
    }
    if (in->precheck == PF_UPD_UI_GATE_CLOCK) {
        apply_key(in, out, "clock", PF_UPD_UI_KIND_PLAIN, PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
        return 1;
    }
    /* The 90 s deadline wins over a service that is still CHECKING. */
    if (timed_out(in)) {
        sound = in->user || in->user_pending ? PF_UPD_UI_SOUND_FAILURE : PF_UPD_UI_SOUND_NONE;
        apply_key(in, out, "timeout", PF_UPD_UI_KIND_ALERT, PF_UPD_UI_BTN_CHECK, sound);
        return 1;
    }
    if (in->state == PF_UPD_ST_CHECKING || (in->user_pending && !check_ended(in))) {
        apply_key(in, out, "checking", PF_UPD_UI_KIND_BUSY, PF_UPD_UI_BTN_CHECK_OFF,
                  PF_UPD_UI_SOUND_NONE);
        return 1;
    }
    if (in->state == PF_UPD_ST_DOWNLOADING) {
        apply_key(in, out, "downloading", PF_UPD_UI_KIND_BUSY, PF_UPD_UI_BTN_CHECK_OFF,
                  PF_UPD_UI_SOUND_NONE);
        return 1;
    }
    if (in->state == PF_UPD_ST_READY) {
        int ask = !(in->check_on && !in->tap_only);
        int nover = offer_nover(in->offer);
        if (!ask && !nover) key = "ready";
        else if (!ask && nover) key = "ready-nover";
        else if (ask && !nover) key = "ready-ask";
        else key = "ready-ask-nover";
        sound = in->user ? PF_UPD_UI_SOUND_SUCCESS : PF_UPD_UI_SOUND_NONE;
        apply_key(in, out, key, PF_UPD_UI_KIND_PLAIN, PF_UPD_UI_BTN_INSTALL, sound);
        return 1;
    }
    if (in->state == PF_UPD_ST_FAILED) {
        key = fail_key(in, &kind, &alert);
        if (strcmp(key, "na") == 0) {
            snprintf(out->key, sizeof out->key, "na");
            out->sound = PF_UPD_UI_SOUND_NONE;
            out->kind = PF_UPD_UI_KIND_PLAIN;
            set_button(out, PF_UPD_UI_BTN_CHECK);
            return 1;
        }
        sound = (in->user && alert) ? PF_UPD_UI_SOUND_FAILURE : PF_UPD_UI_SOUND_NONE;
        apply_key(in, out, key, kind, PF_UPD_UI_BTN_CHECK, sound);
        return 1;
    }
    if (!in->link_up && (in->state == PF_UPD_ST_UPTODATE || in->state == PF_UPD_ST_DISABLED)) {
        sound = in->user ? PF_UPD_UI_SOUND_FAILURE : PF_UPD_UI_SOUND_NONE;
        apply_key(in, out, "nowifi", PF_UPD_UI_KIND_ALERT, PF_UPD_UI_BTN_CHECK, sound);
        return 1;
    }
    if (!in->clock_trusted &&
        (in->state == PF_UPD_ST_UPTODATE || in->state == PF_UPD_ST_DISABLED)) {
        apply_key(in, out, "clock", PF_UPD_UI_KIND_PLAIN, PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
        return 1;
    }
    if (in->state == PF_UPD_ST_DISABLED) {
        key = in->last_check == 0 ? "off-never" : "off";
        apply_key(in, out, key, PF_UPD_UI_KIND_PLAIN, PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
        return 1;
    }
    if (in->state == PF_UPD_ST_UPTODATE && in->show_updated) {
        apply_key(in, out, "updated", PF_UPD_UI_KIND_PLAIN, PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
        return 1;
    }
    if (in->state == PF_UPD_ST_UPTODATE && in->last_check == 0) {
        apply_key(in, out, "never", PF_UPD_UI_KIND_PLAIN, PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
        return 1;
    }
    if (in->state == PF_UPD_ST_UPTODATE) {
        apply_key(in, out, "uptodate", PF_UPD_UI_KIND_PLAIN, PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
        return 1;
    }
    if (in->ack_done && in->state == PF_UPD_ST_ROLLED_BACK) {
        key = offer_nover(in->offer) ? "bad-nover" : "bad";
        apply_key(in, out, key, PF_UPD_UI_KIND_PLAIN, PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
        return 1;
    }
    apply_key(in, out, "server", PF_UPD_UI_KIND_ALERT, PF_UPD_UI_BTN_CHECK, PF_UPD_UI_SOUND_NONE);
    return 1;
}

void pf_upd_ui_view(const pf_upd_ui_in *in, pf_upd_ui_out *out) {
    pf_upd_ui_in z;
    char body[256];
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!in) return;
    z = *in;
    if (z.check_on != 0 && z.check_on != 1) z.check_on = 1;
    if (z.tap_only != 0 && z.tap_only != 1) z.tap_only = 0;
    set_mode(&z, out);
    set_about(&z, out);
    set_settings30(&z, out);
    screen_32(out);

    /* 60 s on 32i wins over a service that is still INSTALLING. */
    if (z.phase == PF_UPD_UI_PHASE_RESTART_FAILED) {
        const char *para;
        if (z.check_on && !z.tap_only)
            para = "The update is still ready. Try again, or it installs by itself overnight.";
        else
            para = "The update is still ready. Try again in a minute.";
        snprintf(out->key, sizeof out->key, "32x");
        fill_notice(&z, out, "32x-update-restart-failed", "Installing update", "Couldn't restart", para,
                    PF_UPD_UI_BTN_TRY, PF_UPD_UI_SOUND_FAILURE);
        out->kind = PF_UPD_UI_KIND_ALERT;
        return;
    }
    if (z.phase == PF_UPD_UI_PHASE_INSTALLING || z.state == PF_UPD_ST_INSTALLING) {
        snprintf(out->key, sizeof out->key, "32i");
        fill_notice(&z, out, "32i-update-installing", "Installing update", "Restarting in a moment",
                    "The frame restarts by itself and is back in a few minutes. Keep it plugged in. "
                    "Your photos and settings stay.",
                    PF_UPD_UI_BTN_NONE, PF_UPD_UI_SOUND_NONE);
        out->kind = PF_UPD_UI_KIND_BUSY;
        return;
    }
    if (z.state == PF_UPD_ST_UNSUPPORTED) {
        out->updates_hidden = 1;
        apply_key(&z, out, "unsupported", PF_UPD_UI_KIND_PLAIN, PF_UPD_UI_BTN_NONE,
                  PF_UPD_UI_SOUND_NONE);
        return;
    }
    if ((z.opening || z.phase == PF_UPD_UI_PHASE_NOTICE) && z.state == PF_UPD_ST_ROLLED_BACK &&
        !z.ack_done) {
        snprintf(body, sizeof body,
                 "The new version didn't start properly, so the frame went back to version %s by "
                 "itself. Your photos and settings are unchanged. It won't try that version again.",
                 z.run_ver[0] ? z.run_ver : "");
        snprintf(out->key, sizeof out->key, "32b");
        fill_notice(&z, out, "32b-update-rolled-back", "About & updates", "The update didn't work", body,
                    PF_UPD_UI_BTN_OK, PF_UPD_UI_SOUND_NONE);
        out->kind = PF_UPD_UI_KIND_ALERT;
        return;
    }
    quiet_rows(&z, out);
}

void pf_upd_ui_status_geom(int portrait, int kind, int lines, int button, int updates_hidden,
                           int line, int *x, int *y, int *w) {
    int xx = 96, yy = 717, ww = W_L_PLAIN;
    if (!x || !y || !w) return;
    if (line < 0 || line > 2 || (lines > 0 && line >= lines)) {
        *x = 0;
        *y = 0;
        *w = 0;
        return;
    }
    if (portrait) {
        xx = (kind == PF_UPD_UI_KIND_PLAIN && !updates_hidden) ? 56 : 104;
        if (kind == PF_UPD_UI_KIND_PLAIN || updates_hidden) xx = 56;
        ww = updates_hidden ? W_P_PLAIN : ((kind == PF_UPD_UI_KIND_PLAIN) ? W_P_PLAIN : W_P_ICON);
        if (updates_hidden) {
            yy = 781 + line * 44;
        } else if (lines <= 1) {
            yy = 1006;
        } else {
            yy = 1005 + line * 45;
        }
    } else {
        if (updates_hidden) {
            xx = 96;
            ww = 1021;
            yy = (lines <= 1) ? 716 : (692 + line * 40);
        } else if (kind == PF_UPD_UI_KIND_BUSY || kind == PF_UPD_UI_KIND_ALERT) {
            xx = 144;
            ww = W_L_ICON;
            yy = (lines <= 1) ? 716 : (693 + line * 39);
        } else {
            xx = 96;
            ww = (button == PF_UPD_UI_BTN_INSTALL) ? W_L_INSTALL
                 : (button == PF_UPD_UI_BTN_CHECK_OFF) ? W_L_DISABLED
                                                       : W_L_PLAIN;
            yy = (lines <= 1) ? 717 : (693 + line * 39);
        }
    }
    *x = xx;
    *y = yy;
    *w = ww;
}

void pf_upd_ui_mark_geom(int portrait, int kind, int lines, int *x, int *y) {
    if (!x || !y) return;
    if (portrait) {
        *x = 56;
        *y = 1002;
        return;
    }
    *x = 96;
    if (kind == PF_UPD_UI_KIND_BUSY && lines <= 1) *y = 713;
    else *y = 689;
}

void pf_upd_ui_inst_begin(pf_upd_ui_inst *s, int64_t now, int quiet, int player_ok) {
    int requests;
    if (!s) return;
    requests = s->requests;
    memset(s, 0, sizeof *s);
    s->requests = requests;
    s->active = 1;
    s->quiet = quiet ? 1 : 0;
    s->begin_mono = now;
    if (quiet || !player_ok) {
        s->delay_ms = 0;
        s->restart_sound = 0;
    } else {
        s->delay_ms = PF_UPD_UI_DRAIN_MS;
        s->restart_sound = 1;
    }
}

int pf_upd_ui_inst_poll(pf_upd_ui_inst *s, int64_t now) {
    if (!s || !s->active || s->requested || s->failed) return 0;
    if (now < s->begin_mono + s->delay_ms) return 0;
    s->requested = 1;
    s->request_mono = now;
    s->requests++;
    return 1;
}

int pf_upd_ui_inst_expired(pf_upd_ui_inst *s, int64_t now) {
    if (!s || !s->requested || s->failed) return 0;
    if (now < s->request_mono + PF_UPD_UI_INSTALL_MS) return 0;
    s->failed = 1;
    s->failure_sound = s->quiet ? 0 : 1;
    s->active = 0;
    return 1;
}

int pf_upd_ui_ack(int ok_tapped) { return ok_tapped ? 1 : 0; }

/* Screenshots and the simulator do not link the update service. */
__attribute__((weak)) int pf_update_status(pf_update_status_t *out) {
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    return 0;
}

__attribute__((weak)) void pf_update_check_now(void) {}

__attribute__((weak)) void pf_update_request_install(void) {}

__attribute__((weak)) int pf_update_settings_get(pf_upd_settings *out) {
    if (!out) return -1;
    out->check_on = 1;
    out->tap_only = 0;
    return 0;
}

__attribute__((weak)) int pf_update_settings_set(const pf_upd_settings *in) {
    (void)in;
    return -1;
}

__attribute__((weak)) int pf_update_clear_rollback(void) { return -1; }

__attribute__((weak)) int pf_update_running(char *ver, size_t n, uint32_t *build) {
    if (ver && n) ver[0] = 0;
    if (build) *build = 0;
    return 0;
}

__attribute__((weak)) int pf_net_link_up(void) { return 0; }

/* #81 is not on this tree. A later strong symbol that returns 0 has played. */
__attribute__((weak)) int pf_sound_play(const char *name) {
    (void)name;
    return -1;
}
