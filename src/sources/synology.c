#define _GNU_SOURCE
#include "src/sources/synology.h"

#include "src/net/clock.h"
#include "src/net/http.h"
#include "src/net/log.h"
#include "src/net/sntp.h"
#include "src/sources/png_jpeg.h"

#include "config.h"
#include "prescale.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { INDEX_CAP = 4096, PAGE_CAP = 100, JSON_CAP = 1024 * 1024, BACKOFF_CAP = 900 };

/* Per-item body skip. Not a PF_SY_* state and not the API code 101. */
enum { SY_ITEM_SKIP = 32 };

typedef struct {
    char id[64];
    char cache_key[96];
    char stem[80];
    int seen;
    int fails;
} row_t;

typedef struct {
    char id[64];
    char cache_key[96];
    char type[24];
} item_t;

static const char *state_file = "synology.state";

const char *pf_synology_state_name(int st) {
    switch (st) {
    case PF_SY_OK: return "ok";
    case PF_SY_NEED_CONFIG: return "need_config";
    case PF_SY_BAD_CONFIG: return "bad_config";
    case PF_SY_NO_RESOLVER: return "no_resolver";
    case PF_SY_CLOCK_CLOSED: return "clock_closed";
    case PF_SY_WRONG_PASSWORD: return "wrong_password";
    case PF_SY_AUTH_FAILED: return "auth_failed";
    case PF_SY_TLS_FAILED: return "tls_failed";
    case PF_SY_UNREACHABLE: return "unreachable";
    case PF_SY_CANCELLED: return "cancelled";
    case PF_SY_NOT_SUPPORTED: return "not_supported";
    case PF_SY_GOFILE: return "gofile";
    default: return "fail";
    }
}

static int host_ok(const char *s) {
    size_t i, n, lab = 0;
    int dots = 0;
    if (!s) return 0;
    n = strlen(s);
    if (n < 1 || n > 253) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '.') {
            if (lab == 0) return 0;
            lab = 0;
            dots++;
            continue;
        }
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-'))
            return 0;
        if (++lab > 63) return 0;
    }
    return lab > 0 && dots > 0;
}

static int id_ok(const char *s) {
    size_t i, n;
    if (!s) return 0;
    n = strlen(s);
    if (n < 1 || n > 63) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

static int sid_ok(const char *s) {
    return id_ok(s);
}

static const char *skip_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
}

static const char *json_value(const char *s, const char *end, const char *key) {
    const char *p = s;
    size_t klen = strlen(key);
    int in = 0, esc = 0;
    while (p < end) {
        char c = *p;
        if (in) {
            if (esc) esc = 0;
            else if (c == '\\') esc = 1;
            else if (c == '"') in = 0;
            p++;
            continue;
        }
        if (c == '"') {
            if ((size_t)(end - (p + 1)) >= klen + 1 && memcmp(p + 1, key, klen) == 0 &&
                p[1 + klen] == '"') {
                const char *v = skip_ws(p + 2 + klen, end);
                if (v < end && *v == ':') return skip_ws(v + 1, end);
            }
            in = 1;
        }
        p++;
    }
    return NULL;
}

static int json_str(const char *v, const char *end, char *out, size_t n) {
    size_t i = 0;
    if (!v || v >= end || *v != '"' || n == 0) return -1;
    v++;
    while (v < end) {
        unsigned char c = (unsigned char)*v++;
        if (c == '"') {
            out[i] = 0;
            return 0;
        }
        if (c == '\\') {
            if (v >= end) return -1;
            c = (unsigned char)*v++;
            if (c == 'n') c = '\n';
            else if (c == 't') c = '\t';
            else if (c != '"' && c != '\\' && c != '/') return -1;
        }
        if (c == '\r' || c == '\n') return -1;
        if (i + 1 >= n) return -1;
        out[i++] = (char)c;
    }
    return -1;
}

static int json_code(const char *s, size_t n, int *code) {
    const char *v = json_value(s, s + n, "code");
    char *end = NULL;
    long vnum;
    if (!v || !code) return 0;
    if (*v == '"') return 0;
    vnum = strtol(v, &end, 10);
    if (end == v) return 0;
    *code = (int)vnum;
    return 1;
}

static int urlenc(const char *s, char *out, size_t n) {
    static const char hex[] = "0123456789ABCDEF";
    size_t i = 0;
    if (!s || !out || n == 0) return -1;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        int raw = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (raw) {
            if (i + 1 >= n) return -1;
            out[i++] = (char)c;
        } else {
            if (i + 3 >= n) return -1;
            out[i++] = '%';
            out[i++] = hex[c >> 4];
            out[i++] = hex[c & 15];
        }
    }
    out[i] = 0;
    return 0;
}

/* JSON string. Escapes " and \. Refuses controls. Empty input is "". */
static int json_quote(const char *s, char *out, size_t n) {
    size_t i = 0;
    if (!s || !out || n < 3) return -1;
    out[i++] = '"';
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x20 || c == 0x7f) return -1;
        if (c == '"' || c == '\\') {
            if (i + 2 >= n) return -1;
            out[i++] = '\\';
            out[i++] = (char)c;
        } else {
            if (i + 1 >= n) return -1;
            out[i++] = (char)c;
        }
    }
    if (i + 1 >= n) return -1;
    out[i++] = '"';
    out[i] = 0;
    return 0;
}

static int lower_eq(const char *s, size_t n, const char *lit) {
    size_t i;
    for (i = 0; lit[i]; i++) {
        unsigned char c;
        if (i >= n) return 0;
        c = (unsigned char)s[i];
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        if (c != (unsigned char)lit[i]) return 0;
    }
    return i == n;
}

static int contains_ci(const char *s, size_t n, const char *lit) {
    size_t ln = strlen(lit);
    size_t i;
    if (ln == 0 || n < ln) return 0;
    for (i = 0; i + ln <= n; i++) {
        if (lower_eq(s + i, ln, lit)) return 1;
    }
    return 0;
}

static int is_alnum_c(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

/* One DNS label: 1–63, letters, digits, hyphen, no leading or trailing hyphen. */
static int label_ok(const char *s, size_t n) {
    size_t i;
    if (n < 1 || n > 63) return 0;
    if (s[0] == '-' || s[n - 1] == '-') return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(is_alnum_c(c) || c == '-')) return 0;
    }
    return 1;
}

static int qc_id_ok(const char *s) {
    if (!s || !s[0]) return 0;
    return label_ok(s, strlen(s));
}

static int share_code_ok(const char *s) {
    size_t i, n;
    if (!s) return 0;
    n = strlen(s);
    if (n < 6 || n > 64) return 0;
    for (i = 0; i < n; i++) {
        if (!is_alnum_c((unsigned char)s[i])) return 0;
    }
    return 1;
}

static int is_ipv4(const char *s, size_t n) {
    int parts = 0;
    size_t i = 0;
    if (n == 0 || n > 15) return 0;
    while (i < n && parts < 4) {
        unsigned int v = 0;
        int digits = 0;
        if (s[i] < '0' || s[i] > '9') return 0;
        while (i < n && s[i] >= '0' && s[i] <= '9') {
            v = v * 10u + (unsigned)(s[i] - '0');
            if (v > 255) return 0;
            i++;
            digits++;
            if (digits > 3) return 0;
        }
        parts++;
        if (parts == 4) return i == n;
        if (i >= n || s[i] != '.') return 0;
        i++;
    }
    return 0;
}

static int host_is_gofile(const char *host, size_t n) {
    /* gofile.me is 9 characters. A subdomain ends with ".gofile.me". */
    if (lower_eq(host, n, "gofile.me")) return 1;
    if (n >= 11 && host[n - 10] == '.' && lower_eq(host + (n - 9), 9, "gofile.me")) return 1;
    return 0;
}

/* 0 when the host is not an exact QuickConnect form. Writes the ID on success. */
static int qc_host_id(const char *host, size_t n, char *qc_id, size_t qc_n) {
    const char *lab[5];
    size_t ln[5];
    int count = 0;
    size_t i = 0;
    const char *id;
    size_t idn;
    if (n == 0 || host[n - 1] == '.') return 0;
    while (i < n) {
        size_t start = i;
        if (count >= 5) return 0;
        while (i < n && host[i] != '.') i++;
        if (i == start) return 0;
        lab[count] = host + start;
        ln[count] = i - start;
        count++;
        if (i < n && host[i] == '.') i++;
    }
    if (count == 3 && lower_eq(lab[1], ln[1], "quickconnect") && lower_eq(lab[2], ln[2], "to")) {
        id = lab[0];
        idn = ln[0];
    } else if (count == 4 && lower_eq(lab[2], ln[2], "quickconnect") && lower_eq(lab[3], ln[3], "to") &&
               label_ok(lab[1], ln[1])) {
        id = lab[0];
        idn = ln[0];
    } else {
        return 0;
    }
    if (!label_ok(id, idn) || idn + 1 > qc_n) return 0;
    memcpy(qc_id, id, idn);
    qc_id[idn] = 0;
    return 1;
}

/* Extra path after the share code: safe segments only. Stops at ? or #. */
static int extra_path_ok(const char *p) {
    if (*p == 0 || *p == '?' || *p == '#') return 1;
    if (*p != '/') return 0;
    while (*p && *p != '?' && *p != '#') {
        const char *seg;
        size_t sl;
        if (*p != '/') return 0;
        p++;
        seg = p;
        while (*p && *p != '/' && *p != '?' && *p != '#') {
            unsigned char c = (unsigned char)*p;
            if (c == '\\' || c == ' ' || c == '@' || c == '%' || c < 0x20 || c == 0x7f) return 0;
            p++;
        }
        sl = (size_t)(p - seg);
        if (sl == 0) return 0;
        if (sl == 1 && seg[0] == '.') return 0;
        if (sl == 2 && seg[0] == '.' && seg[1] == '.') return 0;
    }
    return 1;
}

static int path_share_code(const char *path, char *sharing, size_t sharing_n) {
    const char *code;
    size_t cn = 0, i;
    if (!path || path[0] != '/') return 0;
    if (strncmp(path, "/photo/mo/sharing/", 18) == 0) code = path + 18;
    else if (strncmp(path, "/mo/sharing/", 12) == 0) code = path + 12;
    else return 0;
    while (code[cn] && code[cn] != '/' && code[cn] != '?' && code[cn] != '#') cn++;
    if (cn < 6 || cn > 64 || cn + 1 > sharing_n) return 0;
    for (i = 0; i < cn; i++) {
        if (!is_alnum_c((unsigned char)code[i])) return 0;
    }
    if (!extra_path_ok(code + cn)) return 0;
    memcpy(sharing, code, cn);
    sharing[cn] = 0;
    return 1;
}

int pf_synology_parse_share_url(const char *url, char *qc_id, size_t qc_n,
                                char *sharing_id, size_t sharing_n) {
    char buf[257];
    const char *auth, *auth_end, *hostport, *path, *host;
    size_t n, i, host_n;
    int has_user = 0, has_scheme = 0, https = 0, saw_port = 0;
    char portbuf[8];
    char qc[64], share[65];

    if (qc_id && qc_n > 0) qc_id[0] = 0;
    if (sharing_id && sharing_n > 0) sharing_id[0] = 0;
    if (!url || !qc_id || qc_n < 64 || !sharing_id || sharing_n < 65) return PF_SHARE_URL_BAD;

    while (*url == ' ' || *url == '\t') url++;
    n = strlen(url);
    while (n > 0 && (url[n - 1] == ' ' || url[n - 1] == '\t' || url[n - 1] == '\r' || url[n - 1] == '\n'))
        n--;
    if (n == 0 || n > 256) return PF_SHARE_URL_BAD;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c < 0x20 || c == 0x7f) return PF_SHARE_URL_BAD;
    }
    memcpy(buf, url, n);
    buf[n] = 0;

    {
        const char *sep = strstr(buf, "://");
        if (sep) {
            has_scheme = 1;
            https = lower_eq(buf, (size_t)(sep - buf), "https");
            auth = sep + 3;
        } else {
            auth = buf;
        }
    }
    if (!auth[0]) return PF_SHARE_URL_BAD;

    auth_end = auth;
    while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#') auth_end++;
    path = (*auth_end == '/') ? auth_end : NULL;

    {
        const char *at = NULL;
        const char *q;
        for (q = auth; q < auth_end; q++) {
            if (*q == '@') at = q;
        }
        if (at) {
            has_user = 1;
            hostport = at + 1;
        } else {
            hostport = auth;
        }
    }
    if (hostport >= auth_end) return PF_SHARE_URL_BAD;
    if (hostport[0] == '[') return PF_SHARE_URL_BAD;

    {
        int colons = 0;
        const char *c;
        const char *colon = NULL;
        for (c = hostport; c < auth_end; c++) {
            if (*c == ':') {
                colons++;
                colon = c;
            }
        }
        if (colons > 1) return PF_SHARE_URL_BAD;
        if (colons == 1) {
            size_t pn;
            host = hostport;
            host_n = (size_t)(colon - hostport);
            saw_port = 1;
            pn = (size_t)(auth_end - colon - 1);
            if (pn == 0 || pn >= sizeof portbuf) return PF_SHARE_URL_BAD;
            memcpy(portbuf, colon + 1, pn);
            portbuf[pn] = 0;
        } else {
            host = hostport;
            host_n = (size_t)(auth_end - hostport);
        }
    }
    if (host_n == 0 || host_n > 253) return PF_SHARE_URL_BAD;

    /* gofile.me is rejected before scheme, userinfo, and port, and is never fetched. */
    if (host_is_gofile(host, host_n)) return PF_SHARE_URL_GOFILE;
    if (has_user) return PF_SHARE_URL_BAD;
    if (!has_scheme || !https) return PF_SHARE_URL_BAD;
    if (saw_port && strcmp(portbuf, "443") != 0) return PF_SHARE_URL_BAD;
    if (is_ipv4(host, host_n)) return PF_SHARE_URL_BAD;

    if (qc_host_id(host, host_n, qc, sizeof qc)) {
        if (!path || !path_share_code(path, share, sizeof share)) return PF_SHARE_URL_BAD;
        memcpy(qc_id, qc, strlen(qc) + 1);
        memcpy(sharing_id, share, strlen(share) + 1);
        return PF_SHARE_URL_OK;
    }
    if (contains_ci(host, host_n, "quickconnect")) return PF_SHARE_URL_BAD;
    {
        char htmp[254];
        if (host_n >= sizeof htmp) return PF_SHARE_URL_BAD;
        memcpy(htmp, host, host_n);
        htmp[host_n] = 0;
        if (host_ok(htmp)) return PF_SHARE_URL_NOT_SUPPORTED;
    }
    return PF_SHARE_URL_BAD;
}

/* Format skips in the current hour. fail_count stays the password backoff. */
static int g_skip_n;
static time_t g_skip_since;
static int g_photo_problem;

static void write_state(int st, time_t until, int fails) {
    char buf[512];
    int n = snprintf(buf, sizeof buf,
                     "state=%s\nbackoff_until=%ld\nfail_count=%d\n"
                     "skip_n=%d\nskip_since=%ld\nphoto_problem=%d\n",
                     pf_synology_state_name(st), (long)until, fails,
                     g_skip_n, (long)g_skip_since, g_photo_problem);
    if (n < 0 || (size_t)n >= sizeof buf) return;
    if (pf_config_write(state_file, buf, (size_t)n, 0) != 0)
        pf_logf("synology state write failed");
}

static void read_backoff(time_t *until, int *fails) {
    char buf[512];
    size_t n = 0;
    char *p;
    *until = 0;
    *fails = 0;
    if (pf_config_read(state_file, buf, sizeof buf, &n) != 0) return;
    buf[n < sizeof buf ? n : sizeof buf - 1] = 0;
    p = strstr(buf, "backoff_until=");
    if (p) *until = (time_t)strtol(p + 14, NULL, 10);
    p = strstr(buf, "fail_count=");
    if (p) *fails = atoi(p + 11);
    if (*fails < 0) *fails = 0;
}

static void load_skip_window(void) {
    char buf[512];
    size_t n = 0;
    char *p;
    g_skip_n = 0;
    g_skip_since = 0;
    g_photo_problem = 0;
    if (pf_config_read(state_file, buf, sizeof buf, &n) != 0) return;
    if (n >= sizeof buf) n = sizeof buf - 1;
    buf[n] = 0;
    p = strstr(buf, "skip_n=");
    if (p) g_skip_n = atoi(p + 7);
    p = strstr(buf, "skip_since=");
    if (p) g_skip_since = (time_t)strtol(p + 11, NULL, 10);
    p = strstr(buf, "photo_problem=");
    if (p) g_photo_problem = atoi(p + 14) ? 1 : 0;
    if (g_skip_n < 0) g_skip_n = 0;
    if (g_skip_n > 100000) g_skip_n = 100000;
}

static void add_skips(int add) {
    time_t now;
    if (add <= 0) return;
    now = pf_clock_now();
    if (g_skip_since == 0 || now < g_skip_since || (now - g_skip_since) >= 3600) {
        g_skip_since = now;
        g_skip_n = 0;
    }
    if (add >= 100000 || g_skip_n > 100000 - add) g_skip_n = 100000;
    else g_skip_n += add;
    if (g_skip_n >= 3) g_photo_problem = 1;
}

static void clear_skips(void) {
    g_skip_n = 0;
    g_skip_since = 0;
    g_photo_problem = 0;
}

static int map_http(int r) {
    if (r == PF_HTTP_OK) return PF_SY_OK;
    if (r == PF_HTTP_CLOCK) return PF_SY_CLOCK_CLOSED;
    if (r == PF_HTTP_NO_RESOLVER) return PF_SY_NO_RESOLVER;
    if (r == PF_HTTP_TLS) return PF_SY_TLS_FAILED;
    if (r == PF_HTTP_CANCEL) return PF_SY_CANCELLED;
    if (r == PF_HTTP_TIMEOUT || r == PF_HTTP_DNS || r == PF_HTTP_IO) return PF_SY_UNREACHABLE;
    return PF_SY_FAIL;
}

static int fill_dns(const pf_sy_cfg *cfg, pf_dns_cfg *d) {
    memset(d, 0, sizeof *d);
    d->resolv_path = cfg->resolv_path[0] ? cfg->resolv_path : NULL;
    d->allow_explicit = cfg->allow_public_resolver ? 1 : 0;
    d->explicit_ns = cfg->resolver[0] ? cfg->resolver : NULL;
    d->timeout_ms = 2000;
    d->retries = 1;
    d->cancel = cfg->cancel;
    return 0;
}

static int resolve_ca(const pf_sy_cfg *cfg, char *out, size_t n) {
    if (cfg->ca_path[0]) {
        snprintf(out, n, "%s", cfg->ca_path);
        return 0;
    }
    if (access("/etc/ssl/certs/pf1007-ca.pem", R_OK) == 0) {
        snprintf(out, n, "/etc/ssl/certs/pf1007-ca.pem");
        return 0;
    }
    if (access("/usr/share/pf1007/pf1007-ca.pem", R_OK) == 0) {
        snprintf(out, n, "/usr/share/pf1007/pf1007-ca.pem");
        return 0;
    }
    pf_logf("synology ca bundle missing");
    return -1;
}

static int https_post(pf_https *h, const char *path, const char *ctype, const char *body,
                      const char *extra, char *mem, size_t cap, pf_http_resp *resp) {
    pf_http_req req;
    memset(&req, 0, sizeof req);
    memset(resp, 0, sizeof *resp);
    req.method = "POST";
    req.path = path;
    req.content_type = ctype;
    req.body = body;
    req.body_len = body ? strlen(body) : 0;
    req.extra_headers = extra;
    req.out_mem = mem;
    req.out_cap = cap;
    req.max_body = cap;
    return pf_https_request(h, &req, resp);
}

static int open_https(const pf_sy_cfg *cfg, const char *host, const char *ca, pf_https **out) {
    pf_https_cfg hc;
    pf_dns_cfg dns;
    memset(&hc, 0, sizeof hc);
    fill_dns(cfg, &dns);
    hc.host = host;
    hc.port = cfg->https_port;
    hc.ca_path = ca;
    hc.dns = &dns;
    hc.cancel = cfg->cancel;
    return pf_https_open(out, &hc);
}

static int do_login(const pf_sy_cfg *cfg, pf_https *h, char *sid, size_t sid_n) {
    char qid[192], qpw[800], body[1100];
    char quoted_id[80], quoted_pw[320];
    char *mem;
    pf_http_resp resp;
    int r, code = 0;
    mem = (char *)malloc(8192);
    if (!mem) return PF_SY_FAIL;
    /* Empty password still logs in. JSON "" is urlencoded as %22%22.
       Sharing.Login is what issues sharing_sid, so login is not skipped. */
    if (json_quote(cfg->sharing_id, quoted_id, sizeof quoted_id) != 0 ||
        json_quote(cfg->password, quoted_pw, sizeof quoted_pw) != 0) {
        free(mem);
        return PF_SY_FAIL;
    }
    if (urlenc(quoted_id, qid, sizeof qid) != 0 || urlenc(quoted_pw, qpw, sizeof qpw) != 0) {
        free(mem);
        return PF_SY_FAIL;
    }
    snprintf(body, sizeof body,
             "api=SYNO.Core.Sharing.Login&method=login&version=1&sharing_id=%s&password=%s",
             qid, qpw);
    r = https_post(h, "/webapi/entry.cgi", "application/x-www-form-urlencoded", body, NULL,
                   mem, 8192, &resp);
    pf_wipe(body, sizeof body);
    pf_wipe(qpw, sizeof qpw);
    pf_wipe(quoted_pw, sizeof quoted_pw);
    if (r != PF_HTTP_OK) {
        free(mem);
        return map_http(r);
    }
    if (resp.status != 200) {
        free(mem);
        return PF_SY_UNREACHABLE;
    }
    mem[resp.body_len < 8191 ? resp.body_len : 8191] = 0;
    if (json_code(mem, strlen(mem), &code) && code == 1001) {
        free(mem);
        return PF_SY_WRONG_PASSWORD;
    }
    if (json_code(mem, strlen(mem), &code) && code != 0) {
        free(mem);
        return PF_SY_AUTH_FAILED;
    }
    free(mem);
    if (!resp.have_sid || !sid_ok(resp.sharing_sid)) return PF_SY_AUTH_FAILED;
    snprintf(sid, sid_n, "%s", resp.sharing_sid);
    pf_wipe(resp.sharing_sid, sizeof resp.sharing_sid);
    return PF_SY_OK;
}

static int parse_items(const char *s, size_t n, item_t *items, int cap, int *out_n) {
    const char *end = s + n;
    const char *p = json_value(s, end, "list");
    *out_n = 0;
    if (!p || *p != '[') return -1;
    p++;
    while (p < end) {
        const char *obj;
        int depth = 0, in = 0, esc = 0;
        p = skip_ws(p, end);
        if (p < end && *p == ']') return 0;
        if (p >= end || *p != '{') return -1;
        obj = p;
        for (; p < end; p++) {
            char c = *p;
            if (in) {
                if (esc) esc = 0;
                else if (c == '\\') esc = 1;
                else if (c == '"') in = 0;
                continue;
            }
            if (c == '"') in = 1;
            else if (c == '{') depth++;
            else if (c == '}') {
                depth--;
                if (depth == 0) {
                    p++;
                    break;
                }
            }
        }
        if (depth != 0) return -1;
        if (*out_n < cap) {
            item_t *it = &items[*out_n];
            const char *v;
            memset(it, 0, sizeof *it);
            v = json_value(obj, p, "type");
            if (v) json_str(v, p, it->type, sizeof it->type);
            v = json_value(obj, p, "id");
            if (v && *v == '"') json_str(v, p, it->id, sizeof it->id);
            else if (v && isdigit((unsigned char)*v)) {
                size_t i = 0;
                while (v < p && isdigit((unsigned char)*v) && i + 1 < sizeof it->id) it->id[i++] = *v++;
                it->id[i] = 0;
            }
            v = json_value(obj, p, "cache_key");
            if (v) json_str(v, p, it->cache_key, sizeof it->cache_key);
            (*out_n)++;
        }
        p = skip_ws(p, end);
        if (p < end && *p == ',') p++;
    }
    return -1;
}

static void stem_of(const char *id, char *out, size_t n) {
    size_t j;
    snprintf(out, n, "sy-%s", id);
    for (j = 0; out[j]; j++) {
        unsigned char c = (unsigned char)out[j];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
            out[j] = '_';
    }
}

static int rendition_ready(const char *dir, const char *stem) {
    char land[512], port[512], js[512], buf[2048];
    FILE *f;
    size_t n;
    snprintf(land, sizeof land, "%s/%s.land.jpg", dir, stem);
    snprintf(port, sizeof port, "%s/%s.port.jpg", dir, stem);
    snprintf(js, sizeof js, "%s/%s.json", dir, stem);
    if (access(land, R_OK) != 0 || access(port, R_OK) != 0) return 0;
    f = fopen(js, "rb");
    if (!f) return 0;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    if (n == 0 || strstr(buf, "\"error\"")) return 0;
    return 1;
}

static void unlink_rendition(const char *dir, const char *stem) {
    char p[512];
    snprintf(p, sizeof p, "%s/%s.land.jpg", dir, stem);
    unlink(p);
    snprintf(p, sizeof p, "%s/%s.port.jpg", dir, stem);
    unlink(p);
    snprintf(p, sizeof p, "%s/%s.json", dir, stem);
    unlink(p);
}

static int index_load(const char *dir, row_t *rows, int cap, int *n) {
    char path[512], line[256];
    FILE *f;
    *n = 0;
    snprintf(path, sizeof path, "%s/synology.index", dir);
    f = fopen(path, "rb");
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        char *tab1, *tab2, *nl;
        row_t *r;
        if (*n >= cap) break;
        nl = strchr(line, '\n');
        if (nl) *nl = 0;
        tab1 = strchr(line, '\t');
        if (!tab1) continue;
        *tab1 = 0;
        tab2 = strchr(tab1 + 1, '\t');
        if (!tab2) continue;
        *tab2 = 0;
        {
            char *tab3 = strchr(tab2 + 1, '\t');
            if (tab3) *tab3 = 0;
            r = &rows[*n];
            memset(r, 0, sizeof *r);
            snprintf(r->id, sizeof r->id, "%s", line);
            snprintf(r->cache_key, sizeof r->cache_key, "%s", tab1 + 1);
            snprintf(r->stem, sizeof r->stem, "%s", tab2 + 1);
            if (tab3) {
                r->fails = atoi(tab3 + 1);
                if (r->fails < 0) r->fails = 0;
                if (r->fails > 100) r->fails = 100;
            }
        }
        if (!id_ok(r->id)) continue;
        (*n)++;
    }
    fclose(f);
    return 0;
}

static int index_write(const char *dir, const row_t *rows, int n) {
    char path[512], tmp[512];
    FILE *f;
    int i, fd;
    snprintf(path, sizeof path, "%s/synology.index", dir);
    snprintf(tmp, sizeof tmp, "%s/synology.index.tmp", dir);
    f = fopen(tmp, "wb");
    if (!f) return -1;
    for (i = 0; i < n; i++) {
        if (fprintf(f, "%s\t%s\t%s\t%d\n", rows[i].id, rows[i].cache_key, rows[i].stem, rows[i].fails) < 0) {
            fclose(f);
            unlink(tmp);
            return -1;
        }
    }
    fflush(f);
    fd = fileno(f);
    if (fd >= 0) fsync(fd);
    if (fclose(f) != 0) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static row_t *find_row(row_t *rows, int n, const char *id) {
    int i;
    for (i = 0; i < n; i++) {
        if (strcmp(rows[i].id, id) == 0) return &rows[i];
    }
    return NULL;
}

static int file_kind(const char *path) {
    FILE *f;
    unsigned char b[8];
    size_t n;
    f = fopen(path, "rb");
    if (!f) return 0;
    n = fread(b, 1, sizeof b, f);
    fclose(f);
    if (n >= 2 && b[0] == 0xFF && b[1] == 0xD8) return 1;
    if (n >= 4 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') return 2;
    return 0;
}

static void clear_stage(const char *stage) {
    DIR *d = opendir(stage);
    struct dirent *de;
    if (!d) return;
    while ((de = readdir(d)) != NULL) {
        char p[512];
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        snprintf(p, sizeof p, "%s/%s", stage, de->d_name);
        unlink(p);
    }
    closedir(d);
    rmdir(stage);
}

static int publish(const char *stage, const char *photo, const char *stem) {
    const char *suf[3] = {".land.jpg", ".port.jpg", ".json"};
    int i;
    for (i = 0; i < 3; i++) {
        char a[512], b[512];
        snprintf(a, sizeof a, "%s/%s%s", stage, stem, suf[i]);
        snprintf(b, sizeof b, "%s/%s%s", photo, stem, suf[i]);
        if (rename(a, b) != 0) return -1;
    }
    return 0;
}

static int download_one(pf_sy_cfg *cfg, pf_https *h, const char *sid, const item_t *it,
                        const char *stem) {
    char qid[192], qkey[320], qshare[192];
    char quoted[80];
    char path[1024];
    char stage[512], src[512], jpg[512], extra[512];
    pf_http_req req;
    pf_http_resp resp;
    FILE *f;
    int r, kind;
    snprintf(stage, sizeof stage, "%s/.sy-stage-%s", cfg->photo_dir, stem);
    clear_stage(stage);
    if (mkdir(stage, 0700) != 0 && errno != EEXIST) return PF_SY_FAIL;
    if (urlenc(it->id, qid, sizeof qid) != 0 || urlenc(it->cache_key, qkey, sizeof qkey) != 0)
        return PF_SY_FAIL;
    if (json_quote(cfg->sharing_id, quoted, sizeof quoted) != 0) return PF_SY_FAIL;
    if (urlenc(quoted, qshare, sizeof qshare) != 0) return PF_SY_FAIL;
    snprintf(path, sizeof path,
             "/webapi/entry.cgi?api=SYNO.Foto.Thumbnail&method=get&version=2"
             "&id=%s&cache_key=%s&type=unit&size=xl&_sharing_id=%s",
             qid, qkey, qshare);
    snprintf(extra, sizeof extra, "X-SYNO-SHARING: %s\r\nCookie: sharing_sid=%s\r\n",
             cfg->sharing_id, sid);
    snprintf(src, sizeof src, "%s/%s.bin", stage, stem);
    f = fopen(src, "wb");
    if (!f) {
        pf_wipe(extra, sizeof extra);
        return PF_SY_FAIL;
    }
    memset(&req, 0, sizeof req);
    req.method = "GET";
    req.path = path;
    req.extra_headers = extra;
    req.out_file = f;
    req.max_body = 16 * 1024 * 1024;
    r = pf_https_request(h, &req, &resp);
    fclose(f);
    pf_wipe(extra, sizeof extra);
    if (r != PF_HTTP_OK || resp.status != 200) {
        unlink(src);
        if (r != PF_HTTP_OK) return map_http(r);
        return PF_SY_FAIL;
    }
    snprintf(jpg, sizeof jpg, "%s/%s.jpg", stage, stem);
    kind = file_kind(src);
    /* JPEG SOI is accepted whatever Content-Type says and whatever the item
       was named. A real non-JPEG body is a format skip, not a sync failure.
       API JSON errors stay failures and are not counted as skips. */
    if (kind != 1) {
        int png_body = (kind == 2);
        if (kind == 0) {
            char errb[2048];
            FILE *ef = fopen(src, "rb");
            size_t n = 0;
            int code = 0;
            if (ef) {
                n = fread(errb, 1, sizeof errb - 1, ef);
                fclose(ef);
            }
            errb[n] = 0;
            if (json_code(errb, n, &code) && code == 101) {
                unlink(src);
                clear_stage(stage);
                return 101;
            }
            if (json_code(errb, n, &code) && code != 0) {
                unlink(src);
                clear_stage(stage);
                return PF_SY_FAIL;
            }
        }
        if (png_body) (void)pf_png_file_to_jpeg(src, jpg);
        if (png_body || strcmp(resp.content_type, "image/png") == 0)
            pf_logf("synology png skipped; no pinned png decoder");
        else
            pf_logf("synology skip non-jpeg body");
        unlink(src);
        clear_stage(stage);
        return SY_ITEM_SKIP;
    }
    if (rename(src, jpg) != 0) {
        unlink(src);
        return PF_SY_FAIL;
    }
    if (pf_prescale_file(jpg, stage, stem, "synology") != 0 ||
        !rendition_ready(stage, stem)) {
        pf_logf("synology prescale failed");
        clear_stage(stage);
        return PF_SY_FAIL;
    }
    unlink(jpg);
    if (publish(stage, cfg->photo_dir, stem) != 0) {
        clear_stage(stage);
        return PF_SY_FAIL;
    }
    clear_stage(stage);
    return PF_SY_OK;
}

static int list_page(pf_sy_cfg *cfg, pf_https *h, const char *sid, int offset,
                     item_t *items, int *n_items) {
    char add[128], body[512], extra[512];
    char *mem;
    pf_http_resp resp;
    int r, code = 0;
    const char *raw = "[\"thumbnail\",\"resolution\",\"orientation\"]";
    *n_items = 0;
    if (urlenc(raw, add, sizeof add) != 0) return PF_SY_FAIL;
    snprintf(body, sizeof body,
             "api=SYNO.Foto.Browse.Item&method=list&version=1&offset=%d&limit=100"
             "&additional=%s&sort_by=takentime",
             offset, add);
    snprintf(extra, sizeof extra, "X-SYNO-SHARING: %s\r\nCookie: sharing_sid=%s\r\n",
             cfg->sharing_id, sid);
    mem = (char *)malloc(JSON_CAP);
    if (!mem) {
        pf_wipe(extra, sizeof extra);
        return PF_SY_FAIL;
    }
    r = https_post(h, "/webapi/entry.cgi", "application/x-www-form-urlencoded", body, extra,
                   mem, JSON_CAP, &resp);
    pf_wipe(extra, sizeof extra);
    if (r != PF_HTTP_OK) {
        free(mem);
        return map_http(r);
    }
    if (resp.body_len < JSON_CAP) mem[resp.body_len] = 0;
    else mem[JSON_CAP - 1] = 0;
    if (json_code(mem, resp.body_len, &code) && code == 101) {
        free(mem);
        return 101;
    }
    if (json_code(mem, resp.body_len, &code) && code != 0) {
        free(mem);
        return PF_SY_FAIL;
    }
    if (resp.status != 200 || parse_items(mem, resp.body_len, items, PAGE_CAP, n_items) != 0) {
        free(mem);
        return PF_SY_FAIL;
    }
    free(mem);
    return PF_SY_OK;
}

static int note_wrong_password(void) {
    time_t until = 0, now;
    int fails = 0;
    long delay = 2;
    int i;
    read_backoff(&until, &fails);
    fails++;
    for (i = 1; i < fails && delay < BACKOFF_CAP; i++) {
        delay *= 2;
        if (delay > BACKOFF_CAP) delay = BACKOFF_CAP;
    }
    now = pf_clock_now();
    until = now + (time_t)delay;
    write_state(PF_SY_WRONG_PASSWORD, until, fails);
    pf_logf("synology wrong password; backing off %ld s", delay);
    return PF_SY_WRONG_PASSWORD;
}

static int sync_inner(pf_sy_cfg *cfg) {
    char ca[512], qc[256], region[64], relay[256], sid[128];
    char *mem = NULL;
    pf_https *qc_h = NULL, *relay_h = NULL;
    pf_dns_cfg dns;
    pf_sntp_cfg sntp;
    row_t *rows = NULL;
    item_t *page = NULL;
    int nrows = 0, st, code = 0, complete = 1, offset = 0, relogin = 0;
    int pass_skips = 0, saw_list = 0;
    time_t backoff_until = 0;
    int fails = 0;
    const char *ntp_host;
    sid[0] = 0;
    if (!cfg || !cfg->photo_dir[0]) return PF_SY_FAIL;
    if (cfg->cancel && cfg->cancel()) return PF_SY_CANCELLED;
    if (!qc_id_ok(cfg->qc_id) || !share_code_ok(cfg->sharing_id) || strlen(cfg->password) > 64)
        return PF_SY_BAD_CONFIG;
    load_skip_window();
    read_backoff(&backoff_until, &fails);
    if (backoff_until > pf_clock_now()) {
        write_state(PF_SY_WRONG_PASSWORD, backoff_until, fails);
        pf_logf("synology wrong password; still backing off");
        return PF_SY_WRONG_PASSWORD;
    }
    fill_dns(cfg, &dns);
    ntp_host = (cfg->n_ntp > 0 && cfg->ntp[0][0]) ? cfg->ntp[0] : "pool.ntp.org";
    {
        pf_dns_addr throwaway[1];
        int tn = 0;
        int ds = pf_dns_resolve(&dns, ntp_host, throwaway, 1, &tn);
        if (ds == PF_DNS_NO_RESOLVER) {
            write_state(PF_SY_NO_RESOLVER, 0, fails);
            pf_logf("synology no resolver");
            return PF_SY_NO_RESOLVER;
        }
    }
    memset(&sntp, 0, sizeof sntp);
    if (cfg->n_ntp > 0) {
        int i;
        sntp.n_hosts = cfg->n_ntp > 3 ? 3 : cfg->n_ntp;
        for (i = 0; i < sntp.n_hosts; i++) sntp.hosts[i] = cfg->ntp[i];
    }
    sntp.port = cfg->ntp_port;
    sntp.resolv_path = dns.resolv_path;
    sntp.allow_explicit = dns.allow_explicit;
    sntp.explicit_ns = dns.explicit_ns;
    sntp.timeout_ms = 2000;
    sntp.cancel = cfg->cancel;
    st = pf_sntp_sync(&sntp, NULL);
    if (cfg->cancel && cfg->cancel()) return PF_SY_CANCELLED;
    if (!pf_clock_ready()) {
        write_state(PF_SY_CLOCK_CLOSED, 0, fails);
        if (st == PF_SNTP_DENIED) pf_logf("synology clock gate closed; settime denied");
        else pf_logf("synology clock gate closed");
        return PF_SY_CLOCK_CLOSED;
    }
    if (resolve_ca(cfg, ca, sizeof ca) != 0) {
        write_state(PF_SY_TLS_FAILED, 0, fails);
        return PF_SY_TLS_FAILED;
    }
    snprintf(qc, sizeof qc, "%s", cfg->qc_host[0] ? cfg->qc_host : "global.quickconnect.to");
    if (!host_ok(qc)) return PF_SY_BAD_CONFIG;
    st = open_https(cfg, qc, ca, &qc_h);
    if (st != PF_HTTP_OK) {
        st = map_http(st);
        write_state(st, 0, fails);
        return st;
    }
    mem = (char *)malloc(8192);
    if (!mem) {
        st = PF_SY_FAIL;
        goto done;
    }
    {
        char body[512];
        pf_http_resp resp;
        snprintf(body, sizeof body,
                 "[{\"version\":1,\"command\":\"get_server_info\",\"stop_when_error\":false,"
                 "\"stop_when_success\":false,\"id\":\"%s\",\"serverID\":\"%s\"}]",
                 cfg->qc_id, cfg->qc_id);
        st = https_post(qc_h, "/Serv.php", "application/json", body, NULL, mem, 8192, &resp);
        if (st != PF_HTTP_OK || resp.status != 200) {
            st = st != PF_HTTP_OK ? map_http(st) : PF_SY_UNREACHABLE;
            goto done;
        }
        if (resp.body_len < 8191) mem[resp.body_len] = 0;
        else mem[8191] = 0;
        if (json_code(mem, resp.body_len, &code) && code != 0) {
            st = PF_SY_UNREACHABLE;
            goto done;
        }
        {
            const char *ev = json_value(mem, mem + strlen(mem), "errno");
            if (ev && atoi(ev) != 0) {
                st = PF_SY_UNREACHABLE;
                goto done;
            }
        }
        {
            const char *v = json_value(mem, mem + strlen(mem), "relay_region");
            if (!v || json_str(v, mem + strlen(mem), region, sizeof region) != 0 || !id_ok(region)) {
                pf_logf("synology relay region missing");
                st = PF_SY_UNREACHABLE;
                goto done;
            }
        }
    }
    pf_https_close(qc_h);
    qc_h = NULL;
    snprintf(relay, sizeof relay, "%s.%s.quickconnect.to", cfg->qc_id, region);
    if (!host_ok(relay)) {
        st = PF_SY_FAIL;
        goto done;
    }
    st = open_https(cfg, relay, ca, &relay_h);
    if (st != PF_HTTP_OK) {
        st = map_http(st);
        goto done;
    }
    st = do_login(cfg, relay_h, sid, sizeof sid);
    if (st == PF_SY_WRONG_PASSWORD) {
        st = note_wrong_password();
        goto done;
    }
    if (st != PF_SY_OK) goto done;
    rows = (row_t *)calloc((size_t)INDEX_CAP, sizeof *rows);
    page = (item_t *)calloc((size_t)PAGE_CAP, sizeof *page);
    if (!rows || !page) {
        st = PF_SY_FAIL;
        goto done;
    }
    index_load(cfg->photo_dir, rows, INDEX_CAP, &nrows);
    mkdir(cfg->photo_dir, 0755);
    while (offset < INDEX_CAP) {
        int n_items = 0, i, lr;
        lr = list_page(cfg, relay_h, sid, offset, page, &n_items);
        if (lr == 101 && !relogin) {
            pf_logf("synology session expired; re-login once");
            relogin = 1;
            pf_wipe(sid, sizeof sid);
            sid[0] = 0;
            st = do_login(cfg, relay_h, sid, sizeof sid);
            if (st != PF_SY_OK) goto done;
            continue;
        }
        if (lr == 101) {
            st = PF_SY_AUTH_FAILED;
            goto done;
        }
        if (lr != PF_SY_OK) {
            complete = 0;
            st = lr;
            break;
        }
        saw_list = 1;
        for (i = 0; i < n_items; i++) {
            row_t *row;
            char stem[80];
            int dr;
            if (strcmp(page[i].type, "photo") != 0) {
                pf_logf("synology skip non-photo");
                continue;
            }
            if (!id_ok(page[i].id) || !page[i].cache_key[0]) {
                pf_logf("synology skip item");
                continue;
            }
            if (nrows >= INDEX_CAP && !find_row(rows, nrows, page[i].id)) {
                complete = 0;
                break;
            }
            stem_of(page[i].id, stem, sizeof stem);
            row = find_row(rows, nrows, page[i].id);
            if (row && strcmp(row->cache_key, page[i].cache_key) == 0 && row->fails >= 3) {
                row->seen = 1;
                unlink_rendition(cfg->photo_dir, row->stem);
                pf_logf("synology item left out");
                continue;
            }
            if (row && strcmp(row->cache_key, page[i].cache_key) == 0 &&
                rendition_ready(cfg->photo_dir, row->stem)) {
                row->seen = 1;
                row->fails = 0;
                continue;
            }
            dr = download_one(cfg, relay_h, sid, &page[i], stem);
            if (dr == 101 && !relogin) {
                pf_logf("synology session expired; re-login once");
                relogin = 1;
                pf_wipe(sid, sizeof sid);
                sid[0] = 0;
                st = do_login(cfg, relay_h, sid, sizeof sid);
                if (st != PF_SY_OK) goto done;
                dr = download_one(cfg, relay_h, sid, &page[i], stem);
            }
            if (dr == 101) {
                st = PF_SY_AUTH_FAILED;
                goto done;
            }
            if (dr == SY_ITEM_SKIP) {
                pass_skips++;
                if (!row) {
                    if (nrows >= INDEX_CAP) {
                        complete = 0;
                        break;
                    }
                    row = &rows[nrows++];
                    memset(row, 0, sizeof *row);
                    snprintf(row->id, sizeof row->id, "%s", page[i].id);
                    snprintf(row->stem, sizeof row->stem, "%s", stem);
                }
                if (strcmp(row->cache_key, page[i].cache_key) != 0) {
                    row->fails = 0;
                    snprintf(row->cache_key, sizeof row->cache_key, "%s", page[i].cache_key);
                    snprintf(row->stem, sizeof row->stem, "%s", stem);
                }
                if (row->fails < 100) row->fails++;
                row->seen = 1;
                if (row->fails >= 3) unlink_rendition(cfg->photo_dir, row->stem);
                continue;
            }
            if (dr != PF_SY_OK) {
                if (row) {
                    row->seen = 1;
                    pf_logf("synology item kept after download failure");
                }
                continue;
            }
            if (!row) {
                if (nrows >= INDEX_CAP) {
                    complete = 0;
                    break;
                }
                row = &rows[nrows++];
                memset(row, 0, sizeof *row);
                snprintf(row->id, sizeof row->id, "%s", page[i].id);
            }
            snprintf(row->cache_key, sizeof row->cache_key, "%s", page[i].cache_key);
            snprintf(row->stem, sizeof row->stem, "%s", stem);
            row->seen = 1;
            row->fails = 0;
        }
        if (!complete) break;
        if (n_items < PAGE_CAP) break;
        offset += PAGE_CAP;
        if (offset >= INDEX_CAP) {
            complete = 0;
            break;
        }
    }
    if (complete) {
        int i, w = 0;
        for (i = 0; i < nrows; i++) {
            if (!rows[i].seen) {
                unlink_rendition(cfg->photo_dir, rows[i].stem);
                pf_logf("synology removed item");
                continue;
            }
            if (w != i) rows[w] = rows[i];
            w++;
        }
        nrows = w;
    } else {
        pf_logf("synology list incomplete; keeping local items");
    }
    if (index_write(cfg->photo_dir, rows, nrows) != 0) pf_logf("synology index write failed");
    if (pass_skips > 0) add_skips(pass_skips);
    else if (saw_list && st == PF_SY_OK) clear_skips();
    if (st != PF_SY_OK) goto done;
    write_state(PF_SY_OK, 0, 0);
done:
    if (st != PF_SY_OK && st != PF_SY_WRONG_PASSWORD) write_state(st, 0, fails);
    pf_https_close(qc_h);
    pf_https_close(relay_h);
    free(mem);
    free(rows);
    free(page);
    pf_wipe(sid, sizeof sid);
    return st;
}

int pf_synology_load_file(const char *path, pf_sy_cfg *cfg) {
    int fd, i, bad = 0, url_long = 0;
    int have_url = 0, have_qc = 0, have_share = 0;
    struct stat st;
    char *buf, *line, *save;
    char url_buf[257], file_qc[64], file_share[65];
    ssize_t n;
    url_buf[0] = 0;
    file_qc[0] = 0;
    file_share[0] = 0;
    if (!cfg) return PF_SY_FAIL;
    memset(cfg, 0, sizeof *cfg);
    cfg->refresh_s = 900;
    if (!path || !path[0]) return PF_SY_NEED_CONFIG;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return PF_SY_NEED_CONFIG;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return PF_SY_BAD_CONFIG;
    }
    if ((st.st_mode & 077) != 0) {
        close(fd);
        pf_logf("synology config is group or world accessible");
        return PF_SY_BAD_CONFIG;
    }
    if (st.st_size < 0 || st.st_size > 4096) {
        close(fd);
        return PF_SY_BAD_CONFIG;
    }
    buf = (char *)malloc((size_t)st.st_size + 1);
    if (!buf) {
        close(fd);
        return PF_SY_FAIL;
    }
    n = read(fd, buf, (size_t)st.st_size);
    close(fd);
    if (n < 0) {
        free(buf);
        return PF_SY_FAIL;
    }
    buf[n] = 0;
    line = strtok_r(buf, "\n", &save);
    while (line) {
        char *eq;
        char *key;
        char *val;
        size_t ll = strlen(line);
        if (ll && line[ll - 1] == '\r') line[--ll] = 0;
        if (line[0] != '#' && line[0] != 0) {
            eq = strchr(line, '=');
            if (eq) {
                *eq = 0;
                key = line;
                val = eq + 1;
                if (strcmp(key, "share_url") == 0) {
                    if (strlen(val) > 256) {
                        bad = 1;
                        url_long = 1;
                    } else {
                        memcpy(url_buf, val, strlen(val) + 1);
                        have_url = 1;
                    }
                } else if (strcmp(key, "password") == 0) {
                    size_t pn = strlen(val), pi;
                    if (pn > 64) bad = 1;
                    else {
                        for (pi = 0; pi < pn; pi++) {
                            unsigned char c = (unsigned char)val[pi];
                            if (c < 0x20 || c == 0x7f) bad = 1;
                        }
                        memcpy(cfg->password, val, pn + 1);
                    }
                } else if (strcmp(key, "qc_id") == 0) {
                    if (strlen(val) >= sizeof file_qc) bad = 1;
                    else {
                        memcpy(file_qc, val, strlen(val) + 1);
                        have_qc = 1;
                    }
                } else if (strcmp(key, "sharing_id") == 0) {
                    if (strlen(val) >= sizeof file_share) bad = 1;
                    else {
                        memcpy(file_share, val, strlen(val) + 1);
                        have_share = 1;
                    }
                } else if (strcmp(key, "refresh_s") == 0) cfg->refresh_s = atoi(val);
                else if (strcmp(key, "ntp") == 0 && cfg->n_ntp < 3)
                    snprintf(cfg->ntp[cfg->n_ntp++], 128, "%s", val);
                else if (strcmp(key, "allow_public_resolver") == 0) cfg->allow_public_resolver = strcmp(val, "1") == 0;
                else if (strcmp(key, "resolver") == 0) snprintf(cfg->resolver, sizeof cfg->resolver, "%s", val);
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    pf_wipe(buf, (size_t)n + 1);
    free(buf);
    if (cfg->refresh_s < 1 || cfg->refresh_s > 86400) cfg->refresh_s = 900;
    for (i = 0; i < cfg->n_ntp; i++) {
        if (!host_ok(cfg->ntp[i]) && !id_ok(cfg->ntp[i])) {
            pf_wipe(cfg->password, sizeof cfg->password);
            pf_wipe(url_buf, sizeof url_buf);
            return PF_SY_BAD_CONFIG;
        }
    }
    if (strchr(cfg->resolver, ' ') || strchr(cfg->resolver, '/')) {
        pf_wipe(cfg->password, sizeof cfg->password);
        pf_wipe(url_buf, sizeof url_buf);
        return PF_SY_BAD_CONFIG;
    }
    if (bad) {
        pf_wipe(cfg->password, sizeof cfg->password);
        pf_wipe(cfg->qc_id, sizeof cfg->qc_id);
        pf_wipe(cfg->sharing_id, sizeof cfg->sharing_id);
        pf_wipe(url_buf, sizeof url_buf);
        if (url_long) pf_logf("synology share url rejected");
        return PF_SY_BAD_CONFIG;
    }
    if (have_url) {
        char qc[64], sh[65];
        int pr = pf_synology_parse_share_url(url_buf, qc, sizeof qc, sh, sizeof sh);
        pf_wipe(url_buf, sizeof url_buf);
        if (pr == PF_SHARE_URL_GOFILE) {
            pf_wipe(cfg->password, sizeof cfg->password);
            pf_logf("synology gofile.me link rejected");
            return PF_SY_GOFILE;
        }
        if (pr == PF_SHARE_URL_NOT_SUPPORTED) {
            pf_wipe(cfg->password, sizeof cfg->password);
            pf_logf("synology host not supported yet");
            return PF_SY_NOT_SUPPORTED;
        }
        if (pr != PF_SHARE_URL_OK) {
            pf_wipe(cfg->password, sizeof cfg->password);
            pf_logf("synology share url rejected");
            return PF_SY_BAD_CONFIG;
        }
        snprintf(cfg->qc_id, sizeof cfg->qc_id, "%s", qc);
        snprintf(cfg->sharing_id, sizeof cfg->sharing_id, "%s", sh);
        pf_wipe(qc, sizeof qc);
        pf_wipe(sh, sizeof sh);
    } else if (have_share && have_qc) {
        /* Test pair only. share_url wins when it is also present. */
        pf_wipe(url_buf, sizeof url_buf);
        if (!qc_id_ok(file_qc) || !share_code_ok(file_share)) {
            pf_wipe(cfg->password, sizeof cfg->password);
            pf_wipe(file_qc, sizeof file_qc);
            pf_wipe(file_share, sizeof file_share);
            return PF_SY_BAD_CONFIG;
        }
        snprintf(cfg->qc_id, sizeof cfg->qc_id, "%s", file_qc);
        snprintf(cfg->sharing_id, sizeof cfg->sharing_id, "%s", file_share);
    } else if (have_share) {
        pf_logf("synology sharing_id requires qc_id");
        pf_wipe(cfg->password, sizeof cfg->password);
        pf_wipe(url_buf, sizeof url_buf);
        pf_wipe(file_share, sizeof file_share);
        return PF_SY_BAD_CONFIG;
    } else {
        pf_logf("synology config missing share url");
        pf_wipe(cfg->password, sizeof cfg->password);
        pf_wipe(url_buf, sizeof url_buf);
        return PF_SY_BAD_CONFIG;
    }
    pf_wipe(file_qc, sizeof file_qc);
    pf_wipe(file_share, sizeof file_share);
    if (!qc_id_ok(cfg->qc_id) || !share_code_ok(cfg->sharing_id) || strlen(cfg->password) > 64) {
        pf_wipe(cfg->password, sizeof cfg->password);
        pf_wipe(cfg->qc_id, sizeof cfg->qc_id);
        pf_wipe(cfg->sharing_id, sizeof cfg->sharing_id);
        return PF_SY_BAD_CONFIG;
    }
    return PF_SY_OK;
}

int pf_synology_sync_once(pf_sy_cfg *cfg) {
    int st;
    if (!cfg) return PF_SY_FAIL;
    st = sync_inner(cfg);
    pf_wipe(cfg->password, sizeof cfg->password);
    return st;
}

static char g_cfgdir[512];
static char g_photodir[512];
static pthread_t g_th;
static int g_on;
static volatile sig_atomic_t g_stop;

static int svc_cancel(void) {
    return g_stop != 0;
}

static void sleep_ms(int ms) {
    while (ms > 0 && !g_stop) {
        int slice = ms > 200 ? 200 : ms;
        poll(NULL, 0, slice);
        ms -= slice;
    }
}

static void *svc_main(void *arg) {
    (void)arg;
    while (!g_stop) {
        char path[700];
        struct stat st;
        int wait_s = 30;
        unsigned char jitter = 0;
        load_skip_window();
        snprintf(path, sizeof path, "%s/secrets/synology.conf", g_cfgdir);
        if (stat(path, &st) != 0) {
            write_state(PF_SY_NEED_CONFIG, 0, 0);
            sleep_ms(5000);
            continue;
        }
        if (!S_ISREG(st.st_mode) || (st.st_mode & 077) != 0) {
            write_state(PF_SY_BAD_CONFIG, 0, 0);
            pf_logf("synology config is group or world accessible");
            sleep_ms(5000);
            continue;
        }
        {
            pf_sy_cfg cfg;
            int rc = pf_synology_load_file(path, &cfg);
            if (rc != PF_SY_OK) {
                write_state(rc, 0, 0);
                sleep_ms(5000);
                continue;
            }
            snprintf(cfg.photo_dir, sizeof cfg.photo_dir, "%s", g_photodir);
            cfg.cancel = svc_cancel;
            rc = pf_synology_sync_once(&cfg);
            wait_s = cfg.refresh_s > 0 ? cfg.refresh_s : 900;
            if (rc == PF_SY_WRONG_PASSWORD) {
                time_t until = 0, now;
                int fails = 0;
                read_backoff(&until, &fails);
                now = pf_clock_now();
                if (until > now && until - now < 86400) wait_s = (int)(until - now);
            }
            (void)rc;
        }
        if (pf_random(&jitter, 1) != 0) jitter = 0;
        sleep_ms(wait_s * 1000 + (int)(jitter % 61) * 1000);
    }
    return NULL;
}

void pf_synology_service_start(const char *config_dir, const char *photo_dir) {
    if (g_on) return;
    if (!config_dir || !config_dir[0] || !photo_dir || !photo_dir[0]) return;
    snprintf(g_cfgdir, sizeof g_cfgdir, "%s", config_dir);
    snprintf(g_photodir, sizeof g_photodir, "%s", photo_dir);
    pf_config_set_dir(g_cfgdir);
    g_stop = 0;
    if (pthread_create(&g_th, NULL, svc_main, NULL) != 0) {
        pf_logf("synology thread failed");
        return;
    }
    g_on = 1;
}

void pf_synology_service_stop(void) {
    if (!g_on) return;
    g_stop = 1;
    pthread_join(g_th, NULL);
    g_on = 0;
}
