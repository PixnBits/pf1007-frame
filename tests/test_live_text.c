/* Production text_for path. g_pin stays 0, so layout example strings are
   overrides or hidden. The screenshot pin is a different binary. */
#include "app.h"
#include "backend.h"
#include "catalog.h"
#include "config.h"
#include "layout_gen.h"
#include "prescale.h"
#include "screen_names.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "tmp_sweep.h"

static int g_fail;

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

static int version_ok(const char *s) {
    size_t i, n;
    if (!s || !s[0]) return 0;
    if (strcmp(s, "Unknown") == 0) return 1;
    n = strlen(s);
    if (n != 12) return 0;
    for (i = 0; i < n; i++) {
        char c = s[i];
        int hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                  (c >= 'A' && c <= 'F');
        if (!hex) return 0;
    }
    return 1;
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
    expect_named("set.screen.label", "12-hour", "test_settings_values_stay_with_labels");
    expect_named("set.screen.value", "On", "test_settings_values_stay_with_labels");
    expect_named("set.rotation.label", "24-hour", "test_settings_values_stay_with_labels");
    expect_named("set.rotation.value", "", "test_settings_values_stay_with_labels");
    if (write_time_file("Europe/Berlin", "24h") != 0)
        note_fail("test_settings_values_stay_with_labels", "time 24h");
    sweep_value_owners("test_settings_values_stay_with_labels");
    pf_app_test_select("30-settings", 1);
    pf_app_test_open_settings_page(1);
    expect_named("set.screen.value", "", "test_settings_values_stay_with_labels");
    expect_named("set.rotation.value", "On", "test_settings_values_stay_with_labels");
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

int test_live_text(void) {
    char cfg[384];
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
    test_hide_unseen_codes();
    test_reapply_ui();
    test_captions();
    test_settings_values_stay_with_labels();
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
