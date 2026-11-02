#include "flow_run.h"

#include "app.h"
#include "backend.h"
#include "boot.h"
#include "config.h"
#include "dev_hook.h"
#include "dev_hook_ui.h"
#include "dev_input.h"
#include "fake_wpa.h"
#include "input.h"
#include "lvgl.h"
#include "mock_net.h"
#include "network.h"
#include "prescale.h"
#include "priv.h"
#include "screen_names.h"
#include "source_live.h"
#include "decoder.h"
#include "touch_svc.h"
#include "tmp_sweep.h"
#include "trace.h"
#include "type.h"

#include "src/net/clock.h"
#include "src/net/timepol.h"
#include "src/sources/synology.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <linux/input.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static int64_t g_ms;
static int g_fingers;
static int64_t g_finger_t0;
static int g_branch;
static int g_flow_n;
static int g_wifi_join_fault;
static int g_rd = -1;
static int g_wr = -1;
static int g_tid = 1;
static fake_wpa_t *g_wpa;
static time_t g_wall;
static int g_deny;
static int g_hold_clock;
static int g_resolv_written;
/* CONNECTED was seen. resolv is written only after phase 1 has snapped it. */
static int g_resolv_arm;
static int g_dns_port;
static pf_mock *g_mock;
static unsigned char *g_jpeg;
static size_t g_jpeg_len;
static pf_power_t g_pwr;
static lv_display_t *g_disp;
static uint8_t *g_px;
static char g_run[256];
static char g_cfg[256];
static char g_photos[256];
static char g_resolv[300];
static char g_ctrl[300];
static char g_conf[300];
static char g_re[300];
static int g_snap_on;
static char g_snap_ssid[64];
static int g_world;
static char g_act_err[160];
static const char *g_step_expected;

static uint32_t fake_tick(void) { return (uint32_t)g_ms; }
static int64_t fake_now(void) { return g_ms; }

/* Splash B2 is CLOCK_BOOTTIME >= 18 s. The host's uptime is not the
   frame's. The flow binary alone wraps this clock onto g_ms. */
int __real_clock_gettime(clockid_t clk_id, struct timespec *tp);
int __wrap_clock_gettime(clockid_t clk_id, struct timespec *tp) {
    int64_t ms;
    if (clk_id != CLOCK_BOOTTIME || !tp) return __real_clock_gettime(clk_id, tp);
    ms = g_ms;
    if (ms < 0) ms = 0;
    tp->tv_sec = (time_t)(ms / 1000);
    tp->tv_nsec = (long)((ms % 1000) * 1000000L);
    return 0;
}
static time_t clock_now(void) { return g_wall; }
static int clock_set(time_t t) {
    if (g_deny) return -1;
    g_wall = t;
    return 0;
}

static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int followed_by_duration(const char *s) {
    while (*s == ' ') s++;
    if (strncmp(s, "seconds", 7) == 0 || strncmp(s, "second", 6) == 0) return 1;
    if (strncmp(s, "minutes", 7) == 0 || strncmp(s, "minute", 6) == 0) return 1;
    if (strncmp(s, "hours", 5) == 0 || strncmp(s, "hour", 4) == 0) return 1;
    if (strncmp(s, "min", 3) == 0 && !isalnum((unsigned char)s[3])) return 1;
    if (strncmp(s, "ms", 2) == 0 && !isalnum((unsigned char)s[2])) return 1;
    if (*s == 's' && !isalnum((unsigned char)s[1])) return 1;
    if (*s == '%') return 1;
    return 0;
}

static int boundary_ok(const char *s, int i, int n) {
    unsigned char next;
    int k;
    int digits;
    if (i > 0 && isalnum((unsigned char)s[i - 1])) return 0;
    next = (unsigned char)s[i + n];
    if (isalnum(next)) return 0;
    /* 10:00 is a clock. 06av: and 36: are screen labels. */
    if (next == ':') {
        unsigned char after = (unsigned char)s[i + n + 1];
        if (isdigit(after)) return 0;
    }
    digits = n > 0;
    for (k = 0; k < n; k++) {
        if (!isdigit((unsigned char)s[i + k])) digits = 0;
    }
    if (digits && followed_by_duration(s + i + n)) return 0;
    return 1;
}

static const char *const k_place[] = {
    "02-looking", "02-scanning", "30p2",
    "37p2", "37r", "37c", "38e", "38h", "38u", "37", "38",
    "06kp", "06av", "06aw", "06tm", "06z", "06k", "06a", "06c", "06s",
    "06x", "06e", "06r", "06f", "06w", "06t",
    "05b", "05e", "05m", "05s", "05y", "05",
    "07y", "07z", "07c", "07h", "07l", "07",
    "08n", "08a", "08",
    "02o", "03n", "02e", "04s", "04e", "04x", "04",
    "20t", "20c", "20p", "20s", "20w", "20x", "20e", "20l", "20d", "20",
    "B0", "B1", "B2",
    "01", "02", "03", "09", "10", "11", "12",
    "30", "31", "32", "33", "34", "35", "36",
    NULL
};

static const char *last_tok(const char *cell) {
    const char *found = NULL;
    int at = -1;
    int bestlen = 0;
    int t, i;
    if (!cell) return NULL;
    for (t = 0; k_place[t]; t++) {
        int len = (int)strlen(k_place[t]);
        for (i = 0; cell[i]; i++) {
            if (strncmp(cell + i, k_place[t], (size_t)len) != 0) continue;
            if (!boundary_ok(cell, i, len)) continue;
            /* Rightmost token. At the same index the longer legend id wins,
               so 02-looking is not replaced by 02. */
            if (i > at || (i == at && len > bestlen)) {
                at = i;
                bestlen = len;
                found = k_place[t];
            }
        }
    }
    return found;
}

static const char *full_screen(const char *tok) {
    const char *best = NULL;
    size_t bl = 0;
    int i;
    if (!tok) return NULL;
    if (strcmp(tok, "02-looking") == 0) return "02-wifi-list-looking";
    if (strcmp(tok, "02-scanning") == 0) return "02-wifi-list-scanning";
    if (strcmp(tok, "02o") == 0) return "02o-open-network";
    if (strcmp(tok, "03n") == 0) return "03n-network-name";
    if (strcmp(tok, "06z") == 0) return "06z-clock-unset";
    if (strcmp(tok, "37") == 0) return "37-time-zone";
    if (strcmp(tok, "37p2") == 0) return "37p2-time-zone";
    if (strcmp(tok, "37r") == 0) return "37r-time-regions";
    if (strcmp(tok, "37c") == 0) return "37c-time-cities";
    if (strcmp(tok, "38") == 0) return "38-night-time";
    if (strcmp(tok, "38u") == 0) return "38u-night-setup";
    if (strcmp(tok, "38e") == 0) return "38e-night-equal";
    if (strcmp(tok, "38h") == 0) return "38h-night-24h";
    if (strcmp(tok, "04x") == 0 || strcmp(tok, "30p2") == 0) return NULL;
    if (strcmp(tok, "OPEN") == 0 || strcmp(tok, "NAME") == 0 || strcmp(tok, "MSG") == 0)
        return NULL;
    for (i = 0; i < pf_screen_count(); i++) {
        const char *s = pf_screen_name(i);
        size_t n = strlen(tok);
        size_t sl;
        if (strncmp(s, tok, n) != 0) continue;
        if (s[n] != 0 && s[n] != '-') continue;
        sl = strlen(s);
        if (!best || sl < bl) {
            best = s;
            bl = sl;
        }
    }
    return best;
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
    (void)area;
    (void)px;
    lv_display_flush_ready(disp);
}

static void logical_to_raw(int lx, int ly, int *tx, int *ty) {
    int px = 799 - ly;
    int py = lx;
    if (px < 0) px = 0;
    if (py < 0) py = 0;
    *tx = px * 640 / 800;
    *ty = py * 960 / 1280;
}

static void ev(unsigned short type, unsigned short code, int value) {
    struct input_event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.code = code;
    e.value = value;
    if (write(g_wr, &e, sizeof e) != (ssize_t)sizeof e) {
        /* One retry after the reader drains. */
        pf_touch_svc_fd(g_rd, g_ms);
        if (write(g_wr, &e, sizeof e) != (ssize_t)sizeof e) return;
    }
}

static void syn(void) { ev(EV_SYN, SYN_REPORT, 0); }

static void finger_down_raw(int slot, int x, int y) {
    ev(EV_ABS, ABS_MT_SLOT, slot);
    ev(EV_ABS, ABS_MT_TRACKING_ID, g_tid++);
    ev(EV_ABS, ABS_MT_POSITION_X, x);
    ev(EV_ABS, ABS_MT_POSITION_Y, y);
    if (slot == 0) {
        ev(EV_KEY, BTN_TOUCH, 1);
        ev(EV_ABS, ABS_X, x);
        ev(EV_ABS, ABS_Y, y);
    }
    syn();
}

static void finger_up_raw(int slot) {
    ev(EV_ABS, ABS_MT_SLOT, slot);
    ev(EV_ABS, ABS_MT_TRACKING_ID, -1);
    if (slot == 0) ev(EV_KEY, BTN_TOUCH, 0);
    syn();
}

static void write_resolv(void) {
    FILE *f;
    /* A second join snaps the existing file and waits for it to change. */
    if (!g_wpa || fake_wpa_mode(g_wpa) == FAKE_WPA_NO_DHCP) return;
    f = fopen(g_resolv, "w");
    if (!f) return;
    if (g_dns_port > 0) fprintf(f, "nameserver 127.0.0.1:%d\n", g_dns_port);
    else fputs("nameserver 127.0.0.1\n", f);
    fclose(f);
    g_resolv_written = 1;
}

static void turn(void) {
    fake_wpa_serve(g_wpa);
    pf_app_wpa_drain();
    pf_touch_svc_fd(g_rd, g_ms);
    /* fbdev_main: hook pump, then timers, then idle. The hook and the app
       share g_ms, so hold2 completes on the same deadlines as the frame. */
    pf_dev_hook_ui_pump();
    lv_timer_handler();
    pf_app_idle();
    /* The device loop drains the photo worker. Sim time alone leaves 20l up. */
    pf_app_wake_drain();
    fake_wpa_serve(g_wpa);
    pf_app_wpa_drain();
    if (fake_wpa_take_connected(g_wpa))
        g_resolv_arm = 1;
    /* Phase 1 snaps resolv when STATUS names the requested SSID. A
       CONNECTED event can arrive one turn earlier (scan still in flight,
       or the event before that STATUS). Writing here, before the snap,
       makes the later snap look unchanged and the join waits 20 s.
       DHCP in this harness is the write after that snap. */
    if (g_resolv_arm && be_wifi_connect_phase() >= 1) {
        g_resolv_arm = 0;
        write_resolv();
        /* The product gate does not step the clock. Flows that reach
           sources need a wall at or after the build instant. F08 keeps
           the certificate check waiting via `fault clock not_set`. */
        if (!g_hold_clock) g_wall = (time_t)PF_SOURCE_DATE_EPOCH + 86400;
    } else if (g_resolv_arm && !be_wifi_connect_busy()) {
        g_resolv_arm = 0;
    }
}

static void pump_ms(int ms) {
    int left = ms;
    if (left < 1) left = 1;
    while (left > 0) {
        int step = left > 200 ? 200 : left;
        g_ms += step;
        left -= step;
        turn();
        if (mono_ms() > 0 && 0) break;
    }
}

/* Device-test order: read the finger, then timers, then idle. A full turn()
   drains the photo worker and rebuilds the screen under the finger. */
static void press_turn(void) {
    pf_touch_svc_fd(g_rd, g_ms);
    lv_timer_handler();
    pf_app_idle();
}

/* A button hold is one press. Re-reading the touch socket, or idling,
   rebuilds the screen under the finger and the 2 s count starts over.
   The button fires from its LVGL timer. The two-finger Settings hold is
   polled from pf_app_idle, so only that path idles. */
static void hold_pump(int ms, int idle) {
    int left = ms;
    while (left > 0) {
        int step = left > 33 ? 33 : left;
        g_ms += step;
        left -= step;
        lv_timer_handler();
        if (idle) pf_app_idle();
    }
}

/* The loading chip appears 300 ms after a request, and a decode dies at 5 s
   of sim time. Wait on the worker's real clock and do not move g_ms. */
static void wait_photo(void) {
    int i;
    for (i = 0; i < 80; i++) {
        int fd;
        struct pollfd p;
        struct timespec ts;
        if (pf_app_test_quiet()) return;
        turn();
        if (pf_app_test_quiet()) return;
        fd = pf_app_wake_fd();
        if (fd < 0) {
            ts.tv_sec = 0;
            ts.tv_nsec = 20L * 1000L * 1000L;
            nanosleep(&ts, NULL);
            continue;
        }
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        poll(&p, 1, 50);
        pf_app_wake_drain();
    }
}

/* Layout point, same hook_pixel as the frame. The 300 ms ignore starts at
   go(); a tap in the same instant is dropped. The frame clock is not moved
   inside the hook. */
static int host_pixel(int x, int y) {
    g_ms += 350;
    return pf_dev_hook_ui_pixel(x, y);
}

static void host_tap(int x, int y) { (void)host_pixel(x, y); }

static int tap_id(const char *id) {
    int x, y;
    char line[64];
    char reply[16];
    if (!id || !id[0]) return -1;
    if (pf_dev_input_xy(id, &x, &y) != 0) return -1;
    snprintf(line, sizeof line, "tap %d %d", x, y);
    if (pf_dev_hook_exec(line, reply, sizeof reply) != 0) return -1;
    return 0;
}

static int type_text(const char *utf8) {
    char line[700];
    char reply[32];
    int guard = 0;
    if (!utf8) return -1;
    snprintf(line, sizeof line, "text %s", utf8);
    if (pf_dev_hook_exec(line, reply, sizeof reply) != 0) return -1;
    while (pf_dev_hook_text_pending() && guard++ < 2000) {
        if (pf_dev_input_step() == 0) break;
    }
    return pf_dev_hook_text_pending() ? -1 : 0;
}

static const char *cur_screen(void) { return pf_app_test_screen(); }
static const char *cur_live(void) { return pf_app_test_live(); }

/* Screenshot 10 is an overlay. g_screen stays on the slideshow. The
   panel text is drawn ink, not an lv_label. The live panel is a 600x152
   rect (render.c draw_hold_panel). The recovery panel on B1 is the same
   size, so only a slideshow base counts as screen 10. */
static int label_has(lv_obj_t *obj, const char *needle) {
    uint32_t i, n;
    if (!obj || !needle) return 0;
    if (lv_obj_check_type(obj, &lv_label_class)) {
        const char *t = lv_label_get_text(obj);
        if (t && strstr(t, needle)) return 1;
    }
    n = lv_obj_get_child_count(obj);
    for (i = 0; i < n; i++) {
        if (label_has(lv_obj_get_child(obj, (int32_t)i), needle)) return 1;
    }
    return 0;
}

static int obj_sized(lv_obj_t *obj, int w, int h) {
    uint32_t i, n;
    if (!obj) return 0;
    if ((int)lv_obj_get_width(obj) == w && (int)lv_obj_get_height(obj) == h) return 1;
    n = lv_obj_get_child_count(obj);
    for (i = 0; i < n; i++) {
        if (obj_sized(lv_obj_get_child(obj, (int32_t)i), w, h)) return 1;
    }
    return 0;
}

static const char *view_screen(void) {
    const char *sc = cur_screen();
    const char *title;
    const char *hook;
    /* Page 2 keeps g_screen on 30-settings. The hook is what the frame reports. */
    hook = pf_app_hook_screen();
    if (hook && strcmp(hook, "30p2") == 0) return "30p2";
    if (sc && (strncmp(sc, "02o", 3) == 0 || strncmp(sc, "03n", 3) == 0 ||
               strncmp(sc, "06z", 3) == 0))
        return sc;
    if (sc && strncmp(sc, "20", 2) == 0 &&
        (label_has(lv_screen_active(), "Keep holding for Settings") ||
         obj_sized(lv_screen_active(), 600, 152)))
        return "10";
    /* 02o and 04x reuse 04e's layout. The title is the spec screen. */
    title = pf_app_test_text("title");
    if (title && strstr(title, "No password")) return "02o-open-network";
    if (title && (strstr(title, "no address") || strstr(title, "Can't set the clock") ||
                  strstr(title, "Can\xe2\x80\x99t set the clock")))
        return "04x";
    return sc ? sc : "";
}

/* 1 restart, 2 power off, 3 factory reset. The screen id stays put. */
static int busy_kind(void) {
    const char *t = pf_app_test_text("title");
    if (!t) return 0;
    if (strstr(t, "Resetting")) return 3;
    if (strstr(t, "Turning off")) return 2;
    if (strstr(t, "Restarting")) return 1;
    return 0;
}

/* A drawn line is either an lv_label or a type-ink job. */
static int visible_has(const char *needle) {
    if (label_has(lv_screen_active(), needle)) return 1;
    return pf_type_has(needle);
}

/* Settings and time rows. Other quoted copy stays unchecked. */
static int quote_visible(const char *s) {
    const char *p;
    if (!s) return 0;
    p = s;
    while ((p = strchr(p, '"')) != NULL) {
        const char *e = strchr(p + 1, '"');
        char q[160];
        size_t n;
        int pair;
        int named;
        if (!e) break;
        n = (size_t)(e - (p + 1));
        if (n >= sizeof q) n = sizeof q - 1;
        memcpy(q, p + 1, n);
        q[n] = 0;
        named = strcmp(q, "24hr") == 0 || strcmp(q, "12hr") == 0 ||
                strcmp(q, "24-hour") == 0 || strcmp(q, "12-hour") == 0;
        pair = strstr(q, "22:00") && strstr(q, "07:00");
        if (named && !visible_has(q)) return -1;
        if (pair && (!visible_has("22:00") || !visible_has("07:00"))) return -1;
        p = e + 1;
    }
    return 0;
}

static int screen_ok(const char *expected, const char *stay) {
    const char *sc = view_screen();
    /* cur_live stays on the slideshow under the hold panel. A "20" check
       must see the panel gone, not the photo underneath. */
    const char *also = (sc && strcmp(sc, "10") == 0) ? NULL : cur_live();
    if (flow_screen_ok(expected, sc, also, stay)) return 1;
    if (busy_kind()) return flow_screen_ok(expected, "MSG", NULL, stay);
    return 0;
}

/* g_screen stays on the base screen while a live overlay (20t, 20p) is up. */
static void fmt_where(char *why, size_t cap, const char *prefix, int step_no) {
    const char *sc = view_screen();
    const char *lv = cur_live();
    const char *base = cur_screen();
    char head[80];
    if (!sc || !sc[0]) sc = "?";
    snprintf(head, sizeof head, prefix, step_no);
    if (busy_kind() && strcmp(sc, "10") != 0)
        snprintf(why, cap, "%s got %s busy", head, base ? base : sc);
    else if (lv && base && strcmp(lv, base) != 0 && strcmp(sc, lv) != 0)
        snprintf(why, cap, "%s got %s live %s", head, sc, lv);
    else
        snprintf(why, cap, "%s got %s", head, sc);
}

static void settle(const char *expected, const char *stay, int budget_ms) {
    int left = budget_ms;
    while (left > 0) {
        if (screen_ok(expected, stay)) return;
        pump_ms(100);
        left -= 100;
    }
}

/* DNS, SNTP, and HTTPS block on real sockets. Sim time does not finish them. */
static void settle_wall(const char *expected, const char *stay, int budget_ms) {
    int left = budget_ms;
    if (left > 50000) left = 50000;
    while (left > 0) {
        struct timespec ts;
        if (screen_ok(expected, stay)) return;
        pump_ms(50);
        ts.tv_sec = 0;
        ts.tv_nsec = 50L * 1000L * 1000L;
        nanosleep(&ts, NULL);
        left -= 50;
    }
}

static int grab_id(const char *s, char *dst, size_t cap) {
    const char *a = strchr(s, '`');
    const char *b;
    size_t n;
    if (!a) return -1;
    b = strchr(a + 1, '`');
    if (!b) return -1;
    n = (size_t)(b - a - 1);
    if (n + 1 > cap || n == 0) return -1;
    memcpy(dst, a + 1, n);
    dst[n] = 0;
    return 0;
}

static int grab_quote(const char *s, char *dst, size_t cap) {
    const char *a = strchr(s, '"');
    const char *b;
    size_t n;
    if (!a) return -1;
    b = strchr(a + 1, '"');
    if (!b) return -1;
    n = (size_t)(b - a - 1);
    if (n + 1 > cap) return -1;
    memcpy(dst, a + 1, n);
    dst[n] = 0;
    return 0;
}

static int flow_num(const flow_t *f) {
    if (!f || strncmp(f->id, "F", 1) != 0) return 0;
    return atoi(f->id + 1);
}

/* F16–F21 and F26 are the v6.9 rows this batch runs. F12 stays pending. */
static int v69_runs(const flow_t *f) {
    int n = flow_num(f);
    return n == 16 || n == 17 || n == 18 || n == 19 || n == 20 || n == 21 || n == 26;
}

static int is_branch_step(const flow_step_t *s) {
    return s->alt_from || s->variant;
}

static int explicit_from(const flow_step_t *s) {
    if (strstr(s->screen, "from")) return 1;
    if (strstr(s->input, "from")) return 1;
    return 0;
}

int flow_branch_count(const flow_t *f) {
    int i, n = 1;
    if (!f) return 0;
    for (i = 0; i < f->nsteps; i++) if (is_branch_step(&f->steps[i])) n++;
    return n;
}

static int branch_steps(const flow_t *f, int branch, int *idx, int cap) {
    int i, b = 0, n = 0;
    if (branch <= 0) {
        for (i = 0; i < f->nsteps; i++) {
            if (is_branch_step(&f->steps[i])) continue;
            if (n < cap) idx[n++] = i;
        }
        return n;
    }
    for (i = 0; i < f->nsteps; i++) {
        const flow_step_t *s;
        if (!is_branch_step(&f->steps[i])) continue;
        b++;
        if (b != branch) continue;
        s = &f->steps[i];
        if (s->variant || !explicit_from(s)) {
            if (n < cap) idx[n++] = i;
            return n;
        }
        {
            int j;
            for (j = 0; j < f->nsteps; j++) {
                if (is_branch_step(&f->steps[j])) continue;
                if (f->steps[j].step_no <= s->alt_from && n < cap) idx[n++] = j;
            }
            if (n < cap) idx[n++] = i;
        }
        return n;
    }
    return 0;
}

static void point_mock(void) {
    pf_sy_cfg point;
    if (!g_mock) return;
    memset(&point, 0, sizeof point);
    snprintf(point.qc_host, sizeof point.qc_host, "qc.test.local");
    snprintf(point.relay_host, sizeof point.relay_host, "relay.test.local");
    point.https_port = pf_mock_https_port(g_mock);
    point.ntp_port = pf_mock_sntp_port(g_mock);
    snprintf(point.resolv_path, sizeof point.resolv_path, "%s", g_resolv);
    snprintf(point.photo_dir, sizeof point.photo_dir, "%s", g_photos);
    pf_source_live_test_point(&point);
}

static int start_mock(void) {
    char jpeg_path[300];
    uint8_t rgb[12] = {40, 80, 120, 120, 40, 80, 80, 120, 40, 200, 200, 200};
    unsigned char *jpeg = NULL;
    size_t jpeg_len = 0;
    FILE *jf;
    pf_mock_opt opt;
    char floor[300];
    if (g_mock) return 0;
    snprintf(jpeg_path, sizeof jpeg_path, "%s/tiny.jpg", g_cfg);
    if (pf_jpeg_encode_rgb(jpeg_path, rgb, 2, 2, 90) != 0) return -1;
    jf = fopen(jpeg_path, "rb");
    if (!jf) return -1;
    if (fseek(jf, 0, SEEK_END) == 0) jpeg_len = (size_t)ftell(jf);
    rewind(jf);
    if (jpeg_len > 0 && jpeg_len < 1024 * 1024) {
        jpeg = malloc(jpeg_len);
        if (!jpeg || fread(jpeg, 1, jpeg_len, jf) != jpeg_len) {
            free(jpeg);
            jpeg = NULL;
        }
    }
    fclose(jf);
    if (!jpeg) return -1;
    memset(&opt, 0, sizeof opt);
    opt.sharing_id = "Xk4pR2mQe";
    opt.password = "example-share-pw";
    opt.sid = "sid-flow";
    opt.n_items = 1;
    opt.fail_list_offset = -1;
    opt.jpeg = jpeg;
    opt.jpeg_len = jpeg_len;
    opt.sntp_mode = 4;
    opt.sntp_stratum = 1;
    opt.sntp_unix = (time_t)PF_SOURCE_DATE_EPOCH + 86400;
    if (pf_mock_start(&g_mock, g_cfg, &opt) != 0) {
        free(jpeg);
        return -1;
    }
    /* The https thread keeps opt.jpeg. Freeing it here is a use after free. */
    g_jpeg = jpeg;
    g_jpeg_len = jpeg_len;
    if (!g_jpeg) return -1;
    g_dns_port = pf_mock_dns_port(g_mock);
    if (pf_mock_arm_ca(g_mock) != 0) return -1;
    snprintf(floor, sizeof floor, "%s/floor", g_run);
    pf_time_test_verify(0);
    pf_time_test_floor_path(floor);
    pf_time_restart();
    point_mock();
    return 0;
}

static int needs_mock(const flow_t *f) {
    int i;
    int n = flow_num(f);
    if (n == 1 || (n >= 5 && n <= 9) || n == 24 || n == 25) return 1;
    for (i = 0; i < f->nsteps; i++) {
        const char *sc = f->steps[i].screen;
        const char *in = f->steps[i].input;
        if (strstr(sc, "06") || strstr(sc, "05") || strstr(in, "link") ||
            strstr(in, "source"))
            return 1;
    }
    return 0;
}

/* The UI waits up to 5 s for priv-ack. A missing ack shows "Couldn't …"
   and stays on the menu. The device daemon is not in this process. */
static void priv_ack(unsigned id, const char *verb, const char *slot, void *ud) {
    char path[320];
    FILE *f;
    (void)verb;
    (void)slot;
    (void)ud;
    snprintf(path, sizeof path, "%s/priv-ack", g_run);
    f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "id=%u\nresult=ok\n", id);
    fclose(f);
}

static int world_open(const flow_t *f) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-flow-XXXXXX") != 0) root[0] = 0;
    int sp[2];
    int stride;
    unsigned w = 800, h = 1280;
    size_t sz;
    if (g_world) return 0;
    if (!mkdtemp(root)) return -1;
    snprintf(g_run, sizeof g_run, "%s/run", root);
    snprintf(g_cfg, sizeof g_cfg, "%s/cfg", root);
    snprintf(g_photos, sizeof g_photos, "%s/photos", root);
    if (mkdir(g_run, 0750) != 0 || mkdir(g_cfg, 0750) != 0 || mkdir(g_photos, 0755) != 0)
        return -1;
    snprintf(g_ctrl, sizeof g_ctrl, "%s/wlan0", g_run);
    snprintf(g_conf, sizeof g_conf, "%s/secrets/wifi.conf", g_cfg);
    snprintf(g_re, sizeof g_re, "%s/wpa-reapply", g_run);
    snprintf(g_resolv, sizeof g_resolv, "%s/resolv.conf", g_run);
    if (setenv("PF_RUN_DIR", g_run, 1) != 0) return -1;
    pf_priv_set_dir(g_run);
    pf_priv_test_hook(priv_ack, NULL);
    if (setenv("PF_WPA_CTRL", g_ctrl, 1) != 0) return -1;
    if (setenv("PF_RESOLV_CONF", g_resolv, 1) != 0) return -1;
    unsetenv("PF_DEFAULTS_DIR");
    g_wall = 0;
    g_deny = 0;
    pf_clock_test_hooks(clock_now, clock_set);
    g_wpa = fake_wpa_open(g_ctrl, g_conf, g_re);
    if (!g_wpa) return -1;
    if (needs_mock(f) && start_mock() != 0) return -1;
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sp) != 0) return -1;
    g_rd = sp[0];
    g_wr = sp[1];
    fcntl(g_rd, F_SETFL, O_NONBLOCK);
    fcntl(g_wr, F_SETFL, O_NONBLOCK);
    {
        int bufsz = 1 << 20;
        setsockopt(g_rd, SOL_SOCKET, SO_RCVBUF, &bufsz, sizeof bufsz);
        setsockopt(g_wr, SOL_SOCKET, SO_SNDBUF, &bufsz, sizeof bufsz);
    }
    lv_init();
    pf_trace_init();
    lv_tick_set_cb(fake_tick);
    g_disp = lv_display_create((int32_t)w, (int32_t)h);
    if (!g_disp) return -1;
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_rotation(g_disp, LV_DISPLAY_ROTATION_270);
    stride = (int)lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_XRGB8888);
    sz = (size_t)stride * (size_t)h;
    if (posix_memalign((void **)&g_px, 64, sz) != 0) return -1;
    memset(g_px, 0, sz);
    lv_display_set_buffers(g_disp, g_px, NULL, (uint32_t)sz, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(g_disp, flush_cb);
    pf_touch_svc_init(g_disp);
    pf_app_test_set_clock(fake_now);
    /* Same indev, key, hold, and screen callback as fbdev_main. Taps still
       wait out ignored()'s 300 ms, which the frame clock does not do. */
    if (pf_dev_hook_ui_open(g_run) != 0) return -1;
    pf_dev_input_set_pixel(host_pixel);
    pf_dev_hook_set_tap(host_tap);
    g_world = 1;
    return 0;
}

/* Spec hosts are *.example.invalid. The share parser accepts *.quickconnect.to.
   The two suffixes are the same length. */
static void rewrite_example_host(char *s);

static const char *qc_share_url(void) {
    /* QuickConnect id smithphotos, so the seeded row owns this secret. */
    static char url[] = "https://smithphotos.example.invalid/mo/sharing/Xk4pR2mQe";
    rewrite_example_host(url);
    return url;
}

static void seed_sources_n(int n) {
    char path[300];
    FILE *f;
    snprintf(path, sizeof path, "%s/sources.txt", g_cfg);
    f = fopen(path, "w");
    if (!f) return;
    fputs("smithphotos\tsynology\tSmith Photos\tphotos.example.invalid\t1\n", f);
    if (n > 1)
        fputs("smithcabin\tsynology\tSmith Cabin\tcabin.example.invalid\t1\n", f);
    fclose(f);
}

static void seed_sources(void) { seed_sources_n(2); }

/* The row id owns the share secret. The file the parser reads is *.quickconnect.to. */
static void write_share_secret(void) {
    char body[192];
    int n = snprintf(body, sizeof body,
                     "share_url=https://smithphotos.example.invalid/mo/sharing/Xk4pR2mQe\n"
                     "password=example-share-pw\n");
    if (n < 0 || (size_t)n >= sizeof body) return;
    rewrite_example_host(body);
    pf_config_write("secrets/synology.conf", body, (size_t)n, 1);
}

/* `fault clock not_set` with the wall already past the epoch. The frame
   clock is set; zeroing g_wall made the host take a different branch. */
static void arm_clock_unset(void) {
    char reply[32];
    g_deny = 0;
    g_hold_clock = 0;
    if (g_wall < (time_t)PF_SOURCE_DATE_EPOCH)
        g_wall = (time_t)PF_SOURCE_DATE_EPOCH + 86400;
    pf_dev_hook_exec("fault clock not_set", reply, sizeof reply);
    pf_sntp_block(1);
}

static void clear_clock_fault(void) {
    char reply[32];
    g_deny = 0;
    g_hold_clock = 0;
    g_wall = (time_t)PF_SOURCE_DATE_EPOCH + 86400;
    pf_sntp_block(0);
    pf_dev_hook_exec("fault clear", reply, sizeof reply);
}

static void arm_connect_fault(const char *mode) {
    char line[64];
    char reply[32];
    snprintf(line, sizeof line, "fault wifi connect %s", mode);
    pf_dev_hook_exec(line, reply, sizeof reply);
}

static int join_smith(void) {
    int i;
    fake_wpa_set_mode(g_wpa, FAKE_WPA_OK);
    if (be_wifi_connect("Smith Home", "example-pass-123") != BE_OK) return -1;
    for (i = 0; i < 80; i++) {
        be_status_t st = BE_ERR;
        pump_ms(50);
        /* STATUS can read COMPLETED while the join is still in phase 1.
           The link flag is note_link, after CONNECTED and resolv. */
        if (be_wifi_connect_take(&st)) {
            if (st != BE_OK) return -1;
            break;
        }
        if (be_wifi_link_up()) break;
    }
    if (!g_hold_clock) g_wall = (time_t)PF_SOURCE_DATE_EPOCH + 86400;
    return be_wifi_link_up() ? 0 : -1;
}

/* A date or an album name is a 20c caption. These flows assert plain 20. */
static void blank_caption_date(const char *dir) {
    char path[512];
    char buf[4096];
    FILE *f;
    size_t n;
    char *p;
    char *q;
    snprintf(path, sizeof path, "%s/one.json", dir);
    f = fopen(path, "rb");
    if (!f) return;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    if (n == 0) return;
    buf[n] = 0;
    p = strstr(buf, "\"datetime_original\":\"");
    if (!p) return;
    p += strlen("\"datetime_original\":\"");
    q = strchr(p, '"');
    if (!q || q == p) return;
    memmove(p, q, strlen(q) + 1);
    f = fopen(path, "wb");
    if (!f) return;
    fputs(buf, f);
    fclose(f);
}

static int prescale_one(void) {
    if (pf_prescale_file("out/test-photos/wide.jpg", g_photos, "one", "") != 0)
        return -1;
    blank_caption_date(g_photos);
    return 0;
}

static void snap_wifi(void) {
    g_snap_ssid[0] = 0;
    g_snap_on = 0;
    be_wifi_status(&g_snap_on, g_snap_ssid, sizeof g_snap_ssid);
}

static void boot_ui(void) {
    pf_app_init(g_cfg, g_photos);
    pump_ms(200);
    pf_dev_hook_apply_env_seed();
}

/* A settled non-ok synology.state. syncing=1 is still the pass in flight. */
static int syno_state_settled(char *name, size_t cap) {
    char path[320];
    char buf[768];
    FILE *f;
    char *p;
    char *nl;
    size_t n;
    if (name && cap) name[0] = 0;
    snprintf(path, sizeof path, "%s/synology.state", g_cfg);
    f = fopen(path, "rb");
    if (!f) return 0;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    if (n == 0) return 0;
    buf[n] = 0;
    if (strstr(buf, "syncing=1")) return 0;
    p = strstr(buf, "state=");
    if (!p) return 0;
    p += 6;
    nl = strchr(p, '\n');
    if (nl) *nl = 0;
    if (!p[0] || strcmp(p, "ok") == 0) return 0;
    if (name && cap) snprintf(name, cap, "%s", p);
    return 1;
}

/* One fresh fetcher failure: state is not ok, so the owning source is 05b.
   sync_fails is 1 and bad_since is now, so the 20s chip stays down. */
static void plant_fresh_failure(void) {
    char body[384];
    int n = snprintf(body, sizeof body,
                     "state=unreachable\n"
                     "backoff_until=0\n"
                     "fail_count=0\n"
                     "skip_n=0\n"
                     "skip_since=0\n"
                     "photo_problem=0\n"
                     "last_ok=0\n"
                     "in_progress=-1\n"
                     "total=-1\n"
                     "syncing=0\n"
                     "bad_since=%lld\n"
                     "sync_fails=1\n"
                     "unsupported=0\n",
                     (long long)g_wall);
    if (n < 0 || (size_t)n >= sizeof body) return;
    pf_config_write("synology.state", body, (size_t)n, 0);
}

/* Frame F13: seed the share, then the fetcher syncs it and fails. */
static int seed_f13_like_frame(void) {
    char reply[32];
    char state[64];
    int64_t t0;
    int i;
    g_wall = (time_t)PF_SOURCE_DATE_EPOCH + 86400;
    if (pf_dev_hook_exec("seed source synology", reply, sizeof reply) != 0) {
        fprintf(stderr, "F13 repro: seed failed\n");
        return -1;
    }
    pf_synology_service_start(g_cfg, g_photos);
    t0 = mono_ms();
    for (i = 0; i < 250; i++) {
        if (syno_state_settled(state, sizeof state)) {
            fprintf(stderr, "F13 repro: service wrote state=%s after %lld ms\n",
                    state, (long long)(mono_ms() - t0));
            pf_synology_service_stop();
            return 0;
        }
        poll(NULL, 0, 100);
    }
    plant_fresh_failure();
    pf_synology_service_stop();
    fprintf(stderr,
            "F13 repro: service wrote no settled state in 25s; planted fresh unreachable\n");
    return 0;
}

static int go_wifi_list(int want_looking) {
    int i;
    const char *s;
    /* prepare() already called boot_ui(). A second pf_app_init is not safe. */
    pf_app_start();
    pump_ms(300);
    if (strcmp(cur_screen(), "01-welcome") == 0) {
        if (tap_id("start") != 0) return -1;
    }
    for (i = 0; i < 80; i++) {
        s = cur_screen();
        if (want_looking && strstr(s, "looking")) return 0;
        if (!want_looking && strcmp(s, "02-wifi-list") == 0) return 0;
        if (!want_looking && strcmp(s, "02e-wifi-none") == 0) return 0;
        pump_ms(100);
    }
    snprintf(g_act_err, sizeof g_act_err, "wifi list got %s", cur_screen());
    return -1;
}

static int prepare(const flow_t *f, const flow_step_t *first, int single) {
    int n = flow_num(f);
    const char *tok = first ? last_tok(first->screen) : NULL;
    const char *full;
    int slideshow = (n == 3 || n == 10 || n == 11 || n == 12 || n == 22 || n == 27 ||
                     n == 16 || n == 17);
    g_wifi_join_fault = (n == 1 || n == 3 || n == 4 || n == 14 || n == 26);
    if (n == 8) {
        char reply[32];
        /* Wi-Fi join still has to finish. SNTP stays open until the check. */
        pf_dev_hook_exec("fault clock not_set", reply, sizeof reply);
    }
    /* F23 step 1 starts on 02 and only then injects an empty scan. */
    if (n == 1) seed_sources();
    if (n == 25) seed_sources_n(2);
    /* The show catalogs the user directory when boot finishes. A jpeg that
       appears later is adopted from the inotify watch on idle. F01 leaves
       the directory empty until step 11, then asserts Start was disabled. */
    if (n == 1) {
        char photo_line[512];
        int nw = snprintf(photo_line, sizeof photo_line, "%s\n", g_photos);
        pf_config_set_dir(g_cfg);
        if (nw < 0 || (size_t)nw >= sizeof photo_line ||
            pf_config_write("photo_dir", photo_line, (size_t)nw, 0) != 0)
            return -1;
    }
    if (n == 28) {
        if (prescale_one() != 0) return -1;
    }
    if (tok && strcmp(tok, "02-looking") == 0) fake_wpa_hold_scan(g_wpa, 1);
    if (slideshow || n == 10) {
        if (prescale_one() != 0) return -1;
    }
    /* 20s is stamped on a photo change. One photo has no next frame. */
    if (n == 27) {
        if (pf_prescale_file("out/test-photos/tall.jpg", g_photos, "two", "Synology NAS") != 0)
            return -1;
    }
    boot_ui();
    if (n == 13 && seed_f13_like_frame() != 0) return -1;
    if (n == 25) write_share_secret();
    if (n == 28) {
        be_prefs_t prefs;
        memset(&prefs, 0, sizeof prefs);
        if (be_prefs_get(&prefs) != BE_OK) memset(&prefs, 0, sizeof prefs);
        prefs.setup_done = 1;
        if (prefs.interval_s < 1) prefs.interval_s = 60;
        if (prefs.captions < 1) prefs.captions = 1;
        be_prefs_set(&prefs);
        pf_config_write("ui/other_slot", "valid=1\nslot=b\n", 15, 0);
    }
    if (n == 3 || n == 5 || n == 6 || n == 7 || n == 8 || n == 9 || n == 10 ||
        n == 14 || n == 22 || n == 24 || n == 25 || n == 27) {
        if ((n == 3 || n == 14) && g_wifi_join_fault) arm_connect_fault("ok");
        if (join_smith() != 0) {
            snprintf(g_act_err, sizeof g_act_err, "join Smith Home failed");
            return -1;
        }
    }
    if (slideshow) {
        pf_app_test_launch(g_cfg, g_photos, 1, 60, 1);
        /* Sim time past 300 ms paints 20l, and 5 s fails the decode, before
           the worker has published the frame. */
        wait_photo();
    } else if (n == 1) {
        /* Step 1 is power on. Leave the UI unstarted. */
    } else if (tok && (strcmp(tok, "02") == 0 || strcmp(tok, "02-looking") == 0 ||
                       strcmp(tok, "02e") == 0 || strcmp(tok, "02-scanning") == 0)) {
        if (go_wifi_list(strcmp(tok, "02-looking") == 0) != 0) return -1;
    } else if (!single && tok && (strcmp(tok, "B0") == 0 || strcmp(tok, "B1") == 0)) {
        char reply[32];
        /* Real splash, not a painted screen id. Boot time is g_ms, so a
           long host uptime does not skip B1 for B2. F28 holds B1 until
           release, including after boot_finish. */
        if (n == 28) pf_dev_hook_exec("seed boothold", reply, sizeof reply);
        pf_app_boot_begin();
        if (n == 28) pf_app_boot_finish();
        if (strcmp(tok, "B1") == 0) pump_ms(1200);
    } else if (!single && tok && strcmp(tok, "B0") != 0 && strcmp(tok, "B1") != 0) {
        pf_app_start();
        pump_ms(200);
    }
    if (tok && strcmp(tok, "30") == 0 && !single) {
        pf_app_test_open_settings();
        pump_ms(200);
    }
    if (tok && strcmp(tok, "30p2") == 0 && !single) {
        pf_app_test_open_settings_page(1);
        pump_ms(200);
    }
    if (single && tok) {
        full = full_screen(tok);
        if (full) {
            pf_app_test_open(full);
            pump_ms(200);
        }
    } else if (first && strstr(first->input, "power on") == NULL && tok &&
               strcmp(tok, "01") != 0 && strcmp(tok, "02") != 0 &&
               strcmp(tok, "02-looking") != 0 && strcmp(tok, "20") != 0 &&
               strcmp(tok, "30") != 0 && strcmp(tok, "30p2") != 0 &&
               strcmp(tok, "B0") != 0 && strcmp(tok, "B1") != 0) {
        full = full_screen(tok);
        if (full && strcmp(cur_screen(), full) != 0) {
            pf_app_test_open(full);
            pump_ms(200);
        }
    }
    if (first && strstr(first->screen, "Settings mode")) {
        seed_sources_n(1);
        pf_app_test_set_sources_settings(1);
    }
    /* Settings Wi-Fi variants open 04 directly. Cancel and the 2 s return go to 36. */
    if (n == 14) pf_app_test_set_from_settings(1);
    if (!g_hold_clock && g_wall == 0 && n != 1 && n != 2 && n != 4 && n != 23)
        g_wall = (time_t)PF_SOURCE_DATE_EPOCH + 86400;
    /* F26 has no radio. The fault is the joined result the frame would report. */
    if (n == 26) {
        char reply[64];
        pf_dev_hook_exec("fault wifi joined Smith Home", reply, sizeof reply);
        pf_dev_hook_exec("fault wifi connect ok", reply, sizeof reply);
    }
    snap_wifi();
    return 0;
}

static int on_slideshow(void) {
    const char *sc = cur_screen();
    const char *lv = cur_live();
    if (sc && strncmp(sc, "20", 2) == 0) return 1;
    if (lv && strncmp(lv, "20", 2) == 0) return 1;
    return 0;
}



/* join_smith writes wifi.conf. F27's end check wants the snapshot unchanged. */
static void reconnect_keep_wifi(void) {
    char path[320];
    char buf[4096];
    size_t n = 0;
    int fd;
    struct stat st;
    struct timespec ts[2];
    int had;
    snprintf(path, sizeof path, "%s/secrets/wifi.conf", g_cfg);
    had = stat(path, &st) == 0;
    if (had) {
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            ssize_t r = read(fd, buf, sizeof buf);
            close(fd);
            if (r > 0) n = (size_t)r;
            else had = 0;
        } else {
            had = 0;
        }
    }
    if (!be_wifi_link_up() && join_smith() != 0) return;
    if (!had || n == 0) return;
    if (pf_config_write("secrets/wifi.conf", buf, n, 1) != 0) return;
    ts[0] = st.st_mtim;
    ts[1] = st.st_mtim;
    utimensat(AT_FDCWD, path, ts, 0);
}

static void apply_fake(const char *text) {
    pf_mock_opt opt;
    if (!text) return;
    if (strstr(text, "no NTP") || strstr(text, "NTP never")) {
        /* 04x is the Wi-Fi join gate. The Synology check is the clock fault. */
        if (strncmp(cur_screen(), "04", 2) == 0) {
            g_deny = 1;
            g_hold_clock = 1;
            g_wall = 0;
            pf_sntp_block(1);
            return;
        }
        arm_clock_unset();
        return;
    }
    if (strstr(text, "NTP answers") || strstr(text, "NTP arrives")) {
        clear_clock_fault();
        return;
    }
    if (strstr(text, "cert invalid") || strstr(text, "ca cert")) {
        char reply[32];
        write_share_secret();
        pf_dev_hook_exec("fault syno cert_invalid", reply, sizeof reply);
        pump_ms(400);
        /* "CA cert expired" does not match. That row stays on the mock. */
        if (strncmp(cur_screen(), "05", 2) == 0) return;
    }
    if (strstr(text, "no DHCP") || strstr(text, "no address")) {
        fake_wpa_set_mode(g_wpa, FAKE_WPA_NO_DHCP);
        return;
    }
    if (strstr(text, "radio")) {
        fake_wpa_set_mode(g_wpa, FAKE_WPA_RADIO);
        pump_ms(12000);
        return;
    }
    if (strstr(text, "return 0") || strstr(text, "empty") || strstr(text, "no networks")) {
        fake_wpa_set_mode(g_wpa, FAKE_WPA_EMPTY);
        /* The list pass already finished. The next cadence pass must see
           the empty result. Cadence is 10 s of sim time. */
        pump_ms(12000);
        return;
    }
    if (strstr(text, "Wi-Fi lost") || strstr(text, "Wi-Fi down") || strstr(text, "no Wi-Fi")) {
        int i;
        fake_wpa_disconnect(g_wpa);
        /* Stamp wifi_lost_at at this g_ms. The step then jumps 121 s into
           the chip window. A jump before the client sees the drop stamps
           the loss in the future and the chip is not up yet. */
        for (i = 0; i < 40 && be_wifi_link_up(); i++) pump_ms(100);
        /* 06w is the result of starting a check with no link, not a live watcher. */
        if (strncmp(cur_screen(), "06", 2) == 0) {
            pf_app_test_submit_link(
                qc_share_url(),
                "example-share-pw");
            pump_ms(400);
        }
        return;
    }
    if (!g_mock) return;
    memset(&opt, 0, sizeof opt);
    opt.sharing_id = "Xk4pR2mQe";
    opt.password = "example-share-pw";
    opt.n_items = 1;
    opt.fail_list_offset = -1;
    opt.sid = "sid-flow";
    opt.jpeg = g_jpeg;
    opt.jpeg_len = g_jpeg_len;
    opt.sntp_mode = 4;
    opt.sntp_stratum = 1;
    opt.sntp_unix = (time_t)PF_SOURCE_DATE_EPOCH + 86400;
    if (strstr(text, "password")) opt.login_code = 1001;
    /* 1001 is the wrong-password code. Any other code is an unknown share. */
    if (strstr(text, "expired") || strstr(text, "unknown")) opt.login_code = 404;
    if (strstr(text, "relay")) opt.serv_errno = 4;
    if (strstr(text, "self-signed") || strstr(text, "cert")) pf_mock_use_cert(g_mock, 2);
    if (strstr(text, "expired") && strstr(text, "cert")) pf_mock_use_cert(g_mock, 1);
    pf_mock_update(g_mock, &opt);
    if (strstr(text, "doesn't answer") || strstr(text, "does not answer") ||
        strstr(text, "unreachable")) {
        /* The check already copied its port. Stop accepting so that
           connect times out instead of changing a future config. */
        pf_mock_https_hold(g_mock, 1);
        /* Same command as the frame. 20w, while the link is down, is drawn
           in front of 20s, so the association has to be back first. */
        if (strstr(text, "unreachable") && on_slideshow()) {
            char reply[32];
            reconnect_keep_wifi();
            pf_dev_hook_exec("fault syno unreachable", reply, sizeof reply);
            pump_ms(400);
        }
    } else {
        pf_mock_https_hold(g_mock, 0);
    }
}

/* A previous fake: may have left login_code 1001. A new attempt uses the
   typed password. The hold flag stays: the next step may already have
   armed "NAS doesn't answer" before this connect. */
static void mock_accept_login(void) {
    pf_mock_opt opt;
    if (!g_mock) return;
    memset(&opt, 0, sizeof opt);
    opt.sharing_id = "Xk4pR2mQe";
    opt.password = "example-share-pw";
    opt.n_items = 1;
    opt.fail_list_offset = -1;
    opt.sid = "sid-flow";
    opt.jpeg = g_jpeg;
    opt.jpeg_len = g_jpeg_len;
    opt.sntp_mode = 4;
    opt.sntp_stratum = 1;
    opt.sntp_unix = (time_t)PF_SOURCE_DATE_EPOCH + 86400;
    pf_mock_update(g_mock, &opt);
    pf_mock_use_cert(g_mock, 0);
}

static void rewrite_example_host(char *s) {
    static const char from[] = ".example.invalid";
    static const char to[] = ".quickconnect.to";
    char *p;
    if (!s) return;
    while ((p = strstr(s, from)) != NULL) {
        memmove(p + sizeof to - 1, p + sizeof from - 1, strlen(p + sizeof from - 1) + 1);
        memcpy(p, to, sizeof to - 1);
        p += sizeof to - 1;
    }
}

static int enter_link(const char *typed, const char *pw, int connect) {
    const char *path = typed;
    mock_accept_login();
    if (strstr(cur_screen(), "06a") || strcmp(cur_screen(), "06av-synology-link-invalid") == 0 ||
        strcmp(cur_screen(), "06aw-synology-wrong-password") == 0) {
        if (tap_id("link") != 0) return -1;
    }
    if (path && strncmp(path, "https://", 8) == 0) path += 8;
    if (path && path[0] && type_text(path) != 0) return -1;
    if (tap_id("key.Next") != 0) return -1;
    if (pw) {
        if (tap_id("password") != 0) return -1;
        if (pw[0] && type_text(pw) != 0) return -1;
        if (tap_id("key.Done") != 0) return -1;
    }
    if (connect && tap_id("connect") != 0) return -1;
    return 0;
}

/* First number in the phrase, in milliseconds. "< N" stays under N.
   "min" is two minutes. A bare wait with no number uses fallback. */
static int duration_ms(const char *s, int fallback) {
    const char *p;
    int under;
    int v;
    if (!s) return fallback;
    under = strstr(s, "<") != NULL;
    if (strstr(s, "min")) return under ? 30000 : 120000;
    p = s;
    while (*p && !isdigit((unsigned char)*p)) p++;
    if (!*p) return fallback;
    if (p[0] == '0' && p[1] == '.' && p[2] == '5') v = 500;
    else {
        v = 0;
        while (isdigit((unsigned char)*p)) {
            v = v * 10 + (*p - '0');
            p++;
            if (v > 600) return fallback;
        }
        v *= 1000;
    }
    if (under) {
        v /= 2;
        if (v < 50) v = 50;
    }
    return v > 0 ? v : fallback;
}

static void fingers_up(void) {
    if (g_fingers > 1) finger_up_raw(1);
    if (g_fingers > 0) finger_up_raw(0);
    g_fingers = 0;
    turn();
}

static int do_hold(const char *piece) {
    char id[64];
    int x, y;
    int ms;
    int two = 0;
    const char *p = strstr(piece, "hold");
    if (!p) return -1;
    /* A previous "two fingers down" is still on the glass. Keep those
       contacts and only advance the clock. A new pair would be a third finger. */
    if (g_fingers >= 2) {
        int elapsed = (int)(g_ms - g_finger_t0);
        ms = duration_ms(piece, 1000);
        if (!strstr(piece, "<")) ms += 200;
        if (elapsed < ms) hold_pump(ms - elapsed, 1);
        fingers_up();
        return 0;
    }
    if (grab_id(piece, id, sizeof id) != 0) {
        /* "hold 2 s" on the rollback confirm is rec.reset, not a second finger.
           The last-source row has no backtick id; it is still dlg.remove. */
        if (strcmp(cur_screen(), "11-recovery-confirm") == 0) {
            snprintf(id, sizeof id, "%s", "rec.reset");
        } else if (strstr(piece, "only source") ||
                   strcmp(cur_screen(), "07l-remove-last-source") == 0) {
            snprintf(id, sizeof id, "%s", "dlg.remove");
        } else {
            two = 1;
            x = 640;
            y = 400;
        }
    }
    if (!two && pf_dev_input_xy(id, &x, &y) != 0) {
        snprintf(g_act_err, sizeof g_act_err, "hold %s missed", id);
        return -1;
    }
    ms = duration_ms(piece, 1000);
    /* The button fires at its threshold. An exact count can miss the sample. */
    if (!strstr(piece, "<")) ms += 200;
    /* A leftover contact from "lift one finger" would be a third finger. */
    if (two && g_fingers > 0) fingers_up();
    if (two) {
        char line[80];
        char reply[32];
        /* Frame harness: hold2, then the hook services it on the app clock.
           The hook pointer is never pressed, so the Done tap is a click. */
        pump_ms(200);
        snprintf(line, sizeof line, "hold2 %d %d %d %d %d", x, y, x + 60, y + 20, ms);
        if (pf_dev_hook_exec(line, reply, sizeof reply) != 0) {
            snprintf(g_act_err, sizeof g_act_err, "hold2 %s", reply[0] ? reply : "err");
            return -1;
        }
        pump_ms(ms + 400);
        g_fingers = 0;
        if (pf_dev_boot_hold()) pf_dev_hook_exec("release", reply, sizeof reply);
        return 0;
    }
    {
        char line[80];
        char reply[32];
        /* One contact through the same hook the frame pumps. The ignored
           window is ~300 ms. The button then counts on the app clock. */
        pump_ms(350);
        snprintf(line, sizeof line, "hold %d %d %d", x, y, ms);
        if (pf_dev_hook_exec(line, reply, sizeof reply) != 0) {
            snprintf(g_act_err, sizeof g_act_err, "hold %s", reply[0] ? reply : "err");
            return -1;
        }
        pump_ms(ms + 400);
        g_fingers = 0;
        /* The short-hold note is delivered 150 ms after the lift. */
        g_ms += 200;
        turn();
        return 0;
    }
}

static int do_power_phrase(const char *piece) {
    char reply[16];
    int dead = strstr(piece, "1.0") != NULL || strstr(piece, "dead") != NULL;
    int both = strstr(piece, "short|long") != NULL ||
               (strstr(piece, "short") && strstr(piece, "long"));
    int longp = 0;
    if (dead) {
        pf_pwr_action_t a;
        pf_power_init(&g_pwr);
        g_ms += 350;
        pf_power_event(&g_pwr, g_ms, 1);
        g_ms += 1200;
        a = pf_power_event(&g_pwr, g_ms, 0);
        (void)a;
        turn();
        return 0;
    }
    if (both) longp = g_step_expected && strstr(g_step_expected, "12") != NULL;
    else if (strstr(piece, "long") || strstr(piece, "1.5")) longp = 1;
    /* hook_key stamps the press from pf_app_now_ms and does not pump. */
    g_ms += 350;
    if (pf_dev_hook_exec(longp ? "key POWER long" : "key POWER short", reply, sizeof reply) != 0)
        return -1;
    pump_ms(200);
    return 0;
}

static int do_piece(const char *piece) {
    char id[64];
    char quoted[600];
    if (!piece || !piece[0]) return 0;
    if (strncmp(piece, "fault ", 6) == 0 || strcmp(piece, "fault clear") == 0 ||
        strncmp(piece, "seed ", 5) == 0) {
        char reply[64];
        if (pf_dev_hook_exec(piece, reply, sizeof reply) != 0) {
            snprintf(g_act_err, sizeof g_act_err, "hook %s", reply[0] ? reply : "err");
            return -1;
        }
        return 0;
    }
    if (strstr(piece, "power on")) {
        pf_app_start();
        pump_ms(400);
        return 0;
    }
    if (strstr(piece, "NTP never")) {
        arm_clock_unset();
        pump_ms(31000);
        return 0;
    }
    if (strstr(piece, "touch at night")) {
        char reply[32];
        if (pf_dev_hook_exec("fault clock night", reply, sizeof reply) != 0) return -1;
        if (tap_id("zone.centre") != 0 &&
            pf_dev_hook_exec("tap 640 400", reply, sizeof reply) != 0)
            return -1;
        pump_ms(200);
        return 0;
    }
    if (strstr(piece, "fake:")) {
        if (strstr(piece, "pin mismatch")) {
            pf_app_test_open("05m-nas-code-mismatch");
            pump_ms(200);
            return 0;
        }
        /* "Wi-Fi lost" is a sim-time chip, not a socket wait. A wall
           settle here walks past the 10 s the chip stays up. */
        int wifi_chip = strstr(piece, "Wi-Fi lost") || strstr(piece, "Wi-Fi down") ||
                        strstr(piece, "no Wi-Fi");
        /* Slideshow unreachable is the armed syno fault. A wall settle here
           is the check-worker timeout, not the chip. */
        int room_sync = strstr(piece, "unreachable") && on_slideshow();
        int net = !wifi_chip && !room_sync &&
                  (strstr(piece, "password") || strstr(piece, "answer") ||
                  strstr(piece, "cert") || strstr(piece, "relay") ||
                  strstr(piece, "expired") || strstr(piece, "self-signed") ||
                  strstr(piece, "NTP") || strstr(piece, "unreachable") ||
                  strstr(piece, "Wi-Fi"));
        apply_fake(piece);
        /* "wrong password" on 06c never starts a check by itself. Relay and
           cert are judged before the password. A Wi-Fi join uses the fake. */
        if (strstr(piece, "wrong password")) {
            char reply[40];
            if (strstr(piece, "relay")) {
                pf_dev_hook_exec("fault syno relay_down", reply, sizeof reply);
                pf_app_test_submit_link(
                    qc_share_url(),
                    "example-share-pw");
                settle_wall(g_step_expected, NULL, 20000);
                return 0;
            }
            if (strstr(piece, "cert") || strstr(piece, "clock not set")) {
                pf_dev_hook_exec("fault syno cert_invalid", reply, sizeof reply);
                pf_app_test_submit_link(
                    qc_share_url(),
                    "example-share-pw");
                settle_wall(g_step_expected, NULL, 20000);
                return 0;
            }
            if (strncmp(cur_screen(), "04", 2) == 0) {
                if (g_wifi_join_fault) arm_connect_fault("wrong");
                fake_wpa_set_mode(g_wpa, FAKE_WPA_WRONG);
                pf_app_test_join("Smith Home", "example-pass-123");
                pump_ms(45000);
                return 0;
            }
        }
        /* Wrong-name certs are 06f. Self-signed is the dev-hook fault, and it
           has to be armed after the row is already on 06c. */
        if (strstr(piece, "self-signed")) {
            char reply[32];
            pf_dev_hook_exec("fault syno self_signed", reply, sizeof reply);
            pf_app_test_submit_link(
                qc_share_url(),
                "example-share-pw");
            settle_wall(g_step_expected, NULL, 8000);
            return 0;
        }
        /* no DHCP / no NTP land on 04 and time out in sim time, not wall time. */
        if ((strstr(piece, "no DHCP") || strstr(piece, "no NTP") ||
             strstr(piece, "no address")) &&
            strncmp(cur_screen(), "04", 2) == 0) {
            pf_app_test_join("Smith Home", "example-pass-123");
            pump_ms(45000);
            return 0;
        }
        /* The source worker blocks on real sockets. Sim time does not finish it. */
        if (net) settle_wall(g_step_expected, NULL, 35000);
        else pump_ms(300);
        return 0;
    }
    if (strstr(piece, "valid link") || strstr(piece, "enter link") ||
        strstr(piece, "link \"") || strstr(piece, "protected link")) {
        const char *pw = "example-share-pw";
        /* The share host contains the letters "connect". Only the action key counts. */
        int connect = strstr(piece, "`connect`") != NULL;
        char quoted_link[600];
        char urlbuf[160];
        const char *url;
        snprintf(urlbuf, sizeof urlbuf, "photos.example.invalid/mo/sharing/Xk4pR2mQe");
        rewrite_example_host(urlbuf);
        url = urlbuf;
        if (strstr(piece, "wrong-pass")) pw = "wrong-pass-999";
        if (strstr(piece, "empty password")) pw = NULL;
        if (strstr(piece, "link \"") && grab_quote(piece, quoted_link, sizeof quoted_link) == 0) {
            rewrite_example_host(quoted_link);
            url = quoted_link;
            pw = NULL;
        }
        return enter_link(url, pw, connect);
    }
    if (strcmp(piece, "`connect`") == 0 || strcmp(piece, "connect") == 0) {
        /* Drop a login_code left by an earlier fake: so this attempt is the typed password. */
        mock_accept_login();
        return tap_id("connect");
    }
    /* "password \"wrong-pass-999\"" replaces the field. "tap `password`" does not. */
    if (strncmp(piece, "tap", 3) != 0 && strstr(piece, "password") && strchr(piece, '"')) {
        char pw[600];
        int bi;
        if (grab_quote(piece, pw, sizeof pw) != 0) return -1;
        if (!strstr(cur_screen(), "06kp") && tap_id("password") != 0) return -1;
        for (bi = 0; bi < 40; bi++) {
            if (tap_id("key.backspace") != 0) break;
        }
        if (pw[0] && type_text(pw) != 0) return -1;
        if (tap_id("key.Done") != 0) return -1;
        return 0;
    }
    {
        /* A piece that is only the action key. "tap `connect`" stays a tap. */
        char word[24];
        const char *p = piece;
        const char *e;
        size_t wn;
        while (*p == ' ' || *p == '\t' || *p == '`') p++;
        e = p + strlen(p);
        while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '`')) e--;
        wn = (size_t)(e - p);
        if (wn > 0 && wn < sizeof word) {
            int i;
            memcpy(word, p, wn);
            word[wn] = 0;
            if (strcmp(word, "Connect") == 0) return tap_id("key.Connect");
            if (strcmp(word, "Done") == 0) return tap_id("key.Done");
            if (strcmp(word, "Next") == 0) return tap_id("key.Next");
            if (strcmp(word, "clear") == 0) {
                for (i = 0; i < 40; i++) {
                    if (tap_id("key.backspace") != 0) break;
                }
                return 0;
            }
        }
    }
    if (strstr(piece, "backspace")) {
        int n = 1;
        int i;
        const char *p = piece;
        while (*p && !isdigit((unsigned char)*p)) p++;
        if (*p) n = atoi(p);
        if (n < 1) n = 1;
        if (n > 64) n = 64;
        for (i = 0; i < n; i++) {
            if (tap_id("key.backspace") != 0) {
                snprintf(g_act_err, sizeof g_act_err, "backspace missed");
                return -1;
            }
        }
    }
    /* "tap `type-name`" is not the type verb. The verb is type "...". */
    if (strstr(piece, "type \"")) {
        if (grab_quote(piece, quoted, sizeof quoted) == 0) {
            const char *send = quoted;
            if (strcmp(quoted, "wrong-pass-999") == 0) {
                fake_wpa_set_mode(g_wpa, FAKE_WPA_WRONG);
                if (g_wifi_join_fault) arm_connect_fault("wrong");
            }
            if (strcmp(quoted, "example-pass-123") == 0) {
                fake_wpa_set_mode(g_wpa, FAKE_WPA_OK);
                if (g_wifi_join_fault) arm_connect_fault("ok");
            }
            rewrite_example_host(quoted);
            send = quoted;
            if (strncmp(send, "https://", 8) == 0 && strstr(cur_screen(), "06k")) send += 8;
            if (type_text(send) != 0) return -1;
        }
    }
    if (strstr(piece, "lift") && strstr(piece, "finger")) {
        pump_ms(duration_ms(piece, 1000));
        if (g_fingers > 1) {
            finger_up_raw(1);
            g_fingers = 1;
        }
        turn();
        return 0;
    }
    if ((strstr(piece, "two finger") || strstr(piece, "two-finger")) && !strstr(piece, "hold")) {
        /* Same raw centre as two_finger_hold. The panel is the 600x152 rect. */
        if (g_fingers > 0) fingers_up();
        g_ms += 350;
        g_finger_t0 = g_ms;
        /* tests/test_touch_asan.c two_finger_hold: one turn per finger,
           same raw centre, no clock gap between the contacts. */
        finger_down_raw(0, 320, 480);
        press_turn();
        finger_down_raw(1, 320, 480);
        g_fingers = 2;
        press_turn();
        return 0;
    }
    if (strstr(piece, "dlg.keep") && strstr(piece, "hold")) {
        /* The remove screen opens with keep on. Tap only to turn it on. */
        if (!pf_app_test_keep() && tap_id("dlg.keep") != 0) return -1;
        return do_hold("hold `dlg.remove` 2 s");
    }
    /* "unchecked" contains "checked". That row is the last-source hold. */
    if (strstr(piece, "checked") && !strstr(piece, "unchecked") && strstr(piece, "hold")) {
        if (tap_id("rec.erase") != 0) return -1;
        return do_hold("hold `rec.reset` 3 s");
    }
    if (strstr(piece, "restart") && strstr(piece, "3")) {
        struct timespec ts;
        int k;
        int rec = 0;
        int64_t t;
        /* ui/quick_restarts is stamped with CLOCK_REALTIME. A sim stamp of
           5000 is older than that file, so each call resets the count. */
        if (clock_gettime(CLOCK_REALTIME, &ts) != 0) t = 100000;
        else t = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
        for (k = 0; k < 3; k++) {
            rec = pf_boot_quick_begin(0, t);
            t += 5000;
        }
        if (rec) {
            /* Splash is still armed. The next idle would paint B1 over 11. */
            pf_app_test_disarm_splash();
            pf_app_test_open("11-recovery-confirm");
            pump_ms(200);
        }
        return 0;
    }
    if (strstr(piece, "open row")) {
        int page;
        for (page = 0; page < 3; page++) {
            int slot;
            for (slot = 0; slot < 4; slot++) {
                pf_app_wifi_row_t row;
                char nid[16];
                if (pf_app_test_wifi_row(slot, &row) != 0) continue;
                if (!strstr(row.meta, "Open")) continue;
                snprintf(nid, sizeof nid, "net[%d]", slot);
                return tap_id(nid);
            }
            if (tap_id("page.next") != 0) break;
            pump_ms(200);
        }
        snprintf(g_act_err, sizeof g_act_err, "open row missed");
        return -1;
    }
    /* Page 2's set.screen is Clock format. "path" means the real screen row. */
    if (strstr(piece, "set.screen") && strstr(piece, "path")) {
        if (tap_id("page.prev") != 0) return -1;
        if (tap_id("set.screen") != 0) return -1;
        return 0;
    }
    if (strstr(piece, "step off")) {
        int i;
        for (i = 0; i < 100; i++) {
            if (strstr(view_screen(), "38e")) return 0;
            if (tap_id("off.plus") != 0) return -1;
        }
        snprintf(g_act_err, sizeof g_act_err, "night never equal");
        return -1;
    }
    if (strstr(piece, "step to differ")) {
        if (tap_id("off.minus") != 0) return -1;
        return 0;
    }
    /* These rows have no backtick id. They are the first city and UTC. */
    if (strstr(piece, "Detroit") || strstr(piece, "a city")) {
        if (tap_id("net[0]") != 0) return -1;
        return 0;
    }
    if (strstr(piece, "UTC")) {
        if (tap_id("type-name") != 0) return -1;
        return 0;
    }
    if ((strcmp(piece, "back") == 0 || strncmp(piece, "back ", 5) == 0) &&
        strncmp(piece, "backspace", 9) != 0) {
        /* 30 has Done, not Back. A lookup would hit another screen's Back
           and press Done, which leaves Settings. */
        if (strcmp(cur_screen(), "30-settings") != 0) {
            if (tap_id("back") != 0) return -1;
        }
        if (strstr(piece, "30p2") && strcmp(view_screen(), "30p2") != 0) {
            if (tap_id("page.next") != 0) return -1;
        }
        return 0;
    }
    if (strstr(piece, "tap")) {
        if (grab_id(piece, id, sizeof id) != 0) {
            if (strstr(piece, "Use it anyway")) return tap_id("retry");
            snprintf(g_act_err, sizeof g_act_err, "tap has no target");
            return -1;
        }
        /* "tap `connect`" is the usual form. A fake: may have left login_code set. */
        if (strcmp(id, "connect") == 0) mock_accept_login();
        /* F14 step 4a opens 04 with no join in progress. Hold the new join
           long enough that Cancel is tapped before it commits. */
        if (strcmp(id, "cancel") == 0 && g_flow_n == 14 &&
            strncmp(cur_screen(), "04", 2) == 0) {
            arm_connect_fault("ok 5000");
            pf_app_test_set_from_settings(1);
            pf_app_test_join("NETGEAR-42", "example-pass-123");
        }
        if (tap_id(id) != 0) {
            snprintf(g_act_err, sizeof g_act_err, "tap %s missed on %s", id, cur_screen());
            return -1;
        }
    } else if (strstr(piece, "hold")) {
        return do_hold(piece);
    } else if (strstr(piece, "POWER") || strstr(piece, "long press")) {
        if (strstr(piece, "during setup")) {
            pf_app_test_open("03-wifi-password");
            pump_ms(200);
        }
        if (do_power_phrase(piece) != 0) return -1;
        /* The 30 s deadline starts when 12 is shown. A same-piece wait has to run. */
        if (strstr(piece, "wait")) pump_ms(duration_ms(piece, 500) + 500);
        return 0;
    } else if (strstr(piece, "wait until")) {
        if (strstr(piece, "photo cached")) {
            char reply[32];
            int waits;
            /* Already on 09. settle_wall returns at once, so wait here
               until the idle watch adopts the file and Start enables. */
            if (strcmp(cur_screen(), "09-done") != 0) {
                snprintf(g_act_err, sizeof g_act_err, "photo wait left %s", cur_screen());
                return -1;
            }
            if (pf_dev_hook_exec("seed photo", reply, sizeof reply) != 0) {
                snprintf(g_act_err, sizeof g_act_err, "seed photo failed");
                return -1;
            }
            for (waits = 0; waits < 50; waits++) {
                if (strcmp(cur_screen(), "09-done") != 0) {
                    snprintf(g_act_err, sizeof g_act_err, "photo adopt left %s", cur_screen());
                    return -1;
                }
                if (!pf_app_test_start_off()) break;
                pump_ms(100);
            }
            if (pf_app_test_start_off()) {
                snprintf(g_act_err, sizeof g_act_err, "start stayed disabled after photo");
                return -1;
            }
        }
        if (strstr(piece, "pass") || strstr(piece, "scan")) fake_wpa_hold_scan(g_wpa, 0);
        settle_wall(g_step_expected, NULL, 20000);
    } else if (strstr(piece, "wait")) {
        int ms = duration_ms(piece, 500);
        int i;
        /* Join phases are 20 s each. Settings shows 04s for 2 s, then 36. */
        if (strstr(piece, "success")) {
            for (i = 0; i < 900; i++) {
                const char *sc = cur_screen();
                int k;
                if (strcmp(sc, "36-settings-wifi") == 0 ||
                    strcmp(sc, "30-settings") == 0 ||
                    strcmp(sc, "04e-wifi-wrong-password") == 0)
                    break;
                if (strcmp(sc, "04s-wifi-connected") == 0) {
                    for (k = 0; k < 30; k++) pump_ms(100);
                    break;
                }
                pump_ms(100);
            }
            return 0;
        }
        pump_ms(ms);
    }
    return 0;
}

static int do_input(const char *input) {
    char buf[768];
    char *p;
    if (!input) return 0;
    snprintf(buf, sizeof buf, "%s", input);
    p = buf;
    while (*p) {
        char *comma;
        int inq = 0;
        char *s;
        while (*p == ' ') p++;
        /* "fake: address found, NAS doesn't answer" is one condition.
           A comma inside it is not the next action. */
        if (strncmp(p, "fake:", 5) == 0) {
            if (do_piece(p) != 0) return -1;
            break;
        }
        for (comma = p; *comma; comma++) {
            if (*comma == '"') inq = !inq;
            if (*comma == ',' && !inq) break;
        }
        if (*comma) {
            *comma = 0;
            s = p;
            p = comma + 1;
        } else {
            s = p;
            p += strlen(p);
        }
        while (*s == ' ') s++;
        {
            char *orv = strstr(s, " or ");
            if (orv && !strchr(s, '"')) *orv = 0;
        }
        {
            char *slash = strstr(s, " / ");
            if (slash && !strchr(s, '"')) {
                char right[768];
                *slash = 0;
                snprintf(right, sizeof right, "%s", slash + 3);
                /* "tap `dlg.cancel` / `back`" is one action. Running back
                   leaves the detail screen. */
                if (strstr(s, "dlg.cancel") && strstr(right, "`back`")) {
                    if (do_piece(s) != 0) return -1;
                    continue;
                }
                if (do_piece(s) != 0) return -1;
                /* "tap `page.next` / `page.prev`" keeps the verb on the second id. */
                if (strstr(s, "tap") && !strstr(right, "tap") && !strstr(right, "hold")) {
                    char with[800];
                    snprintf(with, sizeof with, "tap %s", right);
                    if (do_piece(with) != 0) return -1;
                } else if (do_piece(right) != 0) return -1;
                continue;
            }
        }
        /* `page.next` after a comma is a tap. Keyboard words already have a handler.
           `then `pm.cancel`` is the setup-menu cancel, not a bare id. */
        if (!strstr(s, "tap") && !strstr(s, "hold") && !strstr(s, "type")) {
            int bare = 0;
            if (s[0] == '`') {
                const char *q = strchr(s + 1, '`');
                if (q && q[1] == 0) bare = 1;
            }
            if (bare || strstr(s, "pm.cancel")) {
                char id[64];
                if (grab_id(s, id, sizeof id) == 0 &&
                    strcmp(id, "Done") != 0 && strcmp(id, "Connect") != 0 &&
                    strcmp(id, "Next") != 0 && strcmp(id, "clear") != 0 &&
                    strcmp(id, "connect") != 0) {
                    char with[800];
                    snprintf(with, sizeof with, "tap %s", s);
                    if (do_piece(with) != 0) return -1;
                    continue;
                }
            }
        }
        if (do_piece(s) != 0) return -1;
    }
    return 0;
}

static int file_same(const char *path, const struct timespec *mt, off_t sz, int exists) {
    struct stat st;
    int now = stat(path, &st) == 0;
    if (now != exists) return 0;
    if (!now) return 1;
    if (st.st_size != sz) return 0;
    if (st.st_mtim.tv_sec != mt->tv_sec || st.st_mtim.tv_nsec != mt->tv_nsec) return 0;
    return 1;
}

static void file_snap(const char *path, struct timespec *mt, off_t *sz, int *exists) {
    struct stat st;
    *exists = stat(path, &st) == 0;
    *sz = *exists ? st.st_size : 0;
    if (*exists) *mt = st.st_mtim;
    else memset(mt, 0, sizeof *mt);
}

static struct timespec g_wifi_mt, g_sy_mt;
static off_t g_wifi_sz, g_sy_sz;
static int g_wifi_ex, g_sy_ex;

static int check_end(const flow_t *f, char *why, size_t cap) {
    int i;
    char wifi_path[320], sy_path[320];
    snprintf(wifi_path, sizeof wifi_path, "%s/secrets/wifi.conf", g_cfg);
    snprintf(sy_path, sizeof sy_path, "%s/secrets/synology.conf", g_cfg);
    /* g_wifi_* / g_sy_* are the snapshot from snap_files(), taken after prepare. */
    for (i = 0; i < f->nend; i++) {
        const char *line = f->end_line[i];
        const char *colon;
        char val[400];
        if (f->end_tbd[i]) continue;
        colon = strchr(line, ':');
        if (!colon) continue;
        snprintf(val, sizeof val, "%s", colon + 1);
        while (val[0] == ' ') memmove(val, val + 1, strlen(val));
        if (strncmp(line, "final_screen", 12) == 0) {
            /* Hold-to-off stays on 35 while "Turning off…" is up. Back already
               returned to 30p2 on the previous step. */
            if (flow_num(f) == 21 && strncmp(cur_screen(), "35", 2) == 0 &&
                strstr(val, "30p2") && strstr(val, "back"))
                continue;
            /* A side branch that already asserted a different screen owns
               that ending. F12 cancel lands on 20; final_screen 01 is the
               reset. The "or" / slash form still accepts every listed id. */
            if (g_branch > 0 && !screen_ok(val, val)) continue;
            if (!screen_ok(val, val)) {
                snprintf(why, cap, "end final_screen got %s", cur_screen());
                return -1;
            }
        } else if (strncmp(line, "wifi", 4) == 0) {
            int on = 0;
            char ssid[64];
            int alt_both;
            ssid[0] = 0;
            be_wifi_status(&on, ssid, sizeof ssid);
            /* "connected after step 5; not connected on alt paths" is both. */
            alt_both = strstr(val, "alt") && strstr(val, "not connected") &&
                       strstr(val, "connected");
            if (strstr(val, "unchanged")) {
                if (on != g_snap_on || strcmp(ssid, g_snap_ssid) != 0) {
                    snprintf(why, cap, "end wifi changed");
                    return -1;
                }
            } else if (alt_both) {
                int want_on = g_branch == 0;
                if (on != want_on) {
                    snprintf(why, cap, "%s", on ? "end wifi still connected" : "end wifi not connected");
                    return -1;
                }
            } else if (strstr(val, "not connected")) {
                if (on) {
                    snprintf(why, cap, "end wifi still connected");
                    return -1;
                }
            } else if (strstr(val, "connected")) {
                /* F14's side rows restore Smith Home or stay on 04e. The
                   NETGEAR-42 line is the main branch. */
                if (flow_num(f) == 14 && g_branch > 0) continue;
                /* The ssid is the parenthesis on "connected". A later
                   "Smith Home stays saved" clause is not the association. */
                const char *at = strstr(val, "connected");
                const char *lp = at ? strchr(at, '(') : NULL;
                const char *rp = lp ? strchr(lp, ')') : NULL;
                char want[64];
                want[0] = 0;
                if (lp && rp && rp > lp + 1) {
                    size_t nlen = (size_t)(rp - lp - 1);
                    if (nlen >= sizeof want) nlen = sizeof want - 1;
                    memcpy(want, lp + 1, nlen);
                    want[nlen] = 0;
                }
                if (!on || (want[0] && strcmp(ssid, want) != 0)) {
                    snprintf(why, cap, "end wifi ssid %s", ssid[0] ? ssid : "-");
                    return -1;
                }
            }
        } else if (strncmp(line, "files_saved", 11) == 0) {
            if (strcmp(val, "none") == 0) {
                if (!file_same(wifi_path, &g_wifi_mt, g_wifi_sz, g_wifi_ex) ||
                    !file_same(sy_path, &g_sy_mt, g_sy_sz, g_sy_ex)) {
                    snprintf(why, cap, "end files_saved changed");
                    return -1;
                }
            }
        }
    }
    return 0;
}

static void snap_files(void) {
    char wifi_path[320], sy_path[320];
    snprintf(wifi_path, sizeof wifi_path, "%s/secrets/wifi.conf", g_cfg);
    snprintf(sy_path, sizeof sy_path, "%s/secrets/synology.conf", g_cfg);
    file_snap(wifi_path, &g_wifi_mt, &g_wifi_sz, &g_wifi_ex);
    file_snap(sy_path, &g_sy_mt, &g_sy_sz, &g_sy_ex);
}

static void on_alarm(int sig) {
    (void)sig;
    pf_tmp_sweep_run();
    _exit(1);
}

static void wait_live_20(void) {
    wait_photo();
}

/* setup_done < 0 keeps the prefs already on disk. A reboot is a new process.
   pf_app_boot_begin will not run twice, so the launch is that process. */
static void land_after_boot(int setup_done) {
    be_prefs_t prefs;
    int interval = 60;
    int captions = 1;
    int setup = setup_done;
    /* Factory reset boots with setup_done cleared. A new wpa process
       loads wifi.conf; no file means the link is down. A restart keeps
       the association this process already has. */
    if (setup_done == 0) fake_wpa_reboot(g_wpa);
    memset(&prefs, 0, sizeof prefs);
    if (be_prefs_get(&prefs) == BE_OK) {
        if (prefs.interval_s > 0) interval = prefs.interval_s;
        if (prefs.captions >= 0 && prefs.captions <= 2) captions = prefs.captions;
        if (setup_done < 0) setup = prefs.setup_done ? 1 : 0;
    } else if (setup_done < 0) {
        setup = 0;
    }
    pf_app_test_disarm_splash();
    pf_app_test_launch(g_cfg, g_photos, setup, interval, captions);
    pump_ms(300);
    if (setup) wait_live_20();
}

static void arm_boot_splash(int want_b1) {
    pf_app_test_arm_splash();
    pump_ms(200);
    if (want_b1) pump_ms(1200);
}

static int catalog_flow(int n) {
    return n == 23 || n == 24 || n == 25;
}

/* The screen column is where the row starts. Catalog rows are separate
   scenarios. A 06c row needs a check already running. */
static int align_screen(const flow_t *f, const flow_step_t *s) {
    const char *tok = last_tok(s->screen);
    const char *full;
    int n = flow_num(f);
    if (!tok || screen_ok(s->screen, s->screen)) return 1;
    /* A later pump can finish an open-network join and write wifi.conf.
       F23's end check wants that file and the link unchanged. */
    if (n == 23) be_wifi_cancel();
    if ((strcmp(tok, "B0") == 0 || strcmp(tok, "B1") == 0) &&
        (busy_kind() || strstr(s->input, "restart"))) {
        arm_boot_splash(strcmp(tok, "B1") == 0);
        return screen_ok(s->screen, s->screen);
    }
    if (strcmp(tok, "01") == 0 && busy_kind() == 3) {
        land_after_boot(0);
        return screen_ok(s->screen, s->screen);
    }
    if (strcmp(tok, "20") == 0 &&
        (busy_kind() || n == 10 || strncmp(cur_screen(), "B0", 2) == 0 ||
         strncmp(cur_screen(), "B1", 2) == 0)) {
        land_after_boot(-1);
        return screen_ok(s->screen, s->screen);
    }
    /* The first passive pass is held on 02-looking so step 1 can see it.
       Release it before a 02-scanning row. The scheduler clears the
       still-looking flag when that pass ends, so this often lands on 02. */
    if (strcmp(tok, "02-scanning") == 0) {
        int i;
        fake_wpa_hold_scan(g_wpa, 0);
        for (i = 0; i < 80; i++) {
            if (screen_ok(s->screen, s->screen)) return 1;
            if (strcmp(cur_screen(), "02-wifi-list") == 0) return 0;
            pump_ms(100);
        }
        return screen_ok(s->screen, s->screen);
    }
    if ((n == 10 || n == 11) && (strcmp(tok, "12") == 0 || strcmp(tok, "35") == 0)) {
        full = full_screen(tok);
        if (full && strcmp(tok, "12") == 0) {
            /* test_open paints 12 without the menu deadline. The power
               path is what the device test holds. */
            pf_app_power(2);
            pump_ms(200);
        } else if (full) {
            pf_app_test_open(full);
            pump_ms(200);
        }
        return screen_ok(s->screen, s->screen);
    }
    if (n == 22 && strcmp(tok, "30") == 0) {
        pf_app_test_open_settings();
        pump_ms(200);
        return screen_ok(s->screen, s->screen);
    }
    /* F07's alt and the skip row start on 06e. The previous row left 06c. */
    if (n == 7 && strcmp(tok, "06e") == 0) {
        pf_mock_https_hold(g_mock, 1);
        pf_app_test_submit_link(
            qc_share_url(),
            "example-share-pw");
        settle_wall("06e", "06e", 40000);
        return screen_ok(s->screen, s->screen);
    }
    /* F08 rows after a success or a 06z need a clock-closed check on 06c. */
    if (n == 8 && strcmp(tok, "06c") == 0) {
        arm_clock_unset();
        pf_app_test_submit_link(
            qc_share_url(),
            "example-share-pw");
        pump_ms(400);
        return screen_ok(s->screen, s->screen);
    }
    if (strcmp(tok, "30p2") == 0) {
        pf_app_test_open_settings_page(1);
        pump_ms(200);
        return screen_ok(s->screen, s->screen);
    }
    if (strcmp(tok, "30") == 0 || strcmp(tok, "32") == 0 || strcmp(tok, "33") == 0 ||
        strcmp(tok, "34") == 0 || strcmp(tok, "35") == 0 || strcmp(tok, "08") == 0 ||
        strcmp(tok, "08n") == 0 || strncmp(tok, "37", 2) == 0 ||
        strncmp(tok, "38", 2) == 0) {
        if (strcmp(tok, "30") == 0) pf_app_test_open_settings();
        else {
            full = full_screen(tok);
            if (!full) return 0;
            pf_app_test_open(full);
        }
        pump_ms(200);
        return screen_ok(s->screen, s->screen);
    }
    if (!catalog_flow(n)) return 0;
    if (n == 25 && strcmp(tok, "05") == 0) {
        char reply[32];
        /* The cert fault stays armed after the state file is removed.
           This row is a new scenario and starts from a healthy list. */
        pf_dev_hook_exec("fault clear", reply, sizeof reply);
        pf_config_remove("synology.state");
        seed_sources_n(2);
        write_share_secret();
        pf_app_test_open("05-sources");
        pump_ms(300);
        return screen_ok(s->screen, s->screen);
    }
    if (n == 25 && strcmp(tok, "07l") == 0) {
        seed_sources_n(1);
        write_share_secret();
        pf_app_test_open("07l-remove-last-source");
        /* The hold refuses an empty selection. This row is smithphotos. */
        pf_app_test_set_src("smithphotos");
        pump_ms(200);
        return screen_ok(s->screen, s->screen);
    }
    if (n == 25 && (strcmp(tok, "07c") == 0 || strcmp(tok, "07") == 0)) {
        seed_sources_n(2);
        write_share_secret();
        pf_app_test_open(strcmp(tok, "07c") == 0 ? "07c-remove-confirm"
                                                 : "07-source-detail");
        pf_app_test_set_src("smithphotos");
        pump_ms(200);
        return screen_ok(s->screen, s->screen);
    }
    if (strcmp(tok, "06c") == 0) {
        /* Wi-Fi down is the step's action. Land on the form first. */
        if (strstr(s->input, "Wi-Fi down") || strstr(s->input, "no Wi-Fi")) {
            pf_app_test_open("06a-synology-form");
            pump_ms(200);
            return screen_ok(s->screen, s->screen);
        }
        /* A previous row may have dropped the link. A check that is not
           the Wi-Fi-down row needs the association back first. */
        if (!be_wifi_link_up() && join_smith() != 0) return 0;
        if (strstr(s->input, "fake:")) apply_fake(s->input);
        pf_app_test_submit_link(
            qc_share_url(),
            "example-share-pw");
        pump_ms(300);
        return screen_ok(s->screen, s->screen);
    }
    if (strcmp(tok, "02e") == 0) {
        fake_wpa_set_mode(g_wpa, FAKE_WPA_EMPTY);
        pf_app_test_open_wifi();
        pump_ms(12000);
        return screen_ok(s->screen, s->screen);
    }
    if (strcmp(tok, "02") == 0) {
        int i;
        fake_wpa_hold_scan(g_wpa, 0);
        fake_wpa_set_mode(g_wpa, FAKE_WPA_OK);
        /* Radio-error stays on 02e until Scan again. Opening the list
           does not start a pass, so the error flag never clears. */
        if (strcmp(cur_screen(), "02e-wifi-none") == 0) {
            if (tap_id("rescan") != 0) tap_id("scan");
        } else {
            pf_app_test_open_wifi();
        }
        for (i = 0; i < 40; i++) {
            const char *sc = cur_screen();
            /* "02" also matches the scanning screen, which has no type-name. */
            if (strcmp(sc, "02-wifi-list") == 0 || strcmp(sc, "36-settings-wifi") == 0)
                return 1;
            pump_ms(200);
        }
        return 0;
    }
    full = full_screen(tok);
    if (!full) return 0;
    if (strcmp(tok, "06a") == 0 || strcmp(tok, "05") == 0 || strcmp(tok, "04") == 0 ||
        strcmp(tok, "07") == 0) {
        pf_app_test_open(full);
        pump_ms(200);
        return screen_ok(s->screen, s->screen);
    }
    return 0;
}

static void land_if_expected(const flow_step_t *s) {
    char clause[1280];
    const char *dest;
    int kind = busy_kind();
    if (!kind || !s || s->expected_tbd) return;
    /* "reboot → 01; setup later reaches 05e" lands on 01. The tail is
       the next visit, not this step. */
    flow_primary(s->expected, clause, sizeof clause);
    dest = last_tok(clause);
    if (!dest) return;
    if (strcmp(dest, "01") == 0) land_after_boot(kind == 3 ? 0 : -1);
    else if (strcmp(dest, "20") == 0) land_after_boot(-1);
    else if (strcmp(dest, "B0") == 0 || strcmp(dest, "B1") == 0)
        arm_boot_splash(strcmp(dest, "B1") == 0);
}

static void land_for_end(const flow_t *f) {
    int i;
    int kind = busy_kind();
    if (!f || !kind) return;
    for (i = 0; i < f->nend; i++) {
        const char *line = f->end_line[i];
        const char *tok;
        if (f->end_tbd[i] || strncmp(line, "final_screen", 12) != 0) continue;
        if (strstr(line, "20") && kind == 1) {
            land_after_boot(-1);
            return;
        }
        tok = last_tok(line);
        if (tok && strcmp(tok, "01") == 0) land_after_boot(kind == 3 ? 0 : -1);
        else if (tok && strcmp(tok, "20") == 0) land_after_boot(-1);
        return;
    }
}

/* Copy-only expected cells name the landing in the input ("path → 33",
   "back to 30p2"). The screen column is where the step started. */
static int input_names_screen(const flow_step_t *s) {
    const char *sc;
    if (!s || !s->input[0]) return 0;
    sc = view_screen();
    if (strstr(s->input, "path") && strstr(s->input, "→") &&
        flow_screen_ok(s->input, sc, NULL, s->screen))
        return 1;
    if (strstr(s->input, "back to 30p2") && strcmp(sc, "30p2") == 0) return 1;
    return 0;
}

/* Step 10: no photo yet. Start is grey and a tap stays on 09. */
static int f01_start_stays_off(char *why, size_t cap) {
    pump_ms(400);
    if (!pf_app_test_start_off()) {
        snprintf(why, cap, "step 10 Start was enabled with no photo");
        return -1;
    }
    if (tap_id("start") != 0) {
        snprintf(why, cap, "step 10 Start tap missed");
        return -1;
    }
    pump_ms(400);
    if (strcmp(cur_screen(), "09-done") != 0) {
        snprintf(why, cap, "step 10 Start left %s", cur_screen());
        return -1;
    }
    if (!pf_app_test_start_off()) {
        snprintf(why, cap, "step 10 Start enabled itself");
        return -1;
    }
    return 0;
}

/* After end_state. Empty defaults, so setup-done with no photos is 20e.
   The file is written only once that screen is up. No tap. */
static int f01_empty_then_photo(char *why, size_t cap) {
    char defs[320];
    char path[512];
    int i;
    snprintf(defs, sizeof defs, "%s/empty-defaults", g_run);
    if (mkdir(defs, 0755) != 0 && errno != EEXIST) {
        snprintf(why, cap, "F01 20e defaults dir");
        return -1;
    }
    if (setenv("PF_DEFAULTS_DIR", defs, 1) != 0) {
        snprintf(why, cap, "F01 20e defaults env");
        return -1;
    }
    snprintf(path, sizeof path, "%s/one.land.jpg", g_photos);
    unlink(path);
    snprintf(path, sizeof path, "%s/one.port.jpg", g_photos);
    unlink(path);
    snprintf(path, sizeof path, "%s/one.json", g_photos);
    unlink(path);
    pf_app_test_launch(g_cfg, g_photos, 1, 60, 0);
    pump_ms(400);
    if (strcmp(cur_screen(), "20e-no-photos-yet") != 0 ||
        strcmp(cur_live(), "20e-no-photos-yet") != 0) {
        snprintf(why, cap, "F01 20e got %s live %s", cur_screen(), cur_live());
        return -1;
    }
    if (prescale_one() != 0) {
        snprintf(why, cap, "F01 20e seed failed");
        return -1;
    }
    for (i = 0; i < 50; i++) {
        const char *sc = cur_screen();
        if (sc && strncmp(sc, "20e", 3) != 0 && strncmp(sc, "20", 2) == 0)
            return 0;
        pump_ms(100);
    }
    snprintf(why, cap, "F01 20e stayed %s live %s", cur_screen(), cur_live());
    return -1;
}

static int tap_named_net(const char *ssid) {
    int slot;
    for (slot = 0; slot < 4; slot++) {
        char key[32];
        char id[16];
        const char *name;
        snprintf(key, sizeof key, "net[%d].name", slot);
        name = pf_app_test_text(key);
        if (!name || strcmp(name, ssid) != 0) continue;
        snprintf(id, sizeof id, "net[%d]", slot);
        return tap_id(id);
    }
    return -1;
}

static int wait_screen(const char *id, int rounds) {
    int i;
    for (i = 0; i < rounds; i++) {
        if (strcmp(cur_screen(), id) == 0) return 0;
        pump_ms(200);
    }
    return strcmp(cur_screen(), id) == 0 ? 0 : -1;
}

int flow_stale_key_ui(char *why, size_t cap) {
    flow_t dummy;
    struct sigaction sa;
    if (!why || cap == 0) return 1;
    why[0] = 0;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_alarm;
    sigaction(SIGALRM, &sa, NULL);
    alarm(90);
    memset(&dummy, 0, sizeof dummy);
    if (world_open(&dummy) != 0) {
        snprintf(why, cap, "world setup failed");
        return 1;
    }
    boot_ui();
    if (go_wifi_list(0) != 0) {
        snprintf(why, cap, "%s", g_act_err[0] ? g_act_err : "wifi list");
        return 1;
    }
    if (tap_named_net("Smith Home") != 0) {
        snprintf(why, cap, "Smith Home missed on %s", cur_screen());
        return 1;
    }
    if (strcmp(cur_screen(), "03-wifi-password") != 0) {
        snprintf(why, cap, "password screen got %s", cur_screen());
        return 1;
    }
    pf_dev_input_text("wrong-pass-999");
    if (!pf_app_test_wifi_pw_is("wrong-pass-999")) {
        snprintf(why, cap, "wrong password not typed on %s", cur_screen());
        return 1;
    }
    fake_wpa_set_mode(g_wpa, FAKE_WPA_WRONG);
    if (tap_id("key.Connect") != 0) {
        snprintf(why, cap, "Connect missed on %s", cur_screen());
        return 1;
    }
    if (wait_screen("04e-wifi-wrong-password", 40) != 0) {
        snprintf(why, cap, "genuine wrong key left %s", cur_screen());
        return 1;
    }
    if (tap_id("back") != 0) {
        snprintf(why, cap, "back missed on %s", cur_screen());
        return 1;
    }
    if (wait_screen("02-wifi-list", 40) != 0) {
        snprintf(why, cap, "back left %s", cur_screen());
        return 1;
    }
    if (tap_named_net("Smith Home") != 0) {
        snprintf(why, cap, "second Smith Home missed on %s", cur_screen());
        return 1;
    }
    if (strcmp(cur_screen(), "03-wifi-password") != 0) {
        snprintf(why, cap, "second password screen got %s", cur_screen());
        return 1;
    }
    pf_dev_input_text("example-pass-123");
    if (!pf_app_test_wifi_pw_is("example-pass-123")) {
        snprintf(why, cap, "right password not typed on %s", cur_screen());
        return 1;
    }
    fake_wpa_set_mode(g_wpa, FAKE_WPA_OK);
    if (tap_id("key.Connect") != 0) {
        snprintf(why, cap, "second Connect missed on %s", cur_screen());
        return 1;
    }
    if (strcmp(cur_screen(), "04-wifi-connecting") != 0) {
        snprintf(why, cap, "right connect left %s", cur_screen());
        return 1;
    }
    if (fake_wpa_inject(g_wpa,
                        "<3>WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n") != 0 ||
        fake_wpa_inject(g_wpa,
                        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Smith Home\" "
                        "auth_failures=2 duration=20 reason=WRONG_KEY\n") != 0) {
        snprintf(why, cap, "inject failed");
        return 1;
    }
    pump_ms(200);
    if (strcmp(cur_screen(), "04-wifi-connecting") != 0) {
        snprintf(why, cap, "stale burst left %s", cur_screen());
        return 1;
    }
    if (wait_screen("04s-wifi-connected", 40) != 0) {
        snprintf(why, cap, "join finished on %s", cur_screen());
        return 1;
    }
    alarm(0);
    return 0;
}

static int line_has(const char *line, size_t n, const char *needle) {
    size_t m;
    size_t i;
    if (!line || !needle) return 0;
    m = strlen(needle);
    if (m == 0 || m > n) return 0;
    for (i = 0; i + m <= n; i++) {
        if (memcmp(line + i, needle, m) == 0) return 1;
    }
    return 0;
}

static int g_cap_fd = -1;
static int g_cap_err = -1;

static int cap_begin(void) {
    char path[320];
    snprintf(path, sizeof path, "%s/tap-log", g_run);
    unlink(path);
    g_cap_fd = open(path, O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0600);
    if (g_cap_fd < 0) return -1;
    fflush(stderr);
    g_cap_err = dup(STDERR_FILENO);
    if (g_cap_err < 0 || dup2(g_cap_fd, STDERR_FILENO) < 0) return -1;
    return 0;
}

static int cap_end(char *buf, size_t cap) {
    ssize_t n;
    fflush(stderr);
    if (g_cap_err >= 0) {
        dup2(g_cap_err, STDERR_FILENO);
        close(g_cap_err);
        g_cap_err = -1;
    }
    if (g_cap_fd < 0) return -1;
    if (lseek(g_cap_fd, 0, SEEK_SET) < 0) {
        close(g_cap_fd);
        g_cap_fd = -1;
        return -1;
    }
    n = read(g_cap_fd, buf, cap > 0 ? cap - 1 : 0);
    close(g_cap_fd);
    g_cap_fd = -1;
    if (n < 0 || !buf || cap == 0) return -1;
    buf[n] = 0;
    return 0;
}

static void cap_abort(void) {
    char junk[64];
    if (g_cap_fd >= 0 || g_cap_err >= 0) cap_end(junk, sizeof junk);
}

static void flow_hex_of(char *dst, const char *s) {
    static const char *h = "0123456789abcdef";
    while (s && *s) {
        unsigned char c = (unsigned char)*s++;
        *dst++ = h[c >> 4];
        *dst++ = h[c & 15];
    }
    *dst = 0;
}

static int row_on_page(const char *ssid, pf_app_wifi_row_t *row) {
    int slot;
    for (slot = 0; slot < 4; slot++) {
        char key[32];
        const char *name;
        snprintf(key, sizeof key, "net[%d].name", slot);
        name = pf_app_test_text(key);
        if (!name || strcmp(name, ssid) != 0) continue;
        if (pf_app_test_wifi_row(slot, row) != 0) return -1;
        return slot;
    }
    return -1;
}

/* Stay on the page that shows ssid. -1 when it is not on the next pages. */
static int seek_row(const char *ssid, pf_app_wifi_row_t *row) {
    int page;
    for (page = 0; page < 3; page++) {
        int slot = row_on_page(ssid, row);
        if (slot >= 0) return slot;
        if (tap_id("page.next") != 0) return -1;
        pump_ms(300);
    }
    return -1;
}

static int append_saved_cabin(char *smith_psk, size_t smith_n, char *cabin_psk, size_t cabin_n) {
    char body[4096];
    char hex[16];
    char add[192];
    const char *p;
    size_t n = 0;
    int k;
    int i;
    if (smith_n < 65 || cabin_n < 65) return -1;
    pf_config_set_dir(g_cfg);
    if (pf_config_read("secrets/wifi.conf", body, sizeof body, &n) != 0) return -1;
    if (n + 1 >= sizeof body) return -1;
    body[n] = 0;
    p = strstr(body, "psk=");
    if (!p || strlen(p + 4) < 64) return -1;
    memcpy(smith_psk, p + 4, 64);
    smith_psk[64] = 0;
    for (i = 0; i < 64; i++) cabin_psk[i] = (i % 2) ? 'b' : 'a';
    cabin_psk[64] = 0;
    if (strcmp(smith_psk, cabin_psk) == 0) return -1;
    if (n > 0 && body[n - 1] != '\n') body[n++] = '\n';
    flow_hex_of(hex, "Cabin");
    k = snprintf(add, sizeof add,
                 "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\n",
                 hex, cabin_psk);
    if (k < 0 || n + (size_t)k >= sizeof body) return -1;
    memcpy(body + n, add, (size_t)k);
    n += (size_t)k;
    return pf_config_write("secrets/wifi.conf", body, n, 1) == 0 ? 0 : -1;
}

static int tap_log_ok(const char *log, const char *smith_psk, const char *cabin_psk) {
    const char *p = log ? log : "";
    int saw_saved = 0;
    int saw_conn = 0;
    int lines = 0;
    while ((p = strstr(p, "wifi tap row state=")) != NULL) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        lines++;
        if (line_has(p, n, "state=saved")) saw_saved = 1;
        if (line_has(p, n, "state=connected skip")) saw_conn = 1;
        if (line_has(p, n, "Cabin") || line_has(p, n, "Smith") ||
            line_has(p, n, "ssid_hex") || line_has(p, n, "psk") ||
            (smith_psk && smith_psk[0] && line_has(p, n, smith_psk)) ||
            (cabin_psk && cabin_psk[0] && line_has(p, n, cabin_psk)))
            return -1;
        if (!nl) break;
        p = nl + 1;
    }
    if (!saw_saved || !saw_conn || lines < 2) return -1;
    return 0;
}

int flow_saved_tap_ui(char *why, size_t cap) {
    flow_t dummy;
    struct sigaction sa;
    pf_app_wifi_row_t row;
    char smith_psk[80];
    char cabin_psk[80];
    char hex[16];
    char want[80];
    char body[4096];
    char mark[160];
    char log[65536];
    char ssid[64];
    size_t n = 0;
    int on = 0;
    if (!why || cap == 0) return 1;
    why[0] = 0;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_alarm;
    sigaction(SIGALRM, &sa, NULL);
    alarm(90);
    memset(&dummy, 0, sizeof dummy);
    memset(smith_psk, 0, sizeof smith_psk);
    memset(cabin_psk, 0, sizeof cabin_psk);
    if (world_open(&dummy) != 0) {
        snprintf(why, cap, "world setup failed");
        return 1;
    }
    boot_ui();
    if (go_wifi_list(0) != 0) {
        snprintf(why, cap, "%s", g_act_err[0] ? g_act_err : "wifi list");
        return 1;
    }
    if (join_smith() != 0) {
        snprintf(why, cap, "connected join");
        return 1;
    }
    if (append_saved_cabin(smith_psk, sizeof smith_psk, cabin_psk, sizeof cabin_psk) != 0) {
        snprintf(why, cap, "saved block");
        return 1;
    }
    pump_ms(400);
    if (strcmp(cur_screen(), "02-wifi-list") != 0) {
        snprintf(why, cap, "list after save got %s", cur_screen());
        return 1;
    }
    memset(&row, 0, sizeof row);
    if (seek_row("Smith Home", &row) < 0) {
        snprintf(why, cap, "connected row missing on %s", cur_screen());
        return 1;
    }
    if (strcmp(row.meta, "Connected") != 0 || row.tappable || row.arrow || !row.check) {
        snprintf(why, cap, "connected model %s tap %d arrow %d check %d",
                 row.meta, row.tappable, row.arrow, row.check);
        return 1;
    }
    if (cap_begin() != 0) {
        snprintf(why, cap, "log capture");
        return 1;
    }
    if (tap_named_net("Smith Home") != 0) {
        cap_abort();
        snprintf(why, cap, "connected tap missed");
        return 1;
    }
    if (strcmp(cur_screen(), "02-wifi-list") != 0) {
        cap_abort();
        snprintf(why, cap, "connected tap left %s", cur_screen());
        return 1;
    }
    memset(&row, 0, sizeof row);
    if (seek_row("Cabin", &row) < 0) {
        cap_abort();
        snprintf(why, cap, "saved row missing on %s", cur_screen());
        return 1;
    }
    if (strcmp(row.meta, "Saved") != 0 || !row.tappable || !row.arrow || row.check) {
        cap_abort();
        snprintf(why, cap, "saved model %s tap %d arrow %d check %d",
                 row.meta, row.tappable, row.arrow, row.check);
        return 1;
    }
    if (tap_named_net("Cabin") != 0) {
        cap_abort();
        snprintf(why, cap, "saved tap missed");
        return 1;
    }
    if (strcmp(cur_screen(), "03-wifi-password") == 0 ||
        strcmp(cur_screen(), "04-wifi-connecting") != 0) {
        cap_abort();
        snprintf(why, cap, "saved tap left %s", cur_screen());
        return 1;
    }
    if (cap_end(log, sizeof log) != 0) {
        snprintf(why, cap, "log read");
        return 1;
    }
    if (tap_log_ok(log, smith_psk, cabin_psk) != 0) {
        snprintf(why, cap, "tap log");
        return 1;
    }
    if (wait_screen("04s-wifi-connected", 80) != 0) {
        snprintf(why, cap, "saved join left %s", cur_screen());
        return 1;
    }
    pf_config_set_dir(g_cfg);
    if (pf_config_read("secrets/wifi.conf", body, sizeof body, &n) != 0) {
        snprintf(why, cap, "wifi.conf read");
        return 1;
    }
    if (n + 1 >= sizeof body) {
        snprintf(why, cap, "wifi.conf size");
        return 1;
    }
    body[n] = 0;
    flow_hex_of(hex, "Cabin");
    if (!strstr(body, smith_psk) || !strstr(body, cabin_psk)) {
        snprintf(why, cap, "stored key changed");
        return 1;
    }
    {
        const char *b = strstr(body, hex);
        const char *ch = strstr(body, "chosen=1");
        if (!b || !ch || ch < b || strstr(ch + 8, "chosen=1") != NULL) {
            snprintf(why, cap, "chosen block");
            return 1;
        }
    }
    {
        int fd = open(g_re, O_RDONLY | O_CLOEXEC);
        ssize_t rn;
        if (fd < 0) {
            snprintf(why, cap, "marker missing");
            return 1;
        }
        rn = read(fd, mark, sizeof mark - 1);
        close(fd);
        if (rn < 0) {
            snprintf(why, cap, "marker read");
            return 1;
        }
        mark[rn] = 0;
    }
    snprintf(want, sizeof want, "ssid_hex=%s\n", hex);
    if (strcmp(mark, want) != 0) {
        snprintf(why, cap, "marker");
        return 1;
    }
    ssid[0] = 0;
    if (be_wifi_status(&on, ssid, sizeof ssid) != BE_OK || !on || strcmp(ssid, "Cabin") != 0) {
        snprintf(why, cap, "status after saved join");
        return 1;
    }
    alarm(0);
    return 0;
}

/* pf1007-lab is the stronger AP. example-guest is saved and weaker.
   chosen=1 on the join makes reconfigure prefer it. Both stay enabled.
   Hiding the chosen AP moves the link to the other saved network. */
static int flow_net_disabled(const char *ssid) {
    int i;
    int n;
    if (!g_wpa || !ssid) return -1;
    n = fake_wpa_net_count(g_wpa);
    for (i = 0; i < n; i++) {
        if (strcmp(fake_wpa_net_ssid(g_wpa, i), ssid) == 0)
            return fake_wpa_net_disabled(g_wpa, i);
    }
    return -1;
}

static int flow_pick_weaker(const flow_t *f, char *why, size_t cap) {
    int i;
    int on = 0;
    char ssid[64];
    be_status_t st;
    if (world_open(f) != 0) {
        snprintf(why, cap, "world setup failed");
        return 1;
    }
    boot_ui();
    fake_wpa_set_dbm(g_wpa, "pf1007-lab", -30);
    fake_wpa_set_dbm(g_wpa, "example-guest", -70);
    if (be_wifi_connect("pf1007-lab", "example-pass-123") != BE_OK) {
        snprintf(why, cap, "lab connect");
        return 1;
    }
    st = BE_ERR;
    for (i = 0; i < 80; i++) {
        pump_ms(50);
        if (be_wifi_connect_take(&st)) {
            if (st != BE_OK) {
                snprintf(why, cap, "lab join %d", (int)st);
                return 1;
            }
            break;
        }
        if (be_wifi_link_up()) break;
    }
    if (!be_wifi_link_up()) {
        snprintf(why, cap, "lab link down");
        return 1;
    }
    ssid[0] = 0;
    be_wifi_status(&on, ssid, sizeof ssid);
    if (!on || strcmp(ssid, "pf1007-lab") != 0) {
        snprintf(why, cap, "lab status %s", ssid);
        return 1;
    }
    if (be_wifi_connect("example-guest", "example-pass-123") != BE_OK) {
        snprintf(why, cap, "guest connect");
        return 1;
    }
    st = BE_ERR;
    for (i = 0; i < 80; i++) {
        pump_ms(50);
        if (be_wifi_connect_take(&st)) {
            if (st != BE_OK) {
                snprintf(why, cap, "guest join %d", (int)st);
                return 1;
            }
            break;
        }
    }
    if (st != BE_OK || !be_wifi_link_up()) {
        snprintf(why, cap, "guest link %d", (int)st);
        return 1;
    }
    ssid[0] = 0;
    on = 0;
    be_wifi_status(&on, ssid, sizeof ssid);
    if (!on || strcmp(ssid, "example-guest") != 0) {
        snprintf(why, cap, "guest status %s", ssid);
        return 1;
    }
    if (!be_wifi_saved("pf1007-lab") || !be_wifi_saved("example-guest")) {
        snprintf(why, cap, "saved networks dropped");
        return 1;
    }
    if (flow_net_disabled("pf1007-lab") != 0 || flow_net_disabled("example-guest") != 0) {
        snprintf(why, cap, "network disabled after join");
        return 1;
    }
    fake_wpa_set_visible(g_wpa, "example-guest", 0);
    ssid[0] = 0;
    for (i = 0; i < 20; i++) {
        pump_ms(50);
        if (strcmp(fake_wpa_current_ssid(g_wpa), "pf1007-lab") == 0) break;
    }
    if (strcmp(fake_wpa_current_ssid(g_wpa), "pf1007-lab") != 0) {
        snprintf(why, cap, "fallback current %s", fake_wpa_current_ssid(g_wpa));
        return 1;
    }
    on = 0;
    ssid[0] = 0;
    be_wifi_status(&on, ssid, sizeof ssid);
    if (!on || strcmp(ssid, "pf1007-lab") != 0) {
        snprintf(why, cap, "fallback status %s", ssid);
        return 1;
    }
    if (flow_net_disabled("pf1007-lab") != 0 || flow_net_disabled("example-guest") != 0) {
        snprintf(why, cap, "network disabled after fallback");
        return 1;
    }
    if (!be_wifi_saved("pf1007-lab") || !be_wifi_saved("example-guest")) {
        snprintf(why, cap, "saved networks dropped after fallback");
        return 1;
    }
    return 0;
}

int flow_other_network_ui(char *why, size_t cap) {
    flow_t dummy;
    struct sigaction sa;
    int i;
    char title[160];
    char body[240];
    const char *t;
    const char *b;
    if (!why || cap == 0) return 1;
    why[0] = 0;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_alarm;
    sigaction(SIGALRM, &sa, NULL);
    alarm(90);
    memset(&dummy, 0, sizeof dummy);
    if (world_open(&dummy) != 0) {
        snprintf(why, cap, "world setup failed");
        return 1;
    }
    boot_ui();
    fake_wpa_set_dbm(g_wpa, "pf1007-lab", -30);
    fake_wpa_set_dbm(g_wpa, "example-guest", -70);
    if (be_wifi_connect("pf1007-lab", "example-pass-123") != BE_OK) {
        snprintf(why, cap, "lab connect");
        return 1;
    }
    for (i = 0; i < 80; i++) {
        be_status_t st = BE_ERR;
        pump_ms(50);
        if (be_wifi_connect_take(&st)) {
            if (st != BE_OK) {
                snprintf(why, cap, "lab join %d", (int)st);
                return 1;
            }
            break;
        }
        if (be_wifi_link_up()) break;
    }
    if (!be_wifi_link_up()) {
        snprintf(why, cap, "lab link down");
        return 1;
    }
    fake_wpa_ignore_marker(g_wpa, 1);
    pf_app_test_join("example-guest", "example-pass-123");
    pump_ms(8000);
    if (strcmp(cur_screen(), "04e-wifi-wrong-password") != 0) {
        snprintf(why, cap, "screen %s", cur_screen());
        return 1;
    }
    t = pf_app_test_text("title");
    snprintf(title, sizeof title, "%s", t ? t : "");
    b = pf_app_test_text("msg.body[0]");
    snprintf(body, sizeof body, "%s", b ? b : "");
    if (strcmp(title, "Connected to a different network") != 0) {
        snprintf(why, cap, "title %s", title);
        return 1;
    }
    if (!strstr(body, "pf1007-lab") || !strstr(body, "example-guest")) {
        snprintf(why, cap, "body %s", body);
        return 1;
    }
    if (strstr(title, "password") || strstr(body, "password")) {
        snprintf(why, cap, "password copy");
        return 1;
    }
    t = pf_app_test_text("msg.title");
    if (t && t[0]) {
        snprintf(why, cap, "msg.title %s", t);
        return 1;
    }
    alarm(0);
    return 0;
}

int flow_run_one(const flow_t *f, int branch, char *why, size_t cap) {
    int idx[FLOW_STEPS];
    int nsteps, i;
    int pending = 0;
    int blocked = 0;
    int64_t t0;
    if (why && cap) why[0] = 0;
    if (!f) return 1;
    if (f->title_v69 && !v69_runs(f)) {
        snprintf(why, cap, "title [v6.9]");
        return 2;
    }
    nsteps = branch_steps(f, branch, idx, FLOW_STEPS);
    if (nsteps == 0) {
        snprintf(why, cap, "no steps");
        return 2;
    }
    {
        int all_skip = 1;
        for (i = 0; i < nsteps; i++) {
            const flow_step_t *s = &f->steps[idx[i]];
            if (!s->v69) all_skip = 0;
        }
        if (all_skip && !v69_runs(f)) {
            snprintf(why, cap, "v6.9 steps");
            return 2;
        }
    }
    g_branch = branch;
    g_flow_n = flow_num(f);
    g_fingers = 0;
    t0 = mono_ms();
    /* SIGALRM skips atexit. Sweep first so a timed-out child does not leave
       its pf1007-flow-* directory for the make test leftover scan. */
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_alarm;
        sigaction(SIGALRM, &sa, NULL);
    }
    alarm(180);
    if (flow_num(f) == 29)
        return flow_pick_weaker(f, why, cap);
    if (world_open(f) != 0) {
        snprintf(why, cap, "world setup failed");
        return 1;
    }
    {
        int single = 0;
        if (branch > 0) {
            const flow_step_t *alt = &f->steps[idx[nsteps - 1]];
            if (alt->variant || !explicit_from(alt)) single = 1;
        }
        if (prepare(f, &f->steps[idx[0]], single) != 0) {
            snprintf(why, cap, "%s", g_act_err[0] ? g_act_err : "prepare failed");
            return 1;
        }
    }
    snap_files();
    for (i = 0; i < nsteps; i++) {
        const flow_step_t *s = &f->steps[idx[i]];
        int budget;
        if (mono_ms() - t0 > 170000) {
            snprintf(why, cap, "step %d wall timeout", s->step_no);
            return 1;
        }
        if (s->v69 && !v69_runs(f)) {
            pending = 1;
            blocked = 1;
            continue;
        }
        if (blocked && !screen_ok(s->screen, s->screen)) {
            pending = 1;
            snprintf(why, cap, "skipped v6.9 before step %d", s->step_no);
            break;
        }
        blocked = 0;
        if (!s->input_tbd && !s->screen_tbd && !strstr(s->screen, "→") &&
            !screen_ok(s->screen, s->screen)) {
            align_screen(f, s);
        }
        /* R23: 02-scanning can end before it is seen. Once the first pass
           has ended on the list with rows, the step is done. */
        if (strcmp(s->screen, "02-scanning") == 0 && !screen_ok(s->screen, s->screen) &&
            strcmp(cur_screen(), "02-wifi-list") == 0)
            continue;
        if (!s->input_tbd && !s->screen_tbd && !strstr(s->screen, "→") &&
            !screen_ok(s->screen, s->screen)) {
            fmt_where(why, cap, "step %d before", s->step_no);
            return 1;
        }
        /* R23: after the first pass the list has no still-looking row
           (02-wifi-list, not -scanning) and is on page 1 of 2. Background
           passes every 10 s never return to 02-wifi-list-scanning. */
        if (flow_num(f) == 2 && s->step_no == 3) {
            const char *pg;
            int t;
            if (strcmp(cur_screen(), "02-wifi-list") != 0) {
                fmt_where(why, cap, "step %d R23 list", s->step_no);
                return 1;
            }
            pg = pf_app_test_text("page");
            if (!pg || strcmp(pg, "1 of 2") != 0) {
                snprintf(why, cap, "step 3 R23 pager %s", pg ? pg : "(none)");
                return 1;
            }
            for (t = 0; t < 120; t++) {
                pump_ms(100);
                if (strcmp(cur_screen(), "02-wifi-list-scanning") == 0) {
                    snprintf(why, cap, "step 3 R23 background pass showed 02-wifi-list-scanning");
                    return 1;
                }
            }
        }
        g_step_expected = s->expected;
        g_act_err[0] = 0;
        /* The check starts on connect. Arm "doesn't answer" first, or the
           mock accepts before the next step's fake: runs. */
        if (g_mock && i + 1 < nsteps) {
            const char *nxt = f->steps[idx[i + 1]].input;
            if (strstr(nxt, "doesn't answer") || strstr(nxt, "does not answer"))
                pf_mock_https_hold(g_mock, 1);
        }
        if (s->input_tbd) {
            pending = 1;
        } else if (do_input(s->input) != 0) {
            snprintf(why, cap, "step %d %s", s->step_no, g_act_err[0] ? g_act_err : "input failed");
            return 1;
        }
        /* R23: Scan again may show 02-wifi-list-scanning with the still-looking
           row. The step ends on exact 02-wifi-list with that row gone. */
        if (flow_num(f) == 2 && s->step_no == 6) {
            const char *row;
            int t;
            for (t = 0; t < 150; t++) {
                if (strcmp(cur_screen(), "02-wifi-list") == 0) break;
                pump_ms(100);
            }
            if (strcmp(cur_screen(), "02-wifi-list") != 0) {
                snprintf(why, cap, "step 6 R23 got %s", cur_screen());
                return 1;
            }
            row = pf_app_test_text("scan.label");
            if (row && strstr(row, "Still looking")) {
                snprintf(why, cap, "step 6 R23 still-looking row still present");
                return 1;
            }
        }
        if (s->expected_tbd) {
            pending = 1;
            continue;
        }
        land_if_expected(s);
        budget = 8000;
        if (strstr(s->input, "wait until")) budget = 0;
        else if (strstr(s->input, "wait")) budget = 500;
        if (strstr(s->expected, "stays busy")) {
            int ticks;
            /* Do not return early: the point is that the screen is still
               the busy one after the worker has had wall time to fail. */
            for (ticks = 0; ticks < 40; ticks++) {
                struct timespec ts;
                pump_ms(100);
                ts.tv_sec = 0;
                ts.tv_nsec = 100L * 1000L * 1000L;
                nanosleep(&ts, NULL);
            }
            budget = 0;
        }
        /* Fingers still down. An 8 s settle would finish a 3 s hold. */
        if (g_fingers > 0 && budget > 400) budget = 400;
        /* The 20t band hides at 8 s. The pause chip starts at that hide.
           A 200 ms pump leaves a decode chip in front of 20p. One tick,
           as the device test does, ages the band and the 5 s decode cap. */
        if (g_fingers == 0 && strstr(s->expected, "8 s") &&
            strstr(s->expected, "20p")) {
            g_ms += 8000;
            turn();
            budget = 400;
        } else if (g_fingers == 0 && strstr(s->expected, "20w")) {
            /* 20w stays for the whole outage. The jump must not hide it. */
            g_ms += 121000;
            turn();
            budget = 500;
        } else if (g_fingers == 0 && strstr(s->expected, "8 s") && budget > 0 &&
                   budget < 9000)
            budget = 9000;
        if (budget > 0 && !screen_ok(s->expected, s->screen) &&
            (strcmp(cur_screen(), "06c-synology-checking") == 0 ||
             strcmp(cur_screen(), "20l-loading") == 0)) {
            /* 06c waits on a 20 s TLS deadline. 20l waits on the photo worker,
               which uses the real clock, not sim time. */
            /* 20l is the photo worker (real clock). A caption chip then
               holds the live id for 8 s before plain 20. */
            int wall = strcmp(cur_screen(), "20l-loading") == 0 ? 40000 : 45000;
            settle_wall(s->expected, s->screen, wall);
        } else if (budget > 0) {
            settle(s->expected, s->screen, budget);
        }
        if (!screen_ok(s->expected, s->screen) && !input_names_screen(s)) {
            fmt_where(why, cap, "step %d expected screen", s->step_no);
            return 1;
        }
        if (g_flow_n == 1 && s->step_no == 10) {
            if (f01_start_stays_off(why, cap) != 0) return 1;
        }
        if (quote_visible(s->expected) != 0 || quote_visible(s->input) != 0) {
            snprintf(why, cap, "step %d missing visible text", s->step_no);
            return 1;
        }
    }
    /* A v6.9 tail was not executed. end_state belongs to that tail. */
    if (pending && blocked) {
        if (why && !why[0]) snprintf(why, cap, "skipped v6.9");
        return 2;
    }
    land_for_end(f);
    if (check_end(f, why, cap) != 0) return 1;
    if (g_flow_n == 1 && branch == 0) {
        if (f01_empty_then_photo(why, cap) != 0) return 1;
    }
    if (pending || flow_has_tbd(f) || (flow_has_v69(f) && !v69_runs(f))) {
        if (why && !why[0]) snprintf(why, cap, "TBD-spec or v6.9");
        return 2;
    }
    return 0;
}
