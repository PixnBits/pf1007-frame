#define _POSIX_C_SOURCE 200809L
#include "backend.h"
#include "store.h"

#include "config.h"

#include <stdio.h>
#include <string.h>

static int g_connected;
static char g_ssid[64];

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

int be_init(const char *dir) {
    pf_store_init(dir);
    load_wifi();
    return 0;
}

be_status_t be_wifi_scan(be_wifi_t *out, int cap, int *n) {
    static const be_wifi_t rows[] = {
        {"Home Wi-Fi", BE_SEC_WPA2, 0, ""},
        {"Home Wi-Fi 5G", BE_SEC_WPA2, 0, ""},
        {"WPA3-Only", BE_SEC_WPA3, 1, "Not supported yet"},
        {"example-open", BE_SEC_OPEN, 0, ""},
        {"example-transition", BE_SEC_WPA2_WPA3, 0, ""},
    };
    int i, total = (int)(sizeof rows / sizeof rows[0]);
    if (n) *n = total;
    if (!out) return BE_OK;
    if (cap < total) total = cap;
    for (i = 0; i < total; i++) out[i] = rows[i];
    if (n) *n = total;
    return BE_OK;
}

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

be_status_t be_source_add_google(const char *code) {
    be_source_t s;
    if (!code || !code[0] || strcmp(code, "empty") == 0 || strcmp(code, "bad") == 0)
        return BE_BAD_INPUT;
    memset(&s, 0, sizeof s);
    snprintf(s.id, sizeof s.id, "%s", code);
    snprintf(s.kind, sizeof s.kind, "google");
    snprintf(s.title, sizeof s.title, "example-album");
    if (pf_store_source_upsert(&s) != 0) return BE_ERR;
    pf_store_secret_put("src", code, code);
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
