#define _GNU_SOURCE
#include "dns.h"

#include "clock.h"
#include "log.h"
#include "udp_ephemeral.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int fcntl_nonblock(int fd);

enum { QTYPE_A = 1, QTYPE_AAAA = 28, QTYPE_CNAME = 5, CLASS_IN = 1 };

typedef struct {
    int family;
    unsigned char addr[16];
    int port;
} ns_t;

static int decode_name(const uint8_t *pkt, size_t len, size_t off,
                       char *out, size_t out_n, size_t *consumed) {
    size_t pos = off;
    size_t o = 0;
    int jumps = 0;
    int consumed_set = 0;
    if (out_n) out[0] = 0;
    if (off >= len) return -1;
    while (pos < len) {
        uint8_t lab = pkt[pos];
        if (lab == 0) {
            if (!consumed_set && consumed) *consumed = pos + 1 - off;
            if (o == 0 && out_n) out[0] = 0;
            return 0;
        }
        if ((lab & 0xC0) == 0xC0) {
            size_t ptr;
            if (pos + 1 >= len) return -1;
            ptr = ((size_t)(lab & 0x3F) << 8) | pkt[pos + 1];
            if (ptr >= len) return -1;
            if (!consumed_set) {
                if (consumed) *consumed = pos + 2 - off;
                consumed_set = 1;
            }
            if (++jumps > 8) return -1;
            pos = ptr;
            continue;
        }
        if ((lab & 0xC0) != 0) return -1;
        if (pos + 1 + lab > len) return -1;
        if (o && o + 1 < out_n) out[o++] = '.';
        if (o + lab >= out_n) return -1;
        memcpy(out + o, pkt + pos + 1, lab);
        o += lab;
        out[o] = 0;
        pos += 1 + lab;
    }
    return -1;
}

static int encode_name(uint8_t *dst, size_t cap, const char *host) {
    size_t used = 0;
    const char *p = host;
    if (!host || !host[0] || strlen(host) > 253) return -1;
    while (*p) {
        const char *dot = strchr(p, '.');
        size_t lab = dot ? (size_t)(dot - p) : strlen(p);
        size_t i;
        if (lab < 1 || lab > 63) return -1;
        if (used + 1 + lab + 1 > cap) return -1;
        dst[used++] = (uint8_t)lab;
        for (i = 0; i < lab; i++) {
            unsigned char c = (unsigned char)p[i];
            if (c <= 32 || c >= 127 || c == '.') return -1;
            dst[used++] = (uint8_t)tolower(c);
        }
        if (!dot) break;
        p = dot + 1;
        if (!*p) break;
    }
    dst[used++] = 0;
    return (int)used;
}

static int name_eq(const char *a, const char *b) {
    size_t i;
    if (!a || !b) return 0;
    for (i = 0;; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca == '.' && a[i + 1] == 0) ca = 0;
        if (cb == '.' && b[i + 1] == 0) cb = 0;
        if (tolower(ca) != tolower(cb)) return 0;
        if (ca == 0) return 1;
    }
}

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static int build_query(uint8_t *dst, size_t cap, uint16_t id, const char *name, int qtype) {
    int nlen;
    if (cap < 12 + 256) return -1;
    memset(dst, 0, 12);
    wr16(dst, id);
    wr16(dst + 2, 0x0100); /* RD */
    wr16(dst + 4, 1);
    nlen = encode_name(dst + 12, cap - 12 - 4, name);
    if (nlen < 0) return -1;
    wr16(dst + 12 + nlen, (uint16_t)qtype);
    wr16(dst + 12 + nlen + 2, CLASS_IN);
    return 12 + nlen + 4;
}

static int skip_name(const uint8_t *pkt, size_t len, size_t off, size_t *next) {
    size_t pos = off;
    int jumps = 0;
    while (pos < len && jumps < 16) {
        uint8_t lab = pkt[pos];
        if (lab == 0) {
            *next = pos + 1;
            return 0;
        }
        if ((lab & 0xC0) == 0xC0) {
            if (pos + 1 >= len) return -1;
            *next = pos + 2;
            return 0;
        }
        if (pos + 1 + lab > len) return -1;
        pos += 1 + lab;
    }
    return -1;
}

static uint32_t cap_ttl(uint32_t ttl) {
    if (ttl > PF_DNS_TTL_CAP) return PF_DNS_TTL_CAP;
    return ttl;
}

static int ends_ci(const char *s, const char *suf) {
    size_t n = strlen(s), m = strlen(suf);
    size_t i;
    if (n < m) return 0;
    for (i = 0; i < m; i++) {
        unsigned char a = (unsigned char)s[n - m + i];
        unsigned char b = (unsigned char)suf[i];
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

/* 1 when the name is not a special-suffix name. An empty name is public.
   ".example" matches a name ending in that label, not example.com. */
static int name_is_public(const char *name) {
    char buf[256];
    size_t n;
    if (!name || !name[0]) return 1;
    n = strlen(name);
    if (n >= sizeof buf) return 1;
    memcpy(buf, name, n + 1);
    if (n && buf[n - 1] == '.') buf[--n] = 0;
    if (n == 9 && ends_ci(buf, "localhost")) return 0;
    if (ends_ci(buf, ".local") || ends_ci(buf, ".localhost") ||
        ends_ci(buf, ".test") || ends_ci(buf, ".example") ||
        ends_ci(buf, ".invalid"))
        return 0;
    return 1;
}

static int v4_special(const unsigned char a[4]) {
    if (a[0] == 10) return 1;
    if (a[0] == 172 && a[1] >= 16 && a[1] <= 31) return 1;
    if (a[0] == 192 && a[1] == 168) return 1;
    if (a[0] == 127) return 1;
    if (a[0] == 169 && a[1] == 254) return 1;
    if (a[0] == 0 && a[1] == 0 && a[2] == 0 && a[3] == 0) return 1;
    if (a[0] >= 224 && a[0] <= 239) return 1;
    return 0;
}

static int v6_special(const unsigned char a[16]) {
    int i, any = 0;
    for (i = 0; i < 16; i++) if (a[i]) any = 1;
    if (!any) return 1;
    for (i = 0; i < 15; i++) if (a[i]) break;
    if (i == 15 && a[15] == 1) return 1;
    if (a[0] == 0xfe && (a[1] & 0xc0) == 0x80) return 1;
    if (a[0] == 0xff) return 1;
    if ((a[0] & 0xfe) == 0xfc) return 1;
    for (i = 0; i < 10; i++) if (a[i]) break;
    if (i == 10 && a[10] == 0xff && a[11] == 0xff) return v4_special(a + 12);
    return 0;
}

#ifdef PF_TEST
static int g_dns_keep_special;

void pf_dns_test_keep_special(int on) { g_dns_keep_special = on ? 1 : 0; }
#endif

/* Exemption only when the queried name and the owner are both special. */
static int addr_kept(const char *asked, const char *qname, int family, const unsigned char *addr) {
    const char *queried = (asked && asked[0]) ? asked : qname;
#ifdef PF_TEST
    if (g_dns_keep_special) return 1;
#endif
    if (!name_is_public(queried) && !name_is_public(qname)) return 1;
    if (family == AF_INET) return !v4_special(addr);
    if (family == AF_INET6) return !v6_special(addr);
    return 0;
}

/* Parse one response. Returns 1 if TC, 0 if usable, -1 if rejected.
   On rejection *n and cname are restored. */
int pf_dns_parse_response(const uint8_t *pkt, size_t len, uint16_t id,
                          const char *qname, const char *asked, int qtype,
                          char *cname, size_t cname_n,
                          pf_dns_addr *out, int cap, int *n) {
    uint16_t flags, qd, an;
    size_t off;
    int i;
    char got[256];
    size_t consumed = 0;
    int n_snap = (n ? *n : 0);
    char cname_snap[256];
    int have_cname_snap = 0;
    if (cname && cname_n) {
        snprintf(cname_snap, sizeof cname_snap, "%s", cname);
        have_cname_snap = 1;
    }
    if (len < 12 || !qname) goto reject;
    if (rd16(pkt) != id) goto reject;
    flags = rd16(pkt + 2);
    if ((flags & 0x8000) == 0) goto reject; /* QR */
    if ((flags & 0x0200) != 0) return 1;    /* TC, no answers consumed */
    if ((flags & 0x000F) != 0) goto reject; /* rcode */
    qd = rd16(pkt + 4);
    an = rd16(pkt + 6);
    if (qd != 1) goto reject;
    if (decode_name(pkt, len, 12, got, sizeof got, &consumed) != 0) goto reject;
    if (!name_eq(got, qname)) goto reject;
    off = 12 + consumed;
    if (off + 4 > len) goto reject;
    if (rd16(pkt + off) != (uint16_t)qtype) goto reject;
    if (rd16(pkt + off + 2) != CLASS_IN) goto reject;
    off += 4;
    if (cname && cname_n) cname[0] = 0;
    for (i = 0; i < an; i++) {
        char owner[256];
        size_t used = 0;
        uint16_t typ, class, rdlen;
        uint32_t ttl;
        if (decode_name(pkt, len, off, owner, sizeof owner, &used) != 0) goto reject;
        off += used;
        if (off + 10 > len) goto reject;
        typ = rd16(pkt + off);
        class = rd16(pkt + off + 2);
        ttl = cap_ttl(rd32(pkt + off + 4));
        rdlen = rd16(pkt + off + 8);
        off += 10;
        if (off + rdlen > len) goto reject;
        if (class == CLASS_IN && name_eq(owner, qname)) {
            if (typ == QTYPE_A && rdlen == 4 && out && n && *n < cap &&
                addr_kept(asked, qname, AF_INET, pkt + off)) {
                memset(&out[*n], 0, sizeof out[*n]);
                out[*n].family = AF_INET;
                memcpy(out[*n].addr, pkt + off, 4);
                out[*n].addr_len = 4;
                out[*n].ttl = ttl;
                (*n)++;
            } else if (typ == QTYPE_AAAA && rdlen == 16 && out && n && *n < cap &&
                       addr_kept(asked, qname, AF_INET6, pkt + off)) {
                memset(&out[*n], 0, sizeof out[*n]);
                out[*n].family = AF_INET6;
                memcpy(out[*n].addr, pkt + off, 16);
                out[*n].addr_len = 16;
                out[*n].ttl = ttl;
                (*n)++;
            } else if (typ == QTYPE_CNAME && cname && cname[0] == 0) {
                size_t dummy = 0;
                if (decode_name(pkt, len, off, cname, cname_n, &dummy) != 0) goto reject;
            }
        }
        off += rdlen;
    }
    (void)skip_name;
    return 0;
reject:
    if (n) *n = n_snap;
    if (have_cname_snap && cname && cname_n)
        snprintf(cname, cname_n, "%s", cname_snap);
    return -1;
}

static int tcp_connect_ns(const ns_t *ns, int timeout_ms) {
    int fd, r;
    struct sockaddr_storage ss;
    socklen_t sl;
    struct pollfd p;
    int err = 0;
    socklen_t el = sizeof err;
    memset(&ss, 0, sizeof ss);
    if (ns->family == AF_INET) {
        struct sockaddr_in *in = (struct sockaddr_in *)&ss;
        in->sin_family = AF_INET;
        in->sin_port = htons((uint16_t)ns->port);
        memcpy(&in->sin_addr, ns->addr, 4);
        sl = sizeof *in;
    } else {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&ss;
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons((uint16_t)ns->port);
        memcpy(&in6->sin6_addr, ns->addr, 16);
        sl = sizeof *in6;
    }
    fd = socket(ns->family, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (fcntl_nonblock(fd) != 0) {
        close(fd);
        return -1;
    }
    r = connect(fd, (struct sockaddr *)&ss, sl);
    if (r < 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    if (r < 0) {
        p.fd = fd;
        p.events = POLLOUT;
        r = poll(&p, 1, timeout_ms);
        if (r <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err) {
            close(fd);
            return -1;
        }
    }
    return fd;
}

/* local helper declared above via a static prototype after the function... */
static int fcntl_nonblock(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0) return -1;
    return fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int recv_match(int fd, uint8_t *buf, size_t cap, size_t *out_n,
                      uint16_t id, const char *qname, const char *asked, int qtype,
                      char *cname, size_t cname_n,
                      pf_dns_addr *out, int cap_n, int *n,
                      int timeout_ms, int *tc) {
    int64_t start = pf_mono_ms();
    *tc = 0;
    while (pf_mono_ms() - start < timeout_ms) {
        struct pollfd p;
        int wait, pr, got;
        uint16_t rid;
        int parsed;
        int left = timeout_ms - (int)(pf_mono_ms() - start);
        if (left < 1) left = 1;
        wait = left > 200 ? 200 : left;
        p.fd = fd;
        p.events = POLLIN;
        pr = poll(&p, 1, wait);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (pr == 0) continue;
        got = (int)recv(fd, buf, cap, 0);
        if (got < 12) continue;
        rid = rd16(buf);
        if (rid != id) continue; /* mismatch: ignore, do not accept */
        parsed = pf_dns_parse_response(buf, (size_t)got, id, qname, asked, qtype, cname, cname_n, out, cap_n, n);
        if (parsed == 1) {
            *tc = 1;
            *out_n = (size_t)got;
            return 0;
        }
        if (parsed == 0) {
            *out_n = (size_t)got;
            return 0;
        }
    }
    return 1; /* timeout */
}

static int query_udp(const ns_t *ns, const uint8_t *q, int qlen, uint16_t id,
                     const char *qname, const char *asked, int qtype, char *cname, size_t cname_n,
                     pf_dns_addr *out, int cap, int *n, int timeout_ms, int *tc) {
    struct sockaddr_storage ss;
    socklen_t sl;
    int fd, rc;
    uint8_t buf[512];
    size_t got = 0;
    memset(&ss, 0, sizeof ss);
    if (ns->family == AF_INET) {
        struct sockaddr_in *in = (struct sockaddr_in *)&ss;
        in->sin_family = AF_INET;
        in->sin_port = htons((uint16_t)ns->port);
        memcpy(&in->sin_addr, ns->addr, 4);
        sl = sizeof *in;
    } else {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&ss;
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons((uint16_t)ns->port);
        memcpy(&in6->sin6_addr, ns->addr, 16);
        sl = sizeof *in6;
    }
    fd = pf_udp_connect((struct sockaddr *)&ss, sl);
    if (fd < 0) return -1;
    if (send(fd, q, (size_t)qlen, MSG_NOSIGNAL) != qlen) {
        close(fd);
        return -1;
    }
    rc = recv_match(fd, buf, sizeof buf, &got, id, qname, asked, qtype, cname, cname_n,
                    out, cap, n, timeout_ms, tc);
    close(fd);
    return rc;
}

static int read_full(int fd, uint8_t *buf, size_t n, int timeout_ms) {
    size_t off = 0;
    int64_t start = pf_mono_ms();
    while (off < n) {
        struct pollfd p;
        int left, pr, r;
        left = timeout_ms - (int)(pf_mono_ms() - start);
        if (left < 1) return -1;
        p.fd = fd;
        p.events = POLLIN;
        pr = poll(&p, 1, left > 200 ? 200 : left);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (pr == 0) continue;
        r = (int)recv(fd, buf + off, n - off, 0);
        if (r <= 0) return -1;
        off += (size_t)r;
    }
    return 0;
}

static int query_tcp(const ns_t *ns, const uint8_t *q, int qlen, uint16_t id,
                     const char *qname, const char *asked, int qtype, char *cname, size_t cname_n,
                     pf_dns_addr *out, int cap, int *n, int timeout_ms) {
    int fd, rc;
    uint8_t hdr[2];
    uint8_t *buf = NULL;
    uint16_t blen;
    int tc = 0;
    size_t got = 0;
    fd = tcp_connect_ns(ns, timeout_ms);
    if (fd < 0) return -1;
    hdr[0] = (uint8_t)(qlen >> 8);
    hdr[1] = (uint8_t)qlen;
    if (send(fd, hdr, 2, MSG_NOSIGNAL) != 2 || send(fd, q, (size_t)qlen, MSG_NOSIGNAL) != qlen) {
        close(fd);
        return -1;
    }
    if (read_full(fd, hdr, 2, timeout_ms) != 0) {
        close(fd);
        return -1;
    }
    blen = rd16(hdr);
    if (blen < 12 || blen > 4096) {
        close(fd);
        return -1;
    }
    buf = (uint8_t *)malloc(blen);
    if (!buf) {
        close(fd);
        return -1;
    }
    if (read_full(fd, buf, blen, timeout_ms) != 0) {
        free(buf);
        close(fd);
        return -1;
    }
    close(fd);
    if (rd16(buf) != id) {
        free(buf);
        return -1;
    }
    rc = pf_dns_parse_response(buf, blen, id, qname, asked, qtype, cname, cname_n, out, cap, n);
    free(buf);
    if (rc != 0) return -1;
    (void)tc;
    (void)got;
    return 0;
}

static int parse_ns_token(const char *tok, ns_t *ns) {
    char buf[128];
    char *host;
    char *port = NULL;
    int p = 53;
    memset(ns, 0, sizeof *ns);
    if (!tok || !tok[0] || strlen(tok) >= sizeof buf) return -1;
    snprintf(buf, sizeof buf, "%s", tok);
    host = buf;
    if (buf[0] == '[') {
        char *end = strchr(buf, ']');
        if (!end) return -1;
        *end = 0;
        host = buf + 1;
        if (end[1] == ':' && end[2]) port = end + 2;
    } else {
        int colons = 0;
        char *c;
        for (c = buf; *c; c++)
            if (*c == ':') colons++;
        if (colons == 1) {
            port = strchr(buf, ':');
            *port = 0;
            port++;
            host = buf;
        }
    }
    if (port) {
        char *e = NULL;
        long v = strtol(port, &e, 10);
        if (!e || *e || v < 1 || v > 65535) return -1;
        p = (int)v;
    }
    ns->port = p;
    if (inet_pton(AF_INET, host, ns->addr) == 1) {
        ns->family = AF_INET;
        return 0;
    }
    if (inet_pton(AF_INET6, host, ns->addr) == 1) {
        ns->family = AF_INET6;
        return 0;
    }
    return -1;
}

static int load_resolvers(const pf_dns_cfg *cfg, ns_t *ns, int cap, int *n) {
    FILE *f;
    char line[256];
    const char *path;
    *n = 0;
    path = (cfg && cfg->resolv_path && cfg->resolv_path[0]) ? cfg->resolv_path : "/etc/resolv.conf";
    f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof line, f) && *n < cap) {
            char *p = line;
            char *tok;
            while (*p == ' ' || *p == '\t') p++;
            if (strncmp(p, "nameserver", 10) != 0) continue;
            p += 10;
            if (*p != ' ' && *p != '\t') continue;
            while (*p == ' ' || *p == '\t') p++;
            tok = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '#') p++;
            *p = 0;
            if (tok[0] && parse_ns_token(tok, &ns[*n]) == 0) (*n)++;
        }
        fclose(f);
    }
    if (*n == 0 && cfg && cfg->allow_explicit && cfg->explicit_ns && cfg->explicit_ns[0]) {
        if (parse_ns_token(cfg->explicit_ns, &ns[0]) == 0) {
            *n = 1;
            pf_logf("dns explicit resolver enabled by config");
        }
    }
    if (*n == 0) {
        pf_logf("dns no nameserver (resolv.conf missing or empty)");
        return PF_DNS_NO_RESOLVER;
    }
    return PF_DNS_OK;
}

static int resolve_once(const pf_dns_cfg *cfg, const ns_t *ns, int ns_n,
                        const char *name, const char *asked, int qtype,
                        pf_dns_addr *out, int cap, int *n, char *cname, size_t cname_n) {
    int timeout = (cfg && cfg->timeout_ms > 0) ? cfg->timeout_ms : 2000;
    int retries = (cfg && cfg->retries > 0) ? cfg->retries : 2;
    int attempt, s;
    int saw_timeout = 0;
    if (cname && cname_n) cname[0] = 0;
    for (attempt = 0; attempt <= retries; attempt++) {
        for (s = 0; s < ns_n; s++) {
            uint8_t q[300];
            uint16_t id = 0;
            int qlen, tc = 0, rc;
            if (cfg && cfg->cancel && cfg->cancel()) return PF_DNS_FAIL;
            if (pf_random(&id, sizeof id) != 0) return PF_DNS_FAIL;
            qlen = build_query(q, sizeof q, id, name, qtype);
            if (qlen < 0) return PF_DNS_BAD;
            rc = query_udp(&ns[s], q, qlen, id, name, asked, qtype, cname, cname_n, out, cap, n, timeout, &tc);
            if (rc == 0 && tc) {
                uint16_t id2 = 0;
                if (pf_random(&id2, sizeof id2) != 0) return PF_DNS_FAIL;
                qlen = build_query(q, sizeof q, id2, name, qtype);
                if (qlen < 0) return PF_DNS_BAD;
                if (query_tcp(&ns[s], q, qlen, id2, name, asked, qtype, cname, cname_n, out, cap, n, timeout) == 0)
                    return PF_DNS_OK;
                saw_timeout = 1;
                continue;
            }
            if (rc == 0) return PF_DNS_OK;
            if (rc == 1) saw_timeout = 1;
        }
    }
    return saw_timeout ? PF_DNS_TIMEOUT : PF_DNS_FAIL;
}

int pf_dns_resolve(const pf_dns_cfg *cfg, const char *name,
                   pf_dns_addr *out, int cap, int *n) {
    ns_t ns[PF_DNS_NS_MAX];
    int ns_n = 0, st, depth;
    char cur[256];
    char cname[256];
    if (n) *n = 0;
    if (!name || !name[0] || !out || cap < 1) return PF_DNS_BAD;
    st = load_resolvers(cfg, ns, PF_DNS_NS_MAX, &ns_n);
    if (st != PF_DNS_OK) return st;
    snprintf(cur, sizeof cur, "%s", name);
    for (depth = 0; depth <= PF_DNS_CNAME_MAX; depth++) {
        int got = 0;
        int before = *n;
        cname[0] = 0;
        st = resolve_once(cfg, ns, ns_n, cur, name, QTYPE_A, out, cap, n, cname, sizeof cname);
        if (st == PF_DNS_OK) got = 1;
        else if (st == PF_DNS_NO_RESOLVER) return st;
        {
            char cname6[256];
            int n6 = *n;
            cname6[0] = 0;
            st = resolve_once(cfg, ns, ns_n, cur, name, QTYPE_AAAA, out, cap, &n6, cname6, sizeof cname6);
            if (st == PF_DNS_OK) {
                *n = n6;
                got = 1;
                if (!cname[0] && cname6[0]) snprintf(cname, sizeof cname, "%s", cname6);
            }
        }
        if (*n > before) return PF_DNS_OK;
        if (cname[0] && !name_eq(cname, cur)) {
            if (depth == PF_DNS_CNAME_MAX) {
                pf_logf("dns cname chain cap");
                return PF_DNS_FAIL;
            }
            snprintf(cur, sizeof cur, "%s", cname);
            continue;
        }
        if (got && *n == before) return PF_DNS_FAIL;
        return st == PF_DNS_OK ? PF_DNS_FAIL : st;
    }
    pf_logf("dns cname chain cap");
    return PF_DNS_FAIL;
}
