#define _POSIX_C_SOURCE 200809L
#include "wpa_ctrl.h"

#include "config.h"
#include "network.h"
#include "wifi_saved.h"

#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define PF_WPA_Q 16
#define PF_WPA_CMD 384
#define PF_WPA_AP 32
#define PF_WPA_SAVED 8
#define PF_WPA_REPLY 8192
#define PF_CMD_MS 2000
#define PF_SCAN_MS 15000
#define PF_JOIN_MS 20000
#define PF_RESOLV_MS 20000
#define PF_RETRY_MS 2000
/* reconfigure can associate the previous SSID before the higher-priority
   roam. The grace starts on a COMPLETED STATUS for a different SSID only
   after this attempt has seen CTRL-EVENT-CONNECTED or CTRL-EVENT-DISCONNECTED.
   A STATUS that still names the previous network, before either event, does
   not start it. A match inside the grace is the join. A mismatch that is
   still the latest STATUS when the grace ends is BE_OTHER_NETWORK.
   The CONNECTED event itself does not fail the attempt. */
#define PF_OTHER_GRACE_MS 4000
/* A stale 4-way line is followed at once by TEMP-DISABLED. Hold the failure
   so that pair can be dropped together. */
#define PF_STALE_HS_MS 2000

struct pf_wpa {
    int fd;
    int mon_fd;
    char ctrl[108];
    char run[108];
    char resolv[108];
    char client[108];
    char client_mon[108];
    int seq;
    int attached;
    int mon_waiting;
    int64_t mon_sent_at;
    int cap_known;
    int cap_sae;
    int radio_down;
    int64_t retry_at;

    char q[PF_WPA_Q][PF_WPA_CMD];
    int qh, qn;
    int waiting;
    int64_t sent_at;
    char inflight[PF_WPA_CMD];

    int scan_on;
    int scan_done;
    int scan_starts;
    int fell_back;
    be_status_t scan_st;
    int64_t scan_deadline;
    be_wifi_ap_t aps[PF_WPA_AP];
    char ap_flags[PF_WPA_AP][160];
    int nap;
    int cache_valid;

    int conn_on;
    int conn_phase;
    int conn_ready;
    int saw_completed;
    be_status_t conn_result;
    char conn_ssid[64];
    int conn_ssid_len;
    char conn_psk[68];
    int conn_open;
    /* 1: this attempt reuses the stored block. Do not replace psk or key_mgmt. */
    int conn_keep;
    int64_t phase_deadline;
    /* Armed on a COMPLETED STATUS whose SSID is not the request, and only
       after this attempt has seen CONNECTED or DISCONNECTED. 0 means that
       has not happened. Cleared when the request matches. */
    int64_t other_deadline;
    /* One extra STATUS after that first post-event mismatch. Further polls
       wait for another CONNECTED or for the grace to end. */
    int other_polled;
    char other_ssid[64];
    int other_len;
    /* CONNECTED was seen for this attempt. A DISCONNECTED STATUS requeues
       only after that, so a held join with no association keeps the 20 s timer. */
    int conn_saw_connected;
    /* CONNECTED or DISCONNECTED was seen during this attempt. A STATUS that
       still names the previous SSID does not start the grace before this. */
    int conn_attempt_event;
    /* Set when an attempt ends BE_WRONG_PASSWORD. Cleared on CONNECTED and
       on success. A later 4-way may still be the old network retrying. */
    int stale_wrong;
    int hs_pending;
    int64_t hs_deadline;
    int resolv_existed;
    time_t resolv_mtime;
    long resolv_nsec;
    off_t resolv_size;
    unsigned resolv_hash;

    int link_up;
    char link_ssid[64];
    int net_announced;
    int sta_completed;
    char sta_ssid[64];
    /* Bytes of wifi.conf from before this attempt. A failed join puts them back. */
    char snap[4096];
    size_t snap_len;
    int snap_have;
    int snap_ok;
    int revert;
};

static void revert_join(pf_wpa_t *w);

static const char *env_or(const char *key, const char *def) {
    const char *e = getenv(key);
    if (e && e[0]) return e;
    return def;
}

static void copy_path(char *dst, size_t n, const char *src) {
    if (!src) src = "";
    snprintf(dst, n, "%s", src);
}

pf_wpa_t *pf_wpa_new(void) {
    pf_wpa_t *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    w->fd = -1;
    w->mon_fd = -1;
    w->radio_down = 1;
    w->conn_phase = -1;
    pf_wpa_set_paths(w, NULL, NULL, NULL);
    return w;
}

#ifdef PF_TEST
static int g_set_wipes;
static int g_applies;
#endif

static void wipe_bytes(void *p, size_t n) {
    if (p && n) mbedtls_platform_zeroize(p, n);
}

/* Signal handlers may call this. No malloc, locks, stdio, or mbedtls. */
static void volatile_wipe(void *p, size_t n) {
    volatile unsigned char *b = (volatile unsigned char *)p;
    size_t i;
    if (!b) return;
    for (i = 0; i < n; i++) b[i] = 0;
}

void pf_wpa_wipe_secrets(pf_wpa_t *w) {
    int i;
    if (!w) return;
    volatile_wipe(w->conn_psk, sizeof w->conn_psk);
    volatile_wipe(w->inflight, sizeof w->inflight);
    volatile_wipe(w->snap, sizeof w->snap);
    for (i = 0; i < PF_WPA_Q; i++)
        volatile_wipe(w->q[i], sizeof w->q[i]);
}

static void clear_secret(pf_wpa_t *w) {
    wipe_bytes(w->conn_psk, sizeof w->conn_psk);
    wipe_bytes(w->inflight, sizeof w->inflight);
}

static void clear_hs(pf_wpa_t *w) {
    w->hs_pending = 0;
    w->hs_deadline = 0;
}

static void drop_socket(pf_wpa_t *w, int64_t now) {
    if (w->fd >= 0) close(w->fd);
    if (w->mon_fd >= 0) close(w->mon_fd);
    w->fd = -1;
    w->mon_fd = -1;
    if (w->client[0]) unlink(w->client);
    if (w->client_mon[0]) unlink(w->client_mon);
    w->client[0] = 0;
    w->client_mon[0] = 0;
    w->attached = 0;
    w->mon_waiting = 0;
    w->cap_known = 0;
    w->cap_sae = 0;
    w->waiting = 0;
    w->qn = 0;
    w->qh = 0;
    w->link_up = 0;
    w->radio_down = 1;
    w->retry_at = now + PF_RETRY_MS;
    if (w->conn_on) revert_join(w);
    clear_secret(w);
    if (w->conn_on) {
        w->conn_on = 0;
        w->conn_phase = -1;
        w->conn_result = BE_ERR;
        w->conn_ready = 1;
        w->saw_completed = 0;
        w->other_deadline = 0;
        w->other_polled = 0;
        w->conn_saw_connected = 0;
        w->conn_attempt_event = 0;
    }
    clear_hs(w);
}

void pf_wpa_free(pf_wpa_t *w) {
    if (!w) return;
    if (w->fd >= 0) close(w->fd);
    if (w->mon_fd >= 0) close(w->mon_fd);
    if (w->client[0]) unlink(w->client);
    if (w->client_mon[0]) unlink(w->client_mon);
    clear_secret(w);
    free(w);
}

void pf_wpa_set_paths(pf_wpa_t *w, const char *ctrl, const char *run, const char *resolv) {
    if (!w) return;
    copy_path(w->ctrl, sizeof w->ctrl, ctrl ? ctrl : env_or("PF_WPA_CTRL", "/run/wpa_supplicant/wlan0"));
    copy_path(w->run, sizeof w->run, run ? run : env_or("PF_RUN_DIR", "/run/pf1007"));
    copy_path(w->resolv, sizeof w->resolv, resolv ? resolv : env_or("PF_RESOLV_CONF", "/etc/resolv.conf"));
}

int pf_wpa_fd(const pf_wpa_t *w) { return w ? w->fd : -1; }
int pf_wpa_mon_fd(const pf_wpa_t *w) { return w ? w->mon_fd : -1; }
int pf_wpa_scan_busy(const pf_wpa_t *w) { return w && w->scan_on; }
int pf_wpa_scan_starts(const pf_wpa_t *w) { return w ? w->scan_starts : 0; }
int pf_wpa_connect_busy(const pf_wpa_t *w) { return w && w->conn_on; }
int pf_wpa_connect_phase(const pf_wpa_t *w) { return w ? w->conn_phase : -1; }
int pf_wpa_link_up(const pf_wpa_t *w) { return w && w->link_up; }
int pf_wpa_radio_down(const pf_wpa_t *w) { return !w || w->radio_down; }
const char *pf_wpa_client_path(const pf_wpa_t *w) { return w ? w->client : ""; }

static uint32_t delta_ms(int64_t when, int64_t now) {
    if (when <= now) return 0;
    if (when - now > (int64_t)UINT32_MAX) return UINT32_MAX;
    return (uint32_t)(when - now);
}

static uint32_t sooner(uint32_t w, int64_t when, int64_t now) {
    uint32_t d;
    if (when <= 0) return w;
    d = delta_ms(when, now);
    if (d < w) return d;
    return w;
}

uint32_t pf_wpa_next_ms(const pf_wpa_t *w, int64_t now) {
    uint32_t ms = UINT32_MAX;
    if (!w) return ms;
    if (w->radio_down) ms = sooner(ms, w->retry_at, now);
    if (w->waiting) ms = sooner(ms, w->sent_at + PF_CMD_MS, now);
    if (w->mon_waiting) ms = sooner(ms, w->mon_sent_at + PF_CMD_MS, now);
    if (w->scan_on) ms = sooner(ms, w->scan_deadline, now);
    if (w->conn_on) ms = sooner(ms, w->phase_deadline, now);
    if (w->conn_on && w->conn_phase == 0) ms = sooner(ms, w->other_deadline, now);
    if (w->hs_pending) ms = sooner(ms, w->hs_deadline, now);
    return ms;
}

static int q_push(pf_wpa_t *w, const char *cmd) {
    int at;
    if (!cmd || !cmd[0]) return -1;
    if (strncmp(cmd, "SAVE_CONFIG", 11) == 0) {
        fprintf(stderr, "pf1007: refused SAVE_CONFIG\n");
        return -1;
    }
    if (w->qn >= PF_WPA_Q) return -1;
    at = (w->qh + w->qn) % PF_WPA_Q;
    snprintf(w->q[at], PF_WPA_CMD, "%s", cmd);
    w->qn++;
    return 0;
}

/* Command text with the psk argument replaced. Reply class is OK, FAIL, or value. */
static void redact_cmd(char *dst, size_t n, const char *cmd) {
    const char *p;
    size_t keep;
    if (!dst || n == 0) return;
    dst[0] = 0;
    if (!cmd) return;
    p = strstr(cmd, " sae_password ");
    if (p) {
        keep = (size_t)(p - cmd) + strlen(" sae_password ");
    } else {
        p = strstr(cmd, " psk ");
        if (!p) {
            snprintf(dst, n, "%s", cmd);
            return;
        }
        keep = (size_t)(p - cmd) + 5;
    }
    if (keep >= n) keep = n - 1;
    memcpy(dst, cmd, keep);
    dst[keep] = 0;
    snprintf(dst + keep, n - keep, "<redacted>");
}

static void log_cmd(const char *cmd) {
    char line[PF_WPA_CMD];
    redact_cmd(line, sizeof line, cmd);
    fprintf(stderr, "pf1007: wpa %s\n", line);
    memset(line, 0, sizeof line);
}

static void log_reply(const char *msg) {
    const char *kind = "value";
    if (msg && strncmp(msg, "OK", 2) == 0) kind = "OK";
    else if (msg && strncmp(msg, "FAIL", 4) == 0) kind = "FAIL";
    fprintf(stderr, "pf1007: wpa %s\n", kind);
}

static int ensure_client_dir(pf_wpa_t *w) {
    char path[160];
    struct stat st;
    int fd;
    if (stat(w->run, &st) != 0) return -1;
    snprintf(path, sizeof path, "%s/wpa", w->run);
    if (mkdir(path, 0750) != 0 && errno != EEXIST) return -1;
    fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    if (fstat(fd, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != (uid_t)geteuid()) {
        close(fd);
        return -1;
    }
    if (fchmod(fd, 0750) != 0) {
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

/* The one pathname bind. Command and event sockets both use it. */
static int bind_client(int fd, const struct sockaddr_un *local) {
    return bind(fd, (const struct sockaddr *)local, sizeof *local);
}

static int open_dgram(pf_wpa_t *w, int *out_fd, char *path, size_t path_n) {
    struct sockaddr_un local, remote;
    char tmp[180];
    int fd, nw;
    fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    memset(&local, 0, sizeof local);
    local.sun_family = AF_UNIX;
    nw = snprintf(tmp, sizeof tmp, "%s/wpa/%ld-%d", w->run, (long)getpid(), w->seq++);
    if (nw < 1 || nw >= (int)sizeof local.sun_path || (size_t)nw >= path_n) {
        close(fd);
        return -1;
    }
    memcpy(path, tmp, (size_t)nw + 1);
    memcpy(local.sun_path, tmp, (size_t)nw + 1);
    unlink(path);
    if (bind_client(fd, &local) != 0) {
        close(fd);
        path[0] = 0;
        return -1;
    }
    memset(&remote, 0, sizeof remote);
    remote.sun_family = AF_UNIX;
    snprintf(remote.sun_path, sizeof remote.sun_path, "%s", w->ctrl);
    if (connect(fd, (struct sockaddr *)&remote, sizeof remote) != 0) {
        close(fd);
        unlink(path);
        path[0] = 0;
        return -1;
    }
    *out_fd = fd;
    return 0;
}

static void send_attach(pf_wpa_t *w, int64_t now) {
    ssize_t n;
    if (w->mon_fd < 0 || w->attached || w->mon_waiting) return;
    log_cmd("ATTACH");
    n = send(w->mon_fd, "ATTACH", 6, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return;
        drop_socket(w, now);
        return;
    }
    w->mon_waiting = 1;
    w->mon_sent_at = now;
}

static int try_open(pf_wpa_t *w, int64_t now) {
    if (w->fd >= 0 && w->mon_fd >= 0) return 0;
    if (ensure_client_dir(w) != 0) {
        w->radio_down = 1;
        w->retry_at = now + PF_RETRY_MS;
        return -1;
    }
    if (w->fd < 0 && open_dgram(w, &w->fd, w->client, sizeof w->client) != 0) {
        w->radio_down = 1;
        w->retry_at = now + PF_RETRY_MS;
        return -1;
    }
    if (w->mon_fd < 0 && open_dgram(w, &w->mon_fd, w->client_mon, sizeof w->client_mon) != 0) {
        drop_socket(w, now);
        return -1;
    }
    w->radio_down = 0;
    w->attached = 0;
    w->mon_waiting = 0;
    send_attach(w, now);
    return 0;
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void to_hex(char *dst, const unsigned char *s, int n) {
    static const char *h = "0123456789abcdef";
    int i;
    for (i = 0; i < n; i++) {
        dst[i * 2] = h[s[i] >> 4];
        dst[i * 2 + 1] = h[s[i] & 15];
    }
    dst[n * 2] = 0;
}

/* Even-length hex. out_len is octets. Rejects odd length and non-hex. */
static int from_hex(const char *hex, unsigned char *out, int cap, int *out_len) {
    size_t n, i;
    if (!hex || !out || cap < 0) return -1;
    n = strlen(hex);
    if (n == 0 || (n & 1) || (int)(n / 2) > cap) return -1;
    for (i = 0; i < n; i += 2) {
        int a = hexval((unsigned char)hex[i]);
        int b = hexval((unsigned char)hex[i + 1]);
        if (a < 0 || b < 0) return -1;
        out[i / 2] = (unsigned char)((a << 4) | b);
    }
    if (out_len) *out_len = (int)(n / 2);
    return 0;
}

static void classify(const char *flags, pf_wpa_bss_t *b) {
    int sae = flags && strstr(flags, "SAE");
    int psk = flags && strstr(flags, "PSK");
    int eap = flags && (strstr(flags, "EAP") || strstr(flags, "IEEE8021X"));
    int wep = flags && strstr(flags, "WEP");
    b->disabled = 0;
    b->reason[0] = 0;
    if (sae && !psk) {
        b->sec = BE_SEC_WPA3;
        b->disabled = 1;
        snprintf(b->reason, sizeof b->reason, "Not supported yet");
        return;
    }
    if (sae && psk) {
        b->sec = BE_SEC_WPA2_WPA3;
        return;
    }
    if ((eap || wep) && !psk) {
        b->sec = BE_SEC_WPA2;
        b->disabled = 1;
        snprintf(b->reason, sizeof b->reason, "Not supported");
        return;
    }
    if (psk) {
        b->sec = BE_SEC_WPA2;
        return;
    }
    b->sec = BE_SEC_OPEN;
}

int pf_wpa_parse_bss_line(const char *line, pf_wpa_bss_t *out) {
    const char *f[5];
    int fl[5];
    int field = 0;
    const char *s;
    int i;
    unsigned char raw[33];
    int nraw;
    if (!line || !out) return -1;
    if (strncmp(line, "bssid", 5) == 0) return -1;
    memset(out, 0, sizeof *out);
    f[0] = line;
    for (s = line; *s && field < 4; s++) {
        if (*s == '\t') {
            fl[field] = (int)(s - f[field]);
            field++;
            f[field] = s + 1;
        }
    }
    if (field < 4) return -1;
    fl[4] = (int)strlen(f[4]);
    while (fl[4] > 0 && (f[4][fl[4] - 1] == '\r')) fl[4]--;
    if (fl[0] <= 0 || fl[0] >= (int)sizeof out->bssid) return -1;
    memcpy(out->bssid, f[0], (size_t)fl[0]);
    out->bssid[fl[0]] = 0;
    out->freq = atoi(f[1]);
    out->dbm = atoi(f[2]);
    if (fl[3] >= (int)sizeof out->flags) fl[3] = (int)sizeof out->flags - 1;
    memcpy(out->flags, f[3], (size_t)fl[3]);
    out->flags[fl[3]] = 0;
    nraw = 0;
    s = f[4];
    for (i = 0; i < fl[4];) {
        unsigned char c;
        if (s[i] != '\\') {
            c = (unsigned char)s[i++];
        } else {
            i++;
            if (i >= fl[4]) break;
            if (s[i] == '\\' || s[i] == '"') c = (unsigned char)s[i++];
            else if (s[i] == 'n') { c = '\n'; i++; }
            else if (s[i] == 'r') { c = '\r'; i++; }
            else if (s[i] == 't') { c = '\t'; i++; }
            else if (s[i] == 'e') { c = 033; i++; }
            else if (s[i] == 'x' && i + 2 < fl[4]) {
                int a = hexval(s[i + 1]);
                int b = hexval(s[i + 2]);
                if (a < 0 || b < 0) return -1;
                c = (unsigned char)((a << 4) | b);
                i += 3;
            } else {
                c = (unsigned char)s[i++];
            }
        }
        if (nraw >= 32) return -1;
        raw[nraw++] = c;
    }
    out->ssid_len = nraw;
    if (nraw == 0) out->hidden = 1;
    memcpy(out->ssid, raw, (size_t)nraw);
    classify(out->flags, out);
    return 0;
}

static void bss_to_ap(const pf_wpa_bss_t *b, be_wifi_ap_t *a) {
    int i, n;
    memset(a, 0, sizeof *a);
    n = b->ssid_len;
    if (n > 63) n = 63;
    for (i = 0; i < n; i++) {
        if (b->ssid[i] == 0) break;
        a->ssid[i] = (char)b->ssid[i];
    }
    a->ssid[i] = 0;
    a->sec = b->sec;
    a->disabled = b->disabled;
    a->dbm = b->dbm;
    a->hidden = b->hidden;
    snprintf(a->reason, sizeof a->reason, "%s", b->reason);
}

static void finish_scan(pf_wpa_t *w, be_status_t st) {
    w->scan_on = 0;
    w->scan_done = 1;
    w->scan_st = st;
    if (st == BE_OK) w->cache_valid = 1;
    else w->nap = 0;
}

static int same_ssid(const be_wifi_ap_t *a, const pf_wpa_bss_t *b) {
    size_t n = strlen(a->ssid);
    if ((int)n != b->ssid_len) return 0;
    return memcmp(a->ssid, b->ssid, n) == 0;
}

/* PSK-SHA256 and SAE are kept from any BSS of this SSID, not only the loudest. */
static int flag_score(const char *flags) {
    int n = 0;
    if (flags && strstr(flags, "PSK-SHA256")) n++;
    if (flags && strstr(flags, "SAE")) n++;
    return n;
}

static void add_bss(pf_wpa_t *w, const pf_wpa_bss_t *b) {
    int i;
    if (b->hidden || b->ssid_len <= 0) return;
    for (i = 0; i < w->nap; i++) {
        int louder;
        int neu;
        int old;
        if (!same_ssid(&w->aps[i], b)) continue;
        louder = b->dbm > w->aps[i].dbm;
        neu = flag_score(b->flags);
        old = flag_score(w->ap_flags[i]);
        if (louder) bss_to_ap(b, &w->aps[i]);
        if (neu > old || (neu == old && louder))
            snprintf(w->ap_flags[i], sizeof w->ap_flags[i], "%s", b->flags);
        return;
    }
    if (w->nap >= PF_WPA_AP) return;
    bss_to_ap(b, &w->aps[w->nap]);
    snprintf(w->ap_flags[w->nap], sizeof w->ap_flags[w->nap], "%s", b->flags);
    w->nap++;
}

static void parse_results(pf_wpa_t *w, const char *msg) {
    char line[512];
    const char *p = msg ? msg : "";
    w->nap = 0;
    while (*p) {
        int n = 0;
        pf_wpa_bss_t b;
        while (*p && *p != '\n' && n < (int)sizeof line - 1) line[n++] = *p++;
        line[n] = 0;
        if (*p == '\n') p++;
        if (pf_wpa_parse_bss_line(line, &b) != 0) continue;
        add_bss(w, &b);
    }
    finish_scan(w, BE_OK);
}

typedef struct {
    char ssid_hex[68];
    char key_mgmt[16];
    char psk[68];
    int open;
    /* 1 when this block is the last successful join. At most one. */
    int chosen;
} saved_net_t;

static int load_saved(saved_net_t *nets, int cap) {
    char buf[4096];
    char *save = NULL;
    char *line;
    int n = 0;
    saved_net_t cur;
    int in = 0;
    int ch_lines = 0;
    size_t len = 0;
    if (pf_config_read("secrets/wifi.conf", buf, sizeof buf, &len) != 0) return 0;
    if (len + 1 < sizeof buf) buf[len] = 0;
    memset(&cur, 0, sizeof cur);
    line = strtok_r(buf, "\n", &save);
    while (line) {
        if (strcmp(line, "network") == 0) {
            if (in && cur.ssid_hex[0] && n < cap) nets[n++] = cur;
            wipe_bytes(&cur, sizeof cur);
            in = 1;
            ch_lines = 0;
        } else if (in && strncmp(line, "ssid_hex=", 9) == 0) {
            snprintf(cur.ssid_hex, sizeof cur.ssid_hex, "%s", line + 9);
        } else if (in && strncmp(line, "key_mgmt=", 9) == 0) {
            snprintf(cur.key_mgmt, sizeof cur.key_mgmt, "%s", line + 9);
            cur.open = strcmp(line + 9, "NONE") == 0;
        } else if (in && strncmp(line, "psk=", 4) == 0) {
            snprintf(cur.psk, sizeof cur.psk, "%s", line + 4);
        } else if (in && strncmp(line, "chosen=", 7) == 0) {
            /* Exactly one "chosen=1". A second line or any other value is dropped
               so a rewrite does not emit it. */
            ch_lines++;
            if (ch_lines == 1 && strcmp(line + 7, "1") == 0) cur.chosen = 1;
            else cur.chosen = 0;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    if (in && cur.ssid_hex[0] && n < cap) nets[n++] = cur;
    wipe_bytes(&cur, sizeof cur);
    wipe_bytes(buf, sizeof buf);
    return n;
}

static int store_saved(saved_net_t *nets, int n) {
    char buf[4096];
    int o = 0;
    int i;
    int rc;
    o = snprintf(buf, sizeof buf, "v=1\n");
    if (o < 0) {
        wipe_bytes(buf, sizeof buf);
        return -1;
    }
    for (i = 0; i < n; i++) {
        int k = snprintf(buf + o, sizeof buf - (size_t)o,
                         "network\nssid_hex=%s\nkey_mgmt=%s\n%s%s%s%s",
                         nets[i].ssid_hex,
                         nets[i].open ? "NONE" : "WPA-PSK",
                         nets[i].open ? "" : "psk=",
                         nets[i].open ? "" : nets[i].psk,
                         nets[i].open ? "" : "\n",
                         nets[i].chosen ? "chosen=1\n" : "");
        if (k < 0 || o + k >= (int)sizeof buf) {
            wipe_bytes(buf, sizeof buf);
            return -1;
        }
        o += k;
    }
    rc = pf_config_write("secrets/wifi.conf", buf, (size_t)o, 1);
    wipe_bytes(buf, sizeof buf);
    return rc;
}

/* One line, ssid_hex=<lowercase hex of 1..32 bytes>, or empty.
   NULL, empty, or a longer name writes no line. Empty is no marker, so the
   watcher reconfigures. That includes forget of the network that is up.
   The buffer is only that line. The PSK is not read. */
static int touch_reapply(pf_wpa_t *w, const char *ssid) {
    char path[160];
    char line[80];
    int fd = -1;
    int rc = -1;
    struct stat st;
    size_t blen = 0;

    memset(line, 0, sizeof line);
    snprintf(path, sizeof path, "%s/wpa-reapply", w->run);
    fd = open(path, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0644);
    if (fd < 0) goto done;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) goto done;
    if (ssid && ssid[0]) {
        size_t nlen = strnlen(ssid, 33);
        if (nlen >= 1 && nlen <= 32) {
            static const char hexd[] = "0123456789abcdef";
            size_t i;
            memcpy(line, "ssid_hex=", 9);
            for (i = 0; i < nlen; i++) {
                unsigned char c = (unsigned char)ssid[i];
                line[9 + i * 2] = hexd[c >> 4];
                line[9 + i * 2 + 1] = hexd[c & 15];
            }
            line[9 + nlen * 2] = '\n';
            blen = 9 + nlen * 2 + 1;
        }
    }
    if (blen > 0) {
        size_t off = 0;
        while (off < blen) {
            ssize_t wr = write(fd, line + off, blen - off);
            if (wr < 0) {
                if (errno == EINTR) continue;
                goto done;
            }
            if (wr == 0) goto done;
            off += (size_t)wr;
        }
    }
    if (futimens(fd, NULL) != 0) goto done;
    rc = 0;
done:
    if (fd >= 0 && close(fd) != 0) rc = -1;
    wipe_bytes(line, sizeof line);
    return rc;
}

static void note_link(pf_wpa_t *w) {
    if (w->link_up) return;
    w->link_up = 1;
    snprintf(w->link_ssid, sizeof w->link_ssid, "%s", w->conn_ssid[0] ? w->conn_ssid : w->link_ssid);
    if (!w->net_announced) {
        pf_network_up();
        w->net_announced = 1;
    }
}

/* Defined below, after PBKDF2. The joined network and every other block share it. */
static int fill_psk_hex(char *dst, size_t dst_n,
                        const unsigned char *ssid, size_t ssid_len,
                        const char *material);
static int normalize_saved(saved_net_t *net);

/* 1 when the fixed 64-byte fields differ. Always reads all 64 bytes.
   The bytes stay where they are: no copy, nothing new to wipe. */
static int psk64_differs(const char *a, const char *b) {
    const volatile unsigned char *x = (const volatile unsigned char *)a;
    const volatile unsigned char *y = (const volatile unsigned char *)b;
    volatile unsigned char diff = 0;
    int i;
    for (i = 0; i < 64; i++)
        diff = (unsigned char)(diff | (x[i] ^ y[i]));
    return diff != 0;
}

static int write_current(pf_wpa_t *w, int *key_changed, int *chosen_changed) {
    saved_net_t nets[PF_WPA_SAVED];
    int n, i, found = -1, existed;
    char hex[68];
    char live[68];
    int rc = -1;
    int prev_chosen_n = 0;
    int prev_chosen = -1;
    if (key_changed) *key_changed = 0;
    if (chosen_changed) *chosen_changed = 1;
    memset(nets, 0, sizeof nets);
    memset(live, 0, sizeof live);
    n = load_saved(nets, PF_WPA_SAVED);
    to_hex(hex, (const unsigned char *)w->conn_ssid, w->conn_ssid_len);
    for (i = 0; i < n; i++) {
        if (nets[i].chosen) {
            prev_chosen_n++;
            prev_chosen = i;
        }
        if (strcmp(nets[i].ssid_hex, hex) == 0) found = i;
    }
    existed = found >= 0;
    if (w->conn_keep) {
        /* Reuse the stored block. A missing SSID must not create one.
           Normalizing a stored passphrase to hex is not a key change. */
        if (found < 0) goto out;
        if (normalize_saved(&nets[found]) != 0) goto out;
    } else {
        if (found < 0) {
            if (n >= PF_WPA_SAVED) goto out;
            found = n++;
            memset(&nets[found], 0, sizeof nets[found]);
        }
        snprintf(nets[found].ssid_hex, sizeof nets[found].ssid_hex, "%s", hex);
        /* 64 hex digits. A hex entry is copied unchanged. live stays zero when open. */
        if (!w->conn_open &&
            fill_psk_hex(live, sizeof live,
                         (const unsigned char *)w->conn_ssid, (size_t)w->conn_ssid_len,
                         w->conn_psk) != 0) {
            goto out;
        }
        /* An existing entry's key_mgmt or psk. New entries are not a key change.
           The psk walk always runs all 64 bytes, including when key_mgmt differs. */
        if (existed) {
            const char *km = w->conn_open ? "NONE" : "WPA-PSK";
            int changed = strcmp(nets[found].key_mgmt, km) != 0;
            if (psk64_differs(nets[found].psk, live)) changed = 1;
            if (key_changed) *key_changed = changed;
        }
        nets[found].open = w->conn_open;
        if (w->conn_open) {
            wipe_bytes(nets[found].psk, sizeof nets[found].psk);
        } else {
            wipe_bytes(nets[found].psk, sizeof nets[found].psk);
            memcpy(nets[found].psk, live, 65);
        }
    }
    /* Other SSIDs have no passphrase in RAM. Derive from the passphrase still
       stored in the file and the raw SSID in ssid_hex, in this same rewrite,
       so the file is hex-only. A block that cannot be derived skips the write. */
    for (i = 0; i < n; i++) {
        if (i == found) continue;
        if (normalize_saved(&nets[i]) != 0) goto out;
    }
    /* One chosen block: the network this attempt is joining. A block that was
       already the only chosen one is not a change. */
    for (i = 0; i < n; i++) nets[i].chosen = 0;
    nets[found].chosen = 1;
    if (chosen_changed)
        *chosen_changed = !(prev_chosen_n == 1 && prev_chosen == found);
    if (store_saved(nets, n) != 0) goto out;
#ifdef PF_TEST
    g_set_wipes++;
#endif
    rc = 0;
out:
    /* The passphrase was only needed to derive the stored key. */
    wipe_bytes(w->conn_psk, sizeof w->conn_psk);
    wipe_bytes(nets, sizeof nets);
    wipe_bytes(hex, sizeof hex);
    wipe_bytes(live, sizeof live);
    return rc;
}

static void q_clear(pf_wpa_t *w) {
    int i;
    for (i = 0; i < PF_WPA_Q; i++) wipe_bytes(w->q[i], PF_WPA_CMD);
    w->qh = 0;
    w->qn = 0;
}

static int q_has(const pf_wpa_t *w, const char *prefix) {
    int i;
    size_t n;
    if (!prefix) return 0;
    n = strlen(prefix);
    for (i = 0; i < w->qn; i++) {
        const char *cmd = w->q[(w->qh + i) % PF_WPA_Q];
        if (strncmp(cmd, prefix, n) == 0) return 1;
    }
    return w->waiting && strncmp(w->inflight, prefix, n) == 0;
}

/* Copy wifi.conf, or note that it is absent, before this attempt replaces it. */
static int snapshot_conf(pf_wpa_t *w) {
    char buf[4096];
    size_t len = 0;
    volatile_wipe(w->snap, sizeof w->snap);
    w->snap_len = 0;
    w->snap_have = 0;
    w->snap_ok = 0;
    if (pf_config_read("secrets/wifi.conf", buf, sizeof buf, &len) != 0) {
        w->snap_ok = 1;
        wipe_bytes(buf, sizeof buf);
        return 0;
    }
    if (len > sizeof w->snap) {
        wipe_bytes(buf, sizeof buf);
        return -1;
    }
    memcpy(w->snap, buf, len);
    w->snap_len = len;
    w->snap_have = 1;
    w->snap_ok = 1;
    wipe_bytes(buf, sizeof buf);
    return 0;
}

static void revert_join(pf_wpa_t *w) {
    if (!w || !w->revert) return;
    w->revert = 0;
    if (w->snap_ok && w->snap_have) {
        if (pf_config_write("secrets/wifi.conf", w->snap, w->snap_len, 1) != 0)
            fprintf(stderr, "pf1007: wifi.conf restore failed\n");
    } else if (w->snap_ok) {
        pf_config_remove("secrets/wifi.conf");
    }
    /* NULL clears the marker. The restored file is not this attempt. */
    if (touch_reapply(w, NULL) != 0)
        fprintf(stderr, "pf1007: wpa-reapply not touched\n");
    volatile_wipe(w->snap, sizeof w->snap);
    w->snap_len = 0;
    w->snap_have = 0;
    w->snap_ok = 0;
}

/* One apply: hex wifi.conf, then the reapply touch. The watcher joins from that. */
static int apply_join(pf_wpa_t *w) {
    int key_changed = 0;
    int chosen_changed = 0;
    int same_up = 0;
    if (snapshot_conf(w) != 0) return -1;
    if (write_current(w, &key_changed, &chosen_changed) != 0) {
        w->revert = 0;
        volatile_wipe(w->snap, sizeof w->snap);
        w->snap_len = 0;
        w->snap_have = 0;
        w->snap_ok = 0;
        return -1;
    }
    /* A typed password for an SSID the screen already joined or saved does
       not come from begin_connect. This API still accepts it, so a new PSK
       for the connected SSID arrives here with the same conn_ssid. A saved
       tap sets conn_keep: the stored key stays, key_changed stays 0, and a
       switch to a different SSID still names that SSID in the marker.
       Naming the SSID when the key changed, or when chosen moved and this
       SSID is already COMPLETED, makes the watcher skip. Those cases pass
       NULL: the file is empty, which is no marker, and the watcher
       reconfigures. */
    if (w->sta_completed && w->conn_ssid_len > 0) {
        size_t sl = strlen(w->sta_ssid);
        if (sl == (size_t)w->conn_ssid_len &&
            memcmp(w->sta_ssid, w->conn_ssid, sl) == 0)
            same_up = 1;
    }
    if (touch_reapply(w, (key_changed || (chosen_changed && same_up)) ? NULL : w->conn_ssid) != 0) {
        fprintf(stderr, "pf1007: wpa-reapply not touched\n");
        /* The file stays for the next boot. This attempt does not claim the link.
           -2 is the marker failure. Other apply failures stay -1. */
        w->revert = 0;
        volatile_wipe(w->snap, sizeof w->snap);
        w->snap_len = 0;
        w->snap_have = 0;
        w->snap_ok = 0;
        return -2;
    }
    w->revert = 1;
#ifdef PF_TEST
    g_applies++;
#endif
    return 0;
}

static void finish_fail(pf_wpa_t *w, be_status_t st) {
    q_clear(w);
    revert_join(w);
    clear_hs(w);
    w->conn_on = 0;
    w->conn_phase = -1;
    w->saw_completed = 0;
    w->other_deadline = 0;
    w->other_polled = 0;
    w->conn_saw_connected = 0;
    w->conn_attempt_event = 0;
    w->conn_result = st;
    w->conn_ready = 1;
    /* Other failures leave the flag. The old network may still be retrying. */
    if (st == BE_WRONG_PASSWORD) w->stale_wrong = 1;
    clear_secret(w);
}

static void finish_ok(pf_wpa_t *w) {
    clear_hs(w);
    w->stale_wrong = 0;
    w->revert = 0;
    volatile_wipe(w->snap, sizeof w->snap);
    w->snap_len = 0;
    w->snap_have = 0;
    w->snap_ok = 0;
    w->conn_on = 0;
    w->conn_phase = 2;
    w->conn_result = BE_OK;
    w->conn_ready = 1;
    w->saw_completed = 0;
    w->other_deadline = 0;
    w->other_len = 0;
    w->other_ssid[0] = 0;
    w->conn_attempt_event = 0;
    snprintf(w->link_ssid, sizeof w->link_ssid, "%s", w->conn_ssid);
    if (w->conn_ssid[0]) {
        w->sta_completed = 1;
        snprintf(w->sta_ssid, sizeof w->sta_ssid, "%s", w->conn_ssid);
    }
    note_link(w);
    clear_secret(w);
}

static unsigned hash_mem(const char *p, size_t n) {
    unsigned h = 2166136261u;
    size_t i;
    for (i = 0; i < n; i++) {
        h ^= (unsigned char)p[i];
        h *= 16777619u;
    }
    return h;
}

static void resolv_snap(pf_wpa_t *w) {
    struct stat st;
    char buf[1024];
    int fd;
    ssize_t n = 0;
    w->resolv_existed = 0;
    w->resolv_mtime = 0;
    w->resolv_nsec = 0;
    w->resolv_size = 0;
    w->resolv_hash = 0;
    if (stat(w->resolv, &st) != 0) return;
    w->resolv_existed = 1;
    w->resolv_mtime = st.st_mtime;
    w->resolv_nsec = st.st_mtim.tv_nsec;
    w->resolv_size = st.st_size;
    fd = open(w->resolv, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    n = read(fd, buf, sizeof buf);
    close(fd);
    if (n > 0) w->resolv_hash = hash_mem(buf, (size_t)n);
}

static int resolv_changed(pf_wpa_t *w) {
    struct stat st;
    char buf[1024];
    int fd;
    ssize_t n = 0;
    unsigned h = 0;
    if (stat(w->resolv, &st) != 0) return 0;
    if (!w->resolv_existed) return 1;
    if (st.st_mtime != w->resolv_mtime || st.st_mtim.tv_nsec != w->resolv_nsec ||
        st.st_size != w->resolv_size)
        return 1;
    fd = open(w->resolv, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    n = read(fd, buf, sizeof buf);
    close(fd);
    if (n > 0) h = hash_mem(buf, (size_t)n);
    return h != w->resolv_hash;
}

static int resolv_present(pf_wpa_t *w) {
    struct stat st;
    return stat(w->resolv, &st) == 0 && st.st_size > 0;
}

static int printable_ascii(const char *s, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c > 0x7e) return 0;
    }
    return 1;
}

static int is_hex64(const char *s) {
    size_t i;
    if (!s || strlen(s) != 64) return 0;
    for (i = 0; i < 64; i++) if (hexval((unsigned char)s[i]) < 0) return 0;
    return 1;
}

/* PBKDF2-HMAC-SHA1, dkLen 32. Uses mbedtls SHA-1 already built for the CA bundle. */
static int pbkdf2_sha1(const unsigned char *pw, size_t pw_len,
                       const unsigned char *salt, size_t salt_len,
                       unsigned char out[32]) {
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA1);
    unsigned char u[20], t[20], block[40];
    size_t off = 0;
    unsigned bi;
    if (!md || salt_len > 32) return -1;
    for (bi = 1; off < 32; bi++) {
        size_t i, take;
        memcpy(block, salt, salt_len);
        block[salt_len] = (unsigned char)(bi >> 24);
        block[salt_len + 1] = (unsigned char)(bi >> 16);
        block[salt_len + 2] = (unsigned char)(bi >> 8);
        block[salt_len + 3] = (unsigned char)bi;
        if (mbedtls_md_hmac(md, pw, pw_len, block, salt_len + 4, u) != 0) {
            wipe_bytes(u, sizeof u);
            wipe_bytes(t, sizeof t);
            wipe_bytes(block, sizeof block);
            return -1;
        }
        memcpy(t, u, 20);
        for (i = 1; i < 4096; i++) {
            size_t j;
            if (mbedtls_md_hmac(md, pw, pw_len, u, 20, u) != 0) {
                wipe_bytes(u, sizeof u);
                wipe_bytes(t, sizeof t);
                wipe_bytes(block, sizeof block);
                return -1;
            }
            for (j = 0; j < 20; j++) t[j] ^= u[j];
        }
        take = 32 - off;
        if (take > 20) take = 20;
        memcpy(out + off, t, take);
        off += take;
    }
    wipe_bytes(u, sizeof u);
    wipe_bytes(t, sizeof t);
    wipe_bytes(block, sizeof block);
    return 0;
}

/* 64 hex digits in dst. A 64-hex entry is copied unchanged. A passphrase is
   PBKDF2-HMAC-SHA1(material, raw SSID, 4096, 32). Wipes the derived key. */
static int fill_psk_hex(char *dst, size_t dst_n,
                        const unsigned char *ssid, size_t ssid_len,
                        const char *material) {
    unsigned char dk[32];
    size_t plen;
    if (!dst || dst_n < 65 || !material) return -1;
    if (is_hex64(material)) {
        memcpy(dst, material, 64);
        dst[64] = 0;
        return 0;
    }
    plen = strlen(material);
    if (!ssid || ssid_len < 1 || ssid_len > 32) return -1;
    if (plen < 8 || plen > 63 || !printable_ascii(material, plen)) return -1;
    if (pbkdf2_sha1((const unsigned char *)material, plen, ssid, ssid_len, dk) != 0) {
        wipe_bytes(dk, sizeof dk);
        return -1;
    }
    to_hex(dst, dk, 32);
    wipe_bytes(dk, sizeof dk);
    return 0;
}

/* Drop one surrounding pair of double quotes. The bytes inside are the
   passphrase. Backslashes are passphrase bytes. */
static int stored_material(const char *field, char *out, size_t out_n) {
    const char *s = field ? field : "";
    size_t n = strlen(s);
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') {
        s++;
        n -= 2;
    }
    if (n >= out_n) return -1;
    memcpy(out, s, n);
    out[n] = 0;
    return 0;
}

static int normalize_saved(saved_net_t *net) {
    char material[68];
    unsigned char ssid[32];
    char hex[68];
    int ssid_len = 0;
    int rc = -1;
    if (!net) return -1;
    memset(material, 0, sizeof material);
    memset(ssid, 0, sizeof ssid);
    memset(hex, 0, sizeof hex);
    if (net->open) {
        wipe_bytes(net->psk, sizeof net->psk);
        rc = 0;
        goto out;
    }
    if (stored_material(net->psk, material, sizeof material) != 0) goto out;
    if (is_hex64(material)) {
        wipe_bytes(net->psk, sizeof net->psk);
        memcpy(net->psk, material, 65);
        rc = 0;
        goto out;
    }
    if (from_hex(net->ssid_hex, ssid, 32, &ssid_len) != 0 || ssid_len < 1) goto out;
    if (fill_psk_hex(hex, sizeof hex, ssid, (size_t)ssid_len, material) != 0) goto out;
    wipe_bytes(net->psk, sizeof net->psk);
    memcpy(net->psk, hex, 65);
    rc = 0;
out:
    wipe_bytes(material, sizeof material);
    wipe_bytes(ssid, sizeof ssid);
    wipe_bytes(hex, sizeof hex);
    return rc;
}

static int cap_token(const char *msg, const char *tok) {
    size_t n;
    const char *p;
    if (!msg || !tok) return 0;
    n = strlen(tok);
    p = msg;
    while ((p = strstr(p, tok)) != NULL) {
        char before = (p == msg) ? ' ' : p[-1];
        char after = p[n];
        int edge_b = before == ' ' || before == '\n' || before == '\t' || before == '\r';
        int edge_a = after == ' ' || after == '\n' || after == '\t' || after == '\r' || after == 0;
        if (edge_b && edge_a) return 1;
        p += n;
    }
    return 0;
}

static const char *line_key(const char *msg, const char *key) {
    size_t k;
    const char *p;
    if (!msg || !key) return NULL;
    k = strlen(key);
    if (strncmp(msg, key, k) == 0) return msg + k;
    p = msg;
    while ((p = strchr(p, '\n')) != NULL) {
        p++;
        if (strncmp(p, key, k) == 0) return p + k;
    }
    return NULL;
}

static int ssid_bytes_differ(const void *a, int an, const void *b, int bn);

/* STATUS ssid= uses the same escapes as a scan SSID. Stop at CR/LF.
   -1 is a broken escape or a value longer than cap. 0 is an empty value. */
static int decode_status_ssid(const char *p, unsigned char *out, int cap) {
    int n = 0;
    if (!p || !out || cap <= 0) return -1;
    while (*p && *p != '\n' && *p != '\r') {
        unsigned char c;
        if (*p != '\\') {
            c = (unsigned char)*p++;
        } else {
            p++;
            if (!*p || *p == '\n' || *p == '\r') return -1;
            if (*p == '\\' || *p == '"') c = (unsigned char)*p++;
            else if (*p == 'n') { c = '\n'; p++; }
            else if (*p == 'r') { c = '\r'; p++; }
            else if (*p == 't') { c = '\t'; p++; }
            else if (*p == 'e') { c = 033; p++; }
            else if (*p == 'x') {
                int a, b;
                if (!p[1] || !p[2]) return -1;
                a = hexval((unsigned char)p[1]);
                b = hexval((unsigned char)p[2]);
                if (a < 0 || b < 0) return -1;
                c = (unsigned char)((a << 4) | b);
                p += 3;
            } else {
                c = (unsigned char)*p++;
            }
        }
        if (n >= cap) return -1;
        out[n++] = c;
    }
    return n;
}

static void remember_other(pf_wpa_t *w, const unsigned char *raw, int nlen) {
    int copy = nlen;
    if (copy > (int)sizeof w->other_ssid) copy = (int)sizeof w->other_ssid;
    if (copy < 0) copy = 0;
    if (copy > 0) memcpy(w->other_ssid, raw, (size_t)copy);
    w->other_len = copy;
}

static void on_status(pf_wpa_t *w, const char *msg, int64_t now) {
    const char *p;
    int completed = 0;
    int ssid_ok = 1;
    int nlen = 0;
    unsigned char raw[64];
    char ssid[64];
    ssid[0] = 0;
    if (!msg) return;
    p = line_key(msg, "wpa_state=");
    if (p && strncmp(p, "COMPLETED", 9) == 0 &&
        (p[9] == '\0' || p[9] == '\n' || p[9] == '\r'))
        completed = 1;
    p = line_key(msg, "ssid=");
    if (p) nlen = decode_status_ssid(p, raw, (int)sizeof raw);
    if (nlen > 0 && memchr(raw, 0, (size_t)nlen) == NULL) {
        int c = nlen;
        if (c >= (int)sizeof ssid) c = (int)sizeof ssid - 1;
        memcpy(ssid, raw, (size_t)c);
        ssid[c] = 0;
    } else {
        nlen = nlen < 0 ? 0 : nlen;
    }
    if (completed && ssid[0]) {
        w->sta_completed = 1;
        snprintf(w->sta_ssid, sizeof w->sta_ssid, "%s", ssid);
    } else {
        /* Anything but COMPLETED with a non-empty SSID drops the cached STA. */
        w->sta_completed = 0;
        w->sta_ssid[0] = 0;
    }
    if (w->conn_on && w->conn_ssid_len > 0 && nlen > 0 &&
        ssid_bytes_differ(raw, nlen, w->conn_ssid, w->conn_ssid_len))
        ssid_ok = 0;
    /* Phase 0 accepts the join only when these STATUS bytes are the request.
       A different COMPLETED SSID starts a short grace only after this
       attempt's CONNECTED or DISCONNECTED. Before that, STATUS can still
       name the previous network: the watcher has not reconfigured yet.
       That reply does not arm the grace and does not fail the join.
       DISCONNECTED and an empty ssid do not arm the grace and do not clear it. */
    if (w->conn_on && w->conn_phase == 0) {
        if (completed && nlen > 0 && ssid_ok && w->conn_ssid_len > 0) {
            w->conn_phase = 1;
            w->saw_completed = 1;
            w->phase_deadline = now + PF_RESOLV_MS;
            w->other_deadline = 0;
            w->other_len = 0;
            w->other_ssid[0] = 0;
            resolv_snap(w);
            return;
        }
        if (completed && nlen > 0 && !ssid_ok) {
            if (!w->conn_attempt_event)
                return;
            remember_other(w, raw, nlen);
            if (w->other_deadline == 0)
                w->other_deadline = now + PF_OTHER_GRACE_MS;
            if (now >= w->other_deadline) {
                finish_fail(w, BE_OTHER_NETWORK);
                return;
            }
            /* One follow-up. A later CONNECTED queues another. */
            if (!w->other_polled) {
                w->other_polled = 1;
                if (!q_has(w, "STATUS")) q_push(w, "STATUS");
            }
            return;
        }
        /* Before any CONNECTED, a DISCONNECTED reply is the attempt still
           starting. Polling it again holds next_ms at the command timeout
           and hides the 20 s join deadline. After CONNECTED, the reply can
           be the race before the association is visible, so ask once more. */
        if (w->conn_saw_connected && !q_has(w, "STATUS")) q_push(w, "STATUS");
        return;
    }
    if (w->conn_on) {
        if (w->conn_phase >= 1 && completed && ssid_ok) w->saw_completed = 1;
        return;
    }
    if (completed && ssid_ok && resolv_present(w)) {
        if (ssid[0]) snprintf(w->link_ssid, sizeof w->link_ssid, "%s", ssid);
        note_link(w);
    } else if (!completed) {
        w->link_up = 0;
    }
}

static void on_reply(pf_wpa_t *w, const char *msg, int64_t now) {
    const char *cmd = w->inflight;
    w->waiting = 0;
    log_reply(msg);
    if (strncmp(cmd, "GET_CAPABILITY", 14) == 0) {
        w->cap_known = 1;
        w->cap_sae = cap_token(msg, "SAE");
        if (!q_has(w, "STATUS")) q_push(w, "STATUS");
        return;
    }
    if (strncmp(cmd, "SCAN_RESULTS", 12) == 0) {
        parse_results(w, msg);
        return;
    }
    if (strncmp(cmd, "SCAN", 4) == 0) {
        if (strncmp(msg, "FAIL", 4) == 0) {
            if (strstr(cmd, "passive") && !w->fell_back) {
                w->fell_back = 1;
                fprintf(stderr, "pf1007: passive scan not accepted\n");
                q_push(w, "SCAN");
            } else {
                finish_scan(w, BE_ERR);
            }
        }
        return;
    }
    if (strncmp(cmd, "STATUS", 6) == 0) {
        on_status(w, msg, now);
        return;
    }
}

/* Bytes inside ssid="...". Same escapes as a scan SSID. Returns the closing
   quote, or NULL when the value does not close. */
static const char *decode_quoted(const char *s, pf_wpa_temp_disabled_t *out) {
    int n = 0;
    if (!s) return NULL;
    while (*s && *s != '"') {
        unsigned char c;
        if (*s != '\\') {
            c = (unsigned char)*s++;
        } else {
            out->had_escape = 1;
            s++;
            if (!*s) return NULL;
            if (*s == '\\' || *s == '"') c = (unsigned char)*s++;
            else if (*s == 'n') { c = '\n'; s++; }
            else if (*s == 'r') { c = '\r'; s++; }
            else if (*s == 't') { c = '\t'; s++; }
            else if (*s == 'e') { c = 033; s++; }
            else if (*s == 'x') {
                int a, b;
                if (!s[1] || !s[2]) return NULL;
                a = hexval((unsigned char)s[1]);
                b = hexval((unsigned char)s[2]);
                if (a < 0 || b < 0) return NULL;
                c = (unsigned char)((a << 4) | b);
                s += 3;
            } else {
                c = (unsigned char)*s++;
            }
        }
        if (c < 0x20 || c >= 0x7f) out->nonprint = 1;
        if (n >= (int)sizeof out->ssid) return NULL;
        out->ssid[n++] = c;
    }
    if (*s != '"') return NULL;
    out->ssid_len = n;
    out->ssid_ok = 1;
    return s;
}

static int is_field_sep(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* auth_failures and reason tokens after the SSID's closing quote. */
static void parse_post_fields(const char *rest, pf_wpa_temp_disabled_t *out) {
    const char *p = rest;
    int fails_bad = 0;
    if (!p) return;
    while (*p) {
        const char *tok;
        int n;
        while (is_field_sep(*p)) p++;
        if (!*p) break;
        tok = p;
        while (*p && !is_field_sep(*p)) p++;
        n = (int)(p - tok);
        if (n >= 14 && strncmp(tok, "auth_failures=", 14) == 0) {
            const char *d = tok + 14;
            const char *end = tok + n;
            int v = 0;
            int ok = 1;
            if (d == end || *d < '0' || *d > '9') ok = 0;
            while (ok && d < end && *d >= '0' && *d <= '9') {
                if (v < 1000000) v = v * 10 + (*d - '0');
                d++;
            }
            if (d != end) ok = 0;
            if (!ok || fails_bad) {
                fails_bad = 1;
                out->fails_present = 0;
            } else {
                out->fails_present = 1;
                out->fails = v;
            }
        } else if (out->reason_len == 0 && n >= 7 && strncmp(tok, "reason=", 7) == 0) {
            out->reason = tok + 7;
            out->reason_len = n - 7;
        }
    }
}

int pf_wpa_parse_temp_disabled(const char *ev, pf_wpa_temp_disabled_t *out) {
    const char *p;
    const char *endq;
    if (!out) return 0;
    memset(out, 0, sizeof *out);
    if (!ev || strncmp(ev, "CTRL-EVENT-SSID-TEMP-DISABLED", 29) != 0) {
        out->ambiguous = 1;
        return 0;
    }
    p = ev + 29;
    if (strncmp(p, " id=", 4) != 0) {
        out->ambiguous = 1;
        return 0;
    }
    p += 4;
    if (*p < '0' || *p > '9') {
        out->ambiguous = 1;
        return 0;
    }
    while (*p >= '0' && *p <= '9') p++;
    if (strncmp(p, " ssid=\"", 7) != 0) {
        out->ambiguous = 1;
        return 0;
    }
    p += 7;
    endq = decode_quoted(p, out);
    if (!endq) {
        out->ssid_ok = 0;
        out->ambiguous = 1;
        return 0;
    }
    p = endq + 1;
    if (strchr(p, '"')) {
        out->ambiguous = 1;
        return 0;
    }
    parse_post_fields(p, out);
    return 0;
}

/* 1 when the joined SSID has a byte the older text form replaced with '_'. */
static int join_has_nonprint(const pf_wpa_t *w) {
    int i;
    for (i = 0; i < w->conn_ssid_len; i++) {
        unsigned char c = (unsigned char)w->conn_ssid[i];
        if (c < 0x20 || c >= 0x7f) return 1;
    }
    return 0;
}

/* Exact SSID bytes. Length mismatch differs. Two empty values do not. */
static int ssid_bytes_differ(const void *a, int an, const void *b, int bn) {
    if (an != bn) return 1;
    if (an <= 0) return 0;
    return memcmp(a, b, (size_t)an) != 0;
}

static int decoded_ssid_differs(const pf_wpa_t *w, const pf_wpa_temp_disabled_t *td) {
    return ssid_bytes_differ(td->ssid, td->ssid_len, w->conn_ssid, w->conn_ssid_len);
}

/* 1 when this TEMP-DISABLED is not the key just written.
   A decoded SSID that differs from the join is another network.
   auth_failures >= 2 is an older key. An ambiguous line, a value that
   does not decode, or an unescaped value while the join has a
   non-printable byte (older '_' text) is not an SSID mismatch. */
static int temp_disabled_stale(const pf_wpa_t *w, const pf_wpa_temp_disabled_t *td) {
    int blind;
    if (!w || !td || td->ambiguous || !td->ssid_ok) return 0;
    blind = !td->had_escape && join_has_nonprint(w);
    if (!blind && decoded_ssid_differs(w, td)) return 1;
    if (td->fails_present && td->fails >= 2) return 1;
    return 0;
}

static int reason_value_wrong(const char *r, int n) {
    if (n == 9 && memcmp(r, "WRONG_KEY", 9) == 0) return 1;
    if (n >= 4 && memcmp(r, "AUTH", 4) == 0) return 1;
    return 0;
}

static int reason_is_wrong_key(const pf_wpa_temp_disabled_t *td) {
    if (!td || !td->reason || td->reason_len <= 0) return 0;
    return reason_value_wrong(td->reason, td->reason_len);
}

/* 1 when a reason= token after the last quote is a wrong key. */
static int reason_after_last_quote(const char *ev) {
    const char *p;
    const char *last = NULL;
    if (!ev) return 0;
    for (p = ev; *p; p++) {
        if (*p == '"') last = p;
    }
    if (!last) return 0;
    p = last + 1;
    while (*p) {
        const char *tok;
        int n;
        while (is_field_sep(*p)) p++;
        if (!*p) break;
        tok = p;
        while (*p && !is_field_sep(*p)) p++;
        n = (int)(p - tok);
        if (n >= 7 && strncmp(tok, "reason=", 7) == 0)
            return reason_value_wrong(tok + 7, n - 7);
    }
    return 0;
}

static void on_event(pf_wpa_t *w, const char *msg, int64_t now) {
    const char *ev = msg;
    if (!ev) return;
    if (ev[0] == '<') {
        ev = strchr(ev, '>');
        if (!ev) return;
        ev++;
    }
    if (strncmp(ev, "CTRL-EVENT-SCAN-RESULTS", 23) == 0) {
        if (w->scan_on) q_push(w, "SCAN_RESULTS");
        return;
    }
    if (strncmp(ev, "CTRL-EVENT-CONNECTED", 20) == 0) {
        clear_hs(w);
        w->stale_wrong = 0;
        /* The event does not name our SSID. Ask STATUS. Phase 1 starts only
           when that reply's SSID bytes are the request. */
        w->conn_saw_connected = 1;
        w->conn_attempt_event = 1;
        /* Idle too: a roam after the join, or a boot CONNECTED after the one
           STATUS that ran before DHCP wrote resolv.conf, has to refresh. */
        if ((w->conn_on && w->conn_phase < 1) || !w->conn_on) {
            if (!q_has(w, "STATUS")) q_push(w, "STATUS");
        }
        (void)now;
        return;
    }
    if (strncmp(ev, "CTRL-EVENT-DISCONNECTED", 23) == 0) {
        w->link_up = 0;
        w->net_announced = 0;
        w->sta_completed = 0;
        w->sta_ssid[0] = 0;
        /* A link event for this attempt. A later COMPLETED STATUS for
           another SSID may start the grace. This is not CONNECTED: a
           DISCONNECTED STATUS must not requeue on every pump. */
        if (w->conn_on) {
            w->conn_attempt_event = 1;
            if (w->conn_phase == 0 && !q_has(w, "STATUS")) q_push(w, "STATUS");
        }
        return;
    }
    if (strncmp(ev, "WPA: 4-Way Handshake failed",
                sizeof "WPA: 4-Way Handshake failed" - 1) == 0) {
        if (!w->conn_on) return;
        /* First wrong key fails at once. After one, hold the first 4-way
           for the TEMP-DISABLED that follows. A later 4-way does not move it. */
        if (w->stale_wrong) {
            if (!w->hs_pending) {
                w->hs_pending = 1;
                w->hs_deadline = now + PF_STALE_HS_MS;
            }
            return;
        }
        finish_fail(w, BE_WRONG_PASSWORD);
        return;
    }
    if (strncmp(ev, "CTRL-EVENT-SSID-TEMP-DISABLED", 29) == 0) {
        pf_wpa_temp_disabled_t td;
        int stale;
        if (!w->conn_on) return;
        pf_wpa_parse_temp_disabled(ev, &td);
        stale = temp_disabled_stale(w, &td);
        if (w->hs_pending) {
            clear_hs(w);
            if (!stale) finish_fail(w, BE_WRONG_PASSWORD);
            return;
        }
        if (stale) return;
        /* An unparsed line uses only a reason= token after the last quote. */
        if (td.ambiguous ? reason_after_last_quote(ev) : reason_is_wrong_key(&td))
            finish_fail(w, BE_WRONG_PASSWORD);
        else
            finish_fail(w, BE_ERR);
        return;
    }
    if (strncmp(ev, "CTRL-EVENT-NETWORK-NOT-FOUND", 28) == 0) {
        if (w->conn_on) finish_fail(w, BE_NOT_FOUND);
        return;
    }
}

static void check_connect(pf_wpa_t *w, int64_t now) {
    if (!w->conn_on) return;
    if (w->hs_pending && now >= w->hs_deadline) {
        finish_fail(w, BE_WRONG_PASSWORD);
        return;
    }
    /* A matching STATUS that arrives in this same pump is preferred: on_status
       already moved phase to 1, so this deadline applies only while still 0.
       An outstanding STATUS is allowed to answer before the failure. */
    if (w->conn_phase == 0 && w->other_deadline > 0 && now >= w->other_deadline &&
        !q_has(w, "STATUS")) {
        finish_fail(w, BE_OTHER_NETWORK);
        return;
    }
    if (w->conn_phase == 0 && w->phase_deadline > 0 && now >= w->phase_deadline) {
        finish_fail(w, BE_ERR);
        return;
    }
    if (w->conn_phase == 1) {
        if (w->saw_completed && resolv_changed(w)) {
            w->conn_phase = 2;
            w->phase_deadline = now + PF_RESOLV_MS;
        } else if (now >= w->phase_deadline) {
            finish_fail(w, BE_UNREACHABLE);
            return;
        }
    }
    if (w->conn_phase == 2 && w->conn_on) {
        if (pf_sntp_gate()) finish_ok(w);
        else if (now >= w->phase_deadline) finish_fail(w, BE_UNREACHABLE);
    }
}

static void check_timeouts(pf_wpa_t *w, int64_t now) {
    if (w->mon_waiting && now - w->mon_sent_at >= PF_CMD_MS) {
        w->mon_waiting = 0;
        fprintf(stderr, "pf1007: wpa timeout\n");
        if (w->conn_on) finish_fail(w, BE_ERR);
        else send_attach(w, now);
    }
    if (w->waiting && now - w->sent_at >= PF_CMD_MS) {
        char cmd[PF_WPA_CMD];
        snprintf(cmd, sizeof cmd, "%s", w->inflight);
        w->waiting = 0;
        wipe_bytes(w->inflight, sizeof w->inflight);
        fprintf(stderr, "pf1007: wpa timeout\n");
        if (strncmp(cmd, "SCAN_RESULTS", 12) == 0 || strncmp(cmd, "SCAN", 4) == 0)
            finish_scan(w, BE_ERR);
        else if (w->conn_on && strncmp(cmd, "STATUS", 6) == 0)
            q_push(w, "STATUS");
        else if (w->conn_on && strncmp(cmd, "GET_CAPABILITY", 14) == 0) {
            /* A capability probe is not the join. */
        } else if (w->conn_on)
            finish_fail(w, BE_ERR);
        wipe_bytes(cmd, sizeof cmd);
    }
    if (w->scan_on && now >= w->scan_deadline) finish_scan(w, BE_ERR);
}

static void send_next(pf_wpa_t *w, int64_t now) {
    char *cmd;
    ssize_t n;
    if (w->fd < 0 || w->waiting || w->qn <= 0) return;
    cmd = w->q[w->qh];
    log_cmd(cmd);
    n = send(w->fd, cmd, strlen(cmd), 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return;
        drop_socket(w, now);
        return;
    }
    snprintf(w->inflight, sizeof w->inflight, "%s", cmd);
    wipe_bytes(cmd, PF_WPA_CMD);
    w->qh = (w->qh + 1) % PF_WPA_Q;
    w->qn--;
    w->waiting = 1;
    w->sent_at = now;
}

static void drain_fd(pf_wpa_t *w, int fd, int monitor, int64_t now) {
    int i;
    if (fd < 0) return;
    for (i = 0; i < 32; i++) {
        char buf[PF_WPA_REPLY];
        ssize_t n = recv(fd, buf, sizeof buf - 1, 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return;
            drop_socket(w, now);
            return;
        }
        if (n == 0) continue;
        buf[n] = 0;
        if (monitor) {
            if (w->mon_waiting && buf[0] != '<') {
                log_reply(buf);
                w->mon_waiting = 0;
                if (strncmp(buf, "OK", 2) == 0) {
                    w->attached = 1;
                    if (!w->cap_known && !q_has(w, "GET_CAPABILITY"))
                        q_push(w, "GET_CAPABILITY key_mgmt");
                } else {
                    drop_socket(w, now);
                    return;
                }
            } else {
                on_event(w, buf, now);
            }
            continue;
        }
        /* Command socket: a '<N>' line is unsolicited, not the reply. */
        if (buf[0] == '<') {
            fprintf(stderr, "pf1007: wpa unsolicited\n");
            continue;
        }
        if (w->waiting) on_reply(w, buf, now);
    }
}

static void drain(pf_wpa_t *w, int64_t now) {
    drain_fd(w, w->mon_fd, 1, now);
    if (w->fd >= 0) drain_fd(w, w->fd, 0, now);
}

void pf_wpa_pump(pf_wpa_t *w, int64_t now_ms) {
    if (!w) return;
    if ((w->fd < 0 || w->mon_fd < 0) && now_ms >= w->retry_at) try_open(w, now_ms);
    else if (w->mon_fd >= 0 && !w->attached && !w->mon_waiting) send_attach(w, now_ms);
    drain(w, now_ms);
    /* STATUS can complete before udhcpc writes resolv.conf. Promote the
       link once that file is non-empty, without another join. */
    if (!w->conn_on && w->sta_completed && !w->link_up && resolv_present(w)) {
        if (w->sta_ssid[0])
            snprintf(w->link_ssid, sizeof w->link_ssid, "%s", w->sta_ssid);
        note_link(w);
    }
    check_timeouts(w, now_ms);
    check_connect(w, now_ms);
    send_next(w, now_ms);
}

be_status_t pf_wpa_scan_start(pf_wpa_t *w, int kind, int64_t now_ms) {
    if (!w) return BE_ERR;
    if ((w->fd < 0 || w->mon_fd < 0) && try_open(w, now_ms) != 0) return BE_ERR;
    w->scan_on = 1;
    w->scan_done = 0;
    w->fell_back = 0;
    /* Keep the previous flags until SCAN_RESULTS replaces them. */
    w->scan_st = BE_OK;
    w->scan_deadline = now_ms + PF_SCAN_MS;
    w->scan_starts++;
    if (kind == BE_SCAN_ACTIVE) q_push(w, "SCAN");
    else q_push(w, "SCAN passive=1");
    return BE_OK;
}

be_status_t pf_wpa_scan_poll(pf_wpa_t *w, int64_t now_ms, int *done,
                             be_wifi_ap_t *out, int cap, int *n) {
    int got;
    if (done) *done = 0;
    if (n) *n = 0;
    if (!w) return BE_ERR;
    if (w->scan_on && now_ms >= w->scan_deadline) finish_scan(w, BE_ERR);
    if (w->scan_on) return BE_OK;
    if (!w->scan_done) return BE_OK;
    if (done) *done = 1;
    got = w->nap;
    if (out && cap >= 0 && got > cap) got = cap;
    if (out && cap > 0 && got > 0) memcpy(out, w->aps, (size_t)got * sizeof out[0]);
    if (n) *n = got;
    w->scan_done = 0;
    return w->scan_st;
}

be_status_t pf_wpa_scan_cache(const pf_wpa_t *w, be_wifi_t *out, int cap, int *n) {
    int i, got;
    if (!w || !w->cache_valid) {
        if (n) *n = 0;
        return BE_OK;
    }
    got = w->nap;
    if (n) *n = got;
    if (!out) return BE_OK;
    if (got > cap) got = cap;
    for (i = 0; i < got; i++) {
        memset(&out[i], 0, sizeof out[i]);
        snprintf(out[i].ssid, sizeof out[i].ssid, "%s", w->aps[i].ssid);
        out[i].sec = w->aps[i].sec;
        out[i].disabled = w->aps[i].disabled;
        snprintf(out[i].reason, sizeof out[i].reason, "%s", w->aps[i].reason);
    }
    if (n) *n = got;
    return BE_OK;
}

static void drop_inflight_join(pf_wpa_t *w) {
    if (!w->conn_on) return;
    revert_join(w);
    w->conn_on = 0;
    w->conn_phase = -1;
    w->saw_completed = 0;
    w->conn_ready = 0;
}

static void arm_join_wait(pf_wpa_t *w, int64_t now_ms) {
    w->conn_on = 1;
    w->conn_phase = 0;
    w->conn_ready = 0;
    w->saw_completed = 0;
    w->phase_deadline = now_ms + PF_JOIN_MS;
    w->other_deadline = 0;
    w->other_polled = 0;
    w->other_len = 0;
    w->other_ssid[0] = 0;
    w->conn_saw_connected = 0;
    w->conn_attempt_event = 0;
    if (!q_has(w, "STATUS")) q_push(w, "STATUS");
}

static be_status_t finish_apply(pf_wpa_t *w, int64_t now_ms) {
    int aj = apply_join(w);
    w->conn_keep = 0;
    if (aj == -2) {
        clear_secret(w);
        return BE_APPLY;
    }
    if (aj != 0) {
        clear_secret(w);
        return BE_ERR;
    }
    arm_join_wait(w, now_ms);
    return BE_OK;
}

be_status_t pf_wpa_connect(pf_wpa_t *w, const char *ssid, const char *password, int64_t now_ms) {
    size_t slen, plen;
    if (!w || !ssid || !password) return BE_BAD_INPUT;
    slen = strlen(ssid);
    plen = strlen(password);
    if (slen < 1 || slen > 32) return BE_BAD_INPUT;
    if (plen == 0) {
        /* open network */
    } else if (is_hex64(password)) {
        /* 64 hex digits are a raw PSK, passed through. */
    } else if (plen < 8 || plen > 63 || !printable_ascii(password, plen)) {
        return BE_BAD_INPUT;
    }
    drop_inflight_join(w);
    clear_hs(w);
    if ((w->fd < 0 || w->mon_fd < 0) && try_open(w, now_ms) != 0) return BE_ERR;
    wipe_bytes(w->conn_psk, sizeof w->conn_psk);
    snprintf(w->conn_ssid, sizeof w->conn_ssid, "%s", ssid);
    w->conn_ssid_len = (int)slen;
    if (plen) snprintf(w->conn_psk, sizeof w->conn_psk, "%s", password);
    w->conn_open = plen == 0;
    w->conn_keep = 0;
    return finish_apply(w, now_ms);
}

be_status_t pf_wpa_connect_saved(pf_wpa_t *w, const char *ssid, int64_t now_ms) {
    size_t slen;
    if (!w || !ssid) return BE_BAD_INPUT;
    slen = strlen(ssid);
    if (slen < 1 || slen > 32) return BE_BAD_INPUT;
    if (!pf_wpa_saved(w, ssid)) return BE_ERR;
    drop_inflight_join(w);
    clear_hs(w);
    if ((w->fd < 0 || w->mon_fd < 0) && try_open(w, now_ms) != 0) return BE_ERR;
    wipe_bytes(w->conn_psk, sizeof w->conn_psk);
    snprintf(w->conn_ssid, sizeof w->conn_ssid, "%s", ssid);
    w->conn_ssid_len = (int)slen;
    w->conn_open = 0;
    w->conn_keep = 1;
    return finish_apply(w, now_ms);
}

int pf_wpa_connect_take(pf_wpa_t *w, be_status_t *st) {
    if (!w || !w->conn_ready) return 0;
    if (st) *st = w->conn_result;
    w->conn_ready = 0;
    if (w->conn_phase == 2 && w->conn_result == BE_OK) w->conn_phase = -1;
    return 1;
}

void pf_wpa_connect_cancel(pf_wpa_t *w, int64_t now_ms) {
    (void)now_ms;
    if (!w) return;
    if (!w->conn_on && !w->conn_ready) return;
    if (w->conn_on) finish_fail(w, BE_ERR);
    w->conn_ready = 0;
    clear_secret(w);
}

/* Connected is the live link, or the last STATUS reply when wpa_state is
   exactly COMPLETED and that reply's ssid line is non-empty. wifi.conf is not
   a connection. */
be_status_t pf_wpa_status(const pf_wpa_t *w, int *connected, char *ssid, size_t n) {
    int on = 0;
    const char *name = "";
    if (w && w->link_up && w->link_ssid[0]) {
        on = 1;
        name = w->link_ssid;
    } else if (w && w->sta_completed && w->sta_ssid[0]) {
        on = 1;
        name = w->sta_ssid;
    }
    if (connected) *connected = on;
    if (ssid && n) snprintf(ssid, n, "%s", on ? name : "");
    return BE_OK;
}

const char *pf_wpa_ctrl_path(const pf_wpa_t *w) {
    return w ? w->ctrl : "";
}

int pf_wpa_already(const pf_wpa_t *w, const char *ssid) {
    if (!w || !ssid || !ssid[0]) return 0;
    if (w->link_up && strcmp(w->link_ssid, ssid) == 0) return 1;
    if (w->sta_completed && strcmp(w->sta_ssid, ssid) == 0) return 1;
    return 0;
}

int pf_wpa_saved(const pf_wpa_t *w, const char *ssid) {
    (void)w;
    return pf_wifi_conf_has_ssid(ssid);
}

int pf_wpa_other_ssid(const pf_wpa_t *w, char *buf, size_t n) {
    int i;
    if (buf && n) buf[0] = 0;
    if (!w || w->other_len <= 0 || !buf || n == 0) return -1;
    if ((size_t)w->other_len >= n) return -1;
    for (i = 0; i < w->other_len; i++) {
        unsigned char c = (unsigned char)w->other_ssid[i];
        if (c < 0x20 || c > 0x7e) return -1;
    }
    memcpy(buf, w->other_ssid, (size_t)w->other_len);
    buf[w->other_len] = 0;
    return 0;
}

void pf_wpa_refresh(pf_wpa_t *w) {
    if (!w || w->fd < 0) return;
    if (!q_has(w, "STATUS")) q_push(w, "STATUS");
}

be_status_t pf_wpa_forget(pf_wpa_t *w, const char *ssid) {
    saved_net_t nets[PF_WPA_SAVED];
    char hex[68];
    int n, i, wri = 0;
    int len;
    if (!w || !ssid || !ssid[0]) return BE_BAD_INPUT;
    len = (int)strlen(ssid);
    if (len > 32) return BE_BAD_INPUT;
    n = load_saved(nets, PF_WPA_SAVED);
    to_hex(hex, (const unsigned char *)ssid, len);
    for (i = 0; i < n; i++) {
        if (strcmp(nets[i].ssid_hex, hex) == 0) continue;
        if (wri != i) nets[wri] = nets[i];
        wri++;
    }
    if (store_saved(nets, wri) != 0) {
        wipe_bytes(nets, sizeof nets);
        wipe_bytes(hex, sizeof hex);
        return BE_ERR;
    }
    /* NULL clears the marker. A forget of the connected network must reconfigure. */
    if (touch_reapply(w, NULL) != 0)
        fprintf(stderr, "pf1007: wpa-reapply not touched\n");
    if (w->link_up && strcmp(w->link_ssid, ssid) == 0) {
        w->link_up = 0;
        w->link_ssid[0] = 0;
        w->net_announced = 0;
    }
    if (w->sta_completed && strcmp(w->sta_ssid, ssid) == 0) {
        w->sta_completed = 0;
        w->sta_ssid[0] = 0;
    }
    wipe_bytes(nets, sizeof nets);
    wipe_bytes(hex, sizeof hex);
    return BE_OK;
}

#ifdef PF_TEST
static void fill_bytes(void *p, size_t n, unsigned char c) {
    unsigned char *b = p;
    size_t i;
    if (!b) return;
    for (i = 0; i < n; i++) b[i] = c;
}

void pf_wpa_test_plant_secrets(pf_wpa_t *w) {
    int i;
    if (!w) return;
    fill_bytes(w->conn_psk, sizeof w->conn_psk, 'P');
    fill_bytes(w->inflight, sizeof w->inflight, 'I');
    fill_bytes(w->snap, sizeof w->snap, 'S');
    for (i = 0; i < PF_WPA_Q; i++)
        fill_bytes(w->q[i], sizeof w->q[i], 'Q');
}

int pf_wpa_test_secrets_clear(const pf_wpa_t *w) {
    int i, j;
    if (!w) return 0;
    for (i = 0; i < (int)sizeof w->conn_psk; i++)
        if ((unsigned char)w->conn_psk[i] != 0) return 0;
    for (i = 0; i < (int)sizeof w->inflight; i++)
        if ((unsigned char)w->inflight[i] != 0) return 0;
    for (i = 0; i < (int)sizeof w->snap; i++)
        if ((unsigned char)w->snap[i] != 0) return 0;
    for (i = 0; i < PF_WPA_Q; i++)
        for (j = 0; j < PF_WPA_CMD; j++)
            if ((unsigned char)w->q[i][j] != 0) return 0;
    return 1;
}

int pf_wpa_test_set_wipes(void) { return g_set_wipes; }
int pf_wpa_test_applies(void) { return g_applies; }

/* Feed one STATUS reply. 1 when the cached STA is COMPLETED with an SSID. */
int pf_wpa_test_status_sta(pf_wpa_t *w, const char *msg, char *ssid, size_t n) {
    if (!w) return -1;
    on_status(w, msg, 0);
    if (ssid && n) snprintf(ssid, n, "%s", w->sta_ssid);
    return w->sta_completed;
}

void pf_wpa_test_arm_connect(pf_wpa_t *w, const void *ssid, int len) {
    if (!w) return;
    if (len < 0) len = 0;
    if (len > 32) len = 32;
    memset(w->conn_ssid, 0, sizeof w->conn_ssid);
    if (ssid && len) memcpy(w->conn_ssid, ssid, (size_t)len);
    w->conn_ssid_len = len;
    w->conn_on = 1;
    w->conn_phase = 0;
    w->conn_ready = 0;
    w->conn_open = 0;
    w->conn_keep = 0;
    w->revert = 0;
    /* 0 so an event test does not trip the join timer. pf_wpa_connect arms it. */
    w->phase_deadline = 0;
    w->other_deadline = 0;
    w->other_polled = 0;
    w->conn_saw_connected = 0;
    w->conn_attempt_event = 0;
    w->saw_completed = 0;
    clear_hs(w);
}

void pf_wpa_test_on_event(pf_wpa_t *w, const char *msg, int64_t now) {
    if (!w) return;
    on_event(w, msg, now);
}
#endif
