/* Production text_for path. g_pin stays 0, so layout example strings are
   overrides or hidden. The screenshot pin is a different binary. */
#include "app.h"
#include "backend.h"
#include "catalog.h"
#include "config.h"
#include "layout_gen.h"
#include "prescale.h"
#include "screen_names.h"
#include "shot.h"
#include "src/update/service.h"

#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "tmp_sweep.h"

static int g_fail;

static int write_time_file(const char *zone, const char *fmt);

static const char *const k_banned[] = {
    "Smith Home", "smithphotos", "smithcabin", "Lake Tahoe", "Nguyen-WPA3",
    "NETGEAR-42", "Garcia_Family", "xfinitywifi", "1,284", "1.4.2", "slot A",
    "slot B", "192.168.1.42", "9:12 AM", "6:00 AM", "3F2A 9C11", "3F2A   9C11",
    "3F2A", "12 of 48", "12 of 212", "1,180", "July 2024", "Xk4pR2mQe",
    "10:41 PM", "5.1 GB", "7.3 GB", "3.2 GB", "340 of"
};

static const char *k_presented =
    "A1B2 C3D4 E5F6 7081 92A3 B4C5 D6E7 F809 1A2B 3C4D 5E6F 7081 92A3 B4C5 D6E7 F809";
static const char *k_pinned =
    "0A0B 0C0D 0E0F 1011 1213 1415 1617 1819 1A1B 1C1D 1E1F 2021 2223 2425 2627 2829";

static const char *const k_alias[] = {
    "02o-open-network", "03n-network-name", "06z-clock-unset",
    "11v-previous-version", "37-time-zone", "37p2-time-zone",
    "38-night-time", "38e-night-equal", "38h-night-24h", "38u-night-setup"
};

static int64_t g_clk;
static int64_t clk_now(void) { return g_clk; }

static void note_fail(const char *name, const char *why) {
    fprintf(stderr, "FAIL %s: %s\n", name, why);
    g_fail++;
}

static int temp_dir(char *tmpl) {
    if (!mkdtemp(tmpl)) {
        perror(tmpl);
        return -1;
    }
    return 0;
}

static int banned_in(const char *text, const char **hit) {
    size_t i;
    if (!text || !text[0]) return 0;
    for (i = 0; i < sizeof k_banned / sizeof k_banned[0]; i++) {
        if (strstr(text, k_banned[i])) {
            if (hit) *hit = k_banned[i];
            return 1;
        }
    }
    return 0;
}

/* Visible text elements only. Same hide_cb + text_for the renderer uses. */
static int sweep_one(const char *id, int portrait, const char *label) {
    int i, n, bad = 0;
    pf_app_test_select(id, portrait);
    n = pf_app_test_el_count();
    for (i = 0; i < n; i++) {
        int hidden = 1;
        char buf[700];
        const char *hit = NULL;
        if (pf_app_test_el_text(i, &hidden, buf, sizeof buf) != 1 || hidden) continue;
        if (!banned_in(buf, &hit)) continue;
        fprintf(stderr, "FAIL %s: %s portrait %d el %d shows \"%s\" (%s)\n",
                label, id, portrait, i, buf, hit);
        bad++;
        g_fail++;
    }
    return bad;
}

static int sweep_all(const char *label) {
    int s, p, n;
    n = pf_screen_count();
    for (s = 0; s < n; s++) {
        const char *id = pf_screen_name(s);
        for (p = 0; p < 2; p++) sweep_one(id, p, label);
    }
    for (s = 0; s < (int)(sizeof k_alias / sizeof k_alias[0]); s++) {
        for (p = 0; p < 2; p++) sweep_one(k_alias[s], p, label);
    }
    return 0;
}

static int visible_has(const char *id, int portrait, const char *tok) {
    int i, n;
    pf_app_test_select(id, portrait);
    n = pf_app_test_el_count();
    for (i = 0; i < n; i++) {
        int hidden = 1;
        char buf[700];
        if (pf_app_test_el_text(i, &hidden, buf, sizeof buf) != 1 || hidden) continue;
        if (tok && strstr(buf, tok)) return 1;
    }
    return 0;
}

static int copy_named(const char *name, char *buf, size_t n) {
    const char *s;
    if (!buf || n == 0) return 0;
    buf[0] = 0;
    s = pf_app_test_text(name);
    if (!s) return 0;
    snprintf(buf, n, "%s", s);
    return 1;
}

static int dotted_version(const char *s) {
    int dots = 0;
    int digits = 0;
    if (!s || !s[0]) return 0;
    while (*s) {
        if (*s >= '0' && *s <= '9') {
            digits++;
            s++;
            continue;
        }
        if (*s == '.' && digits > 0) {
            dots++;
            digits = 0;
            s++;
            continue;
        }
        return 0;
    }
    return dots >= 1 && dots <= 3 && digits > 0;
}

/* Unknown, or a dotted version and a build number. A bare git sha fails. */
static int version_ok(const char *s) {
    const char *p;
    char ver[40];
    unsigned build = 0;
    size_t n;
    int used = 0;
    if (!s || !s[0]) return 0;
    if (strcmp(s, "Unknown") == 0) return 1;
    if (strstr(s, "1.4.2") || strstr(s, "slot")) return 0;
    p = strstr(s, " (build ");
    if (!p) return 0;
    n = (size_t)(p - s);
    if (n == 0 || n >= sizeof ver) return 0;
    memcpy(ver, s, n);
    ver[n] = 0;
    if (!dotted_version(ver)) return 0;
    if (sscanf(p, " (build %u)%n", &build, &used) != 1) return 0;
    return p[used] == 0;
}

static int require_hidden(const char *id, int portrait, const char *name) {
    pf_app_test_select(id, portrait);
    if (!pf_app_test_text(name)) return 0;
    if (!pf_app_test_hidden(name)) {
        fprintf(stderr, "FAIL hide: %s on %s portrait %d is visible\n",
                name, id, portrait);
        g_fail++;
        return -1;
    }
    return 1;
}

static int write_sync_state(void) {
    char path[512];
    FILE *f;
    const char *dir = pf_config_dir();
    const char *body =
        "state=ok\n"
        "backoff_until=0\n"
        "fail_count=0\n"
        "skip_n=0\n"
        "skip_since=0\n"
        "photo_problem=0\n"
        "last_ok=1700000000\n";
    if (!dir || !dir[0]) return -1;
    snprintf(path, sizeof path, "%s/synology.state", dir);
    f = fopen(path, "w");
    if (!f) return -1;
    if (fputs(body, f) < 0) {
        fclose(f);
        return -1;
    }
    if (fclose(f) != 0) return -1;
    return 0;
}

static void script_live_facts(const char *presented, const char *pinned) {
    be_source_script_facts("share.example.invalid", "North Room", 40,
                           presented, pinned);
}

static int test_32_offline(void) {
    char ver[64], wifi[96], sync[96];
    int bad = g_fail;
    pf_app_test_select("32-settings-about", 0);
    if (!copy_named("about[2].value", wifi, sizeof wifi) ||
        strcmp(wifi, "Not connected") != 0) {
        fprintf(stderr, "FAIL test_32_offline_and_connected wifi '%s'\n", wifi);
        g_fail++;
    }
    if (!copy_named("about[5].value", sync, sizeof sync) || strcmp(sync, "Never") != 0) {
        fprintf(stderr, "FAIL test_32_offline_and_connected sync '%s'\n", sync);
        g_fail++;
    }
    if (!copy_named("about[0].value", ver, sizeof ver) || !version_ok(ver) ||
        strstr(ver, "1.4.2") || strstr(ver, "slot")) {
        fprintf(stderr, "FAIL test_32_offline_and_connected version '%s'\n", ver);
        g_fail++;
    }
    require_hidden("32-settings-about", 0, "about[1].label");
    require_hidden("32-settings-about", 0, "about[1].value");
    require_hidden("32-settings-about", 0, "update.status");
    require_hidden("32-settings-about", 0, "update.check");
    if (visible_has("32-settings-about", 0, "Previous version") ||
        visible_has("32-settings-about", 0, "6:00 AM") ||
        !visible_has("32-settings-about", 0, "own storage")) {
        fprintf(stderr, "FAIL test_32_offline_and_connected update row\n");
        g_fail++;
    }
    if (g_fail == bad) printf("test_32_offline_and_connected offline ok\n");
    return 0;
}

static int test_32_online(void) {
    char wifi[96], sync[96];
    int bad = g_fail;
    pf_app_test_select("32-settings-about", 0);
    if (!copy_named("about[2].value", wifi, sizeof wifi) ||
        strcmp(wifi, "Example Net, 192.0.2.15") != 0) {
        fprintf(stderr, "FAIL test_32_offline_and_connected connected '%s'\n", wifi);
        g_fail++;
    }
    if (!copy_named("about[5].value", sync, sizeof sync) || !strstr(sync, "2023") ||
        strstr(sync, "9:12 AM") || strstr(sync, "6:00 AM")) {
        fprintf(stderr, "FAIL test_32_offline_and_connected last sync '%s'\n", sync);
        g_fail++;
    }
    if (g_fail == bad) printf("test_32_offline_and_connected connected ok\n");
    return 0;
}

static int test_06t(void) {
    int bad = g_fail;
    if (!visible_has("06t-synology-trust", 0, "A1B2 C3D4 E5F6") ||
        !visible_has("06t-synology-trust", 0, "share.example.invalid") ||
        visible_has("06t-synology-trust", 0, "3F2A") ||
        visible_has("06t-synology-trust", 0, "smithphotos"))
        note_fail("test_06t_shows_real_fingerprint", "landscape");
    if (!visible_has("06t-synology-trust", 1, "A1B2") ||
        !visible_has("06t-synology-trust", 1, "F809") ||
        !visible_has("06t-synology-trust", 1, "share.example.invalid") ||
        visible_has("06t-synology-trust", 1, "3F2A"))
        note_fail("test_06t_shows_real_fingerprint", "portrait");
    if (g_fail == bad) printf("test_06t_shows_real_fingerprint ok\n");
    return 0;
}

static int test_05m(void) {
    int bad = g_fail;
    if (!visible_has("05m-nas-code-mismatch", 0, "0A0B 0C0D") ||
        !visible_has("05m-nas-code-mismatch", 0, "A1B2 C3D4") ||
        !visible_has("05m-nas-code-mismatch", 0, "share.example.invalid") ||
        visible_has("05m-nas-code-mismatch", 0, "3F2A") ||
        visible_has("05m-nas-code-mismatch", 0, "smithphotos"))
        note_fail("test_05m_shows_both_codes", "landscape");
    if (!visible_has("05m-nas-code-mismatch", 1, "0A0B") ||
        !visible_has("05m-nas-code-mismatch", 1, "A1B2") ||
        visible_has("05m-nas-code-mismatch", 1, "3F2A"))
        note_fail("test_05m_shows_both_codes", "portrait");
    if (g_fail == bad) printf("test_05m_shows_both_codes ok\n");
    return 0;
}

static int test_06s(void) {
    int bad = g_fail;
    if (!visible_has("06s-synology-added", 0, "North Room") ||
        !visible_has("06s-synology-added", 0, "share.example.invalid") ||
        !visible_has("06s-synology-added", 0, "40") ||
        !visible_has("06s-synology-added", 0, "minute") ||
        visible_has("06s-synology-added", 0, "1,284") ||
        visible_has("06s-synology-added", 0, "Lake Tahoe"))
        note_fail("test_06s_real_album_and_count", "landscape");
    if (!visible_has("06s-synology-added", 1, "North Room") ||
        visible_has("06s-synology-added", 1, "1,284"))
        note_fail("test_06s_real_album_and_count", "portrait");
    if (g_fail == bad) printf("test_06s_real_album_and_count ok\n");
    return 0;
}

static int test_20d(void) {
    char title[160];
    int bad = g_fail;
    pf_app_test_select("20d-dark-off-note", 0);
    if (!copy_named("note.title", title, sizeof title) ||
        strcmp(title, "The screen is off until 6:30 AM") != 0) {
        fprintf(stderr, "FAIL test_20d_wake_from_prefs '%s'\n", title);
        g_fail++;
    }
    if (g_fail == bad) printf("test_20d_wake_from_prefs ok\n");
    return 0;
}

/* One slideshow with a real photo. Later checks repaint the night note
   over it. g_screen stays whatever enter_slideshow picked. */
static char g_ov_cfg[384];
static char g_ov_photos[384];
static int g_ov_ready;

static int wait_showing(void) {
    int i;
    for (i = 0; i < 80; i++) {
        int fd;
        struct pollfd p;
        const char *path;
        pf_app_idle();
        path = pf_app_test_path();
        if (pf_app_test_quiet() && path && path[0]) return 0;
        fd = pf_app_wake_fd();
        if (fd < 0) {
            struct timespec ts;
            ts.tv_sec = 0;
            ts.tv_nsec = 20L * 1000L * 1000L;
            nanosleep(&ts, NULL);
            continue;
        }
        pf_app_wake_drain();
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        poll(&p, 1, 50);
        pf_app_wake_drain();
    }
    return -1;
}

static int overlay_setup(void) {
    const char *screen;
    const char *path;
    if (g_ov_ready) return 0;
    if (pf_tmp_template(g_ov_cfg, sizeof g_ov_cfg, "pf1007-ovc-XXXXXX") != 0)
        g_ov_cfg[0] = 0;
    if (pf_tmp_template(g_ov_photos, sizeof g_ov_photos, "pf1007-ovp-XXXXXX") != 0)
        g_ov_photos[0] = 0;
    if (access("out/test-photos/small.jpg", R_OK) != 0) return -1;
    if (temp_dir(g_ov_cfg) != 0 || temp_dir(g_ov_photos) != 0) return -1;
    if (pf_prescale_file("out/test-photos/small.jpg", g_ov_photos, "wake",
                         "North Room") != 0)
        return -1;
    pf_app_test_set_portrait(0);
    pf_app_test_launch(g_ov_cfg, g_ov_photos, 1, 3600, 0);
    if (wait_showing() != 0) return -1;
    screen = pf_app_test_screen();
    path = pf_app_test_path();
    if (!screen || !path || !path[0]) return -1;
    if (strcmp(screen, "20d-dark-off-note") == 0) return -1;
    if (strcmp(screen, "20e-no-photos-yet") == 0) return -1;
    g_ov_ready = 1;
    return 0;
}

static int set_wake(int mins, const char *fmt) {
    be_prefs_t prefs;
    if (be_prefs_get(&prefs) != BE_OK) return -1;
    prefs.sleep_on_min = mins;
    if (be_prefs_set(&prefs) != BE_OK) return -1;
    return write_time_file("Europe/Berlin", fmt);
}

/* Night touch, then the real render. g_screen must stay off 20d or this
   passed through the full-screen select path. Wake prefs are written
   after launch, into that config dir. */
static void expect_overlay_title(const char *tag, int mins, const char *fmt,
                                 const char *want) {
    char title[160];
    const char *screen;
    const char *live;
    if (overlay_setup() != 0) {
        note_fail(tag, "slideshow");
        return;
    }
    if (set_wake(mins, fmt) != 0) {
        note_fail(tag, "wake prefs");
        return;
    }
    screen = pf_app_test_screen();
    if (!screen || strcmp(screen, "20d-dark-off-note") == 0) {
        fprintf(stderr, "FAIL %s: g_screen is %s before the overlay\n",
                tag, screen ? screen : "(null)");
        g_fail++;
        return;
    }
    pf_app_test_night_touch();
    pf_app_render();
    screen = pf_app_test_screen();
    live = pf_app_test_live();
    if (!screen || strcmp(screen, "20d-dark-off-note") == 0) {
        fprintf(stderr, "FAIL %s: g_screen is %s during the overlay\n",
                tag, screen ? screen : "(null)");
        g_fail++;
    }
    if (!live || strcmp(live, "20d-dark-off-note") != 0) {
        fprintf(stderr, "FAIL %s: live screen %s\n", tag, live ? live : "(null)");
        g_fail++;
    }
    if (!copy_named("note.title", title, sizeof title) || strcmp(title, want) != 0) {
        fprintf(stderr, "FAIL %s: note.title '%s'\n", tag, title);
        g_fail++;
    }
}

static int test_20d_overlay_wake_24h(void) {
    int bad = g_fail;
    expect_overlay_title("test_20d_overlay_wake_24h", 1154, "24h",
                         "The screen is off until 19:14");
    if (g_fail == bad) printf("test_20d_overlay_wake_24h ok\n");
    return 0;
}

static int test_20d_overlay_wake_12h(void) {
    int bad = g_fail;
    expect_overlay_title("test_20d_overlay_wake_12h", 1154, "12h",
                         "The screen is off until 7:14 PM");
    if (g_fail == bad) printf("test_20d_overlay_wake_12h ok\n");
    return 0;
}

static int test_20d_overlay_midnight_noon(void) {
    int bad = g_fail;
    expect_overlay_title("test_20d_overlay_midnight_noon", 0, "12h",
                         "The screen is off until 12:00 AM");
    expect_overlay_title("test_20d_overlay_midnight_noon", 0, "24h",
                         "The screen is off until 00:00");
    expect_overlay_title("test_20d_overlay_midnight_noon", 720, "12h",
                         "The screen is off until 12:00 PM");
    expect_overlay_title("test_20d_overlay_midnight_noon", 720, "24h",
                         "The screen is off until 12:00");
    if (g_fail == bad) printf("test_20d_overlay_midnight_noon ok\n");
    return 0;
}

/* Empty catalog: enter goes to 20e once. Pin g_screen back on the slideshow
   the way a later show-screen change leaves it, then render. pf_show_screen
   is 20e and does not call go(). */
static int test_20e_overlay_count(void) {
    char cfg[384];
    char photos[384];
    char count[80];
    const char *screen;
    const char *live;
    int bad = g_fail;
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-ove-XXXXXX") != 0) cfg[0] = 0;
    if (pf_tmp_template(photos, sizeof photos, "pf1007-ovf-XXXXXX") != 0) photos[0] = 0;
    if (temp_dir(cfg) != 0 || temp_dir(photos) != 0) {
        note_fail("test_20e_overlay_count", "temp dir");
        return -1;
    }
    pf_app_test_set_portrait(0);
    pf_app_test_launch(cfg, photos, 1, 3600, 0);
    pf_app_test_show_layout("20-slideshow", 0);
    if (be_source_add_synology("north", "viewer", "example-pass",
                               "share.example.invalid") != BE_OK) {
        note_fail("test_20e_overlay_count", "add source");
        return -1;
    }
    be_source_script_full("north", 40, 80);
    screen = pf_app_test_screen();
    live = pf_app_test_live();
    if (!screen || strcmp(screen, "20e-no-photos-yet") == 0) {
        fprintf(stderr, "FAIL test_20e_overlay_count: g_screen is %s\n",
                screen ? screen : "(null)");
        g_fail++;
    }
    if (!live || strcmp(live, "20e-no-photos-yet") != 0) {
        fprintf(stderr, "FAIL test_20e_overlay_count: live screen %s\n",
                live ? live : "(null)");
        g_fail++;
    }
    pf_app_render();
    screen = pf_app_test_screen();
    if (!screen || strcmp(screen, "20e-no-photos-yet") == 0) {
        fprintf(stderr, "FAIL test_20e_overlay_count: g_screen became %s\n",
                screen ? screen : "(null)");
        g_fail++;
    }
    if (!copy_named("empty.count", count, sizeof count) ||
        strcmp(count, "40 of 80") != 0) {
        fprintf(stderr, "FAIL test_20e_overlay_count: empty.count '%s'\n", count);
        g_fail++;
    }
    if (g_fail == bad) printf("test_20e_overlay_count ok\n");
    return 0;
}

static int test_hide_unseen_codes(void) {
    int saw_code = 0, saw_trust = 0, saw_saved = 0, saw_help = 0;
    int bad = g_fail;
    script_live_facts("", "");
    saw_code += require_hidden("06t-synology-trust", 0, "code") == 1;
    saw_code += require_hidden("06t-synology-trust", 1, "code[0]") == 1;
    saw_code += require_hidden("06t-synology-trust", 1, "code[1]") == 1;
    saw_trust += require_hidden("06t-synology-trust", 0, "trust") == 1;
    saw_trust += require_hidden("06t-synology-trust", 0, "trust.label") == 1;
    if (saw_code < 1 || saw_trust < 1)
        note_fail("test_06t_shows_real_fingerprint", "missing code was not hidden");
    script_live_facts(k_presented, "");
    saw_saved += require_hidden("05m-nas-code-mismatch", 0, "codes[0].code") == 1;
    saw_saved += require_hidden("05m-nas-code-mismatch", 0, "codes[1].code") == 1;
    saw_help += require_hidden("05m-nas-code-mismatch", 0, "helper-changed") == 1;
    saw_help += require_hidden("05m-nas-code-mismatch", 0, "helper-changed.label") == 1;
    if (saw_saved < 1 || saw_help < 1)
        note_fail("test_05m_shows_both_codes", "unseen codes were not hidden");
    if (visible_has("06t-synology-trust", 0, "3F2A") ||
        visible_has("05m-nas-code-mismatch", 0, "3F2A"))
        note_fail("test_06t_shows_real_fingerprint", "sample code still visible");
    if (g_fail == bad) printf("test_unseen_codes_hidden ok\n");
    return 0;
}

static int test_reapply_ui(void) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-liver-XXXXXX") != 0) cfg[0] = 0;
    char photos[384];
    if (pf_tmp_template(photos, sizeof photos, "pf1007-livee-XXXXXX") != 0) photos[0] = 0;
    char title[160];
    const char *screen;
    int bad = g_fail;
    if (temp_dir(cfg) != 0 || temp_dir(photos) != 0) {
        note_fail("test_reapply_failure_not_04e", "temp dir");
        return -1;
    }
    pf_app_test_launch(cfg, photos, 1, 60, 0);
    pf_app_test_select("02-wifi-list", 0);
    be_wifi_script_connect(BE_APPLY);
    g_clk = 100000000000LL;
    pf_app_test_set_clock(clk_now);
    pf_app_test_join("Example Net", "example-pass-123");
    g_clk += 500;
    pf_app_idle();
    screen = pf_app_test_screen();
    if (!screen || strcmp(screen, "04e-wifi-wrong-password") == 0 ||
        strcmp(screen, "02e-wifi-none") != 0) {
        fprintf(stderr, "FAIL test_reapply_failure_not_04e screen %s\n",
                screen ? screen : "(null)");
        g_fail++;
    }
    pf_app_test_select("02e-wifi-none", 0);
    if (!copy_named("msg.title", title, sizeof title) || !strstr(title, "apply")) {
        fprintf(stderr, "FAIL test_reapply_failure_not_04e title '%s'\n", title);
        g_fail++;
    }
    if (visible_has("02e-wifi-none", 0, "Smith Home"))
        note_fail("test_reapply_failure_not_04e", "example ssid still visible");
    be_wifi_script_connect(-1);
    pf_app_test_restore_wifi_pw();
    if (g_fail == bad) printf("test_reapply_failure_not_04e ok\n");
    return 0;
}

/* show_layout keeps the slideshow up. bind would clear it and blank captions. */
static int caption_visible(const char *id, const char *tok) {
    int i, n;
    pf_app_test_show_layout(id, 0);
    n = pf_app_test_el_count();
    for (i = 0; i < n; i++) {
        int hidden = 1;
        char buf[700];
        if (pf_app_test_el_text(i, &hidden, buf, sizeof buf) != 1 || hidden) continue;
        if (tok && strstr(buf, tok)) return 1;
    }
    return 0;
}

static int caption_launch(const char *src, const char *album, char *cfg, char *photos,
                          const char *stem) {
    if (temp_dir(cfg) != 0 || temp_dir(photos) != 0) return -1;
    if (pf_prescale_file(src, photos, stem, album) != 0) {
        fprintf(stderr, "FAIL prescale %s\n", src);
        return -1;
    }
    pf_app_test_set_portrait(0);
    pf_app_test_launch(cfg, photos, 1, 3600, 2);
    pf_app_test_raise_bar();
    return 0;
}

static int test_captions(void) {
    char scfg[384];
    if (pf_tmp_template(scfg, sizeof scfg, "pf1007-lives-XXXXXX") != 0) scfg[0] = 0;
    char sphotos[384];
    if (pf_tmp_template(sphotos, sizeof sphotos, "pf1007-livep-XXXXXX") != 0) sphotos[0] = 0;
    char ncfg[384];
    if (pf_tmp_template(ncfg, sizeof ncfg, "pf1007-livenc-XXXXXX") != 0) ncfg[0] = 0;
    char nphotos[384];
    if (pf_tmp_template(nphotos, sizeof nphotos, "pf1007-liven-XXXXXX") != 0) nphotos[0] = 0;
    int bad = g_fail;
    if (access("out/test-photos/small.jpg", R_OK) != 0 ||
        access("out/test-photos/tall.jpg", R_OK) != 0) {
        note_fail("test_captions_sample_photo", "missing out/test-photos");
        return -1;
    }
    if (caption_launch("out/test-photos/small.jpg", "pf1007-defaults",
                       scfg, sphotos, "sample") != 0) {
        note_fail("test_captions_sample_photo", "sample launch");
        return -1;
    }
    if (!caption_visible("20t-tap-controls", "Sample photo") ||
        caption_visible("20t-tap-controls", "July 2024") ||
        caption_visible("20t-tap-controls", "Lake Tahoe") ||
        caption_visible("20c-caption", "July 2024"))
        note_fail("test_captions_sample_photo", "sample caption");
    /* tall.jpg is March 2024. wide.jpg is July 2024, the layout example. */
    if (caption_launch("out/test-photos/tall.jpg", "North Room",
                       ncfg, nphotos, "room") != 0) {
        note_fail("test_captions_sample_photo", "synology launch");
        return -1;
    }
    if (!caption_visible("20c-caption", "North Room") ||
        !caption_visible("20c-caption", "March 2024") ||
        caption_visible("20c-caption", "July 2024") ||
        caption_visible("20c-caption", "Lake Tahoe") ||
        caption_visible("20t-tap-controls", "Synology NAS"))
        note_fail("test_captions_sample_photo", "synology caption");
    if (g_fail == bad) printf("test_captions_sample_photo ok\n");
    return 0;
}

/* A layout .value string that belongs to one sibling label must not show
   beside a different label. Page 2 of Settings is the case that leaked
   "Auto, off at night" and "Landscape" onto the hour-format rows. */
static char g_own_value[64][96];
static char g_own_label[64][96];
static int g_own_n;
static int g_own_ambiguous[64];

static void own_note(const char *value, const char *label) {
    int i;
    if (!value || !value[0] || !label) return;
    if (strlen(value) >= sizeof g_own_value[0]) return;
    if (strlen(label) >= sizeof g_own_label[0]) return;
    for (i = 0; i < g_own_n; i++) {
        if (strcmp(g_own_value[i], value) != 0) continue;
        if (strcmp(g_own_label[i], label) != 0) g_own_ambiguous[i] = 1;
        return;
    }
    if (g_own_n >= (int)(sizeof g_own_value / sizeof g_own_value[0])) return;
    snprintf(g_own_value[g_own_n], sizeof g_own_value[0], "%s", value);
    snprintf(g_own_label[g_own_n], sizeof g_own_label[0], "%s", label);
    g_own_ambiguous[g_own_n] = 0;
    g_own_n++;
}

static void build_value_owners(void) {
    int i;
    if (g_own_n) return;
    for (i = 0; i < pf_layout_count(); i++) {
        const pf_layout_t *L = pf_layout_at(i);
        int e;
        if (!L) continue;
        for (e = 0; e < L->n; e++) {
            const char *name = pf_str(L->els[e].name);
            const char *text;
            char lname[96];
            size_t nlen;
            int s;
            const char *lab = "";
            if (!name) continue;
            nlen = strlen(name);
            if (nlen < 7 || strcmp(name + nlen - 6, ".value") != 0) continue;
            text = pf_str(L->els[e].text);
            if (!text || !text[0]) continue;
            if (nlen >= sizeof lname) continue;
            memcpy(lname, name, nlen - 6);
            memcpy(lname + nlen - 6, ".label", 7);
            for (s = 0; s < L->n; s++) {
                const char *sn = pf_str(L->els[s].name);
                if (sn && strcmp(sn, lname) == 0) {
                    lab = pf_str(L->els[s].text);
                    if (!lab) lab = "";
                    break;
                }
            }
            own_note(text, lab);
        }
    }
}

static const char *exclusive_owner(const char *value) {
    int i;
    if (!value || !value[0]) return NULL;
    for (i = 0; i < g_own_n; i++) {
        if (g_own_ambiguous[i]) continue;
        if (!g_own_label[i][0]) continue;
        if (strcmp(g_own_value[i], value) == 0) return g_own_label[i];
    }
    return NULL;
}

static void check_row_values(const char *id, int portrait, const char *tag) {
    int i, n;
    n = pf_app_test_el_count();
    for (i = 0; i < n; i++) {
        int hidden = 1;
        char name[96], text[160], lname[96], live[160];
        const char *owner;
        const char *lab;
        size_t nlen;
        if (pf_app_test_el_name(i, name, sizeof name) != 0) continue;
        nlen = strlen(name);
        if (nlen < 7 || strcmp(name + nlen - 6, ".value") != 0) continue;
        if (pf_app_test_el_text(i, &hidden, text, sizeof text) != 1 || hidden) continue;
        if (!text[0]) continue;
        owner = exclusive_owner(text);
        if (!owner) continue;
        if (nlen >= sizeof lname) continue;
        memcpy(lname, name, nlen - 6);
        memcpy(lname + nlen - 6, ".label", 7);
        lab = pf_app_test_text(lname);
        snprintf(live, sizeof live, "%s", lab ? lab : "");
        if (strcmp(live, owner) != 0) {
            fprintf(stderr,
                    "FAIL %s: %s portrait %d %s value \"%s\" belongs with \"%s\", label is \"%s\"\n",
                    tag, id, portrait, name, text, owner, live);
            g_fail++;
        }
    }
}

static int write_time_file(const char *zone, const char *fmt) {
    char body[128];
    int n = snprintf(body, sizeof body, "zone=%s\nformat=%s\n", zone, fmt);
    if (n < 0 || (size_t)n >= sizeof body) return -1;
    return pf_config_write("time.txt", body, (size_t)n, 0);
}

static void sweep_value_owners(const char *tag) {
    int s, p, n;
    n = pf_screen_count();
    pf_app_test_open_settings_page(0);
    for (s = 0; s < n; s++) {
        const char *id = pf_screen_name(s);
        for (p = 0; p < 2; p++) {
            pf_app_test_select(id, p);
            if (id && strcmp(id, "30-settings") == 0) pf_app_test_open_settings_page(0);
            check_row_values(id, p, tag);
        }
    }
    for (s = 0; s < (int)(sizeof k_alias / sizeof k_alias[0]); s++) {
        for (p = 0; p < 2; p++) {
            pf_app_test_select(k_alias[s], p);
            check_row_values(k_alias[s], p, tag);
        }
    }
    for (p = 0; p < 2; p++) {
        pf_app_test_select("30-settings", p);
        pf_app_test_open_settings_page(1);
        check_row_values("30-settings", p, tag);
    }
}

static void expect_named(const char *name, const char *want, const char *tag) {
    char buf[160];
    if (!copy_named(name, buf, sizeof buf) || strcmp(buf, want) != 0) {
        fprintf(stderr, "FAIL %s: %s '%s'\n", tag, name, buf);
        g_fail++;
    }
}

static int test_settings_values_stay_with_labels(void) {
    be_prefs_t saved, prefs;
    int bad = g_fail;
    int have = be_prefs_get(&saved) == BE_OK;
    build_value_owners();
    if (g_own_n < 10) note_fail("test_settings_values_stay_with_labels", "owner map");
    if (have) {
        prefs = saved;
        prefs.theme = 0;
        prefs.dark_off = 1;
        if (be_prefs_set(&prefs) != BE_OK)
            note_fail("test_settings_values_stay_with_labels", "prefs");
    }
    if (write_time_file("Europe/Berlin", "12h") != 0)
        note_fail("test_settings_values_stay_with_labels", "time 12h");
    sweep_value_owners("test_settings_values_stay_with_labels");
    pf_app_test_select("30-settings", 0);
    pf_app_test_open_settings_page(1);
    expect_named("clockfmt.label", "Clock format", "test_settings_values_stay_with_labels");
    expect_named("clockfmt[0].label", "12hr", "test_settings_values_stay_with_labels");
    expect_named("clockfmt[1].label", "24hr", "test_settings_values_stay_with_labels");
    if (pf_app_test_hidden("clockfmt.label"))
        note_fail("test_settings_values_stay_with_labels", "clockfmt hidden on page 2");
    if (!pf_app_test_hidden("set.rotation.label"))
        note_fail("test_settings_values_stay_with_labels", "24-hour row still visible");
    if (write_time_file("Europe/Berlin", "24h") != 0)
        note_fail("test_settings_values_stay_with_labels", "time 24h");
    sweep_value_owners("test_settings_values_stay_with_labels");
    pf_app_test_select("30-settings", 1);
    pf_app_test_open_settings_page(1);
    expect_named("clockfmt.label", "Clock format", "test_settings_values_stay_with_labels");
    expect_named("set.timezone.label", "Time zone", "test_settings_values_stay_with_labels");
    if (have && be_prefs_set(&saved) != BE_OK)
        note_fail("test_settings_values_stay_with_labels", "prefs restore");
    pf_app_test_open_settings_page(0);
    if (g_fail == bad) printf("test_settings_values_stay_with_labels ok\n");
    return 0;
}

static int test_about_sync_zone(void) {
    char sync[96];
    int bad = g_fail;
    if (write_sync_state() != 0) note_fail("test_about_sync_zone", "state");
    if (write_time_file("Europe/Berlin", "12h") != 0)
        note_fail("test_about_sync_zone", "berlin 12h");
    pf_app_test_select("32-settings-about", 0);
    expect_named("about[5].value", "Nov 14, 2023, 11:13 PM", "test_about_sync_zone");
    if (write_time_file("Europe/Berlin", "24h") != 0)
        note_fail("test_about_sync_zone", "berlin 24h");
    pf_app_test_select("32-settings-about", 0);
    expect_named("about[5].value", "Nov 14, 2023, 23:13", "test_about_sync_zone");
    if (write_time_file("Example/Nowhere", "12h") != 0)
        note_fail("test_about_sync_zone", "unknown");
    pf_app_test_select("32-settings-about", 1);
    expect_named("about[5].value", "Nov 14, 2023, 10:13 PM UTC", "test_about_sync_zone");
    if (write_time_file("Asia/Tokyo", "12h") != 0)
        note_fail("test_about_sync_zone", "tokyo");
    pf_app_test_select("32-settings-about", 0);
    expect_named("about[5].value", "Nov 14, 2023, 10:13 PM UTC", "test_about_sync_zone");
    if (write_time_file("Etc/UTC", "12h") != 0) note_fail("test_about_sync_zone", "utc");
    pf_app_test_select("32-settings-about", 0);
    if (!copy_named("about[5].value", sync, sizeof sync) ||
        strcmp(sync, "Nov 14, 2023, 10:13 PM") != 0 || strstr(sync, "UTC")) {
        fprintf(stderr, "FAIL test_about_sync_zone: Etc/UTC '%s'\n", sync);
        g_fail++;
    }
    if (write_time_file("Europe/Berlin", "12h") != 0)
        note_fail("test_about_sync_zone", "restore");
    pf_app_test_select("32-settings-about", 0);
    expect_named("about[5].value", "Nov 14, 2023, 11:13 PM", "test_about_sync_zone");
    pf_app_test_open_settings_page(0);
    if (g_fail == bad) printf("test_about_sync_zone ok\n");
    return 0;
}

/* Landscape 02-wifi-list has four net slots, so five networks are "1 of 2".
   Portrait has six, so the same list is "1 of 1". g_L is still the landscape
   layout until the next paint. The page string has to follow the portrait
   layout or a tap and the draw disagree. */
static int test_wifi_page_follows_target_layout(void) {
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-livew-XXXXXX") != 0) cfg[0] = 0;
    char photos[384];
    if (pf_tmp_template(photos, sizeof photos, "pf1007-liveq-XXXXXX") != 0) photos[0] = 0;
    be_wifi_script_ap_t rows[5];
    const char *page = NULL;
    const char *name = NULL;
    const char *screen;
    int i, bad = g_fail;
    if (temp_dir(cfg) != 0 || temp_dir(photos) != 0) {
        note_fail("test_wifi_page_follows_target_layout", "temp dir");
        return -1;
    }
    memset(rows, 0, sizeof rows);
    for (i = 0; i < 5; i++) {
        if (i == 0) snprintf(rows[i].ssid, sizeof rows[i].ssid, "pf1007-lab");
        else snprintf(rows[i].ssid, sizeof rows[i].ssid, "pf1007-lab-%d", i + 1);
        rows[i].sec = BE_SEC_WPA2;
        rows[i].dbm = -30 - i * 10;
        rows[i].seen_passive = 1;
        rows[i].seen_active = 1;
    }
    pf_app_test_set_clock(clk_now);
    g_clk = 200000000000LL;
    pf_app_test_set_portrait(0);
    pf_app_test_set_from_settings(0);
    pf_app_test_launch(cfg, photos, 0, 3600, 0);
    /* Launch calls be_init, which restores the default script. Age any
       rows from that pass, install the lab list, then enter from settings
       so the scheduler rebuilds and starts a scan. */
    g_clk += 120000;
    be_wifi_script_set(rows, 5, 0, 0);
    pf_app_test_open("30-settings");
    pf_app_test_open_wifi();
    for (i = 0; i < 40; i++) {
        g_clk += 200;
        pf_app_idle();
        screen = pf_app_test_screen();
        page = pf_app_test_text("page");
        name = pf_app_test_text("net[0].name");
        if (screen && strcmp(screen, "02-wifi-list") == 0 &&
            page && strcmp(page, "1 of 2") == 0 &&
            name && strcmp(name, "pf1007-lab") == 0)
            break;
    }
    if (i == 40) {
        fprintf(stderr,
                "FAIL test_wifi_page_follows_target_layout landscape screen %s page %s net0 %s\n",
                pf_app_test_screen() ? pf_app_test_screen() : "(null)",
                page ? page : "(null)", name ? name : "(null)");
        g_fail++;
        pf_app_test_set_portrait(0);
        pf_app_test_set_clock(NULL);
        return -1;
    }
    /* No paint. g_L is still the four-slot landscape list. */
    pf_app_test_set_portrait(1);
    page = pf_app_test_text("page");
    if (!page || strcmp(page, "1 of 1") != 0) {
        fprintf(stderr, "FAIL test_wifi_page_follows_target_layout portrait page '%s'\n",
                page ? page : "(null)");
        g_fail++;
    }
    pf_app_test_set_portrait(0);
    pf_app_test_set_clock(NULL);
    if (g_fail == bad) printf("test_wifi_page_follows_target_layout ok\n");
    return 0;
}

static int collect_row_labels(char out[][64], int cap) {
    int i, n, k = 0;
    n = pf_app_test_el_count();
    for (i = 0; i < n; i++) {
        char name[96], text[160];
        int hidden = 1;
        if (pf_app_test_el_name(i, name, sizeof name) != 0) continue;
        if (!strstr(name, ".label")) continue;
        if (strchr(name, '[')) continue;
        if (strncmp(name, "set.", 4) != 0 && strcmp(name, "clockfmt.label") != 0)
            continue;
        if (pf_app_test_el_text(i, &hidden, text, sizeof text) != 1 || hidden)
            continue;
        if (!text[0]) continue;
        if (k >= cap) return -1;
        snprintf(out[k], 64, "%s", text);
        k++;
    }
    return k;
}

static int visible_banned_hour_names(int portrait) {
    return visible_has("30-settings", portrait, "12-hour") ||
           visible_has("30-settings", portrait, "24-hour");
}

static int test_clock_format_rows(void) {
    char rows[12][64];
    int n, i;
    int bad = g_fail;
    pf_app_test_select("30-settings", 0);
    pf_app_test_open_settings_page(1);
    n = collect_row_labels(rows, 12);
    if (n != 4) {
        fprintf(stderr, "FAIL test_clock_format_rows: landscape page 2 count %d\n", n);
        g_fail++;
    } else if (strcmp(rows[0], "About & updates") != 0 ||
               strcmp(rows[1], "Restart or reset") != 0 ||
               strcmp(rows[2], "Time zone") != 0 ||
               strcmp(rows[3], "Clock format") != 0) {
        fprintf(stderr, "FAIL test_clock_format_rows: landscape");
        for (i = 0; i < n; i++) fprintf(stderr, " [%s]", rows[i]);
        fprintf(stderr, "\n");
        g_fail++;
    }
    expect_named("page", "2 of 2", "test_clock_format_rows");
    pf_app_test_open_settings_page(1);
    if (visible_banned_hour_names(0))
        note_fail("test_clock_format_rows", "12-hour/24-hour still on landscape page 2");
    pf_app_test_open_settings_page(0);
    pf_app_test_set_rotation_pref(1);
    pf_app_test_select("30-settings", 1);
    n = collect_row_labels(rows, 12);
    if (n != 9) {
        fprintf(stderr, "FAIL test_clock_format_rows: portrait count %d\n", n);
        g_fail++;
    } else if (strcmp(rows[7], "Time zone") != 0 ||
               strcmp(rows[8], "Clock format") != 0) {
        fprintf(stderr, "FAIL test_clock_format_rows: portrait ends [%s] [%s]\n",
                rows[7], rows[8]);
        g_fail++;
    }
    if (visible_banned_hour_names(1))
        note_fail("test_clock_format_rows", "12-hour/24-hour still on portrait");
    pf_app_test_set_rotation_pref(0);
    pf_app_test_select("30-settings", 0);
    pf_app_test_open_settings_page(0);
    if (g_fail == bad) printf("test_clock_format_rows ok\n");
    return 0;
}

static int time_file_stat(struct stat *st) {
    char path[512];
    const char *dir = pf_config_dir();
    if (!dir || !dir[0] || !st) return -1;
    snprintf(path, sizeof path, "%s/time.txt", dir);
    return stat(path, st);
}

/* pf_config_write renames into place, so a same-byte rewrite in the same
   second still gets a new inode. Whole-second st_mtime misses that. */
static int same_time_file(const struct stat *a, const struct stat *b,
                          const char *body_a, const char *body_b) {
    if (!a || !b || !body_a || !body_b) return 0;
    if (strcmp(body_a, body_b) != 0) return 0;
    if (a->st_ino != b->st_ino) return 0;
    if (a->st_mtim.tv_sec != b->st_mtim.tv_sec ||
        a->st_mtim.tv_nsec != b->st_mtim.tv_nsec)
        return 0;
    if (a->st_ctim.tv_sec != b->st_ctim.tv_sec ||
        a->st_ctim.tv_nsec != b->st_ctim.tv_nsec)
        return 0;
    return 1;
}

static int time_file_body(char *buf, size_t n) {
    size_t got = 0;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    if (pf_config_read("time.txt", buf, n, &got) != 0) return -1;
    if (got < n) buf[got] = 0;
    else buf[n - 1] = 0;
    return 0;
}

static int test_clock_format_taps(void) {
    char before[160], after[160];
    struct stat st0, st1;
    int bad = g_fail;
    char path[512];
    const char *dir = pf_config_dir();

    pf_app_test_set_clock(clk_now);
    g_clk = 200000000000LL;
    pf_app_test_select("30-settings", 0);
    pf_app_test_open_settings_page(1);
    if (write_time_file("Europe/Berlin", "12h") != 0)
        note_fail("test_clock_format_taps", "seed 12h");
    g_clk += 400;
    pf_app_test_click_name("clockfmt[1]");
    if (time_file_body(after, sizeof after) != 0 || !strstr(after, "format=24h")) {
        fprintf(stderr, "FAIL test_clock_format_taps: tap 24hr wrote '%s'\n", after);
        g_fail++;
    }
    if (pf_app_test_option_checked("clockfmt[1]") != 1 ||
        pf_app_test_option_checked("clockfmt[0]") != 0)
        note_fail("test_clock_format_taps", "24hr not the checked option");
    g_clk += 400;
    pf_app_test_click_name("clockfmt[0]");
    if (time_file_body(after, sizeof after) != 0 || !strstr(after, "format=12h")) {
        fprintf(stderr, "FAIL test_clock_format_taps: tap 12hr wrote '%s'\n", after);
        g_fail++;
    }
    if (time_file_body(before, sizeof before) != 0 || time_file_stat(&st0) != 0)
        note_fail("test_clock_format_taps", "stat selected");
    g_clk += 400;
    pf_app_test_click_name("clockfmt[0]");
    if (time_file_body(after, sizeof after) != 0 || time_file_stat(&st1) != 0)
        note_fail("test_clock_format_taps", "re-tap read");
    else if (!same_time_file(&st0, &st1, before, after)) {
        fprintf(stderr, "FAIL test_clock_format_taps: re-tap wrote\n");
        g_fail++;
    }
    if (time_file_stat(&st0) != 0) note_fail("test_clock_format_taps", "label stat");
    g_clk += 400;
    pf_app_test_click_name("clockfmt.label");
    if (time_file_body(after, sizeof after) != 0 || time_file_stat(&st1) != 0)
        note_fail("test_clock_format_taps", "label read");
    else if (!same_time_file(&st0, &st1, before, after)) {
        fprintf(stderr, "FAIL test_clock_format_taps: label tap wrote\n");
        g_fail++;
    }

    if (dir && dir[0]) {
        snprintf(path, sizeof path, "%s/time.txt", dir);
        unlink(path);
    }
    pf_app_test_select("30-settings", 0);
    pf_app_test_open_settings_page(1);
    if (pf_app_test_hidden("clockfmt.label"))
        note_fail("test_clock_format_taps", "missing file hid clockfmt");
    if (pf_app_test_option_checked("clockfmt[0]") != 1 ||
        pf_app_test_option_checked("clockfmt[1]") != 0)
        note_fail("test_clock_format_taps", "missing file did not select 12hr");
    if (time_file_stat(&st0) == 0)
        note_fail("test_clock_format_taps", "missing file already present");
    g_clk += 400;
    pf_app_test_click_name("clockfmt[0]");
    if (time_file_stat(&st0) == 0) {
        fprintf(stderr, "FAIL test_clock_format_taps: missing 12hr tap created file\n");
        g_fail++;
    }
    if (write_time_file("Europe/Berlin", "12h") != 0)
        note_fail("test_clock_format_taps", "restore");
    pf_app_test_open_settings_page(0);
    pf_app_test_set_clock(NULL);
    if (g_fail == bad) printf("test_clock_format_taps ok\n");
    return 0;
}

static int clockfmt_hidden_here(const char *tag) {
    int i, n, seen = 0;
    n = pf_app_test_el_count();
    for (i = 0; i < n; i++) {
        char name[96];
        if (pf_app_test_el_name(i, name, sizeof name) != 0) continue;
        if (strncmp(name, "clockfmt", 8) != 0) continue;
        seen++;
        if (!pf_app_test_hidden(name)) {
            fprintf(stderr, "FAIL %s: %s visible\n", tag, name);
            g_fail++;
        }
    }
    if (seen == 0) note_fail(tag, "no clockfmt elements");
    return seen;
}

static int page1_rows_ok(const char *tag) {
    char rows[12][64];
    int n, i;
    static const char *want[] = {
        "Photo sources", "Wi-Fi", "Slideshow", "Screen & colors", "Rotation"
    };
    n = collect_row_labels(rows, 12);
    if (n != 5) {
        fprintf(stderr, "FAIL %s: landscape page 1 count %d\n", tag, n);
        for (i = 0; i < n && i < 12; i++) fprintf(stderr, " [%s]", rows[i]);
        if (n > 0) fprintf(stderr, "\n");
        g_fail++;
        return -1;
    }
    for (i = 0; i < 5; i++) {
        if (strcmp(rows[i], want[i]) != 0) {
            fprintf(stderr, "FAIL %s: row %d '%s'\n", tag, i, rows[i]);
            g_fail++;
            return -1;
        }
    }
    return 0;
}

/* Screenshot layouts have no page index. Landscape 30 is page 1. */
static int shot_clockfmt_visible(const pf_layout_t *L) {
    int i, vis = 0, n = 0;
    if (!L) return -1;
    for (i = 0; i < L->n; i++) {
        const char *name = pf_str(L->els[i].name);
        if (!name || strncmp(name, "clockfmt", 8) != 0) continue;
        n++;
        if (!pf_shot_hides(L, &L->els[i])) vis++;
    }
    if (n == 0) return -1;
    return vis;
}

static int test_clock_format_page1(void) {
    const pf_layout_t *land = pf_layout_get("30-settings", 0);
    const pf_layout_t *port = pf_layout_get("30-settings", 1);
    int i;
    int bad = g_fail;
    pf_app_test_set_rotation_pref(0);
    pf_app_test_select("30-settings", 0);
    pf_app_test_open_settings_page(0);
    if (clockfmt_hidden_here("test_clock_format_page1 live") < 1)
        note_fail("test_clock_format_page1", "live clockfmt");
    page1_rows_ok("test_clock_format_page1 live");
    pf_app_jump("30-settings");
    if (clockfmt_hidden_here("test_clock_format_page1 pin") < 1)
        note_fail("test_clock_format_page1", "pin clockfmt");
    page1_rows_ok("test_clock_format_page1 pin");
    if (!land || shot_clockfmt_visible(land) != 0)
        note_fail("test_clock_format_page1", "screenshot landscape shows clockfmt");
    if (!port || shot_clockfmt_visible(port) <= 0)
        note_fail("test_clock_format_page1", "screenshot portrait hid clockfmt");
    if (land) {
        for (i = 0; i < land->n; i++) {
            const char *name = pf_str(land->els[i].name);
            if (name && strcmp(name, "set.screen.label") == 0 &&
                pf_shot_hides(land, &land->els[i]))
                note_fail("test_clock_format_page1", "screenshot hid Screen & colors");
        }
    }
    pf_app_test_open_settings_page(0);
    if (g_fail == bad) printf("test_clock_format_page1 ok\n");
    return 0;
}

static int test_clock_format_follows(void) {
    be_prefs_t saved, prefs;
    int have;
    int bad = g_fail;
    const char *am = "10:00 PM \xe2\x80\x93 7:00 AM";
    const char *hm = "22:00 \xe2\x80\x93 07:00";
    have = be_prefs_get(&saved) == BE_OK;
    if (!have)
        note_fail("test_clock_format_follows", "prefs");
    else {
        prefs = saved;
        prefs.sleep_scheduled = 1;
        prefs.sleep_off_min = 22 * 60;
        prefs.sleep_on_min = 7 * 60;
        if (be_prefs_set(&prefs) != BE_OK)
            note_fail("test_clock_format_follows", "prefs set");
    }
    if (write_time_file("Europe/Berlin", "12h") != 0)
        note_fail("test_clock_format_follows", "12h");
    pf_app_test_select("33-settings-screen", 0);
    expect_named("sleep.value", am, "test_clock_format_follows");
    pf_app_test_set_clock(clk_now);
    g_clk = 200000000000LL;
    pf_app_test_select("30-settings", 0);
    pf_app_test_open_settings_page(1);
    g_clk += 400;
    pf_app_test_click_name("clockfmt[1]");
    pf_app_test_select("33-settings-screen", 0);
    expect_named("sleep.value", hm, "test_clock_format_follows");
    if (write_time_file("Europe/Berlin", "12h") != 0)
        note_fail("test_clock_format_follows", "restore time");
    pf_app_test_select("33-settings-screen", 0);
    expect_named("sleep.value", am, "test_clock_format_follows");
    if (have && be_prefs_set(&saved) != BE_OK)
        note_fail("test_clock_format_follows", "prefs restore");
    pf_app_test_open_settings_page(0);
    pf_app_test_set_clock(NULL);
    if (g_fail == bad) printf("test_clock_format_follows ok\n");
    return 0;
}

static void pin_update_unsupported(void) {
    pf_update_status_t st;
    pf_update_service_stop();
    memset(&st, 0, sizeof st);
    st.state = PF_UPD_ST_UNSUPPORTED;
    pf_update_test_status(&st);
}

int test_live_text(void) {
    char cfg[384];
    pin_update_unsupported();
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-livet-XXXXXX") != 0) cfg[0] = 0;
    char photos[384];
    if (pf_tmp_template(photos, sizeof photos, "pf1007-liveu-XXXXXX") != 0) photos[0] = 0;
    be_prefs_t prefs;
    int bad;
    g_fail = 0;
    be_source_test_use_live(0);
    pf_saved_usage_test_hook(1, 2, 200000000ull, 800000000ull, 900000000ull);
    pf_app_test_set_ipv4("");
    if (temp_dir(cfg) != 0 || temp_dir(photos) != 0) {
        note_fail("sweep_layout_examples_offline", "temp dir");
        goto done;
    }
    pf_app_test_launch(cfg, photos, 1, 60, 0);
    bad = g_fail;
    sweep_all("sweep_layout_examples_offline");
    if (g_fail == bad) printf("sweep_layout_examples_offline ok\n");
    test_32_offline();

    script_live_facts(k_presented, k_pinned);
    if (be_source_add_synology("north", "viewer", "example-pass",
                               "share.example.invalid") != BE_OK) {
        note_fail("sweep_layout_examples_online", "add source");
        goto done;
    }
    be_source_script_photos("north", 40);
    be_source_script_full("north", 40, 80);
    if (be_wifi_connect("Example Net", "example-pass-123") != BE_OK) {
        note_fail("sweep_layout_examples_online", "connect");
        goto done;
    }
    pf_app_test_set_ipv4("192.0.2.15");
    if (write_sync_state() != 0) {
        note_fail("sweep_layout_examples_online", "synology.state");
        goto done;
    }
    if (be_prefs_get(&prefs) != BE_OK) {
        note_fail("test_20d_wake_from_prefs", "prefs");
        goto done;
    }
    prefs.sleep_on_min = 390;
    if (be_prefs_set(&prefs) != BE_OK) {
        note_fail("test_20d_wake_from_prefs", "prefs set");
        goto done;
    }
    bad = g_fail;
    sweep_all("sweep_layout_examples_online");
    if (g_fail == bad) printf("sweep_layout_examples_online ok\n");
    test_32_online();
    test_06t();
    test_05m();
    test_06s();
    test_20d();
    test_20d_overlay_wake_24h();
    test_20d_overlay_wake_12h();
    test_20d_overlay_midnight_noon();
    test_20e_overlay_count();
    test_hide_unseen_codes();
    test_reapply_ui();
    test_captions();
    test_settings_values_stay_with_labels();
    test_clock_format_rows();
    test_clock_format_page1();
    test_clock_format_taps();
    test_clock_format_follows();
    test_about_sync_zone();
    test_wifi_page_follows_target_layout();
done:
    pf_saved_usage_test_hook(0, 0, 0, 0, 0);
    pf_app_test_set_ipv4("");
    be_wifi_script_connect(-1);
    be_source_test_use_live(0);
    pf_app_test_restore_wifi_pw();
    if (g_fail) fprintf(stderr, "live text %d failures\n", g_fail);
    else printf("live text ok\n");
    return g_fail ? 1 : 0;
}
