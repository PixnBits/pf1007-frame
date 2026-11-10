#define _GNU_SOURCE
#include "src/sources/synology.h"

#include "src/net/clock.h"
#include "src/net/http.h"
#include "src/net/log.h"
#include "src/net/dns.h"
#include "src/net/netjob.h"
#include "src/net/netup.h"
#include "src/net/sntp.h"
#include "src/sources/png_jpeg.h"

#include "config.h"
#include "prescale.h"
#include "prescale_run.h"
#include "source_photos.h"
#include "status.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "mbedtls/platform_util.h"

enum { INDEX_CAP = 16384, PAGE_CAP = 100, JSON_CAP = 1024 * 1024, BACKOFF_CAP = 900 };

/* Per-item body skip. Not a PF_SY_* state and not the API code 101.
   UNSUPPORTED is HEIC: not a failure and not a skip. */
enum { SY_ITEM_SKIP = 32, SY_ITEM_UNSUPPORTED = 33 };

typedef struct {
    char id[64];
    char cache_key[129];
    char stem[80];
    int seen;
    int fails;
} row_t;

typedef struct {
    char id[64];
    char cache_key[129];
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
    case PF_SY_STORAGE_FULL: return "storage_full";
    case PF_SY_RELAY: return "relay_down";
    default: return "fail";
    }
}

int pf_synology_id_token(const char *s, size_t max_len) {
    size_t i, n;
    if (!s || max_len < 1 || max_len > 128) return -1;
    n = strlen(s);
    if (n < 1 || n > max_len) return -1;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return -1;
    }
    return 0;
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
    return pf_synology_id_token(s, 63) == 0;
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

static int hex_nibble(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Decode one JSON string. \\uXXXX is accepted only for printable ASCII.
   A failure zeroes out[0]. Controls, NUL, and non-ASCII are refused. */
static int json_str(const char *v, const char *end, char *out, size_t n) {
    size_t i = 0;
    if (n == 0) return -1;
    out[0] = 0;
    if (!v || v >= end || *v != '"') return -1;
    v++;
    while (v < end) {
        unsigned char c = (unsigned char)*v++;
        if (c == 0) goto fail;
        if (c == '"') {
            out[i] = 0;
            return 0;
        }
        if (c == '\\') {
            int k, cp, h;
            if (v >= end) goto fail;
            c = (unsigned char)*v++;
            if (c == 'u') {
                if ((size_t)(end - v) < 4) goto fail;
                cp = 0;
                for (k = 0; k < 4; k++) {
                    h = hex_nibble((unsigned char)v[k]);
                    if (h < 0) goto fail;
                    cp = (cp << 4) | h;
                }
                v += 4;
                if (cp < 0x20 || cp > 0x7e) goto fail;
                c = (unsigned char)cp;
            } else if (c == '"' || c == '\\' || c == '/') {
                /* keep c */
            } else {
                goto fail;
            }
        }
        if (c < 0x20 || c > 0x7e) goto fail;
        if (i + 1 >= n) goto fail;
        out[i++] = (char)c;
    }
fail:
    out[0] = 0;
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

static int eq_ci_n(const char *a, size_t an, const char *b, size_t bn) {
    size_t i;
    if (an != bn) return 0;
    for (i = 0; i < an; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
    }
    return 1;
}

/* A relay label, and not the direct-tunnel name. */
static int relay_label(const char *s, size_t n) {
    if (!label_ok(s, n)) return 0;
    if (eq_ci_n(s, n, "direct", 6)) return 0;
    return 1;
}

int pf_synology_relay_redirect_ok(const char *host, const char *qc_id, const char *region) {
    const char *lab[4];
    size_t len[4];
    const char *p;
    size_t hn, qn, rn, i;
    int n = 0;
    if (!host || !qc_id || !region) return 0;
    qn = strlen(qc_id);
    rn = strlen(region);
    if (!relay_label(qc_id, qn) || !relay_label(region, rn)) return 0;
    hn = strlen(host);
    if (hn < 1 || hn > 253 || host[hn - 1] == '.') return 0;
    p = host;
    for (i = 0;; i++) {
        if (host[i] != '.' && host[i] != 0) continue;
        if (n >= 4) return 0;
        len[n] = (size_t)(host + i - p);
        if (!relay_label(p, len[n])) return 0;
        lab[n] = p;
        n++;
        if (host[i] == 0) break;
        p = host + i + 1;
    }
    if (n != 4) return 0;
    if (!eq_ci_n(lab[0], len[0], qc_id, qn)) return 0;
    if (len[1] == rn) {
        if (!eq_ci_n(lab[1], len[1], region, rn)) return 0;
    } else if (len[1] == rn + 1 || len[1] == rn + 2) {
        size_t k;
        if (!eq_ci_n(lab[1], rn, region, rn)) return 0;
        for (k = rn; k < len[1]; k++) {
            unsigned char c = (unsigned char)lab[1][k];
            if (c < '0' || c > '9') return 0;
        }
    } else {
        return 0;
    }
    if (!eq_ci_n(lab[2], len[2], "quickconnect", 12)) return 0;
    if (!eq_ci_n(lab[3], len[3], "to", 2)) return 0;
    return 1;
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

int pf_synology_parse_share_url(const char *url, char *qc_id, size_t qc_n,
                                char *sharing_id, size_t sharing_n) {
    return pf_share_url_classify(url, qc_id, qc_n, sharing_id, sharing_n, NULL, 0);
}


/* Format skips in the current hour. fail_count stays the password backoff.
   Optional keys follow photo_problem so a six-key reader still matches. */
static int g_skip_n;
static time_t g_skip_since;
static int g_photo_problem;
static char g_hold_state[32];
static time_t g_last_ok;
static int g_in_progress = -1;
static int g_total = -1;
static int g_syncing;
static time_t g_bad_since;
static int g_sync_fails;
static int g_unsupported;

/* total < 0 means the count is not known yet. */
static void clamp_progress(void) {
    if (g_total < 0) return;
    if (g_in_progress < 0) g_in_progress = 0;
    if (g_in_progress > g_total) g_in_progress = g_total;
}

static void write_named(const char *name, time_t until, int fails) {
    char buf[768];
    const char *stname = (name && name[0]) ? name : "fail";
    int n;
    clamp_progress();
    n = snprintf(buf, sizeof buf,
                     "state=%s\nbackoff_until=%lld\nfail_count=%d\n"
                     "skip_n=%d\nskip_since=%lld\nphoto_problem=%d\n"
                     "last_ok=%lld\nin_progress=%d\ntotal=%d\n"
                     "syncing=%d\nbad_since=%lld\nsync_fails=%d\nunsupported=%d\n",
                     stname, (long long)until, fails, g_skip_n, (long long)g_skip_since,
                     g_photo_problem, (long long)g_last_ok, g_in_progress, g_total, g_syncing,
                     (long long)g_bad_since, g_sync_fails, g_unsupported);
    if (n < 0 || (size_t)n >= sizeof buf) return;
    if (pf_config_write(state_file, buf, (size_t)n, 1) != 0)
        pf_logf("synology state write failed");
}

static void write_state(int st, time_t until, int fails) {
    const char *name = pf_synology_state_name(st);
    snprintf(g_hold_state, sizeof g_hold_state, "%s", name);
    write_named(name, until, fails);
}

static void write_progress(time_t until, int fails) {
    write_named(g_hold_state[0] ? g_hold_state : "ok", until, fails);
}

static void mark_problem(int st) {
    if (st == PF_SY_OK || st == PF_SY_STORAGE_FULL || st == PF_SY_CANCELLED ||
        st == PF_SY_NEED_CONFIG)
        return;
    if (g_bad_since == 0) g_bad_since = pf_clock_now();
    if (g_sync_fails < 1000000) g_sync_fails++;
}

/* tally 1 counts a real failure toward 20s. A refresh of an existing
   backoff passes 0 so one wrong password does not arm the chip twice. */
static void commit_state(int st, time_t until, int fails, int tally) {
    g_syncing = 0;
    if (st == PF_SY_OK) {
        g_last_ok = pf_clock_now();
        g_bad_since = 0;
        g_sync_fails = 0;
    } else if (tally) {
        mark_problem(st);
    }
    write_state(st, until, fails);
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
    if (p) {
        char *end = NULL;
        long long v;
        const char *num = p + 14;
        errno = 0;
        v = strtoll(num, &end, 10);
        if (end && end != num && errno == 0 && (long long)(time_t)v == v)
            *until = (time_t)v;
    }
    p = strstr(buf, "fail_count=");
    if (p) *fails = atoi(p + 11);
    if (*fails < 0) *fails = 0;
}

static void load_skip_window(void) {
    pf_sync_file_t f;
    char path[700];
    const char *dir = pf_config_dir();
    g_skip_n = 0;
    g_skip_since = 0;
    g_photo_problem = 0;
    g_hold_state[0] = 0;
    g_last_ok = 0;
    g_in_progress = -1;
    g_total = -1;
    g_syncing = 0;
    g_bad_since = 0;
    g_sync_fails = 0;
    g_unsupported = 0;
    if (!dir || !dir[0]) return;
    snprintf(path, sizeof path, "%s/%s", dir, state_file);
    if (pf_sync_file_load(path, pf_clock_now(), &f) != 0) return;
    if (f.kind == PF_STATUS_MISSING || f.kind == PF_STATUS_CORRUPT) return;
    g_skip_n = f.skip_n;
    g_skip_since = f.skip_since;
    g_photo_problem = f.photo_problem ? 1 : 0;
    g_last_ok = f.last_ok;
    g_in_progress = f.in_progress;
    g_total = f.total;
    clamp_progress();
    g_syncing = f.syncing ? 1 : 0;
    g_bad_since = f.bad_since;
    g_sync_fails = f.sync_fails;
    g_unsupported = f.unsupported;
    snprintf(g_hold_state, sizeof g_hold_state, "%s", f.state);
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

typedef struct {
    char qc_id[64];
    char region[64];
} relay_redir_ctx;

static int relay_host_ok(const char *host, void *ctx) {
    const relay_redir_ctx *p = (const relay_redir_ctx *)ctx;
    if (!p) return 0;
    return pf_synology_relay_redirect_ok(host, p->qc_id, p->region);
}

static int open_https(const pf_sy_cfg *cfg, const char *host,
                      int (*redirect_host_ok)(const char *host, void *ctx),
                      void *redirect_ctx, pf_https **out) {
    pf_https_cfg hc;
    pf_dns_cfg dns;
    memset(&hc, 0, sizeof hc);
    fill_dns(cfg, &dns);
    hc.host = host;
    hc.port = cfg->https_port;
    hc.dns = &dns;
    hc.cancel = cfg->cancel;
    hc.redirect_host_ok = redirect_host_ok;
    hc.redirect_ctx = redirect_ctx;
    /* QuickConnect and the relay. A verified handshake may raise the floor. */
    hc.note_verified_time = 1;
    return pf_https_open(out, &hc);
}

static void free_secret(char *mem, size_t n) {
    if (!mem) return;
    mbedtls_platform_zeroize(mem, n);
    free(mem);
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
        free_secret(mem, 8192);
        return PF_SY_FAIL;
    }
    if (urlenc(quoted_id, qid, sizeof qid) != 0 || urlenc(quoted_pw, qpw, sizeof qpw) != 0) {
        free_secret(mem, 8192);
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
        free_secret(mem, 8192);
        return map_http(r);
    }
    if (resp.status != 200) {
        free_secret(mem, 8192);
        return PF_SY_UNREACHABLE;
    }
    mem[resp.body_len < 8191 ? resp.body_len : 8191] = 0;
    if (json_code(mem, strlen(mem), &code) && code == 1001) {
        free_secret(mem, 8192);
        return PF_SY_WRONG_PASSWORD;
    }
    if (json_code(mem, strlen(mem), &code) && code != 0) {
        free_secret(mem, 8192);
        return PF_SY_AUTH_FAILED;
    }
    free_secret(mem, 8192);
    if (!resp.have_sid || !sid_ok(resp.sharing_sid)) return PF_SY_AUTH_FAILED;
    snprintf(sid, sid_n, "%s", resp.sharing_sid);
    pf_wipe(resp.sharing_sid, sizeof resp.sharing_sid);
    return PF_SY_OK;
}

static int keep_item(item_t *it) {
    if (!id_ok(it->id) || pf_synology_id_token(it->cache_key, 128) != 0) return 0;
    return 1;
}

static int parse_items(const char *s, size_t n, item_t *items, int cap, int *out_n, int *dropped) {
    const char *end = s + n;
    const char *p = json_value(s, end, "list");
    *out_n = 0;
    if (dropped) *dropped = 0;
    if (!p || p >= end || *p != '[') return -1;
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
        {
            item_t tmp;
            const char *v;
            int over = 0;
            memset(&tmp, 0, sizeof tmp);
            v = json_value(obj, p, "type");
            if (v) json_str(v, p, tmp.type, sizeof tmp.type);
            v = json_value(obj, p, "id");
            if (v && *v == '"') json_str(v, p, tmp.id, sizeof tmp.id);
            else if (v && isdigit((unsigned char)*v)) {
                size_t i = 0;
                while (v < p && isdigit((unsigned char)*v)) {
                    if (i + 1 >= sizeof tmp.id) {
                        over = 1;
                        break;
                    }
                    tmp.id[i++] = *v++;
                }
                tmp.id[i] = 0;
                if (v < p && isdigit((unsigned char)*v)) over = 1;
            }
            v = json_value(obj, p, "cache_key");
            if (v) json_str(v, p, tmp.cache_key, sizeof tmp.cache_key);
            if (over || !keep_item(&tmp)) {
                if (dropped) (*dropped)++;
                pf_logf("synology skip item");
            } else if (*out_n < cap) {
                items[*out_n] = tmp;
                (*out_n)++;
            }
        }
        p = skip_ws(p, end);
        if (p < end && *p == ',') p++;
    }
    return -1;
}

static int stem_of(const char *id, char *out, size_t n) {
    int w;
    if (pf_synology_id_token(id, 63) != 0 || !out || n < 8) return -1;
    w = snprintf(out, n, "sy-%s", id);
    if (w < 0 || (size_t)w >= n) return -1;
    return 0;
}

int pf_synology_stem_from_id(const char *id, char *out, size_t n) {
    return stem_of(id, out, n);
}

/* One path component. Not "." or "..", no slash, 1..96 of [A-Za-z0-9._-]. */
static int component_ok(const char *name) {
    size_t i, n;
    if (!name) return 0;
    n = strlen(name);
    if (n < 1 || n > 96) return 0;
    if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

/* Parents of the photo root are trusted and root-owned. This open does not
   walk them. The photo index walker checks each component of its own path. */
static int open_photo_dir(const char *dir) {
    if (!dir || !dir[0]) return -1;
    return open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

/* The open file must be dir/name and nothing else. */
static int final_check(int dirfd, int fd, const char *name) {
    char proc[64], got[512], base[512], expect[640];
    ssize_t ng, nb;
    size_t nl;
    if (dirfd < 0 || fd < 0 || !name) return 0;
    snprintf(proc, sizeof proc, "/proc/self/fd/%d", fd);
    ng = readlink(proc, got, sizeof got - 1);
    if (ng < 0) return 0;
    got[ng] = 0;
    snprintf(proc, sizeof proc, "/proc/self/fd/%d", dirfd);
    nb = readlink(proc, base, sizeof base - 1);
    if (nb < 0) return 0;
    base[nb] = 0;
    nl = strlen(name);
    if ((size_t)nb + 1 + nl >= sizeof expect) return 0;
    memcpy(expect, base, (size_t)nb);
    expect[nb] = '/';
    memcpy(expect + nb + 1, name, nl + 1);
    return strcmp(got, expect) == 0;
}

/* ENOENT is success. A symlink is removed as itself. Other names must
   pass the final path check before unlink. */
static int unlink_component(int dirfd, const char *name) {
    struct stat st;
    int fd;
    if (dirfd < 0 || !component_ok(name)) return -1;
    if (fstatat(dirfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0)
        return errno == ENOENT ? 0 : -1;
    if (S_ISLNK(st.st_mode))
        return unlinkat(dirfd, name, 0) == 0 || errno == ENOENT ? 0 : -1;
    if (S_ISDIR(st.st_mode)) {
        fd = openat(dirfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) return -1;
        if (!final_check(dirfd, fd, name)) {
            close(fd);
            return -1;
        }
        close(fd);
        return unlinkat(dirfd, name, AT_REMOVEDIR) == 0 || errno == ENOENT ? 0 : -1;
    }
    if (!S_ISREG(st.st_mode)) return -1;
    fd = openat(dirfd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    if (!final_check(dirfd, fd, name)) {
        close(fd);
        return -1;
    }
    close(fd);
    return unlinkat(dirfd, name, 0) == 0 || errno == ENOENT ? 0 : -1;
}

static int unlink_stem_fd(int dirfd, const char *stem) {
    static const char *suf[3] = {".land.jpg", ".port.jpg", ".json"};
    int i, rc = 0;
    if (!component_ok(stem)) return -1;
    for (i = 0; i < 3; i++) {
        char name[128];
        int n = snprintf(name, sizeof name, "%s%s", stem, suf[i]);
        if (n < 0 || (size_t)n >= sizeof name || !component_ok(name)) return -1;
        if (unlink_component(dirfd, name) != 0) rc = -1;
    }
    return rc;
}

int pf_synology_unlink_stem(const char *dir, const char *id) {
    char stem[80];
    int dfd, rc;
    if (stem_of(id, stem, sizeof stem) != 0) return -1;
    dfd = open_photo_dir(dir);
    if (dfd < 0) return -1;
    rc = unlink_stem_fd(dfd, stem);
    close(dfd);
    return rc;
}

static int read_component(int dirfd, const char *name, char *buf, size_t cap, size_t *n_out) {
    int fd;
    ssize_t n;
    if (!component_ok(name) || !buf || cap < 2) return -1;
    fd = openat(dirfd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    if (!final_check(dirfd, fd, name)) {
        close(fd);
        return -1;
    }
    n = read(fd, buf, cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = 0;
    if (n_out) *n_out = (size_t)n;
    return 0;
}

static int rendition_ready(const char *dir, const char *stem) {
    char land[96], port[96], js[96], buf[2048];
    int dfd, n;
    size_t got = 0;
    if (!component_ok(stem)) return 0;
    n = snprintf(land, sizeof land, "%s.land.jpg", stem);
    if (n < 0 || (size_t)n >= sizeof land || !component_ok(land)) return 0;
    n = snprintf(port, sizeof port, "%s.port.jpg", stem);
    if (n < 0 || (size_t)n >= sizeof port || !component_ok(port)) return 0;
    n = snprintf(js, sizeof js, "%s.json", stem);
    if (n < 0 || (size_t)n >= sizeof js || !component_ok(js)) return 0;
    dfd = open_photo_dir(dir);
    if (dfd < 0) return 0;
    {
        struct stat st;
        if (fstatat(dfd, land, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode) ||
            fstatat(dfd, port, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode)) {
            close(dfd);
            return 0;
        }
    }
    if (read_component(dfd, js, buf, sizeof buf, &got) != 0) {
        close(dfd);
        return 0;
    }
    close(dfd);
    if (got == 0 || strstr(buf, "\"error\"")) return 0;
    return 1;
}

static void unlink_rendition(const char *dir, const char *stem) {
    int dfd = open_photo_dir(dir);
    if (dfd < 0) return;
    unlink_stem_fd(dfd, stem);
    close(dfd);
}

static int index_load(const char *dir, row_t *rows, int cap, int *n, int *dropped, char *owner,
                      size_t owner_n) {
    char line[512];
    int dfd, fd;
    FILE *f;
    *n = 0;
    if (dropped) *dropped = 0;
    if (owner && owner_n) owner[0] = 0;
    dfd = open_photo_dir(dir);
    if (dfd < 0) return 0;
    fd = openat(dfd, "synology.index", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        int e = errno;
        close(dfd);
        return e == ELOOP ? -1 : 0;
    }
    if (!final_check(dfd, fd, "synology.index")) {
        close(fd);
        close(dfd);
        return -1;
    }
    f = fdopen(fd, "rb");
    if (!f) {
        close(fd);
        close(dfd);
        return -1;
    }
    while (fgets(line, sizeof line, f)) {
        char *tab1, *tab2, *tab3;
        size_t len = strlen(line);
        row_t scratch;
        if (len && line[len - 1] != '\n' && !feof(f)) {
            int ch;
            while ((ch = fgetc(f)) != EOF && ch != '\n') {}
            if (dropped) (*dropped)++;
            continue;
        }
        if (len && line[len - 1] == '\n') line[--len] = 0;
        if (len && line[len - 1] == '\r') line[--len] = 0;
        tab1 = strchr(line, '\t');
        if (!tab1) {
            if (dropped) (*dropped)++;
            continue;
        }
        *tab1 = 0;
        tab2 = strchr(tab1 + 1, '\t');
        if (!tab2) {
            if (strcmp(line, "owner") == 0 && id_ok(tab1 + 1)) {
                if (owner && owner_n) snprintf(owner, owner_n, "%s", tab1 + 1);
                continue;
            }
            if (dropped) (*dropped)++;
            continue;
        }
        *tab2 = 0;
        tab3 = strchr(tab2 + 1, '\t');
        if (tab3) *tab3 = 0;
        memset(&scratch, 0, sizeof scratch);
        if (strlen(line) >= sizeof scratch.id || strlen(tab1 + 1) >= sizeof scratch.cache_key) {
            if (dropped) (*dropped)++;
            continue;
        }
        memcpy(scratch.id, line, strlen(line) + 1);
        memcpy(scratch.cache_key, tab1 + 1, strlen(tab1 + 1) + 1);
        /* Column 3 is ignored. The stem is rebuilt from the checked id. */
        if (!id_ok(scratch.id) || pf_synology_id_token(scratch.cache_key, 128) != 0 ||
            stem_of(scratch.id, scratch.stem, sizeof scratch.stem) != 0) {
            if (dropped) (*dropped)++;
            continue;
        }
        if (tab3) {
            scratch.fails = atoi(tab3 + 1);
            if (scratch.fails < 0) scratch.fails = 0;
            if (scratch.fails > 100) scratch.fails = 100;
        }
        if (*n >= cap) break;
        rows[*n] = scratch;
        (*n)++;
    }
    fclose(f);
    close(dfd);
    return 0;
}

static int index_write(const char *dir, const char *owner, const row_t *rows, int n) {
    int dfd, fd, i;
    FILE *f;
    dfd = open_photo_dir(dir);
    if (dfd < 0) return -1;
    if (!id_ok(owner)) {
        close(dfd);
        return -1;
    }
    if (unlink_component(dfd, "synology.index.tmp") != 0) {
        close(dfd);
        return -1;
    }
    fd = openat(dfd, "synology.index.tmp",
                O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) {
        close(dfd);
        return -1;
    }
    f = fdopen(fd, "wb");
    if (!f) {
        close(fd);
        unlinkat(dfd, "synology.index.tmp", 0);
        close(dfd);
        return -1;
    }
    if (fprintf(f, "owner\t%s\n", owner) < 0) {
        fclose(f);
        unlinkat(dfd, "synology.index.tmp", 0);
        close(dfd);
        return -1;
    }
    for (i = 0; i < n; i++) {
        if (!id_ok(rows[i].id) || !component_ok(rows[i].stem)) {
            fclose(f);
            unlinkat(dfd, "synology.index.tmp", 0);
            close(dfd);
            return -1;
        }
        if (fprintf(f, "%s\t%s\t%s\t%d\n", rows[i].id, rows[i].cache_key, rows[i].stem,
                    rows[i].fails) < 0) {
            fclose(f);
            unlinkat(dfd, "synology.index.tmp", 0);
            close(dfd);
            return -1;
        }
    }
    if (fflush(f) != 0 || fsync(fileno(f)) != 0 || fclose(f) != 0) {
        unlinkat(dfd, "synology.index.tmp", 0);
        close(dfd);
        return -1;
    }
    if (renameat(dfd, "synology.index.tmp", dfd, "synology.index") != 0) {
        unlinkat(dfd, "synology.index.tmp", 0);
        close(dfd);
        return -1;
    }
    fsync(dfd);
    close(dfd);
    return 0;
}

int pf_synology_forget_index(const char *dir) {
    row_t *rows;
    int n = 0, drops = 0, i, dfd, rc;
    rows = (row_t *)calloc((size_t)INDEX_CAP, sizeof *rows);
    if (!rows) return -1;
    rc = index_load(dir, rows, INDEX_CAP, &n, &drops, NULL, 0);
    if (rc != 0) {
        free(rows);
        return -1;
    }
    dfd = open_photo_dir(dir);
    if (dfd < 0) {
        free(rows);
        return -1;
    }
    for (i = 0; i < n; i++) unlink_stem_fd(dfd, rows[i].stem);
    close(dfd);
    free(rows);
    return drops;
}

int pf_synology_count_list(const char *json, size_t n, int *kept, int *dropped) {
    item_t items[64];
    int kn = 0, dr = 0, rc;
    if (!json) return -1;
    rc = parse_items(json, n, items, 64, &kn, &dr);
    if (kept) *kept = rc == 0 ? kn : 0;
    if (dropped) *dropped = dr;
    return rc;
}

static row_t *find_row(row_t *rows, int n, const char *id) {
    int i;
    for (i = 0; i < n; i++) {
        if (strcmp(rows[i].id, id) == 0) return &rows[i];
    }
    return NULL;
}

static int file_kind_fd(int fd) {
    unsigned char b[12];
    ssize_t n;
    if (fd < 0) return 0;
    n = pread(fd, b, sizeof b, 0);
    if (n >= 2 && b[0] == 0xFF && b[1] == 0xD8) return 1;
    if (n >= 4 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') return 2;
    /* ISO BMFF: size, 'ftyp', brand. HEIC is unsupported, not a failed photo. */
    if (n >= 12 && memcmp(b + 4, "ftyp", 4) == 0 &&
        (memcmp(b + 8, "hei", 3) == 0 || memcmp(b + 8, "mif", 3) == 0 ||
         memcmp(b + 8, "msf", 3) == 0))
        return 3;
    return 0;
}

#ifdef PF_TEST
static int g_index_fail;
#endif

static int publish_json_only(int sfd, int parent, const char *stem);
static int publish_fd(int parent, const char *stage_name, const char *stem);

static int index_stored(const pf_sy_cfg *cfg, const char *stem, int with_images) {
    static const char *suf[3] = {".land.jpg", ".port.jpg", ".json"};
    int n = with_images ? 3 : 1;
    int i;
#ifdef PF_TEST
    if (g_index_fail) return -1;
#endif
    if (!cfg || !stem || !stem[0] || !cfg->qc_id[0] || !cfg->photo_dir[0]) return -1;
    for (i = 0; i < n; i++) {
        char name[128];
        int w = snprintf(name, sizeof name, "%s%s", stem, with_images ? suf[i] : ".json");
        if (w < 0 || (size_t)w >= sizeof name) return -1;
        if (pf_source_photos_add(cfg->photo_dir, cfg->qc_id, name) != 0) return -1;
    }
    return 0;
}

static int index_then_publish(const pf_sy_cfg *cfg, int dfd, int sfd, const char *stage_name,
                             const char *stem, int with_images) {
    if (index_stored(cfg, stem, with_images) != 0) { /* INDEX_BEFORE_PUBLISH */
        pf_logf("synology photo index failed");
        return 1;
    }
    if (with_images) {
        if (publish_fd(dfd, stage_name, stem) != 0) return -1;
    } else {
        if (publish_json_only(sfd, dfd, stem) != 0) return -1;
    }
    return 0;
}

static int write_backfill_marker(int sources_fd) {
    static const char body[] = "1\n";
    struct stat st;
    int fd;
    size_t off = 0;
    if (fstatat(sources_fd, "sy-backfill", &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) return -1;
        return 0;
    } else if (errno != ENOENT) {
        return -1;
    }
    fd = openat(sources_fd, "sy-backfill", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    while (off < sizeof body - 1) {
        ssize_t w = write(fd, body + off, (sizeof body - 1) - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlinkat(sources_fd, "sy-backfill", 0);
            return -1;
        }
        off += (size_t)w;
    }
    if (fsync(fd) != 0) {
        close(fd);
        return -1;
    }
    if (close(fd) != 0) return -1;
    return fsync(sources_fd) == 0 ? 0 : -1;
}

static int sync_has_stem(const row_t *rows, int n, const char *stem) {
    int i;
    if (!rows || !stem) return 0;
    for (i = 0; i < n; i++) {
        if (strcmp(rows[i].stem, stem) == 0) return 1;
    }
    return 0;
}

/* 1 when name is sy-<id> plus a rendition suffix. Stem is the sy- id part. */
static int rendition_stem(const char *name, char *out, size_t n) {
    static const char *suf[3] = {".land.jpg", ".port.jpg", ".json"};
    size_t len, i;
    if (!name || !out || n < 2) return 0;
    len = strlen(name);
    for (i = 0; i < 3; i++) {
        size_t sl = strlen(suf[i]);
        size_t stem_n;
        if (len <= sl || memcmp(name + (len - sl), suf[i], sl) != 0) continue;
        stem_n = len - sl;
        if (stem_n < 4 || memcmp(name, "sy-", 3) != 0 || stem_n + 1 > n) return 0;
        memcpy(out, name, stem_n);
        out[stem_n] = 0;
        return 1;
    }
    return 0;
}

static int backfill_sy_index(const pf_sy_cfg *cfg) {
    int dfd = -1, sfd = -1, dupfd = -1;
    DIR *dir = NULL;
    struct dirent *de;
    int rc = -1;
    struct stat st;
    row_t *rows = NULL;
    int nrows = 0;
    int owner_ok = 0;
    char owner[64];
    if (!cfg || !cfg->photo_dir[0] || !id_ok(cfg->qc_id)) return 0;
    dfd = open_photo_dir(cfg->photo_dir);
    if (dfd < 0) return -1;
    if (mkdirat(dfd, "sources", 0755) != 0 && errno != EEXIST) goto out;
    sfd = openat(dfd, "sources", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (sfd < 0) goto out;
    if (fstatat(sfd, "sy-backfill", &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) goto out;
        rc = 0;
        goto out;
    } else if (errno != ENOENT) {
        goto out;
    }
    rows = (row_t *)calloc((size_t)INDEX_CAP, sizeof *rows);
    if (!rows) goto out;
    owner[0] = 0;
    if (index_load(cfg->photo_dir, rows, INDEX_CAP, &nrows, NULL, owner, sizeof owner) != 0)
        goto out;
    owner_ok = owner[0] && strcmp(owner, cfg->qc_id) == 0; /* BACKFILL_OWN */
    dupfd = dup(dfd);
    if (dupfd < 0) goto out;
    dir = fdopendir(dupfd);
    if (!dir) {
        close(dupfd);
        goto out;
    }
    dupfd = -1;
    while ((de = readdir(dir)) != NULL) {
        char stem[80];
        int own = 0;
        if (strncmp(de->d_name, "sy-", 3) != 0) continue;
        if (!component_ok(de->d_name)) continue;
        if (fstatat(dfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (!S_ISREG(st.st_mode)) continue;
        if (owner_ok && rendition_stem(de->d_name, stem, sizeof stem))
            own = sync_has_stem(rows, nrows, stem);
        if (own) {
            if (pf_source_photos_add(cfg->photo_dir, cfg->qc_id, de->d_name) != 0) {
                pf_logf("synology photo index failed");
                goto out;
            }
        } else if (pf_source_photos_keep(cfg->photo_dir, de->d_name) != 0) {
            pf_logf("synology photo index failed");
            goto out;
        }
    }
    if (write_backfill_marker(sfd) != 0) goto out;
    rc = 0;
out:
    free(rows);
    if (dir) closedir(dir);
    if (sfd >= 0) close(sfd);
    if (dfd >= 0) close(dfd);
    return rc;
}

static int publish_json_only(int sfd, int parent, const char *stem) {
    char name[128];
    int n = snprintf(name, sizeof name, "%s.json", stem);
    if (n < 0 || (size_t)n >= sizeof name || !component_ok(name)) return -1;
    if (renameat(sfd, name, parent, name) != 0) return -1;
    return 0;
}

static int run_prescale(const char *src, const char *out_dir, const char *stem,
                        const char *album) {
    if (!album) album = "";
#ifdef PF_TARGET_FRAME
    pf_prescale_job_t job;
    pf_prescale_job_result_t res;
    memset(&job, 0, sizeof job);
    memset(&res, 0, sizeof res);
    job.src = src;
    job.out_dir = out_dir;
    job.stem = stem;
    job.album = album;
    if (pf_prescale_job(&job, &res) != 0) return -1;
    if (res.unsupported) return 2;
    if (res.failed || res.timed_out) return -1;
    return 0;
#else
    return pf_prescale_file(src, out_dir, stem, album);
#endif
}

static void clear_stage_fd(int parent, const char *stage_name) {
    int fd;
    DIR *d;
    struct dirent *de;
    if (parent < 0 || !component_ok(stage_name)) return;
    fd = openat(parent, stage_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return;
    if (!final_check(parent, fd, stage_name)) {
        close(fd);
        return;
    }
    d = fdopendir(fd);
    if (!d) {
        close(fd);
        return;
    }
    while ((de = readdir(d)) != NULL) {
        if (!component_ok(de->d_name)) continue;
        unlinkat(dirfd(d), de->d_name, 0);
    }
    closedir(d);
    unlinkat(parent, stage_name, AT_REMOVEDIR);
}

static int publish_fd(int parent, const char *stage_name, const char *stem) {
    static const char *suf[3] = {".land.jpg", ".port.jpg", ".json"};
    int sfd, i;
    if (parent < 0 || !component_ok(stage_name) || !component_ok(stem)) return -1;
    sfd = openat(parent, stage_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (sfd < 0) return -1;
    if (!final_check(parent, sfd, stage_name)) {
        close(sfd);
        return -1;
    }
    for (i = 0; i < 3; i++) {
        char name[128];
        int n = snprintf(name, sizeof name, "%s%s", stem, suf[i]);
        if (n < 0 || (size_t)n >= sizeof name || !component_ok(name)) {
            close(sfd);
            return -1;
        }
        if (renameat(sfd, name, parent, name) != 0) {
            close(sfd);
            return -1;
        }
    }
    close(sfd);
    return 0;
}

static int path_join(char *out, size_t n, const char *a, const char *b) {
    int w = snprintf(out, n, "%s/%s", a, b);
    if (w < 0 || (size_t)w >= n) return -1;
    return 0;
}

static int download_one(pf_sy_cfg *cfg, pf_https *h, const char *sid, const item_t *it,
                        const char *stem) {
    char qid[192], qkey[400], qshare[192];
    char quoted[80];
    char path[1200];
    char stage_name[96], bin_name[96], jpg_name[96];
    char stage_path[512], bin_path[512], jpg_path[512], extra[512];
    pf_http_req req;
    pf_http_resp resp;
    FILE *f;
    int r, kind, dfd = -1, sfd = -1, bfd = -1, nw;
    if (!component_ok(stem)) return PF_SY_FAIL;
    nw = snprintf(stage_name, sizeof stage_name, ".sy-stage-%s", stem);
    if (nw < 0 || (size_t)nw >= sizeof stage_name || !component_ok(stage_name)) return PF_SY_FAIL;
    nw = snprintf(bin_name, sizeof bin_name, "%s.bin", stem);
    if (nw < 0 || (size_t)nw >= sizeof bin_name || !component_ok(bin_name)) return PF_SY_FAIL;
    nw = snprintf(jpg_name, sizeof jpg_name, "%s.jpg", stem);
    if (nw < 0 || (size_t)nw >= sizeof jpg_name || !component_ok(jpg_name)) return PF_SY_FAIL;
    if (path_join(stage_path, sizeof stage_path, cfg->photo_dir, stage_name) != 0) return PF_SY_FAIL;
    if (path_join(bin_path, sizeof bin_path, stage_path, bin_name) != 0) return PF_SY_FAIL;
    if (path_join(jpg_path, sizeof jpg_path, stage_path, jpg_name) != 0) return PF_SY_FAIL;
    dfd = open_photo_dir(cfg->photo_dir);
    if (dfd < 0) return PF_SY_FAIL;
    clear_stage_fd(dfd, stage_name);
    if (mkdirat(dfd, stage_name, 0700) != 0 && errno != EEXIST) {
        close(dfd);
        return PF_SY_FAIL;
    }
    sfd = openat(dfd, stage_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (sfd < 0 || !final_check(dfd, sfd, stage_name)) {
        if (sfd >= 0) close(sfd);
        close(dfd);
        return PF_SY_FAIL;
    }
    if (urlenc(it->id, qid, sizeof qid) != 0 || urlenc(it->cache_key, qkey, sizeof qkey) != 0 ||
        json_quote(cfg->sharing_id, quoted, sizeof quoted) != 0 ||
        urlenc(quoted, qshare, sizeof qshare) != 0) {
        close(sfd);
        close(dfd);
        return PF_SY_FAIL;
    }
    snprintf(path, sizeof path,
             "/webapi/entry.cgi?api=SYNO.Foto.Thumbnail&method=get&version=2"
             "&id=%s&cache_key=%s&type=unit&size=xl&_sharing_id=%s",
             qid, qkey, qshare);
    snprintf(extra, sizeof extra, "X-SYNO-SHARING: %s\r\nCookie: sharing_sid=%s\r\n",
             cfg->sharing_id, sid);
    bfd = openat(sfd, bin_name, O_RDWR | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (bfd < 0 || !final_check(sfd, bfd, bin_name)) {
        if (bfd >= 0) close(bfd);
        pf_wipe(extra, sizeof extra);
        close(sfd);
        clear_stage_fd(dfd, stage_name);
        close(dfd);
        return PF_SY_FAIL;
    }
    f = fdopen(bfd, "wb");
    if (!f) {
        close(bfd);
        pf_wipe(extra, sizeof extra);
        close(sfd);
        clear_stage_fd(dfd, stage_name);
        close(dfd);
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
        unlinkat(sfd, bin_name, 0);
        close(sfd);
        clear_stage_fd(dfd, stage_name);
        close(dfd);
        if (r != PF_HTTP_OK) return map_http(r);
        return PF_SY_FAIL;
    }
    bfd = openat(sfd, bin_name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    kind = (bfd >= 0 && final_check(sfd, bfd, bin_name)) ? file_kind_fd(bfd) : 0;
    /* JPEG SOI is accepted whatever Content-Type says and whatever the item
       was named. A real non-JPEG body is a format skip, not a sync failure.
       API JSON errors stay failures and are not counted as skips. */
    if (kind == 3) {
        if (bfd >= 0) close(bfd);
        pf_logf("synology heic unsupported");
        unlinkat(sfd, bin_name, 0);
        close(sfd);
        clear_stage_fd(dfd, stage_name);
        close(dfd);
        return SY_ITEM_UNSUPPORTED;
    }
    if (kind != 1) {
        int png_body = (kind == 2);
        if (kind == 0 && bfd >= 0) {
            char errb[2048];
            ssize_t n = pread(bfd, errb, sizeof errb - 1, 0);
            int code = 0;
            if (n < 0) n = 0;
            errb[n] = 0;
            if (json_code(errb, (size_t)n, &code) && code == 101) {
                close(bfd);
                unlinkat(sfd, bin_name, 0);
                close(sfd);
                clear_stage_fd(dfd, stage_name);
                close(dfd);
                return 101;
            }
            if (json_code(errb, (size_t)n, &code) && code != 0) {
                close(bfd);
                unlinkat(sfd, bin_name, 0);
                close(sfd);
                clear_stage_fd(dfd, stage_name);
                close(dfd);
                return PF_SY_FAIL;
            }
        }
        if (bfd >= 0) close(bfd);
        if (png_body) (void)pf_png_file_to_jpeg(bin_path, jpg_path);
        if (png_body || strcmp(resp.content_type, "image/png") == 0)
            pf_logf("synology png skipped; no pinned png decoder");
        else
            pf_logf("synology skip non-jpeg body");
        unlinkat(sfd, bin_name, 0);
        close(sfd);
        clear_stage_fd(dfd, stage_name);
        close(dfd);
        return SY_ITEM_SKIP;
    }
    if (bfd >= 0) close(bfd);
    if (renameat(sfd, bin_name, sfd, jpg_name) != 0) {
        unlinkat(sfd, bin_name, 0);
        close(sfd);
        clear_stage_fd(dfd, stage_name);
        close(dfd);
        return PF_SY_FAIL;
    }
    if (run_prescale(jpg_path, stage_path, stem, pf_synology_catalog_album(cfg)) != 0 ||
        !rendition_ready(stage_path, stem)) {
        pf_logf("synology prescale failed");
        {
            int ip = index_then_publish(cfg, dfd, sfd, stage_name, stem, 0);
            if (ip < 0) pf_prescale_mark_failed(cfg->photo_dir, stem, stem);
        }
        close(sfd);
        clear_stage_fd(dfd, stage_name);
        close(dfd);
        return SY_ITEM_SKIP;
    }
    unlinkat(sfd, jpg_name, 0);
    close(sfd);
    sfd = -1;
    {
        int ip = index_then_publish(cfg, dfd, -1, stage_name, stem, 1);
        if (ip != 0) {
            clear_stage_fd(dfd, stage_name);
            close(dfd);
            if (ip > 0) return SY_ITEM_SKIP;
            return PF_SY_FAIL;
        }
    }
    clear_stage_fd(dfd, stage_name);
    close(dfd);
    return PF_SY_OK;
}

static int list_page(pf_sy_cfg *cfg, pf_https *h, const char *sid, int offset,
                     item_t *items, int *n_items, int *dropped) {
    char add[128], body[512], extra[512];
    char *mem;
    pf_http_resp resp;
    int r, code = 0;
    const char *raw = "[\"thumbnail\",\"resolution\",\"orientation\"]";
    *n_items = 0;
    if (dropped) *dropped = 0;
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
    if (resp.status != 200 ||
        parse_items(mem, resp.body_len, items, PAGE_CAP, n_items, dropped) != 0) {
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
    commit_state(PF_SY_WRONG_PASSWORD, until, fails, 1);
    pf_logf("synology wrong password; backing off %ld s", delay);
    return PF_SY_WRONG_PASSWORD;
}

#if !defined(PF_TARGET_FRAME)
static int g_storage_hook;
static uint64_t g_storage_avail;
static uint64_t g_storage_used;
#endif

void pf_synology_storage_test_hook(int enabled, uint64_t avail, uint64_t used) {
#if defined(PF_TARGET_FRAME)
    (void)enabled;
    (void)avail;
    (void)used;
#else
    g_storage_hook = enabled ? 1 : 0;
    g_storage_avail = avail;
    g_storage_used = used;
#endif
}

static uint64_t usage_fd(int dfd, int depth) {
    int fd;
    DIR *d;
    struct dirent *de;
    uint64_t sum = 0;
    if (dfd < 0 || depth > 1) return 0;
    fd = dup(dfd);
    if (fd < 0) return 0;
    d = fdopendir(fd);
    if (!d) {
        close(fd);
        return 0;
    }
    while ((de = readdir(d)) != NULL) {
        struct stat st;
        if (!component_ok(de->d_name)) continue;
        if (fstatat(dirfd(d), de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (S_ISREG(st.st_mode)) sum += (uint64_t)st.st_size;
        else if (S_ISDIR(st.st_mode) && depth < 1) {
            int sub = openat(dirfd(d), de->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (sub >= 0) {
                if (final_check(dirfd(d), sub, de->d_name)) sum += usage_fd(sub, depth + 1);
                close(sub);
            }
        }
    }
    closedir(d);
    return sum;
}

static int storage_room(const char *dir) {
    uint64_t avail, used;
    int dfd;
#if !defined(PF_TARGET_FRAME)
    if (g_storage_hook) {
        avail = g_storage_avail;
        used = g_storage_used;
        goto check;
    }
#endif
    {
        struct statvfs sv;
        if (!dir || statvfs(dir, &sv) != 0 || sv.f_frsize <= 0) return 0;
        avail = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
    }
    dfd = open_photo_dir(dir);
    if (dfd < 0) return 0;
    used = usage_fd(dfd, 0);
    close(dfd);
#if !defined(PF_TARGET_FRAME)
check:
#endif
    if (avail < (uint64_t)PF_STORAGE_RESERVE_BYTES + (uint64_t)PF_STORAGE_ITEM_BUDGET) return 0;
    if (used > (uint64_t)PF_STORAGE_QUOTA_BYTES ||
        (uint64_t)PF_STORAGE_QUOTA_BYTES - used < (uint64_t)PF_STORAGE_ITEM_BUDGET)
        return 0;
    return 1;
}

static int sync_inner(pf_sy_cfg *cfg) {
    char qc[256], region[64], relay[256], sid[128];
    relay_redir_ctx rctx;
    char *mem = NULL;
    pf_https *qc_h = NULL, *relay_h = NULL;
    row_t *rows = NULL;
    item_t *page = NULL;
    int nrows = 0, st, code = 0, complete = 1, offset = 0, relogin = 0;
    int pass_skips = 0, saw_list = 0;
    time_t backoff_until = 0;
    int fails = 0;
    sid[0] = 0;
    if (!cfg || !cfg->photo_dir[0]) return PF_SY_FAIL;
    if (cfg->cancel && cfg->cancel()) return PF_SY_CANCELLED;
    if (!qc_id_ok(cfg->qc_id) || !share_code_ok(cfg->sharing_id) || strlen(cfg->password) > 64)
        return PF_SY_BAD_CONFIG;
    /* The clock runner queries SNTP. This pass does not. A closed clock
       does not write synology.state and does not open HTTPS, so an HTTP
       Date cannot move a clock that is still before the build instant.
       This sits ahead of the backoff read so a 1970 clock does not stamp
       bad_since or treat a saved backoff as real. */
    if (!pf_clock_ready()) {
        pf_logf("synology clock gate closed");
        return PF_SY_CLOCK_CLOSED;
    }
    load_skip_window();
    read_backoff(&backoff_until, &fails);
    if (backoff_until > pf_clock_now()) {
        commit_state(PF_SY_WRONG_PASSWORD, backoff_until, fails, 0);
        pf_logf("synology wrong password; still backing off");
        return PF_SY_WRONG_PASSWORD;
    }
    snprintf(qc, sizeof qc, "%s", cfg->qc_host[0] ? cfg->qc_host : "global.quickconnect.to");
    if (!host_ok(qc)) return PF_SY_BAD_CONFIG;
    {
        pf_dns_cfg dns;
        pf_dns_addr throwaway[1];
        int tn = 0;
        fill_dns(cfg, &dns);
        if (pf_dns_resolve(&dns, qc, throwaway, 1, &tn) == PF_DNS_NO_RESOLVER) {
            commit_state(PF_SY_NO_RESOLVER, 0, fails, 1);
            pf_logf("synology no resolver");
            return PF_SY_NO_RESOLVER;
        }
    }
    /* Serv.php stays on this host. The relay handle carries the policy. */
    st = open_https(cfg, qc, NULL, NULL, &qc_h);
    if (st != PF_HTTP_OK) {
        st = map_http(st);
        commit_state(st, 0, fails, 1);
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
        /* id is the client name. The QuickConnect id is serverID. */
        snprintf(body, sizeof body,
                 "[{\"version\":1,\"command\":\"get_server_info\",\"stop_when_error\":false,"
                 "\"stop_when_success\":false,\"id\":\"mainapp_https\",\"serverID\":\"%s\"}]",
                 cfg->qc_id);
        st = https_post(qc_h, "/Serv.php", "application/json", body, NULL, mem, 8192, &resp);
        if (st != PF_HTTP_OK || resp.status != 200) {
            st = st != PF_HTTP_OK ? map_http(st) : PF_SY_UNREACHABLE;
            goto done;
        }
        if (resp.body_len < 8191) mem[resp.body_len] = 0;
        else mem[8191] = 0;
        /* The handshake above was verified. One Date is a single sample:
           same policy and pending step as SNTP, and it does not raise the
           floor. The clock runner owns SNTP, so a Date is applied whenever
           the response has one. */
        if (resp.date_unix != 0) {
            int as = pf_time_apply_sample(resp.date_unix, NULL);
            if (as == PF_SNTP_OK) pf_logf("synology http date stepped");
            else if (as != PF_SNTP_UNCHANGED) pf_logf("synology http date refused");
        }
        if (json_code(mem, resp.body_len, &code) && code != 0) {
            st = PF_SY_UNREACHABLE;
            goto done;
        }
        {
            const char *ev = json_value(mem, mem + strlen(mem), "errno");
            if (ev && atoi(ev) != 0) {
                st = PF_SY_RELAY;
                goto done;
            }
        }
        {
            const char *v = json_value(mem, mem + strlen(mem), "relay_region");
            if (!v || json_str(v, mem + strlen(mem), region, sizeof region) != 0 || !id_ok(region)) {
                pf_logf("synology relay region missing");
                st = PF_SY_RELAY;
                goto done;
            }
        }
    }
    pf_https_close(qc_h);
    qc_h = NULL;
#ifdef PF_TEST
    /* Test dial name. Not a config key. The shipped build always builds the
       relay name and always runs the shape check below. */
    if (cfg->relay_host[0])
        snprintf(relay, sizeof relay, "%s", cfg->relay_host);
    else
#endif
        snprintf(relay, sizeof relay, "%s.%s.quickconnect.to", cfg->qc_id, region);
    if (!host_ok(relay)) {
        st = PF_SY_FAIL;
        goto done;
    }
    /* A region such as "direct" is not a relay we dial. */
#ifdef PF_TEST
    if (!cfg->relay_host[0] && !pf_synology_relay_redirect_ok(relay, cfg->qc_id, region)) {
#else
    if (!pf_synology_relay_redirect_ok(relay, cfg->qc_id, region)) {
#endif
        pf_logf("synology relay region refused");
        st = PF_SY_RELAY;
        goto done;
    }
    memset(&rctx, 0, sizeof rctx);
    snprintf(rctx.qc_id, sizeof rctx.qc_id, "%s", cfg->qc_id);
    snprintf(rctx.region, sizeof rctx.region, "%s", region);
    /* Login 307/308 may move to <qc id>.<region or region plus 1–2 digits>.quickconnect.to.
       A label "direct" is refused. One cross-host move per handle. ASCII case
       and one trailing dot are the same host and do not spend it. Serv.php does not move. */
    st = open_https(cfg, relay, relay_host_ok, &rctx, &relay_h);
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
    mkdir(cfg->photo_dir, 0755);
    if (index_load(cfg->photo_dir, rows, INDEX_CAP, &nrows, NULL, NULL, 0) != 0) {
        st = PF_SY_FAIL;
        goto done;
    }
    g_syncing = 1;
    g_in_progress = 0;
    g_unsupported = 0;
    g_total = -1;
    write_progress(backoff_until, fails);
    while (offset < INDEX_CAP) {
        int n_items = 0, i, lr, page_drops = 0;
        lr = list_page(cfg, relay_h, sid, offset, page, &n_items, &page_drops);
        if (page_drops > 0) pass_skips += page_drops;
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
        if (n_items < PAGE_CAP) g_total = offset + n_items;
        for (i = 0; i < n_items; i++) {
            row_t *row;
            char stem[80];
            int dr;
            if (strcmp(page[i].type, "photo") != 0) {
                pf_logf("synology skip non-photo");
                continue;
            }
            if (stem_of(page[i].id, stem, sizeof stem) != 0) {
                pass_skips++;
                pf_logf("synology skip item");
                continue;
            }
            if (nrows >= INDEX_CAP && !find_row(rows, nrows, page[i].id)) {
                pf_logf("synology photo index full");
                complete = 0;
                break;
            }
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
                if (g_in_progress < 1000000) g_in_progress++;
                continue;
            }
            if (!storage_room(cfg->photo_dir)) {
                pf_logf("synology storage full");
                st = PF_SY_STORAGE_FULL;
                complete = 0;
                break;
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
            if (dr == SY_ITEM_UNSUPPORTED) {
                if (g_unsupported < 1000000) g_unsupported++;
                continue;
            }
            if (dr == SY_ITEM_SKIP) {
                pass_skips++;
                if (!row) {
                    if (nrows >= INDEX_CAP) {
                        pf_logf("synology photo index full");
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
                    pf_logf("synology photo index full");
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
            if (g_in_progress < 1000000) g_in_progress++;
        }
        write_progress(backoff_until, fails);
        if (!complete) break;
        if (n_items < PAGE_CAP) break;
        offset += PAGE_CAP;
        if (offset >= INDEX_CAP) {
            pf_logf("synology photo index full");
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
    if (index_write(cfg->photo_dir, cfg->qc_id, rows, nrows) != 0)
        pf_logf("synology index write failed");
    if (pass_skips > 0) add_skips(pass_skips);
    else if (saw_list && st == PF_SY_OK) clear_skips();
    if (st != PF_SY_OK) goto done;
done:
    if (st == PF_SY_OK) commit_state(PF_SY_OK, 0, 0, 0);
    else if (st == PF_SY_STORAGE_FULL) commit_state(st, 0, fails, 0);
    else if (st != PF_SY_WRONG_PASSWORD && st != PF_SY_CLOCK_CLOSED)
        commit_state(st, 0, fails, 1);
    pf_https_close(qc_h);
    pf_https_close(relay_h);
    free(mem);
    free(rows);
    free(page);
    pf_wipe(sid, sizeof sid);
    return st;
}

const char *pf_synology_catalog_album(const pf_sy_cfg *cfg) {
    if (!cfg) return "";
    if (cfg->album_name[0]) return cfg->album_name;
    if (cfg->qc_id[0]) return cfg->qc_id;
    return "";
}

int pf_synology_last_total(void) { return g_total; }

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
    if (st.st_uid != geteuid()) {
        close(fd);
        pf_logf("synology config owner mismatch");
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
                else if (strcmp(key, "album") == 0) {
                    /* Optional. A value that does not fit is ignored, not a bad file. */
                    if (strlen(val) < sizeof cfg->album_name)
                        snprintf(cfg->album_name, sizeof cfg->album_name, "%s", val);
                }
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

static volatile sig_atomic_t g_pass_busy;

int pf_synology_pass_busy(void) { return g_pass_busy != 0; }

void pf_synology_test_busy(int on) { g_pass_busy = on ? 1 : 0; }

int pf_synology_sync_once(pf_sy_cfg *cfg) {
    int st;
    if (!cfg) return PF_SY_FAIL;
    if (cfg->photo_dir[0] && cfg->qc_id[0]) (void)backfill_sy_index(cfg);
    /* One TLS job. Uncontended trylock does not sleep and does not
       change the pass result. Cancel while waiting does not start it. */
    while (pf_netjob_trylock() != 0) {
        if (cfg->cancel && cfg->cancel()) {
            pf_wipe(cfg->password, sizeof cfg->password);
            return PF_SY_CANCELLED;
        }
        poll(NULL, 0, 200);
    }
    g_pass_busy = 1;
    st = sync_inner(cfg);
    g_pass_busy = 0;
    pf_netjob_unlock();
    pf_wipe(cfg->password, sizeof cfg->password);
    return st;
}

static char g_cfgdir[512];
static char g_photodir[512];

int pf_synology_copy_photo_dir(char *out, size_t n) {
    if (!out || n == 0) return -1;
    out[0] = 0;
    if (!g_photodir[0]) return -1;
    snprintf(out, n, "%s", g_photodir);
    return 0;
}

static pthread_t g_th;
static int g_on;
static volatile sig_atomic_t g_stop;

static int svc_cancel(void) {
    return __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) != 0;
}

#ifdef PF_TEST
static void (*g_wait_hook)(int ms);
static int g_dial_on;
static char g_dial_resolv[512];
static char g_dial_qc[256];
static char g_dial_relay[256];
static int g_dial_https;
static int g_dial_ntp;

void pf_synology_test_wait_hook(void (*fn)(int ms)) { g_wait_hook = fn; }

void pf_synology_test_dial(const char *resolv_path, const char *qc_host, const char *relay_host,
                           int https_port, int ntp_port) {
    g_dial_on = 1;
    snprintf(g_dial_resolv, sizeof g_dial_resolv, "%s", resolv_path ? resolv_path : "");
    snprintf(g_dial_qc, sizeof g_dial_qc, "%s", qc_host ? qc_host : "");
    snprintf(g_dial_relay, sizeof g_dial_relay, "%s", relay_host ? relay_host : "");
    g_dial_https = https_port;
    g_dial_ntp = ntp_port;
}

void pf_synology_test_dial_clear(void) {
    g_dial_on = 0;
    g_dial_resolv[0] = 0;
    g_dial_qc[0] = 0;
    g_dial_relay[0] = 0;
    g_dial_https = 0;
    g_dial_ntp = 0;
}

int pf_synology_test_index_stem(const char *photo_dir, const char *qc_id, const char *stem,
                               int with_images) {
    pf_sy_cfg cfg;
    memset(&cfg, 0, sizeof cfg);
    if (!photo_dir || !qc_id || !stem) return -1;
    snprintf(cfg.photo_dir, sizeof cfg.photo_dir, "%s", photo_dir);
    snprintf(cfg.qc_id, sizeof cfg.qc_id, "%s", qc_id);
    return index_stored(&cfg, stem, with_images);
}

int pf_synology_test_backfill(const char *photo_dir, const char *qc_id) {
    pf_sy_cfg cfg;
    memset(&cfg, 0, sizeof cfg);
    if (!photo_dir || !qc_id) return -1;
    snprintf(cfg.photo_dir, sizeof cfg.photo_dir, "%s", photo_dir);
    snprintf(cfg.qc_id, sizeof cfg.qc_id, "%s", qc_id);
    return backfill_sy_index(&cfg);
}

void pf_synology_test_index_fail(int on) { g_index_fail = on ? 1 : 0; }

int pf_synology_test_commit_stage(const char *photo_dir, const char *qc_id, const char *stage_name,
                                 const char *stem, int with_images) {
    pf_sy_cfg cfg;
    int dfd, sfd, rc;
    memset(&cfg, 0, sizeof cfg);
    if (!photo_dir || !qc_id || !stage_name || !stem) return -1;
    snprintf(cfg.photo_dir, sizeof cfg.photo_dir, "%s", photo_dir);
    snprintf(cfg.qc_id, sizeof cfg.qc_id, "%s", qc_id);
    dfd = open_photo_dir(photo_dir);
    if (dfd < 0) return -1;
    sfd = openat(dfd, stage_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (sfd < 0) {
        close(dfd);
        return -1;
    }
    rc = index_then_publish(&cfg, dfd, sfd, stage_name, stem, with_images);
    close(sfd);
    close(dfd);
    return rc;
}
#endif

int pf_synology_wait_ms(int clock_ready, int refresh_s, unsigned jitter) {
    int base;
    if (!clock_ready) return 3000 + (int)(jitter % 5u) * 1000;
    base = refresh_s;
    if (base < 1 || base > 86400) base = 900;
    return base * 1000 + (int)(jitter % 61u) * 1000;
}

static void sleep_ms(int ms, int wake_clock) {
    int down;
    int clock_down;
#ifdef PF_TEST
    if (g_wait_hook) {
        g_wait_hook(ms);
        return;
    }
#endif
    down = !pf_net_link_up();
    clock_down = wake_clock && !pf_clock_ready();
    while (ms > 0 && __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) == 0) {
        int slice = ms > 200 ? 200 : ms;
        poll(NULL, 0, slice);
        ms -= slice;
        if (down && pf_net_link_up()) return;
        if (clock_down && pf_clock_ready()) return;
    }
}

static void *svc_main(void *arg) {
    (void)arg;
    while (__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) == 0) {
        char path[700];
        struct stat st;
        int wait_s = 30;
        unsigned char jitter = 0;
        int wake_clock = 0;
        load_skip_window();
        snprintf(path, sizeof path, "%s/secrets/synology.conf", g_cfgdir);
        if (stat(path, &st) != 0) {
            g_syncing = 0;
            write_state(PF_SY_NEED_CONFIG, 0, 0);
            sleep_ms(5000, 0);
            continue;
        }
        if (!S_ISREG(st.st_mode) || (st.st_mode & 077) != 0) {
            g_syncing = 0;
            write_state(PF_SY_BAD_CONFIG, 0, 0);
            pf_logf("synology config is group or world accessible");
            sleep_ms(5000, 0);
            continue;
        }
        if (st.st_uid != geteuid()) {
            g_syncing = 0;
            write_state(PF_SY_BAD_CONFIG, 0, 0);
            pf_logf("synology config owner mismatch");
            sleep_ms(5000, 0);
            continue;
        }
        {
            pf_sy_cfg cfg;
            int rc = pf_synology_load_file(path, &cfg);
            if (rc != PF_SY_OK) {
                g_syncing = 0;
                write_state(rc, 0, 0);
                sleep_ms(5000, 0);
                continue;
            }
            snprintf(cfg.photo_dir, sizeof cfg.photo_dir, "%s", g_photodir);
            cfg.cancel = svc_cancel;
#ifdef PF_TEST
            if (g_dial_on) {
                if (g_dial_resolv[0])
                    snprintf(cfg.resolv_path, sizeof cfg.resolv_path, "%s", g_dial_resolv);
                if (g_dial_qc[0]) snprintf(cfg.qc_host, sizeof cfg.qc_host, "%s", g_dial_qc);
                if (g_dial_relay[0])
                    snprintf(cfg.relay_host, sizeof cfg.relay_host, "%s", g_dial_relay);
                if (g_dial_https > 0) cfg.https_port = g_dial_https;
                if (g_dial_ntp > 0) cfg.ntp_port = g_dial_ntp;
            }
#endif
            rc = pf_synology_sync_once(&cfg);
            wait_s = cfg.refresh_s > 0 ? cfg.refresh_s : 900;
            if (rc == PF_SY_WRONG_PASSWORD && pf_clock_ready()) {
                time_t until = 0, now;
                int fails = 0;
                read_backoff(&until, &fails);
                now = pf_clock_now();
                if (until > now && until - now < 86400) wait_s = (int)(until - now);
            }
            if (!pf_clock_ready() || rc == PF_SY_NO_RESOLVER || rc == PF_SY_CLOCK_CLOSED)
                wait_s = -1;
            wake_clock = !pf_clock_ready();
            (void)rc;
        }
        if (pf_random(&jitter, 1) != 0) jitter = 0;
        if (wait_s < 0)
            sleep_ms(pf_synology_wait_ms(0, 0, jitter), wake_clock);
        else
            sleep_ms(pf_synology_wait_ms(1, wait_s, jitter), 0);
    }
    return NULL;
}

int pf_synology_fetcher_allowed(uid_t uid) {
    return uid != 0;
}

void pf_synology_service_start(const char *config_dir, const char *photo_dir) {
    if (g_on) return;
    if (!config_dir || !config_dir[0] || !photo_dir || !photo_dir[0]) return;
    snprintf(g_cfgdir, sizeof g_cfgdir, "%s", config_dir);
    snprintf(g_photodir, sizeof g_photodir, "%s", photo_dir);
    pf_config_set_dir(g_cfgdir);
    __atomic_store_n(&g_stop, 0, __ATOMIC_RELEASE);
    if (pthread_create(&g_th, NULL, svc_main, NULL) != 0) {
        pf_logf("synology thread failed");
        return;
    }
    g_on = 1;
}

int pf_config_file_ok(const struct stat *st, uid_t uid) {
    if (!st || !S_ISREG(st->st_mode)) return 0;
    if ((st->st_mode & 077) != 0) return 0;
    if (st->st_uid != uid) return 0;
    return 1;
}

void pf_synology_service_stop(void) {
    if (!g_on) return;
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
    pthread_join(g_th, NULL);
    g_on = 0;
}
