#define _POSIX_C_SOURCE 200809L
#include "backend.h"
#include "store.h"

#include "config.h"

#include <stdio.h>
#include <string.h>

static int g_connected;
static char g_ssid[64];

#define BE_SCRIPT_CAP 32

static be_wifi_script_ap_t g_script[BE_SCRIPT_CAP];
static int g_script_n;
static int g_script_dur = 5000;
static int g_random_cap = 1;
static int g_script_error;
static int g_scan_on;
static int g_scan_kind;
static int64_t g_scan_t0;
static int g_scan_starts;
static int g_last_random;
static int g_cache_valid;
static be_wifi_ap_t g_cache[BE_SCRIPT_CAP];
static int g_cache_n;

static int atoi_line(const char *s) {
    int v = 0;
    if (!s) return 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    return v;
}

static void remember_wifi(void) {
    char buf[160];
    int n = snprintf(buf, sizeof buf, "connected=%d\nssid=%s\n", g_connected, g_ssid);
    if (n > 0) pf_config_write("wifi.txt", buf, (size_t)n, 0);
}

static void load_wifi(void) {
    char buf[256];
    char *line;
    char *save = NULL;
    g_connected = 0;
    g_ssid[0] = 0;
    if (pf_config_read("wifi.txt", buf, sizeof buf, NULL) != 0) return;
    line = strtok_r(buf, "\n", &save);
    while (line) {
        if (strncmp(line, "connected=", 10) == 0) g_connected = atoi_line(line + 10);
        else if (strncmp(line, "ssid=", 5) == 0) snprintf(g_ssid, sizeof g_ssid, "%s", line + 5);
        line = strtok_r(NULL, "\n", &save);
    }
}

static void script_defaults(void) {
    static const be_wifi_script_ap_t rows[] = {
        {"Home Wi-Fi", BE_SEC_WPA2, -50, 0, "", 1, 1, 0},
        {"Home Wi-Fi 5G", BE_SEC_WPA2, -60, 0, "", 1, 1, 0},
        {"WPA3-Only", BE_SEC_WPA3, -65, 1, "Not supported yet", 1, 1, 0},
        {"example-open", BE_SEC_OPEN, -80, 0, "", 1, 1, 0},
        {"example-transition", BE_SEC_WPA2_WPA3, -70, 0, "", 1, 1, 0},
    };
    g_script_n = (int)(sizeof rows / sizeof rows[0]);
    memcpy(g_script, rows, sizeof rows);
    g_script_dur = 5000;
    g_random_cap = 1;
    g_script_error = 0;
    g_scan_on = 0;
    g_scan_starts = 0;
    g_last_random = 0;
    g_cache_valid = 0;
    g_cache_n = 0;
}

int be_init(const char *dir) {
    pf_store_init(dir);
    load_wifi();
    script_defaults();
    return 0;
}

static void collect_pass(int kind, be_wifi_ap_t *out, int cap, int *n) {
    int i, got = 0;
    for (i = 0; i < g_script_n; i++) {
        const be_wifi_script_ap_t *a = &g_script[i];
        int seen = (kind == BE_SCAN_ACTIVE) ? a->seen_active : a->seen_passive;
        int j, found = -1;
        if (!seen || a->hidden || !a->ssid[0]) continue;
        for (j = 0; j < got; j++) {
            if (strcmp(out[j].ssid, a->ssid) == 0) { found = j; break; }
        }
        if (found >= 0) {
            if (a->dbm > out[found].dbm) {
                out[found].dbm = a->dbm;
                out[found].sec = a->sec;
                out[found].disabled = a->disabled;
                snprintf(out[found].reason, sizeof out[found].reason, "%s", a->reason);
            }
            continue;
        }
        if (got >= cap) continue;
        memset(&out[got], 0, sizeof out[got]);
        snprintf(out[got].ssid, sizeof out[got].ssid, "%s", a->ssid);
        out[got].sec = a->sec;
        out[got].disabled = a->disabled;
        snprintf(out[got].reason, sizeof out[got].reason, "%s", a->reason);
        out[got].dbm = a->dbm;
        got++;
    }
    if (n) *n = got;
}

be_status_t be_wifi_scan(be_wifi_t *out, int cap, int *n) {
    static const be_wifi_t rows[] = {
        {"Home Wi-Fi", BE_SEC_WPA2, 0, ""},
        {"Home Wi-Fi 5G", BE_SEC_WPA2, 0, ""},
        {"WPA3-Only", BE_SEC_WPA3, 1, "Not supported yet"},
        {"example-open", BE_SEC_OPEN, 0, ""},
        {"example-transition", BE_SEC_WPA2_WPA3, 0, ""},
    };
    int i, total;
    if (g_cache_valid) {
        total = g_cache_n;
        if (n) *n = total;
        if (!out) return BE_OK;
        if (cap < total) total = cap;
        for (i = 0; i < total; i++) {
            memset(&out[i], 0, sizeof out[i]);
            snprintf(out[i].ssid, sizeof out[i].ssid, "%s", g_cache[i].ssid);
            out[i].sec = g_cache[i].sec;
            out[i].disabled = g_cache[i].disabled;
            snprintf(out[i].reason, sizeof out[i].reason, "%s", g_cache[i].reason);
        }
        if (n) *n = total;
        return BE_OK;
    }
    total = (int)(sizeof rows / sizeof rows[0]);
    if (n) *n = total;
    if (!out) return BE_OK;
    if (cap < total) total = cap;
    for (i = 0; i < total; i++) out[i] = rows[i];
    if (n) *n = total;
    return BE_OK;
}

be_status_t be_wifi_caps(be_wifi_caps_t *out) {
    if (out) out->random_mac = g_random_cap;
    return BE_OK;
}

be_status_t be_wifi_scan_start(int kind, int64_t now_ms) {
    g_scan_on = 1;
    g_scan_kind = kind;
    g_scan_t0 = now_ms;
    g_scan_starts++;
    return BE_OK;
}

be_status_t be_wifi_scan_poll(int64_t now_ms, int *done, be_wifi_ap_t *out, int cap, int *n) {
    int got = 0;
    if (done) *done = 0;
    if (n) *n = 0;
    if (!g_scan_on) return BE_OK;
    if (now_ms < g_scan_t0 + (int64_t)g_script_dur) return BE_OK;
    g_scan_on = 0;
    if (done) *done = 1;
    if (g_script_error) return BE_ERR;
    if (g_scan_kind == BE_SCAN_ACTIVE) g_last_random = g_random_cap ? 1 : 0;
    if (out && cap > 0) collect_pass(g_scan_kind, out, cap, &got);
    else collect_pass(g_scan_kind, g_cache, BE_SCRIPT_CAP, &got);
    if (got > BE_SCRIPT_CAP) got = BE_SCRIPT_CAP;
    if (out && cap > 0) {
        g_cache_n = got;
        if (g_cache_n > BE_SCRIPT_CAP) g_cache_n = BE_SCRIPT_CAP;
        memcpy(g_cache, out, (size_t)g_cache_n * sizeof g_cache[0]);
    } else {
        g_cache_n = got;
    }
    g_cache_valid = 1;
    if (n) *n = got;
    return BE_OK;
}

int be_wifi_scan_busy(void) { return g_scan_on; }

int be_wifi_scan_starts(void) { return g_scan_starts; }

int be_wifi_random_mac_used(void) { return g_last_random; }

void be_wifi_script_set(const be_wifi_script_ap_t *aps, int n, int duration_ms, int random_mac) {
    if (n < 0) n = 0;
    if (n > BE_SCRIPT_CAP) n = BE_SCRIPT_CAP;
    memset(g_script, 0, sizeof g_script);
    if (aps && n > 0) memcpy(g_script, aps, (size_t)n * sizeof g_script[0]);
    g_script_n = n;
    g_script_dur = duration_ms < 0 ? 5000 : duration_ms;
    g_random_cap = random_mac ? 1 : 0;
    g_script_error = 0;
    g_scan_on = 0;
    g_scan_starts = 0;
    g_last_random = 0;
    g_cache_valid = 0;
    g_cache_n = 0;
}

void be_wifi_script_set_error(int on) { g_script_error = on ? 1 : 0; }

be_status_t be_wifi_connect(const char *ssid, const char *password) {
    size_t len;
    if (!ssid || !ssid[0] || !password) return BE_BAD_INPUT;
    len = strlen(password);
    if (strcmp(password, "wrong-password") == 0 || len < 8) {
        g_connected = 0;
        g_ssid[0] = 0;
        remember_wifi();
        return BE_WRONG_PASSWORD;
    }
    snprintf(g_ssid, sizeof g_ssid, "%s", ssid);
    g_connected = 1;
    pf_store_secret_put("wifi", ssid, password);
    remember_wifi();
    return BE_OK;
}

be_status_t be_wifi_status(int *connected, char *ssid, size_t n) {
    if (connected) *connected = g_connected;
    if (ssid && n) snprintf(ssid, n, "%s", g_connected ? g_ssid : "");
    return BE_OK;
}

be_status_t be_sources_list(be_source_t *out, int cap, int *n) {
    if (pf_store_sources(out, cap, n) != 0) return BE_ERR;
    return BE_OK;
}

be_status_t be_source_add_synology(const char *qc_id, const char *account,
                                   const char *password, const char *host) {
    be_source_t s;
    if (!qc_id || !qc_id[0]) return BE_BAD_INPUT;
    if (strcmp(qc_id, "unreachable") == 0 || (host && strcmp(host, "unreachable") == 0))
        return BE_UNREACHABLE;
    if (strcmp(qc_id, "selfsigned") == 0) return BE_SELFSIGNED;
    if (password && strcmp(password, "bad-login") == 0) return BE_AUTH;
    if (strcmp(qc_id, "mismatch") == 0) return BE_ERR;
    memset(&s, 0, sizeof s);
    snprintf(s.id, sizeof s.id, "%s", qc_id);
    snprintf(s.kind, sizeof s.kind, "synology");
    snprintf(s.title, sizeof s.title, "%s", qc_id);
    snprintf(s.host, sizeof s.host, "%s", host && host[0] ? host : "example-nas.local");
    if (pf_store_source_upsert(&s) != 0) return BE_ERR;
    if (password && password[0]) pf_store_secret_put("src", qc_id, password);
    (void)account;
    return BE_OK;
}

be_status_t be_source_check(const char *id) {
    if (!id || !id[0]) return BE_BAD_INPUT;
    if (pf_store_source_find(id, NULL) != 0) return BE_NOT_FOUND;
    if (strstr(id, "problem")) return BE_ERR;
    return BE_OK;
}

be_status_t be_source_remove(const char *id, int keep_photos) {
    be_source_t s;
    if (!id || !id[0]) return BE_BAD_INPUT;
    if (pf_store_source_find(id, &s) != 0) return BE_NOT_FOUND;
    pf_store_secret_del("src", id);
    if (keep_photos) {
        s.keep_photos = 1;
        if (pf_store_source_upsert(&s) != 0) return BE_ERR;
        return BE_OK;
    }
    if (pf_store_source_remove(id) != 0) return BE_ERR;
    return BE_OK;
}

be_status_t be_prefs_get(be_prefs_t *prefs) {
    if (!prefs) return BE_BAD_INPUT;
    if (pf_store_prefs_get(prefs) != 0) return BE_ERR;
    return BE_OK;
}

be_status_t be_prefs_set(const be_prefs_t *prefs) {
    if (!prefs) return BE_BAD_INPUT;
    if (pf_store_prefs_set(prefs) != 0) return BE_ERR;
    return BE_OK;
}

be_status_t be_setup_done(void) {
    be_prefs_t p;
    if (pf_store_prefs_get(&p) != 0) return BE_ERR;
    p.setup_done = 1;
    if (pf_store_prefs_set(&p) != 0) return BE_ERR;
    return BE_OK;
}

int be_wifi_fd(void) { return -1; }
void be_wifi_pump(int64_t now_ms) { (void)now_ms; }
int be_wifi_connect_busy(void) { return 0; }
int be_wifi_connect_phase(void) { return -1; }
int be_wifi_connect_take(be_status_t *st) {
    if (st) *st = BE_OK;
    return 0;
}
be_status_t be_wifi_forget(const char *ssid) {
    if (ssid && g_ssid[0] && strcmp(ssid, g_ssid) == 0) {
        g_connected = 0;
        g_ssid[0] = 0;
        remember_wifi();
    }
    return BE_OK;
}
int be_wifi_link_up(void) { return g_connected; }
void be_wifi_cancel(void) {}
int be_wifi_drives_link(void) { return 0; }
int be_wifi_radio_down(void) { return 0; }
uint32_t be_wifi_next_ms(int64_t now_ms) {
    (void)now_ms;
    return UINT32_MAX;
}
