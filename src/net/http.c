#define _GNU_SOURCE
#include "http.h"

#include "ca.h"
#include "clock.h"
#include "log.h"
#include "timepol.h"
#include "tls.h"

#include <stdint.h>
#include <time.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "mbedtls/platform_util.h"

enum {
    /* Outgoing request only. The response cap below is a counter, not this array. */
    REQ_CAP = 8192,
    /* Response header block, status line included. Measured 2026-12-17:
       GitHub's 302 for the v1.0.0 asset is 5737 bytes, and one CSP line is
       4203. 8192 only works once that line is discarded (about 2455 bytes
       left), and /latest also carries Set-Cookie lines (415, 134, 123).
       32 KiB is the hard stop: every discarded byte counts, and the reader
       takes no byte past it. */
    HDR_CAP = 32 * 1024,
    /* Location value, the path copied from it, and a header line the client
       parses. That 302's Location line is 929 bytes (value 919, query 794).
       1024 is within about a hundred bytes. 4096 still fails closed. */
    LOC_CAP = 4096,
    /* Status line, reason phrase included. Longer than this is a protocol error. */
    STATUS_CAP = 1024,
    JSON_CAP = 1024 * 1024,
    FILE_CAP = 16 * 1024 * 1024,
    INTERIM_CAP = 8
};

struct pf_https {
    pf_https_cfg cfg;
    pf_dns_cfg dns;
    char host[256];
    char orig_host[256]; /* host at open; restored if the moving request fails */
    int cross_moves;     /* cross-host changes committed on this handle */
    int fd;
    pf_tls *tls;
    int64_t deadline;
    int64_t total_end;
    int alive;
};

static int set_nonblock(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0) return -1;
    return fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static void close_conn(pf_https *c) {
    if (c->tls) {
        pf_tls_free(c->tls);
        c->tls = NULL;
    }
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
    c->alive = 0;
}

static void bump(pf_https *c) {
    int64_t idle = pf_mono_ms() + (c->cfg.read_ms > 0 ? c->cfg.read_ms : 20000);
    c->deadline = idle < c->total_end ? idle : c->total_end;
}

static int tcp_connect(const pf_dns_addr *a, int port, int timeout_ms, int (*cancel)(void)) {
    struct sockaddr_storage ss;
    socklen_t sl;
    int fd, r, err = 0;
    socklen_t el = sizeof err;
    int64_t end;
    memset(&ss, 0, sizeof ss);
    if (a->family == AF_INET) {
        struct sockaddr_in *in = (struct sockaddr_in *)&ss;
        in->sin_family = AF_INET;
        in->sin_port = htons((uint16_t)port);
        memcpy(&in->sin_addr, a->addr, 4);
        sl = sizeof *in;
    } else if (a->family == AF_INET6) {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&ss;
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons((uint16_t)port);
        memcpy(&in6->sin6_addr, a->addr, 16);
        sl = sizeof *in6;
    } else {
        return -1;
    }
    /* Connected client only. The kernel picks the source port. No bind, no listen. */
    fd = socket(a->family, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (set_nonblock(fd) != 0) {
        close(fd);
        return -1;
    }
    r = connect(fd, (struct sockaddr *)&ss, sl);
    if (r < 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    end = pf_mono_ms() + (timeout_ms > 0 ? timeout_ms : 10000);
    while (r < 0) {
        struct pollfd p;
        int64_t left = end - pf_mono_ms();
        int slice, pr;
        if (cancel && cancel()) {
            close(fd);
            return -2;
        }
        if (left <= 0) {
            close(fd);
            return -2;
        }
        slice = left > 200 ? 200 : (int)left;
        p.fd = fd;
        p.events = POLLOUT;
        pr = poll(&p, 1, slice);
        if (pr < 0 && errno == EINTR) continue;
        if (pr < 0) {
            close(fd);
            return -1;
        }
        if (pr == 0) continue;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err) {
            close(fd);
            return -1;
        }
        break;
    }
    return fd;
}

int pf_http_parse_content_length(const char *val, size_t *out) {
    uint64_t v = 0;
    size_t i;
    if (!val || !val[0] || !out) return -1;
    for (i = 0; val[i]; i++) {
        unsigned char c = (unsigned char)val[i];
        if (c < '0' || c > '9') return -1;
        if (i >= 10) return -1;
        v = v * 10u + (uint64_t)(c - '0');
    }
    if (v > (uint64_t)SIZE_MAX) return -1;
    *out = (size_t)v;
    return 0;
}

static int dial(pf_https *c) {
    pf_dns_addr addrs[4];
    int n = 0, i, st, port, saw_tcp = 0;
    unsigned char *ca = NULL;
    size_t ca_n = 0;
    if (!pf_clock_ready()) return PF_HTTP_CLOCK;
    if (c->cfg.cancel && c->cfg.cancel()) return PF_HTTP_CANCEL;
    if (pf_ca_read(&ca, &ca_n) != 0) return PF_HTTP_TLS;
    st = pf_dns_resolve(&c->dns, c->host, addrs, 4, &n);
    if (st == PF_DNS_NO_RESOLVER) {
        free(ca);
        return PF_HTTP_NO_RESOLVER;
    }
    if (st != PF_DNS_OK || n < 1) {
        free(ca);
        return PF_HTTP_DNS;
    }
    port = c->cfg.port > 0 ? c->cfg.port : 443;
    c->total_end = pf_mono_ms() + (c->cfg.total_ms > 0 ? c->cfg.total_ms : 60000);
    bump(c);
    /* No TCP connection is unreachable. A handshake that ran and failed stays TLS. */
    for (i = 0; i < n && i < 4; i++) {
        pf_tls_opts opt;
        int fd = tcp_connect(&addrs[i], port, c->cfg.connect_ms, c->cfg.cancel);
        int hs;
        if (fd == -2) {
            free(ca);
            return PF_HTTP_CANCEL;
        }
        if (fd < 0) continue;
        saw_tcp = 1;
        memset(&opt, 0, sizeof opt);
        opt.fd = fd;
        opt.hostname = c->host;
        opt.ca_pem = ca;
        opt.ca_pem_len = ca_n;
        opt.cancel = c->cfg.cancel;
        opt.deadline_ms = &c->deadline;
        bump(c);
        hs = pf_tls_handshake(&c->tls, &opt);
        if (hs == 0) {
            time_t nb = 0;
            c->fd = fd;
            c->alive = 1;
            /* Floor value is the chain notBefore. There is no clock fallback. */
            if (c->cfg.note_verified_time && pf_tls_chain_not_before(c->tls, &nb) == 0)
                pf_time_on_tls(1, nb);
            free(ca);
            return PF_HTTP_OK;
        }
        close(fd);
        c->tls = NULL;
        if (hs == -2) {
            free(ca);
            return c->cfg.cancel && c->cfg.cancel() ? PF_HTTP_CANCEL : PF_HTTP_TIMEOUT;
        }
    }
    free(ca);
    if (!saw_tcp) {
        pf_logf("tcp connect failed");
        return PF_HTTP_IO;
    }
    /* Handshake ran and failed. ok=0 does not move the floor. */
    if (c->cfg.note_verified_time) pf_time_on_tls(0, 0);
    pf_logf("tls connect failed");
    return PF_HTTP_TLS;
}

int pf_https_open(pf_https **out, const pf_https_cfg *cfg) {
    pf_https *c;
    if (out) *out = NULL;
    if (!out || !cfg || !cfg->host || !cfg->host[0]) return PF_HTTP_PROTO;
    if (!pf_clock_ready()) return PF_HTTP_CLOCK;
    c = (pf_https *)calloc(1, sizeof *c);
    if (!c) return PF_HTTP_IO;
    c->cfg = *cfg;
    c->fd = -1;
    snprintf(c->host, sizeof c->host, "%s", cfg->host);
    snprintf(c->orig_host, sizeof c->orig_host, "%s", cfg->host);
    c->cross_moves = 0;
    c->cfg.host = c->host;
    if (cfg->dns) c->dns = *cfg->dns;
    c->cfg.dns = &c->dns;
    c->cfg.cancel = cfg->cancel;
    *out = c;
    return PF_HTTP_OK;
}

static int io_map(int r) {
    if (r == -2) return PF_HTTP_TIMEOUT;
    return PF_HTTP_IO;
}

static int read_some(pf_https *c, void *buf, size_t n, size_t *got) {
    int r;
    bump(c);
    r = pf_tls_read(c->tls, buf, n, got);
    if (r == 0 && *got == 0) return 1; /* eof */
    if (r != 0) return io_map(r);
    return PF_HTTP_OK;
}

static int read_full(pf_https *c, void *buf, size_t n) {
    unsigned char *p = (unsigned char *)buf;
    size_t off = 0;
    while (off < n) {
        size_t got = 0;
        int r = read_some(c, p + off, n - off, &got);
        if (r != PF_HTTP_OK) return r;
        off += got;
    }
    return PF_HTTP_OK;
}

static int read_line(pf_https *c, char *buf, size_t n) {
    size_t i = 0;
    while (i + 1 < n) {
        char ch;
        size_t got = 0;
        int r = read_some(c, &ch, 1, &got);
        if (r != PF_HTTP_OK) return r;
        if (ch == '\n') {
            if (i > 0 && buf[i - 1] == '\r') i--;
            buf[i] = 0;
            return PF_HTTP_OK;
        }
        /* A NUL would end the C string and hide the rest of the line. */
        if (ch == '\0') return PF_HTTP_PROTO;
        buf[i++] = ch;
    }
    return PF_HTTP_PROTO;
}

static void take_sid(pf_http_resp *resp, const char *line) {
    const char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    for (;;) {
        const char *sc;
        if (strncmp(p, "sharing_sid=", 12) == 0) {
            const char *v = p + 12;
            size_t i = 0;
            while (v[i] && v[i] != ';' && v[i] != ' ' && v[i] != '\t' && i + 1 < sizeof resp->sharing_sid) {
                resp->sharing_sid[i] = v[i];
                i++;
            }
            resp->sharing_sid[i] = 0;
            if (i > 0) resp->have_sid = 1;
            return;
        }
        sc = strchr(p, ';');
        if (!sc) break;
        p = sc + 1;
        while (*p == ' ' || *p == '\t') p++;
    }
}

static void take_content_type(pf_http_resp *resp, const char *val) {
    size_t n = 0, i;
    if (!resp) return;
    resp->content_type[0] = 0;
    if (!val) return;
    while (*val == ' ' || *val == '\t') val++;
    while (val[n] && val[n] != ';' && val[n] != ' ' && val[n] != '\t' &&
           val[n] != '\r' && n + 1 < sizeof resp->content_type)
        n++;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)val[i];
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        resp->content_type[i] = (char)c;
    }
    resp->content_type[n] = 0;
}

static int header_is(const char *line, const char *name, const char **val) {
    size_t n = strlen(name);
    size_t i;
    for (i = 0; i < n; i++) {
        if (tolower((unsigned char)line[i]) != tolower((unsigned char)name[i])) return 0;
    }
    if (line[n] != ':') return 0;
    *val = line + n + 1;
    while (**val == ' ' || **val == '\t') (*val)++;
    return 1;
}

/* Names exchange_once2 parses. Anything else may be discarded on overflow. */
static int header_used(const char *line) {
    const char *val = NULL;
    return header_is(line, "Set-Cookie", &val) || header_is(line, "Content-Type", &val) ||
           header_is(line, "Content-Length", &val) || header_is(line, "Transfer-Encoding", &val) ||
           header_is(line, "Connection", &val) || header_is(line, "Date", &val) ||
           header_is(line, "Location", &val);
}

/* One status or header line. n includes the NUL. *got counts every byte
   read, including CR and LF, and this reads no byte that would make *got
   pass cap. discard is 0 for the status line: overflow is PF_HTTP_PROTO
   and the next byte stays unread. A header the client parses fails the
   same way. An unused header is drained through LF, and those bytes still
   count. A NUL is a protocol error. EOF is the read_some code, not OK. */
static int read_hdr_line(pf_https *c, char *buf, size_t n, int discard, size_t *got, size_t cap) {
    size_t i = 0;
    int drain = 0;
    if (!buf || n < 2 || !got) return PF_HTTP_PROTO;
    buf[0] = 0;
    for (;;) {
        char ch;
        size_t g = 0;
        int r;
        if (*got >= cap) return PF_HTTP_PROTO;
        if (!drain && i + 1 >= n) {
            buf[i] = 0;
            if (!discard || header_used(buf)) return PF_HTTP_PROTO;
            drain = 1;
        }
        r = read_some(c, &ch, 1, &g);
        if (r != PF_HTTP_OK) return r;
        (*got)++;
        if (ch == '\0') return PF_HTTP_PROTO;
        if (ch == '\n') {
            if (!drain && i > 0 && buf[i - 1] == '\r') i--;
            buf[i] = 0;
            return PF_HTTP_OK;
        }
        if (!drain) buf[i++] = ch;
    }
}

static int sink_bytes(pf_https *c, const pf_http_req *req, pf_http_resp *resp, size_t n, size_t cap) {
    while (n) {
        unsigned char buf[4096];
        size_t chunk = n > sizeof buf ? sizeof buf : n;
        int r;
        if (resp->body_len + chunk > cap) return PF_HTTP_TOO_LARGE;
        r = read_full(c, buf, chunk);
        if (r != PF_HTTP_OK) return r;
        if (req->out_file) {
            if (fwrite(buf, 1, chunk, req->out_file) != chunk) return PF_HTTP_IO;
        } else if (req->out_mem) {
            if (resp->body_len + chunk > req->out_cap) return PF_HTTP_TOO_LARGE;
            memcpy(req->out_mem + resp->body_len, buf, chunk);
        }
        resp->body_len += chunk;
        n -= chunk;
    }
    return PF_HTTP_OK;
}

static int read_chunked(pf_https *c, const pf_http_req *req, pf_http_resp *resp, size_t cap) {
    for (;;) {
        char line[64];
        char *end = NULL;
        unsigned long sz;
        int r = read_line(c, line, sizeof line);
        if (r != PF_HTTP_OK) return r;
        sz = strtoul(line, &end, 16);
        if (end == line) return PF_HTTP_PROTO;
        if (sz == 0) {
            /* Trailer lines until a blank line. */
            for (;;) {
                r = read_line(c, line, sizeof line);
                if (r != PF_HTTP_OK) return r;
                if (line[0] == 0) return PF_HTTP_OK;
            }
        }
        if (sz > cap || resp->body_len + sz > cap) return PF_HTTP_TOO_LARGE;
        r = sink_bytes(c, req, resp, (size_t)sz, cap);
        if (r != PF_HTTP_OK) return r;
        r = read_line(c, line, sizeof line);
        if (r != PF_HTTP_OK) return r;
        if (line[0] != 0) return PF_HTTP_PROTO;
    }
}

static int read_until_close(pf_https *c, const pf_http_req *req, pf_http_resp *resp, size_t cap) {
    for (;;) {
        unsigned char buf[4096];
        size_t got = 0;
        int r = read_some(c, buf, sizeof buf, &got);
        if (r == 1) return PF_HTTP_OK;
        if (r != PF_HTTP_OK) return r;
        if (resp->body_len + got > cap) return PF_HTTP_TOO_LARGE;
        if (req->out_file) {
            if (fwrite(buf, 1, got, req->out_file) != got) return PF_HTTP_IO;
        } else if (req->out_mem) {
            if (resp->body_len + got > req->out_cap) return PF_HTTP_TOO_LARGE;
            memcpy(req->out_mem + resp->body_len, buf, got);
        }
        resp->body_len += got;
    }
}

static int printable_ascii(const char *s) {
    size_t i;
    if (!s || !s[0]) return 0;
    for (i = 0; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x21 || c > 0x7e) return 0;
    }
    return 1;
}

static int ldh_hostname(const char *s) {
    size_t i, n, lab = 0;
    int start = 1;
    if (!s || !s[0]) return 0;
    n = strlen(s);
    if (n > 253) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '.') {
            if (lab == 0 || s[i - 1] == '-') return 0;
            lab = 0;
            start = 1;
            continue;
        }
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-'))
            return 0;
        if (start && c == '-') return 0;
        start = 0;
        if (++lab > 63) return 0;
    }
    return lab > 0 && s[n - 1] != '-';
}

/* 1 when a and b are the same DNS name. ASCII case only. One trailing
   dot does not differ. Same rule as the DNS name compare. */
static int host_same(const char *a, const char *b) {
    size_t i;
    if (!a || !b) return 0;
    for (i = 0;; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca == '.' && a[i + 1] == 0) ca = 0;
        if (cb == '.' && b[i + 1] == 0) cb = 0;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
        if (ca == 0) return 1;
    }
}

/* 0 relative (*path_in_loc is loc). 1 absolute https. -1 refuse.
   On 1, host_out and port_out are set. *path_in_loc NULL means "/". */
static int split_location(const char *loc, char *host_out, size_t host_n, int *port_out,
                          const char **path_in_loc) {
    const char *p, *slash, *colon;
    size_t hlen;
    int lport;
    if (!loc || !host_out || host_n < 2 || !port_out || !path_in_loc) return -1;
    if (!printable_ascii(loc)) return -1;
    if (loc[0] == '/') {
        if (loc[1] == '/') return -1;
        *path_in_loc = loc;
        return 0;
    }
    if (strncmp(loc, "https://", 8) != 0) return -1;
    p = loc + 8;
    slash = strchr(p, '/');
    if (!slash) slash = p + strlen(p);
    if (memchr(p, '@', (size_t)(slash - p))) return -1;
    colon = NULL;
    if (*p != '[') {
        const char *c;
        for (c = p; c < slash; c++) {
            if (*c == ':') {
                colon = c;
                break;
            }
        }
    }
    if (colon) {
        const char *d;
        unsigned portv = 0;
        int digits = 0;
        hlen = (size_t)(colon - p);
        /* ":0443" and ":0" are not the same port as 443. No leading zero. */
        if (colon + 1 >= slash || colon[1] == '0') return -1;
        for (d = colon + 1; d < slash; d++) {
            if (*d < '0' || *d > '9') return -1;
            digits++;
            if (digits > 5) return -1;
            portv = portv * 10u + (unsigned)(*d - '0');
            if (portv > 65535u) return -1;
        }
        if (digits < 1 || portv < 1u || portv > 65535u) return -1;
        lport = (int)portv;
    } else {
        hlen = (size_t)(slash - p);
        lport = 443;
    }
    if (hlen == 0 || hlen + 1 > host_n) return -1;
    memcpy(host_out, p, hlen);
    host_out[hlen] = 0;
    *port_out = lport;
    *path_in_loc = (*slash == '/') ? slash : NULL;
    return 1;
}

static int copy_loc_path(const char *pathpart, char *path, size_t path_n) {
    const char *src = pathpart ? pathpart : "/";
    size_t plen = strlen(src);
    if (!path || plen + 1 > path_n) return -1;
    memcpy(path, src, plen + 1);
    return 0;
}

static int date_leap(int y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

static int date_month_days(int y, int m) {
    static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && date_leap(y)) return 29;
    return d[m - 1];
}

/* Days from 1970-01-01. y is the full year, m is 1-12. */
static int date_ymd_ok(int y, int m, int d, int *wday) {
    static const int mdays_before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    int64_t days;
    int yy, i;
    if (y < 1970 || y > 9999 || m < 1 || m > 12 || d < 1 || d > date_month_days(y, m)) return -1;
    days = 0;
    for (yy = 1970; yy < y; yy++) days += date_leap(yy) ? 366 : 365;
    days += mdays_before[m - 1];
    if (m > 2 && date_leap(y)) days += 1;
    days += d - 1;
    i = (int)((days + 4) % 7); /* 1970-01-01 was Thursday. */
    if (i < 0) i += 7;
    *wday = i;
    return 0;
}

static int two_digits(const char *s) {
    if (s[0] < '0' || s[0] > '9' || s[1] < '0' || s[1] > '9') return -1;
    return (s[0] - '0') * 10 + (s[1] - '0');
}

static int four_digits(const char *s) {
    int i, v = 0;
    for (i = 0; i < 4; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + (s[i] - '0');
    }
    return v;
}

int pf_http_parse_date(const char *val, time_t *out) {
    static const char *wd[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *mo[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                  "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int day, year, hour, min, sec, month = -1, wday = -1, i;
    int64_t days, unix_s;
    if (out) *out = 0;
    if (!val || !out) return -1;
    if (strlen(val) != 29) return -1;
    if (val[3] != ',' || val[4] != ' ' || val[7] != ' ' || val[11] != ' ' || val[16] != ' ')
        return -1;
    if (val[19] != ':' || val[22] != ':' || val[25] != ' ') return -1;
    if (memcmp(val + 26, "GMT", 3) != 0) return -1;
    day = two_digits(val + 5);
    year = four_digits(val + 12);
    hour = two_digits(val + 17);
    min = two_digits(val + 20);
    sec = two_digits(val + 23);
    if (day < 0 || year < 0 || hour < 0 || min < 0 || sec < 0) return -1;
    if (hour > 23 || min > 59 || sec > 59) return -1;
    for (i = 0; i < 12; i++) {
        if (memcmp(val + 8, mo[i], 3) == 0) month = i + 1;
    }
    if (month < 0) return -1;
    if (date_ymd_ok(year, month, day, &wday) != 0) return -1;
    for (i = 0; i < 7; i++) {
        if (memcmp(val, wd[i], 3) == 0 && i == wday) break;
    }
    if (i == 7) return -1;
    days = 0;
    {
        int yy;
        static const int before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
        for (yy = 1970; yy < year; yy++) days += date_leap(yy) ? 366 : 365;
        days += before[month - 1];
        if (month > 2 && date_leap(year)) days += 1;
        days += day - 1;
    }
    unix_s = days * 86400 + (int64_t)hour * 3600 + (int64_t)min * 60 + sec;
    if (unix_s < 0 || unix_s > (int64_t)2147483647) return -1;
    *out = (time_t)unix_s;
    return 0;
}

/* 0 keep path (relative). 1 absolute same host. -1 refuse. */
int pf_http_redirect_path(const char *loc, const char *host, int port, char *path, size_t path_n) {
    char hbuf[256];
    const char *pathpart = NULL;
    int lport = 0;
    int k;
    if (!path || path_n < 2 || !host || !host[0]) return -1;
    k = split_location(loc, hbuf, sizeof hbuf, &lport, &pathpart);
    if (k < 0) return -1;
    if (k == 1 && (strcmp(hbuf, host) != 0 || lport != port)) return -1;
    if (copy_loc_path(pathpart, path, path_n) != 0) return -1;
    return k;
}

static int exchange_once2(pf_https *c, const pf_http_req *req, pf_http_resp *resp,
                          int *close_after, char *location, size_t location_n) {
    char hdr[REQ_CAP];
    char line[LOC_CAP];
    int n, r, status = 0, interim, rc;
    int have_len = 0, chunked = 0, bad_loc = 0, n_loc = 0, n_date = 0;
    size_t content_len = 0;
    size_t cap;
    char hostbuf[320];
    int port = c->cfg.port > 0 ? c->cfg.port : 443;
    size_t hdr_used = 0;
    *close_after = 0;
    if (location && location_n) location[0] = 0;
    if (port == 443) snprintf(hostbuf, sizeof hostbuf, "%s", c->host);
    else snprintf(hostbuf, sizeof hostbuf, "%s:%d", c->host, port);
    n = snprintf(hdr, sizeof hdr,
                 "%s %s HTTP/1.1\r\n"
                 "Host: %s\r\n"
                 "User-Agent: pf1007\r\n"
                 "Accept: */*\r\n"
                 "Connection: keep-alive\r\n",
                 req->method, req->path, hostbuf);
    if (n < 0 || (size_t)n >= sizeof hdr) {
        rc = PF_HTTP_PROTO;
        goto out;
    }
    hdr_used = (size_t)n;
    if (req->body && req->body_len) {
        int m = snprintf(hdr + hdr_used, sizeof hdr - hdr_used,
                         "Content-Type: %s\r\nContent-Length: %zu\r\n",
                         req->content_type ? req->content_type : "application/octet-stream",
                         req->body_len);
        if (m < 0 || (size_t)m >= sizeof hdr - hdr_used) {
            rc = PF_HTTP_PROTO;
            goto out;
        }
        hdr_used += (size_t)m;
    }
    if (req->extra_headers) {
        size_t el = strlen(req->extra_headers);
        if (hdr_used + el + 3 >= sizeof hdr) {
            rc = PF_HTTP_PROTO;
            goto out;
        }
        memcpy(hdr + hdr_used, req->extra_headers, el);
        hdr_used += el;
    }
    if (hdr_used + 2 >= sizeof hdr) {
        rc = PF_HTTP_PROTO;
        goto out;
    }
    memcpy(hdr + hdr_used, "\r\n", 2);
    hdr_used += 2;
    bump(c);
    r = pf_tls_write(c->tls, hdr, hdr_used);
    if (r != 0) {
        rc = io_map(r);
        goto out;
    }
    if (req->body && req->body_len) {
        r = pf_tls_write(c->tls, req->body, req->body_len);
        if (r != 0) {
            rc = io_map(r);
            goto out;
        }
    }
    /* Header block is capped at HDR_CAP bytes, status line included.
       read_hdr_line counts every byte, including a discarded tail.
       1xx is interim: it is not the response, and it carries no body.
       The cap resets for each interim block. */
    for (interim = 0; interim < INTERIM_CAP; interim++) {
        size_t got_hdr = 0;
        have_len = 0;
        chunked = 0;
        content_len = 0;
        bad_loc = 0;
        n_loc = 0;
        n_date = 0;
        status = 0;
        resp->date_unix = 0;
        r = read_hdr_line(c, line, STATUS_CAP, 0, &got_hdr, HDR_CAP);
        if (r != PF_HTTP_OK) {
            rc = r;
            goto out;
        }
        if (strncmp(line, "HTTP/1.", 7) != 0) {
            rc = PF_HTTP_PROTO;
            goto out;
        }
        {
            const char *sp = strchr(line, ' ');
            if (!sp) {
                rc = PF_HTTP_PROTO;
                goto out;
            }
            status = atoi(sp + 1);
        }
        if (status < 100 || status > 599) {
            rc = PF_HTTP_PROTO;
            goto out;
        }
        resp->status = status;
        for (;;) {
            const char *val = NULL;
            r = read_hdr_line(c, line, sizeof line, 1, &got_hdr, HDR_CAP);
            if (r != PF_HTTP_OK) {
                rc = r;
                goto out;
            }
            if (line[0] == 0) break;
            if (header_is(line, "Set-Cookie", &val)) take_sid(resp, val);
            else if (header_is(line, "Content-Type", &val)) take_content_type(resp, val);
            else if (header_is(line, "Content-Length", &val)) {
                size_t parsed = 0;
                if (have_len || pf_http_parse_content_length(val, &parsed) != 0) {
                    rc = PF_HTTP_PROTO;
                    goto out;
                }
                content_len = parsed;
                have_len = 1;
            } else if (header_is(line, "Transfer-Encoding", &val)) {
                if (strcasestr(val, "chunked")) chunked = 1;
            } else if (header_is(line, "Connection", &val)) {
                if (strcasestr(val, "close")) *close_after = 1;
            } else if (header_is(line, "Date", &val)) {
                time_t parsed = 0;
                if (n_date) {
                    rc = PF_HTTP_PROTO;
                    goto out;
                }
                n_date++;
                if (pf_http_parse_date(val, &parsed) == 0) resp->date_unix = parsed;
                else resp->date_unix = 0;
            } else if (header_is(line, "Location", &val)) {
                size_t ln;
                /* Two Location headers is a protocol error. Last does not win.
                   The count is per response; the loop resets it after a 1xx. */
                n_loc++;
                if (n_loc > 1) {
                    rc = PF_HTTP_PROTO;
                    goto out;
                }
                ln = strlen(val);
                if (location && location_n) {
                    if (ln + 1 > location_n || !printable_ascii(val)) bad_loc = 1;
                    else memcpy(location, val, ln + 1);
                }
            }
        }
        if (status >= 100 && status <= 199) {
            if (chunked || (have_len && content_len > 0)) {
                rc = PF_HTTP_PROTO;
                goto out;
            }
            if (location && location_n) location[0] = 0;
            resp->status = 0;
            resp->content_type[0] = 0;
            resp->date_unix = 0;
            continue;
        }
        break;
    }
    if (status >= 100 && status <= 199) {
        rc = PF_HTTP_PROTO;
        goto out;
    }
    if (bad_loc && location && location_n) location[0] = 0;
    cap = req->max_body;
    if (cap == 0) cap = req->out_file ? (size_t)FILE_CAP : (size_t)JSON_CAP;
    if (have_len && chunked) {
        rc = PF_HTTP_PROTO;
        goto out;
    }
    if (status == 204 || status == 304) {
        rc = PF_HTTP_OK;
        goto out;
    }
    if (chunked) {
        rc = read_chunked(c, req, resp, cap);
        goto out;
    }
    if (have_len) {
        if (content_len > cap) {
            rc = PF_HTTP_TOO_LARGE;
            goto out;
        }
        rc = sink_bytes(c, req, resp, content_len, cap);
        goto out;
    }
    *close_after = 1;
    rc = read_until_close(c, req, resp, cap);
out:
    mbedtls_platform_zeroize(hdr, sizeof hdr);
    mbedtls_platform_zeroize(line, sizeof line);
    return rc;
}

static int host_on_list(const char *const *list, const char *host) {
    size_t i;
    if (!list || !host) return 0;
    for (i = 0; list[i]; i++) {
        if (host_same(list[i], host)) return 1;
    }
    return 0;
}

/* ldh_hostname rejects a trailing dot. One trailing dot is stripped
   first. Two trailing dots stay a refusal. */
static int ldh_host_token(const char *host) {
    char tmp[256];
    size_t n;
    if (!host || !host[0]) return 0;
    n = strlen(host);
    if (n >= sizeof tmp) return 0;
    memcpy(tmp, host, n + 1);
    if (tmp[n - 1] == '.') {
        tmp[--n] = 0;
        if (n == 0 || tmp[n - 1] == '.') return 0;
    }
    return ldh_hostname(tmp);
}

static int already_left(char left[][256], int nleft, const char *host) {
    int i;
    for (i = 0; i < nleft; i++) {
        if (host_same(left[i], host)) return 1;
    }
    return 0;
}

/* GET allowlist follow. Does not touch cross_moves. On success the path
   is updated and, for a host change, the connection is closed. */
static int get_allow_follow(pf_https *c, const pf_http_req *req, int hop, int follow_cap,
                            char left[][256], int *nleft, int *get_moves, char *path, size_t path_n,
                            const char *location, int port, int *moved) {
    char nhost[256];
    const char *pathpart = NULL;
    int nport = 0, kind, cross = 0, prc = 0;
    nhost[0] = 0;
    if (hop >= follow_cap) {
        pf_logf("http redirect cap");
        return PF_HTTP_REDIRECT;
    }
    kind = split_location(location, nhost, sizeof nhost, &nport, &pathpart);
    if (kind < 0 || (kind == 1 && nport != port)) {
        pf_logf("http redirect refused");
        prc = PF_HTTP_REDIRECT;
    } else if (kind == 1 && !host_same(nhost, c->host)) {
        if (!ldh_host_token(nhost) || *get_moves >= 2 || already_left(left, *nleft, nhost) ||
            strlen(nhost) + 1 > sizeof c->host) {
            pf_logf("http redirect refused");
            prc = PF_HTTP_REDIRECT;
        } else {
            /* mutation-anchor: redirect-allowlist */
            if (!host_on_list(c->cfg.get_hosts, nhost)) {
                pf_logf("http redirect refused");
                prc = PF_HTTP_REDIRECT;
            }
            /* mutation-anchor: redirect-allowlist-end */
            if (!prc) cross = 1;
        }
    }
    if (!prc && copy_loc_path(pathpart, path, path_n) != 0) {
        pf_logf("http redirect refused");
        prc = PF_HTTP_REDIRECT;
    }
    if (prc) {
        pf_wipe(nhost, sizeof nhost);
        return prc;
    }
    if (cross) {
        if (*nleft < 2) {
            size_t hn = strlen(c->host);
            memcpy(left[*nleft], c->host, hn + 1);
            (*nleft)++;
        }
        close_conn(c);
        pf_wipe(c->host, sizeof c->host);
        memcpy(c->host, nhost, strlen(nhost) + 1);
        (*get_moves)++;
        *moved = 1;
    }
    pf_wipe(nhost, sizeof nhost);
    if (req->out_file) {
        rewind(req->out_file);
        if (ftruncate(fileno(req->out_file), 0) != 0) return PF_HTTP_IO;
    }
    return PF_HTTP_OK;
}

/* Close first. A failed move puts the handle back on the open host and
   leaves cross_moves spent. A failure that did not move only closes. */
static int fail_request(pf_https *c, int moved, int rc) {
    close_conn(c);
    if (moved) {
        pf_wipe(c->host, sizeof c->host);
        memcpy(c->host, c->orig_host, strlen(c->orig_host) + 1);
    }
    return rc;
}

int pf_https_request(pf_https *c, const pf_http_req *req, pf_http_resp *resp) {
    char path[LOC_CAP];
    char location[LOC_CAP];
    char left_host[2][256];
    int hop, port, moved = 0, nleft = 0, get_moves = 0;
    int follow_cap = 4, hop_lim = 4;
    if (!c || !req || !resp || !req->method || !req->path || req->path[0] != '/') return PF_HTTP_PROTO;
    memset(resp, 0, sizeof *resp);
    if (!pf_clock_ready()) return PF_HTTP_CLOCK;
    if (c->cfg.cancel && c->cfg.cancel()) return PF_HTTP_CANCEL;
    snprintf(path, sizeof path, "%s", req->path);
    port = c->cfg.port > 0 ? c->cfg.port : 443;
    c->total_end = pf_mono_ms() + (c->cfg.total_ms > 0 ? c->cfg.total_ms : 60000);
    /* Zero get_hosts keeps hop_lim at 4, which is the old three-follow cap. */
    if (c->cfg.get_hosts) {
        if (c->cfg.max_get_redirects >= 1 && c->cfg.max_get_redirects <= 4)
            follow_cap = c->cfg.max_get_redirects;
        hop_lim = follow_cap + 1;
    }
    memset(left_host, 0, sizeof left_host);
    for (hop = 0; hop < hop_lim; hop++) {
        pf_http_req one = *req;
        int close_after = 0;
        int r;
        one.path = path;
        if (!c->alive) {
            r = dial(c);
            if (r != PF_HTTP_OK) return fail_request(c, moved, r);
        }
        resp->body_len = 0;
        resp->status = 0;
        resp->content_type[0] = 0;
        location[0] = 0;
        r = exchange_once2(c, &one, resp, &close_after, location, sizeof location);
        if (r != PF_HTTP_OK) return fail_request(c, moved, r);
        if (close_after) close_conn(c);
        if (resp->status < 300 || resp->status > 399) return PF_HTTP_OK;
        if (strcmp(req->method, "GET") != 0) {
            char nhost[256];
            const char *pathpart = NULL;
            int nport = 0, kind = -1, cross = 0, prc = 0;
            nhost[0] = 0;
            if (resp->status != 307 && resp->status != 308) {
                pf_logf("http redirect refused for %s", req->method);
                prc = PF_HTTP_REDIRECT;
            } else if (hop == 2) {
                /* Hops 0 and 1 may follow. A redirect on hop 2 is the third. */
                pf_logf("http redirect cap");
                prc = PF_HTTP_REDIRECT;
            } else {
                kind = split_location(location, nhost, sizeof nhost, &nport, &pathpart);
                if (kind < 0 || (kind == 1 && nport != port)) {
                    pf_logf("http redirect refused");
                    prc = PF_HTTP_REDIRECT;
                } else if (kind == 1 && !host_same(nhost, c->host) &&
                           (c->cross_moves >= 1 || !ldh_hostname(nhost) ||
                            !c->cfg.redirect_host_ok ||
                            c->cfg.redirect_host_ok(nhost, c->cfg.redirect_ctx) != 1 ||
                            strlen(nhost) + 1 > sizeof c->host)) {
                    /* Policy and the one-move cap, before any dial.
                       Case and one trailing dot are the same host. */
                    pf_logf("http redirect refused");
                    prc = PF_HTTP_REDIRECT;
                } else if (copy_loc_path(pathpart, path, sizeof path) != 0) {
                    pf_logf("http redirect refused");
                    prc = PF_HTTP_REDIRECT;
                } else if (kind == 1 && !host_same(nhost, c->host)) {
                    cross = 1;
                }
            }
            if (prc) {
                pf_wipe(nhost, sizeof nhost);
                return fail_request(c, moved, prc);
            }
            if (cross) {
                close_conn(c);
                pf_wipe(c->host, sizeof c->host);
                memcpy(c->host, nhost, strlen(nhost) + 1);
                c->cross_moves++;
                moved = 1;
            }
            pf_wipe(nhost, sizeof nhost);
            resp->body_len = 0;
            if (req->out_file) {
                rewind(req->out_file);
                if (ftruncate(fileno(req->out_file), 0) != 0)
                    return fail_request(c, moved, PF_HTTP_IO);
            }
            continue;
        }
        if (c->cfg.get_hosts) {
            int gr = get_allow_follow(c, req, hop, follow_cap, left_host, &nleft, &get_moves, path,
                                      sizeof path, location, port, &moved);
            if (gr != PF_HTTP_OK) return fail_request(c, moved, gr);
            resp->body_len = 0;
            continue;
        }
        if (hop == 3) {
            pf_logf("http redirect cap");
            return fail_request(c, moved, PF_HTTP_REDIRECT);
        }
        if (pf_http_redirect_path(location, c->host, port, path, sizeof path) < 0) {
            pf_logf("http redirect refused");
            return fail_request(c, moved, PF_HTTP_REDIRECT);
        }
        /* A redirect drops any previous body. The caller sees the final response. */
        resp->body_len = 0;
        if (req->out_file) {
            rewind(req->out_file);
            if (ftruncate(fileno(req->out_file), 0) != 0)
                return fail_request(c, moved, PF_HTTP_IO);
        }
    }
    return fail_request(c, moved, PF_HTTP_REDIRECT);
}

void pf_https_close(pf_https *c) {
    if (!c) return;
    close_conn(c);
    pf_wipe(c->host, sizeof c->host);
    pf_wipe(c->orig_host, sizeof c->orig_host);
    free(c);
}
