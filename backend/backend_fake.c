#define _POSIX_C_SOURCE 200809L
#include "backend.h"
#ifdef PF_DEV_HOOK
#include "dev_hook.h"
#endif
#ifdef PF_SOURCE_LIVE
#include "source_live.h"
#endif
#include "store.h"
#include "source_photos.h"
#include "share_link.h"
#include "share_secret.h"

#include "config.h"
#include "status.h"
#include "wifi_saved.h"

#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

static void fake_recover(const char *id);

static void source_script_reset(void);

static int g_connected;
static char g_ssid[64];
static int g_connects;
/* -1 is the normal connect path. Any other value is returned once. */
static int g_force_connect = -1;
static be_link_facts_t g_facts = {.photos = -1};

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
    pf_source_photos_set_recover(fake_recover);
    pf_store_init(dir);
    load_wifi();
    script_defaults();
    source_script_reset();
    g_force_connect = -1;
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
#ifdef PF_DEV_HOOK
    if (pf_dev_fault_wifi() == PF_DEV_WIFI_RADIO) return BE_ERR;
#endif
    g_scan_on = 1;
    g_scan_kind = kind;
    g_scan_t0 = now_ms;
    g_scan_starts++;
    return BE_OK;
}

be_status_t be_wifi_scan_poll(int64_t now_ms, int *done, be_wifi_ap_t *out, int cap, int *n) {
    int got = 0;
#ifdef PF_DEV_HOOK
    {
        char ssid[64];
        int sec = 0, hidden = 0, rows = 0;
        if (pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows)) {
            g_scan_on = 0;
            if (done) *done = 1;
            if (n) *n = 0;
            if (rows > 0 && out && cap > 0) {
                memset(&out[0], 0, sizeof out[0]);
                snprintf(out[0].ssid, sizeof out[0].ssid, "%s", ssid);
                out[0].sec = (be_sec_t)sec;
                out[0].hidden = hidden;
                if (!hidden && sec == BE_SEC_WPA2) out[0].dbm = -50;
                if (n) *n = 1;
            }
            return BE_OK;
        }
    }
#endif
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
    g_connects++;
    if (!ssid || !ssid[0] || !password) return BE_BAD_INPUT;
    if (g_force_connect >= 0) {
        be_status_t st = (be_status_t)g_force_connect;
        g_force_connect = -1;
        if (st == BE_OK) {
            snprintf(g_ssid, sizeof g_ssid, "%s", ssid);
            g_connected = 1;
            remember_wifi();
        } else {
            g_connected = 0;
            g_ssid[0] = 0;
            remember_wifi();
        }
        return st;
    }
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
#ifdef PF_DEV_HOOK
    if (pf_dev_fault_wifi() == PF_DEV_WIFI_NO_DHCP) return BE_UNREACHABLE;
#endif
    return BE_OK;
}

be_status_t be_wifi_connect_saved(const char *ssid) {
    g_connects++;
    if (!ssid || !ssid[0]) return BE_BAD_INPUT;
    if (!pf_wifi_conf_has_ssid(ssid)) return BE_NOT_FOUND;
    if (g_force_connect >= 0) {
        be_status_t st = (be_status_t)g_force_connect;
        g_force_connect = -1;
        if (st == BE_OK) {
            snprintf(g_ssid, sizeof g_ssid, "%s", ssid);
            g_connected = 1;
        } else {
            g_connected = 0;
            g_ssid[0] = 0;
        }
        return st;
    }
    snprintf(g_ssid, sizeof g_ssid, "%s", ssid);
    g_connected = 1;
    return BE_OK;
}

be_status_t be_wifi_status(int *connected, char *ssid, size_t n) {
    if (g_connected && g_ssid[0]) {
        if (connected) *connected = 1;
        if (ssid && n) snprintf(ssid, n, "%s", g_ssid);
        return BE_OK;
    }
    if (connected) *connected = 0;
    if (ssid && n) ssid[0] = 0;
    return BE_OK;
}

int be_wifi_joined(const char *ssid) {
    int on = 0;
    char cur[64];
    if (!ssid || !ssid[0]) return 0;
    cur[0] = 0;
    if (be_wifi_status(&on, cur, sizeof cur) == BE_OK && on && strcmp(cur, ssid) == 0)
        return 1;
    return 0;
}

int be_wifi_saved(const char *ssid) {
    return pf_wifi_conf_has_ssid(ssid);
}

int be_wifi_last_mismatch(char *buf, size_t n) {
    if (buf && n) buf[0] = 0;
    return -1;
}

void be_wifi_refresh(void) {}

int be_wifi_test_connects(void) { return g_connects; }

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
    if (pf_store_source_touch_gen(&s) != 0) return BE_ERR;
    if (pf_store_source_upsert(&s) != 0) return BE_ERR;
    if (password && password[0]) pf_store_secret_put("src", qc_id, password);
    (void)account;
    return BE_OK;
}

static int write_new(const char *path, const char *data) {
    size_t n = strlen(data);
    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    if (write(fd, data, n) != (ssize_t)n) {
        close(fd);
        return -1;
    }
    return close(fd) == 0 ? 0 : -1;
}

be_status_t be_source_fetch_store(const char *id, const char *stem) {
    char photo[512];
    char path[768];
    static const char *suf[3] = {".land.jpg", ".port.jpg", ".json"};
    static const char *body[3] = {"land-bytes", "port-bytes", "{\"file\":\"fetched\"}"};
    int i;
    if (!id || !id[0] || !stem || !stem[0]) return BE_BAD_INPUT;
    if (strchr(stem, '/') || strchr(stem, '\\') || strcmp(stem, ".") == 0 || strcmp(stem, "..") == 0)
        return BE_BAD_INPUT;
    if (pf_store_source_find(id, NULL) != 0) return BE_NOT_FOUND;
    if (pf_config_resolve_photo_dir(NULL, photo, sizeof photo) != 0) return BE_ERR;
    for (i = 0; i < 3; i++) {
        char name[160];
        int w = snprintf(name, sizeof name, "%s%s", stem, suf[i]);
        if (w < 0 || (size_t)w >= sizeof name) return BE_ERR;
        if (pf_source_photos_add(photo, id, name) != 0) return BE_ERR;
        pf_source_photos_note_root(id, name);
        w = snprintf(path, sizeof path, "%s/sources/%s/%s", photo, id, name);
        if (w < 0 || (size_t)w >= sizeof path) return BE_ERR;
        if (write_new(path, body[i]) != 0) return BE_ERR;
    }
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
        if (pf_source_photos_keep_source(id) != 0) return BE_ERR;
        s.keep_photos = 1;
        if (pf_store_source_upsert(&s) != 0) return BE_ERR;
        return BE_OK;
    }
    {
        int pr = pf_source_photos_remove(id);
        if (pr == -2) return BE_LIMIT;
        if (pr < 0) return BE_ERR;
        if (pr > 0) return BE_OK;
    }
    if (pf_store_source_remove(id) != 0) return BE_ERR;
    return BE_OK;
}

#define SRC_CAP 32

#ifdef PF_SOURCE_LIVE
static int g_use_live;
#endif

static be_link_result_t g_forced = BE_LINK_NONE;
static int g_src_delay;
static int g_src_wifi = 1;
static int g_check_on;
static int g_check_done;
static int g_logged;
static int64_t g_deadline;
static be_link_result_t g_result = BE_LINK_NONE;
static char g_pend_url[257];
static char g_pend_pw[65];
static char g_pend_id[64];
static char g_pend_host[254];

typedef struct {
    char id[64];
    int used;
    int selfsigned;
    int photos;
    be_sync_t sync;
    int on_frame;
    int total;
} src_meta_t;

static src_meta_t g_meta[SRC_CAP];

static void wipe_mem(void *p, size_t n) {
    volatile unsigned char *v = p;
    while (n--) *v++ = 0;
}

static void source_script_reset(void) {
    g_forced = BE_LINK_NONE;
    g_src_delay = 0;
    g_src_wifi = 1;
    g_check_on = 0;
    g_check_done = 0;
    g_logged = 0;
    g_deadline = 0;
    g_result = BE_LINK_NONE;
    wipe_mem(g_pend_url, sizeof g_pend_url);
    wipe_mem(g_pend_pw, sizeof g_pend_pw);
    g_pend_id[0] = 0;
    g_pend_host[0] = 0;
    memset(g_meta, 0, sizeof g_meta);
    memset(&g_facts, 0, sizeof g_facts);
    g_facts.photos = -1;
}

static int eq_ci(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
    }
    return *a == 0 && *b == 0;
}

static const char *result_name(be_link_result_t r) {
    switch (r) {
    case BE_LINK_OK: return "ok";
    case BE_LINK_NOT_SHARE: return "not_share_link";
    case BE_LINK_UNSUPPORTED: return "unsupported";
    case BE_LINK_BAD_PASSWORD: return "bad_password";
    case BE_LINK_INVALID: return "link_invalid_or_expired";
    case BE_LINK_RELAY: return "relay_unavailable";
    case BE_LINK_CERT: return "cert_invalid";
    case BE_LINK_NO_WIFI: return "no_wifi";
    case BE_LINK_UNREACHABLE: return "unreachable";
    case BE_LINK_SELFSIGNED: return "selfsigned";
    case BE_LINK_CLOCK: return "clock_closed";
    default: return "none";
    }
}

static void log_result(be_link_result_t r, const char *host) {
    if (g_logged) return;
    g_logged = 1;
    fprintf(stderr, "pf1007: source result=%s host=%s\n", result_name(r),
            host && host[0] ? host : "-");
}

static be_link_result_t classify_link(const pf_share_link_t *link, const char *pw) {
    if (!g_src_wifi) return BE_LINK_NO_WIFI;
#ifdef PF_DEV_HOOK
    {
        int link_r = 0;
        if (pf_dev_fault_take_link(&link_r)) return (be_link_result_t)link_r;
    }
#endif
    if (g_forced != BE_LINK_NONE) return g_forced;
    if (pw && strcmp(pw, "bad-password") == 0) return BE_LINK_BAD_PASSWORD;
    if (eq_ci(link->qc_id, "needpw") && (!pw || !pw[0])) return BE_LINK_BAD_PASSWORD;
    if (eq_ci(link->qc_id, "relaydown")) return BE_LINK_RELAY;
    if (eq_ci(link->qc_id, "badcert")) return BE_LINK_CERT;
    if (eq_ci(link->qc_id, "expired")) return BE_LINK_INVALID;
    if (eq_ci(link->qc_id, "offline")) return BE_LINK_UNREACHABLE;
    if (eq_ci(link->qc_id, "selfsign")) return BE_LINK_SELFSIGNED;
    if (eq_ci(link->qc_id, "notphoto")) return BE_LINK_NOT_SHARE;
    return BE_LINK_OK;
}

static src_meta_t *meta_slot(const char *id, int create) {
    int i, free_i = -1;
    if (!id || !id[0]) return NULL;
    for (i = 0; i < SRC_CAP; i++) {
        if (g_meta[i].used && strcmp(g_meta[i].id, id) == 0) return &g_meta[i];
        if (!g_meta[i].used && free_i < 0) free_i = i;
    }
    if (!create || free_i < 0) return NULL;
    memset(&g_meta[free_i], 0, sizeof g_meta[free_i]);
    snprintf(g_meta[free_i].id, sizeof g_meta[free_i].id, "%s", id);
    g_meta[free_i].used = 1;
    g_meta[free_i].sync = BE_SYNC_READY;
    g_meta[free_i].on_frame = -1;
    g_meta[free_i].total = -1;
    return &g_meta[free_i];
}

static void id_file(char *dst, size_t n, const char *id) {
    char safe[64];
    size_t i = 0;
    const char *p = id ? id : "";
    for (; *p && i + 1 < sizeof safe; p++) {
        char c = *p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_';
        safe[i++] = ok ? c : '_';
    }
    safe[i] = 0;
    snprintf(dst, n, "secrets/synology-%s.conf", safe);
}

static int primary_id(char *id, size_t n) {
    char buf[512];
    char *line;
    char *nl;
    pf_share_link_t link;
    size_t len = 0;
    int rc = pf_share_secret_read("secrets/synology.conf", buf, sizeof buf, &len);
    if (rc != 0) return rc;
    line = strstr(buf, "share_url=");
    if (!line) {
        wipe_mem(buf, sizeof buf);
        return -1;
    }
    line += 10;
    nl = strchr(line, '\n');
    if (nl) *nl = 0;
    if (pf_share_link_normalize(line, &link) != PF_LINK_OK) {
        wipe_mem(buf, sizeof buf);
        return -1;
    }
    snprintf(id, n, "%s", link.qc_id);
    wipe_mem(buf, sizeof buf);
    return 0;
}

static void fill_tail(const char *url, char *dst, size_t n) {
    const char *s = url ? url : "";
    size_t len;
    if (strncmp(s, "https://", 8) == 0) s += 8;
    len = strlen(s);
    if (n == 0) return;
    if (len + 1 <= n) {
        snprintf(dst, n, "%s", s);
        return;
    }
    if (n < 4) {
        dst[0] = 0;
        return;
    }
    snprintf(dst, n, "…%s", s + (len - (n - 4)));
}

static void read_link_file(const char *rel, int *has_pw, char *tail, size_t tail_n) {
    char buf[512];
    char *u;
    char *p;
    char *nl;
    size_t len = 0;
    *has_pw = 0;
    if (tail && tail_n) tail[0] = 0;
    if (pf_share_secret_read(rel, buf, sizeof buf, &len) != 0) return;
    u = strstr(buf, "share_url=");
    p = strstr(buf, "\npassword=");
    if (!p) p = strstr(buf, "password=");
    if (u && tail && tail_n) {
        u += 10;
        nl = strchr(u, '\n');
        if (nl) *nl = 0;
        fill_tail(u, tail, tail_n);
    }
    if (p) {
        if (*p == '\n') p++;
        if (strncmp(p, "password=", 9) == 0) p += 9;
        nl = strchr(p, '\n');
        if (nl) *nl = 0;
        *has_pw = p[0] ? 1 : 0;
    }
    wipe_mem(buf, sizeof buf);
}

void be_source_test_use_live(int on) {
#ifdef PF_SOURCE_LIVE
    g_use_live = on ? 1 : 0;
#else
    (void)on;
#endif
}

be_status_t be_source_check_link(const char *url, const char *password) {
#ifdef PF_SOURCE_LIVE
    if (g_use_live) return pf_source_live_check_link(url, password);
#endif
    pf_share_link_t link;
    pf_link_status_t fmt;
    size_t pw_n;
    if (!url) return BE_BAD_INPUT;
    if (!password) password = "";
    pw_n = strlen(password);
    if (pw_n > 64) return BE_BAD_INPUT;
    wipe_mem(g_pend_pw, sizeof g_pend_pw);
    g_check_on = 0;
    g_check_done = 0;
    g_logged = 0;
    g_deadline = 0;
    g_pend_url[0] = 0;
    g_pend_id[0] = 0;
    g_pend_host[0] = 0;
    fmt = pf_share_link_normalize(url, &link);
    if (fmt != PF_LINK_OK) {
        g_result = (fmt == PF_LINK_NOT_SUPPORTED) ? BE_LINK_UNSUPPORTED : BE_LINK_NOT_SHARE;
        g_check_done = 1;
        log_result(g_result, "-");
        return BE_OK;
    }
    g_result = classify_link(&link, password);
    snprintf(g_pend_url, sizeof g_pend_url, "%s", link.url);
    memcpy(g_pend_pw, password, pw_n + 1);
    snprintf(g_pend_id, sizeof g_pend_id, "%s", link.qc_id);
    snprintf(g_pend_host, sizeof g_pend_host, "%s", link.host);
    if (g_src_delay <= 0) {
        g_check_done = 1;
        log_result(g_result, g_pend_host);
    } else {
        g_check_on = 1;
    }
    return BE_OK;
}

int be_source_check_poll(int64_t now_ms, be_link_result_t *result) {
#ifdef PF_SOURCE_LIVE
    if (g_use_live) return pf_source_live_check_poll(now_ms, result);
#endif
    if (!g_check_done) {
        if (!g_check_on) return 0;
        if (g_deadline == 0) g_deadline = now_ms + (int64_t)g_src_delay;
        if (now_ms < g_deadline) return 0;
        g_check_done = 1;
        g_check_on = 0;
        log_result(g_result, g_pend_host);
    }
    if (result) *result = g_result;
    if (g_result != BE_LINK_OK) wipe_mem(g_pend_pw, sizeof g_pend_pw);
    return 1;
}

int be_source_test_pw_clear(void) {
    size_t i;
#ifdef PF_SOURCE_LIVE
    if (g_use_live) return pf_source_live_test_pw_clear();
#endif
    for (i = 0; i < sizeof g_pend_pw; i++) {
        if (g_pend_pw[i]) return 0;
    }
    return 1;
}

void be_source_check_cancel(void) {
#ifdef PF_SOURCE_LIVE
    if (g_use_live) {
        pf_source_live_check_cancel();
        return;
    }
#endif
    g_check_on = 0;
    g_check_done = 0;
    g_result = BE_LINK_NONE;
    g_deadline = 0;
    wipe_mem(g_pend_url, sizeof g_pend_url);
    wipe_mem(g_pend_pw, sizeof g_pend_pw);
    g_pend_id[0] = 0;
    g_pend_host[0] = 0;
}

be_status_t be_source_add(const char *url, const char *password) {
#ifdef PF_SOURCE_LIVE
    if (g_use_live) return pf_source_live_add(url, password);
#endif
    pf_share_link_t link;
    char rel[192];
    char extra[192];
    char pid[64];
    int rc;
    be_source_t row;
    src_meta_t *m;
    if (!url) return BE_ERR;
    if (!password) password = "";
    if (!g_check_done) return BE_ERR;
    if (g_result != BE_LINK_OK) return BE_ERR;
    if (pf_share_link_normalize(url, &link) != PF_LINK_OK) return BE_ERR;
    if (strcmp(link.url, g_pend_url) != 0 || strcmp(password, g_pend_pw) != 0) return BE_ERR;
    rc = primary_id(pid, sizeof pid);
    if (rc == -2) {
        fprintf(stderr, "pf1007: source secret refused\n");
        return BE_ERR;
    }
    (void)pid;
    snprintf(rel, sizeof rel, "secrets/synology.conf");
    if (pf_share_secret_write(rel, link.url, password) != 0) return BE_ERR;
    id_file(extra, sizeof extra, link.qc_id);
    pf_config_remove(extra);
    memset(&row, 0, sizeof row);
    snprintf(row.id, sizeof row.id, "%s", link.qc_id);
    snprintf(row.kind, sizeof row.kind, "synology");
    snprintf(row.title, sizeof row.title, "%s", link.qc_id);
    {
        size_t hn = strlen(link.host);
        if (hn >= sizeof row.host) hn = sizeof row.host - 1;
        memcpy(row.host, link.host, hn);
        row.host[hn] = 0;
    }
    if (pf_store_source_touch_gen(&row) != 0) {
        pf_config_remove(rel);
        return BE_ERR;
    }
    if (pf_store_source_upsert(&row) != 0) {
        pf_config_remove(rel);
        return BE_ERR;
    }
    if (pf_share_cache_write(link.qc_id, "source\n") != 0) return BE_ERR;
    m = meta_slot(link.qc_id, 1);
    if (m) m->selfsigned = 0;
    wipe_mem(g_pend_pw, sizeof g_pend_pw);
    return BE_OK;
}

static int promote_next(void) {
    be_source_t list[32];
    char rel[192];
    char buf[512];
    size_t len = 0;
    int n = 0;
    int rc;
    if (pf_store_sources(list, 32, &n) != 0 || n < 1) return 0;
    id_file(rel, sizeof rel, list[0].id);
    rc = pf_share_secret_read(rel, buf, sizeof buf, &len);
    if (rc == -2) {
        fprintf(stderr, "pf1007: source secret refused\n");
        return -1;
    }
    if (rc != 0) return 0;
    if (pf_config_write("secrets/synology.conf", buf, len, 1) != 0) {
        wipe_mem(buf, sizeof buf);
        return -1;
    }
    wipe_mem(buf, sizeof buf);
    pf_config_remove(rel);
    return 0;
}

static void scrub_source_secrets(const char *id, int *owns_out, int *wiped_out) {
    char pid[64];
    char rel[192];
    int owns = 0;
    int wiped = 0;
    int rc = primary_id(pid, sizeof pid);
    if (rc == -2) {
        fprintf(stderr, "pf1007: source secret refused\n");
        pf_config_remove("secrets/synology.conf");
        wiped = 1;
        rc = -1;
    }
    if (rc == 0 && id && strcmp(pid, id) == 0) {
        owns = 1;
        pf_config_remove("secrets/synology.conf");
    }
    id_file(rel, sizeof rel, id);
    pf_config_remove(rel);
    pf_store_secret_del("src", id);
    if (owns_out) *owns_out = owns;
    if (wiped_out) *wiped_out = wiped;
}

static void clear_meta_id(const char *id) {
    int s;
    for (s = 0; s < SRC_CAP; s++) {
        if (g_meta[s].used && strcmp(g_meta[s].id, id) == 0)
            memset(&g_meta[s], 0, sizeof g_meta[s]);
    }
}

static void cache_mark(const char *id, int keep_photos) {
    char crel[128];
    char safe[64];
    size_t i = 0;
    const char *p = id ? id : "";
    for (; *p && i + 1 < sizeof safe; p++) {
        char c = *p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_';
        safe[i++] = ok ? c : '_';
    }
    safe[i] = 0;
    snprintf(crel, sizeof crel, "cache/%s", safe);
    if (keep_photos) pf_share_cache_write(id, "kept\n");
    else pf_config_remove(crel);
}

static int g_drops;

int be_source_test_drops(void) { return g_drops; }

be_status_t be_source_drop(const char *id, int keep_photos) {
    int owns = 0;
    int wiped = 0;
    int pr;
    g_drops++;
#ifdef PF_SOURCE_LIVE
    if (g_use_live) return pf_source_live_drop(id, keep_photos);
#endif
    if (!id || !id[0]) return BE_BAD_INPUT;
    if (pf_store_source_find(id, NULL) != 0) return BE_NOT_FOUND;
    if (!keep_photos && pf_source_photos_arm_sy_root(id) != 0) return BE_ERR;
    scrub_source_secrets(id, &owns, &wiped);
    if (keep_photos) {
        if (pf_source_photos_keep_source(id) != 0) return BE_ERR;
        if (pf_store_source_remove(id) != 0) return BE_ERR;
        clear_meta_id(id);
        if (owns || wiped) promote_next();
        cache_mark(id, 1);
        return BE_OK;
    }
    pr = pf_source_photos_remove(id);
    cache_mark(id, 0);
    if (pr == 0) {
        if (pf_store_source_remove(id) != 0) return BE_ERR;
        clear_meta_id(id);
        if (owns || wiped) promote_next();
        return BE_OK;
    }
    if (pr == -2) return BE_LIMIT;
    if (pr < 0) return BE_ERR;
    return BE_OK;
}

static void fake_recover(const char *id) {
    if (!id || !id[0]) return;
#ifdef PF_SOURCE_LIVE
    if (g_use_live) {
        pf_source_live_recover(id);
        return;
    }
#endif
    if (pf_store_source_find(id, NULL) == 0) {
        be_source_drop(id, 0);
        return;
    }
    scrub_source_secrets(id, NULL, NULL);
    pf_source_photos_remove(id);
}

be_status_t be_source_status(const char *id, be_source_status_t *out) {
#ifdef PF_SOURCE_LIVE
    if (g_use_live) return pf_source_live_status(id, out);
#endif
    be_source_t row;
    src_meta_t *m;
    char rel[192];
    char pid[64];
    int has_pw = 0;
    be_sync_t sync = BE_SYNC_READY;
    int selfsigned = 0;
    if (!id || !id[0] || !out) return BE_BAD_INPUT;
    memset(out, 0, sizeof *out);
    out->progress_permille = -1;
    if (pf_store_source_find(id, &row) != 0) return BE_NOT_FOUND;
    m = meta_slot(id, 0);
    if (m) {
        sync = m->sync;
        selfsigned = m->selfsigned;
    }
    if (primary_id(pid, sizeof pid) == 0 && strcmp(pid, id) == 0)
        snprintf(rel, sizeof rel, "secrets/synology.conf");
    else
        id_file(rel, sizeof rel, id);
    read_link_file(rel, &has_pw, out->link_tail, sizeof out->link_tail);
    out->sync = sync;
    out->has_password = has_pw;
    snprintf(out->cert, sizeof out->cert, "%s",
             selfsigned ? "Own certificate" : "Valid · name matches");
    if (sync == BE_SYNC_CHECKING) snprintf(out->status_line, sizeof out->status_line, "Checking");
    else if (sync == BE_SYNC_SYNCING) snprintf(out->status_line, sizeof out->status_line, "Syncing");
    else if (sync == BE_SYNC_PROBLEM || sync == BE_SYNC_FULL)
        snprintf(out->status_line, sizeof out->status_line, "Problem");
    else snprintf(out->status_line, sizeof out->status_line, "Ready");
    if (sync == BE_SYNC_CHECKING)
        snprintf(out->subtitle, sizeof out->subtitle, "Synology NAS · checking");
    else if (sync == BE_SYNC_SYNCING)
        snprintf(out->subtitle, sizeof out->subtitle, "Copying photos");
    else if (sync == BE_SYNC_FULL)
        snprintf(out->subtitle, sizeof out->subtitle, "The frame is full");
    else if (sync == BE_SYNC_PROBLEM)
        snprintf(out->subtitle, sizeof out->subtitle, "Problem");
    else {
        int n = m ? m->photos : 0;
        if (n < 0) n = 0;
        snprintf(out->subtitle, sizeof out->subtitle, "Synology NAS · %d photo%s",
                 n, n == 1 ? "" : "s");
    }
    if (m && m->total > 0 && m->on_frame >= 0) {
        pf_status_full_photos_line(m->on_frame, m->total, out->photos_line,
                                   sizeof out->photos_line);
        pf_status_progress_count(m->on_frame, m->total, out->progress_count,
                                 sizeof out->progress_count);
        out->progress_permille = pf_status_progress_permille(m->on_frame, m->total);
    }
    (void)row;
    return BE_OK;
}

void be_source_script_result(be_link_result_t forced) { g_forced = forced; }
void be_source_script_delay(int ms) { g_src_delay = ms < 0 ? 0 : ms; }
void be_source_script_wifi(int up) { g_src_wifi = up ? 1 : 0; }

void be_source_script_sync(const char *id, be_sync_t state) {
    src_meta_t *m = meta_slot(id, 1);
    if (m) m->sync = state;
}

void be_source_script_photos(const char *id, int n) {
    src_meta_t *m = meta_slot(id, 1);
    if (m) m->photos = n < 0 ? 0 : n;
}

static void copy_fact(char *dst, size_t n, const char *src) {
    if (!dst || n == 0) return;
    if (!src) src = "";
    snprintf(dst, n, "%s", src);
}

void be_source_link_facts(be_link_facts_t *out) {
#ifdef PF_SOURCE_LIVE
    if (g_use_live) {
        pf_source_live_link_facts(out);
        return;
    }
#endif
    if (!out) return;
    *out = g_facts;
    if (!out->host[0] && g_pend_host[0])
        snprintf(out->host, sizeof out->host, "%s", g_pend_host);
}

void be_source_script_facts(const char *host, const char *album, int photos,
                            const char *presented, const char *pinned) {
    memset(&g_facts, 0, sizeof g_facts);
    g_facts.photos = photos;
    copy_fact(g_facts.host, sizeof g_facts.host, host);
    copy_fact(g_facts.album, sizeof g_facts.album, album);
    copy_fact(g_facts.presented, sizeof g_facts.presented, presented);
    copy_fact(g_facts.pinned, sizeof g_facts.pinned, pinned);
}

void be_source_script_full(const char *id, int on_frame, int total) {
    src_meta_t *m = meta_slot(id, 1);
    if (!m) return;
    m->on_frame = on_frame;
    m->total = total;
}

void be_wifi_script_connect(int st) { g_force_connect = st; }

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
int be_wifi_mon_fd(void) { return -1; }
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
int be_wifi_link_up(void) {
#ifdef PF_DEV_HOOK
    if (pf_dev_fault_wifi() == PF_DEV_WIFI_DOWN) return 0;
#endif
    return g_connected;
}
void be_wifi_cancel(void) {}
void be_wifi_fake_reset(void) { g_force_connect = -1; }
int be_wifi_drives_link(void) { return 0; }
int be_wifi_radio_down(void) {
#ifdef PF_DEV_HOOK
    if (pf_dev_fault_wifi() == PF_DEV_WIFI_RADIO) return 1;
#endif
    return 0;
}

void be_wifi_wipe_secrets(void) {}
uint32_t be_wifi_next_ms(int64_t now_ms) {
    (void)now_ms;
    return UINT32_MAX;
}
