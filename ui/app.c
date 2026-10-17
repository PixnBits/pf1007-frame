#include "app.h"

#include "backend.h"
#include "render.h"
#include "backlight.h"
#include "input.h"
#include "mt.h"
#include "slide.h"
#include "worker.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static char g_screen[64] = "01-welcome";
static char g_back[64] = "01-welcome";
static int g_night = 1;
static int g_blank;
static int g_dirty = 1;
static int g_show;
static int g_shift;
static char g_ssid[64] = "Smith Home";
static char g_password[96] = "home-wifi!";
static char g_qc[64] = "smithphotos";
static char g_account[64] = "frame-viewer";
static char g_nas_pw[64] = "example-pass";
static char g_google[96] = "AbC123xyz";
static int g_focus; /* 0 qc, 1 account, 2 nas password */
static int g_keep = 1;
static int g_erase;
static be_status_t g_pending;
static int g_wait;
static int64_t g_until;
static int64_t g_opened;
static char g_mask[256];
static int g_show_slide;
static pf_slide_t *g_slide;
static pf_gesture_t g_gest;
static pf_hold_t *g_hold;
static pf_backlight_t *g_bl;
static pf_worker_t *g_worker;

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void go(const char *id) {
    snprintf(g_back, sizeof g_back, "%s", g_screen);
    snprintf(g_screen, sizeof g_screen, "%s", id);
    g_dirty = 1;
    g_opened = now_ms();
    fprintf(stderr, "pf1007: screen %s\n", g_screen);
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

static void type_char(char *dst, size_t cap, const char *ch) {
    size_t n = strlen(dst);
    char c = ch && ch[0] ? ch[0] : 0;
    if (g_shift && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    g_shift = 0;
    if (!c || n + 1 >= cap) return;
    dst[n] = c;
    dst[n + 1] = 0;
}

static void backspace(char *dst) {
    size_t n = strlen(dst);
    if (n) dst[n - 1] = 0;
}

static char *focus_buf(void) {
    if (strcmp(g_screen, "03-wifi-password") == 0) return g_password;
    if (strcmp(g_screen, "06g-google-link") == 0) return g_google;
    if (g_focus == 1) return g_account;
    if (g_focus == 2) return g_nas_pw;
    return g_qc;
}

static void on_key(const pf_el_t *el) {
    const char *name = pf_str(el->name);
    const char *label = pf_str(el->text);
    char *buf;
    if (strcmp(name, "key.shift") == 0) {
        g_shift = !g_shift;
        return;
    }
    if (strcmp(name, "key.backspace") == 0) {
        backspace(focus_buf());
        return;
    }
    if (strcmp(name, "key.symbols") == 0) {
        fprintf(stderr, "pf1007: symbol keyboard is not in the layout\n");
        return;
    }
    if (strcmp(name, "key.Connect") == 0) {
        g_pending = be_wifi_connect(g_ssid, g_password);
        g_wait = 1;
        g_until = now_ms() + 400;
        go("04-wifi-connecting");
        return;
    }
    if (strcmp(name, "key.Next") == 0) {
        go("06a-synology-form");
        return;
    }
    if (strcmp(name, "key.Add album") == 0) {
        be_status_t st = be_source_add_google(g_google);
        fprintf(stderr, "pf1007: google add %d\n", (int)st);
        if (st == BE_OK) go("05-sources");
        return;
    }
    if (strcmp(name, "key.space") == 0) {
        type_char(focus_buf(), 96, " ");
        return;
    }
    buf = focus_buf();
    type_char(buf, 96, label);
}

static int settings_screen(void) {
    return strcmp(g_screen, "30-settings") == 0 ||
           strcmp(g_screen, "31-settings-slideshow") == 0 ||
           strcmp(g_screen, "32-settings-about") == 0;
}

static void enter_slideshow(void) {
    g_show_slide = 1;
    if (g_slide) go(pf_slide_screen(g_slide, now_ms()));
    else go("20e-no-photos-yet");
}

static void on_settings_click(const char *name) {
    be_prefs_t p;
    g_opened = now_ms();
    if (strcmp(g_screen, "30-settings") == 0 && strcmp(name, "done") == 0) {
        enter_slideshow();
        return;
    }
    if (strcmp(name, "set.slideshow") == 0) { go("31-settings-slideshow"); return; }
    if (strcmp(name, "set.about") == 0) { go("32-settings-about"); return; }
    if (strcmp(name, "back") == 0) { go("30-settings"); return; }
    if (strcmp(g_screen, "31-settings-slideshow") == 0) {
        be_prefs_get(&p);
        if (strcmp(name, "interval.minus") == 0 && p.interval_s > 15) p.interval_s -= 15;
        else if (strcmp(name, "interval.plus") == 0 && p.interval_s < 600) p.interval_s += 15;
        else if (strcmp(name, "shuffle[0]") == 0) p.shuffle = 1;
        else if (strcmp(name, "shuffle[1]") == 0) p.shuffle = 0;
        else if (strcmp(name, "captions[0]") == 0) p.captions = 0;
        else if (strcmp(name, "captions[1]") == 0) p.captions = 1;
        else if (strcmp(name, "captions[2]") == 0) p.captions = 2;
        else {
            fprintf(stderr, "pf1007: unhandled %s on %s\n", name, g_screen);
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
    if (strncmp(name, "set.", 4) == 0 || strcmp(name, "update.check") == 0) {
        fprintf(stderr, "pf1007: %s is not a designed screen\n", name);
        return;
    }
    fprintf(stderr, "pf1007: unhandled %s on %s\n", name, g_screen);
}

static void on_slide_click(const char *name) {
    int64_t t = now_ms();
    if (!g_slide) return;
    if (strcmp(name, "zone.prev") == 0) pf_slide_zone_tap(g_slide, t, 10, 10);
    else if (strcmp(name, "zone.next") == 0) pf_slide_zone_tap(g_slide, t, 1000, 10);
    else if (strcmp(name, "zone.centre") == 0) pf_slide_zone_tap(g_slide, t, 640, 10);
    else if (strcmp(name, "tap.prev") == 0) pf_slide_button(g_slide, t, -1);
    else if (strcmp(name, "tap.next") == 0) pf_slide_button(g_slide, t, 1);
    else if (strcmp(name, "tap.pause") == 0) pf_slide_button(g_slide, t, 0);
    else fprintf(stderr, "pf1007: unhandled %s on slideshow\n", name);
    g_dirty = 1;
}

static void on_click(const pf_el_t *el, void *ud) {
    const char *name = pf_str(el->name);
    (void)ud;
    if (g_blank) return;
    if (settings_screen()) {
        on_settings_click(name);
        return;
    }
    if (g_show_slide) {
        on_slide_click(name);
        return;
    }
    if (el->kind == PF_EL_KEY) {
        on_key(el);
        g_dirty = 1;
        return;
    }
    if (strcmp(name, "start") == 0) {
        if (strcmp(g_screen, "09-done") == 0) {
            be_setup_done();
            enter_slideshow();
            return;
        }
        go("02-wifi-list");
        return;
    }
    if (strcmp(name, "back") == 0) {
        if (strcmp(g_screen, "02-wifi-list") == 0 || strcmp(g_screen, "02e-wifi-none") == 0)
            go("01-welcome");
        else if (strcmp(g_screen, "03-wifi-password") == 0) go("02-wifi-list");
        else if (strcmp(g_screen, "04e-wifi-wrong-password") == 0) go("02-wifi-list");
        else if (strcmp(g_screen, "05-sources") == 0 || strcmp(g_screen, "05b-sources-problem") == 0 ||
                 strcmp(g_screen, "05e-sources-empty") == 0) go("02-wifi-list");
        else if (strcmp(g_screen, "05m-nas-code-mismatch") == 0) go("05-sources");
        else if (strcmp(g_screen, "05s-settings-photo-sources") == 0)
            fprintf(stderr, "pf1007: settings list is not a designed screen\n");
        else if (strcmp(g_screen, "06-add-source") == 0) go("05-sources");
        else if (strcmp(g_screen, "06a-synology-form") == 0 || strcmp(g_screen, "06g-google-link") == 0)
            go("06-add-source");
        else if (strcmp(g_screen, "06k-synology-keyboard") == 0 ||
                 strcmp(g_screen, "06t-synology-trust") == 0 ||
                 strcmp(g_screen, "06e-source-unreachable") == 0) go("06a-synology-form");
        else if (strcmp(g_screen, "07-source-detail") == 0) go("05-sources");
        else if (strcmp(g_screen, "07c-remove-confirm") == 0 || strcmp(g_screen, "07h-remove-holding") == 0)
            go("07-source-detail");
        else if (strncmp(g_screen, "08", 2) == 0) go("05-sources");
        else if (strcmp(g_screen, "09-done") == 0) go("08-preferences");
        else if (strcmp(g_screen, "12-power-menu") == 0) go(g_back);
        return;
    }
    if (strcmp(name, "cancel") == 0) { g_wait = 0; go("02-wifi-list"); return; }
    if (strncmp(name, "net[", 4) == 0) { go("03-wifi-password"); return; }
    if (strcmp(name, "scan") == 0 || strcmp(name, "rescan") == 0) {
        int n = 0;
        be_wifi_scan(NULL, 0, &n);
        fprintf(stderr, "pf1007: scan %d\n", n);
        go("02-wifi-list");
        return;
    }
    if (strcmp(name, "type-name") == 0) {
        fprintf(stderr, "pf1007: network-name keyboard is not in the layout\n");
        return;
    }
    if (strcmp(name, "show") == 0) { g_show = !g_show; g_dirty = 1; return; }
    if (strcmp(name, "continue") == 0) {
        if (strcmp(g_screen, "04s-wifi-connected") == 0) go("05-sources");
        else if (strncmp(g_screen, "05", 2) == 0) go("08-preferences");
        else {
            be_prefs_t p;
            be_prefs_get(&p);
            p.theme = g_night ? 2 : 1;
            be_prefs_set(&p);
            go("09-done");
        }
        return;
    }
    if (strcmp(name, "retry") == 0) {
        if (strcmp(g_screen, "06e-source-unreachable") == 0) go("06a-synology-form");
        else go("03-wifi-password");
        return;
    }
    if (strcmp(name, "other-net") == 0) { go("02-wifi-list"); return; }
    if (strncmp(name, "src[", 4) == 0) { go("07-source-detail"); return; }
    if (strcmp(name, "add") == 0) { go("06-add-source"); return; }
    if (strcmp(name, "src.synology") == 0) { go("06a-synology-form"); return; }
    if (strcmp(name, "src.google") == 0) { go("06g-google-link"); return; }
    if (strcmp(name, "qc-id") == 0) { g_focus = 0; go("06k-synology-keyboard"); return; }
    if (strcmp(name, "account") == 0) { g_focus = 1; go("06k-synology-keyboard"); return; }
    if (strcmp(name, "password") == 0) { g_focus = 2; go("06k-synology-keyboard"); return; }
    if (strcmp(name, "connect") == 0) {
        const char *host = strcmp(g_qc, "unreachable") == 0 ? "unreachable" : "example-nas.local";
        be_status_t st = be_source_add_synology(g_qc, g_account, g_nas_pw, host);
        fprintf(stderr, "pf1007: synology %d\n", (int)st);
        if (st == BE_UNREACHABLE) go("06e-source-unreachable");
        else if (st == BE_SELFSIGNED) go("06t-synology-trust");
        else if (st == BE_ERR) go("05m-nas-code-mismatch");
        else if (st == BE_OK) go("05-sources");
        return;
    }
    if (strcmp(name, "trust") == 0) {
        be_source_add_synology("example-nas", g_account, g_nas_pw, "example-nas.local");
        go("05-sources");
        return;
    }
    if (strcmp(name, "no-match") == 0) { go("05m-nas-code-mismatch"); return; }
    if (strcmp(name, "edit") == 0) { go("06a-synology-form"); return; }
    if (strcmp(name, "skip") == 0 && strcmp(g_screen, "06e-source-unreachable") == 0) {
        go("05-sources");
        return;
    }
    if (strcmp(name, "back-sources") == 0 || strcmp(name, "helper-changed") == 0) {
        go("05-sources");
        return;
    }
    if (strcmp(name, "done") == 0 && strncmp(g_screen, "07", 2) == 0) { go("05-sources"); return; }
    if (strcmp(name, "remove") == 0) { go("07c-remove-confirm"); return; }
    if (strcmp(name, "check") == 0) {
        fprintf(stderr, "pf1007: check %d\n", (int)be_source_check("example-nas"));
        return;
    }
    if (strcmp(name, "dlg.keep") == 0) { g_keep = !g_keep; g_dirty = 1; return; }
    if (strcmp(name, "dlg.cancel") == 0) { go("07-source-detail"); return; }
    if (strcmp(name, "dlg.remove") == 0) {
        be_source_remove("example-nas", g_keep);
        go("05-sources");
        return;
    }
    if (strcmp(name, "skip") == 0) { go("09-done"); return; }
    if (strcmp(name, "sleep.change") == 0) {
        fprintf(stderr, "pf1007: sleep time picker is not in the layout\n");
        return;
    }
    if (strncmp(name, "theme[", 6) == 0) {
        g_night = name[6] != '1';
        g_dirty = 1;
        return;
    }
    if (strcmp(name, "done") == 0) { go("08-preferences"); return; }
    if (strcmp(name, "sound.test") == 0) {
        fprintf(stderr, "pf1007: sound test is not implemented\n");
        return;
    }
    if (strcmp(name, "pm.settings") == 0) { go("05s-settings-photo-sources"); return; }
    if (strcmp(name, "pm.restart") == 0) {
        fprintf(stderr, "pf1007: restart is not implemented\n");
        return;
    }
    if (strcmp(name, "pm.off") == 0) {
        fprintf(stderr, "pf1007: power off is not implemented\n");
        return;
    }
    if (strcmp(name, "pm.cancel") == 0 || strcmp(name, "rec.cancel") == 0) {
        go(g_back[0] ? g_back : "01-welcome");
        return;
    }
    if (strcmp(name, "rec.erase") == 0) { g_erase = !g_erase; g_dirty = 1; return; }
    if (strcmp(name, "rec.reset") == 0) {
        fprintf(stderr, "pf1007: factory reset is not implemented (erase=%d)\n", g_erase);
        return;
    }
    if (strncmp(name, "interval.", 9) == 0 || strncmp(name, "shuffle[", 8) == 0 ||
        strncmp(name, "sleep.mode[", 11) == 0 || strncmp(name, "brightness[", 11) == 0 ||
        strncmp(name, "sound.", 6) == 0) {
        be_prefs_t p;
        be_prefs_get(&p);
        if (strcmp(name, "interval.minus") == 0 && p.interval_s > 15) p.interval_s -= 15;
        if (strcmp(name, "interval.plus") == 0 && p.interval_s < 600) p.interval_s += 15;
        if (strcmp(name, "shuffle[0]") == 0) p.shuffle = 1;
        if (strcmp(name, "shuffle[1]") == 0) p.shuffle = 0;
        if (strcmp(name, "sleep.mode[0]") == 0) { p.sleep_scheduled = 1; }
        if (strcmp(name, "sleep.mode[1]") == 0) {
            p.sleep_scheduled = 0;
            be_prefs_set(&p);
            go("08n-preferences-never");
            return;
        }
        if (strcmp(name, "brightness[0]") == 0) p.brightness = 0;
        if (strcmp(name, "brightness[1]") == 0) p.brightness = 1;
        if (strcmp(name, "brightness[2]") == 0) p.brightness = 2;
        if (strcmp(name, "brightness[3]") == 0) p.brightness = 3;
        be_prefs_set(&p);
        g_dirty = 1;
        return;
    }
    fprintf(stderr, "pf1007: unhandled %s on %s\n", name, g_screen);
}

static const char *text_for(const pf_el_t *el, const char *layout_text, void *ud) {
    const char *name = pf_str(el->name);
    (void)ud;
    (void)layout_text;
    if (g_show_slide && g_slide && strcmp(name, "status.line[0]") == 0 &&
        pf_slide_view(g_slide, now_ms()) == PF_VIEW_FAIL)
        return "Can't show some photos";
    if (strcmp(g_screen, "03-wifi-password") == 0 && strcmp(name, "field.value") == 0)
        return g_show ? g_password : bullets((int)strlen(g_password));
    if (strcmp(g_screen, "06k-synology-keyboard") == 0 && strcmp(name, "field.value") == 0) {
        if (g_focus == 2) return bullets((int)strlen(g_nas_pw));
        return focus_buf();
    }
    if (strcmp(g_screen, "06g-google-link") == 0 && strcmp(name, "field.value") == 0)
        return g_google;
    if (strcmp(g_screen, "06a-synology-form") == 0 && strcmp(name, "qc-id.value") == 0) return g_qc;
    if (strcmp(g_screen, "06a-synology-form") == 0 && strcmp(name, "account.value") == 0) return g_account;
    if (strcmp(g_screen, "06a-synology-form") == 0 && strcmp(name, "password.value") == 0)
        return bullets((int)strlen(g_nas_pw));
    return NULL;
}

void pf_app_set_backlight(pf_backlight_t *b) { g_bl = b; }

void pf_app_mt_frame(int64_t t_ms, const pf_mt_edge_t *edges, int nedges,
                     int n_down, int primary_down, int lx, int ly) {
    int i;
    pf_gest_kind_t kind;
    if (!g_show_slide || g_blank || !g_slide || !g_hold) return;
    for (i = 0; i < nedges; i++) {
        pf_hold_state_t hs = pf_hold_event(g_hold, t_ms, edges[i].id, edges[i].x,
                                            edges[i].y, edges[i].down);
        if (hs == PF_HOLD_DONE) {
            g_show_slide = 0;
            go("30-settings");
            return;
        }
    }
    kind = pf_gesture_pointer(&g_gest, t_ms, lx, ly, primary_down, n_down);
    if (kind == PF_GEST_TAP) pf_slide_zone_tap(g_slide, t_ms, lx, ly);
    else if (kind == PF_GEST_SWIPE_NEXT) pf_slide_go(g_slide, t_ms, 1);
    else if (kind == PF_GEST_SWIPE_PREV) pf_slide_go(g_slide, t_ms, -1);
    g_dirty = 1;
}

void pf_app_init(const char *config_dir) {
    be_prefs_t prefs;
    be_init(config_dir);
    g_hold = pf_hold_new(3000, 150, 40);
    g_slide = pf_slide_new(0);
    pf_gesture_init(&g_gest);
    g_worker = pf_worker_create(&pf_decoder_jpeg_ops, 1280, 800);
    if (be_prefs_get(&prefs) == BE_OK && g_slide) {
        pf_slide_set_interval(g_slide, prefs.interval_s);
        pf_slide_set_captions(g_slide, prefs.captions);
    }
    g_dirty = 1;
    g_opened = now_ms();
}

void pf_app_render(void) {
    const pf_layout_t *L;
    pf_render_opts_t opt;
    g_dirty = 0;
    if (g_blank) {
        pf_render_blank(1280, 800);
        return;
    }
    if (g_show_slide && g_slide) L = pf_layout_get(pf_slide_screen(g_slide, now_ms()), 0);
    else L = pf_layout_get(g_screen, 0);
    if (!L) {
        fprintf(stderr, "pf1007: missing layout %s\n", g_screen);
        return;
    }
    memset(&opt, 0, sizeof opt);
    opt.night = g_night;
    opt.text_for = text_for;
    opt.on_click = on_click;
    pf_render_layout(L, &opt);
}

void pf_app_idle(void) {
    int64_t t = now_ms();
    if (g_wait && strcmp(g_screen, "04-wifi-connecting") == 0 && t >= g_until) {
        g_wait = 0;
        if (g_pending == BE_OK) go("04s-wifi-connected");
        else go("04e-wifi-wrong-password");
    }
    if (strcmp(g_screen, "12-power-menu") == 0 && t - g_opened > 30000) {
        go(g_back[0] ? g_back : "01-welcome");
    }
    if (strcmp(g_screen, "11-recovery-confirm") == 0 && t - g_opened > 60000) {
        go("01-welcome");
    }
    if (g_show_slide && g_slide && pf_slide_tick(g_slide, t)) g_dirty = 1;
    if (g_worker && g_show_slide && g_slide && pf_slide_count(g_slide) > 0) {
        static char req_next[256];
        int id = pf_slide_prefetch_next(g_slide);
        pf_worker_frame_t fr;
        if (id >= 0) {
            const char *path = pf_slide_path(g_slide, id, 0);
            if (strcmp(req_next, path) != 0) {
                snprintf(req_next, sizeof req_next, "%s", path);
                pf_worker_request(g_worker, 1, path, 0);
            }
        }
        if (pf_worker_take(g_worker, 1, &fr) && fr.ok && id >= 0)
            pf_slide_note_cache(g_slide, 1, id);
    }
    if (settings_screen() && t - g_opened > 120000) enter_slideshow();
    if (g_dirty) pf_app_render();
}

void pf_app_power(int action) {
    if (action == 2) {
        if (strcmp(g_screen, "12-power-menu") != 0) go("12-power-menu");
        else fprintf(stderr, "pf1007: power menu already open\n");
        return;
    }
    if (action == 1) {
        if (strcmp(g_screen, "12-power-menu") == 0) {
            go(g_back[0] ? g_back : "01-welcome");
            return;
        }
        g_blank = !g_blank;
        g_dirty = 1;
        if (g_bl) {
            if (g_blank) pf_backlight_blank(g_bl);
            else pf_backlight_unblank(g_bl);
        }
        fprintf(stderr, "pf1007: screen blank %d\n", g_blank);
    }
}
