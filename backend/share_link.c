#include "share_link.h"

#include <stdio.h>
#include <string.h>

static int ascii_printable(const char *s, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x21 || c > 0x7e) return 0;
    }
    return 1;
}

static int eq_lit(const char *s, size_t n, const char *lit) {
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

static int has_lit(const char *s, size_t n, const char *lit) {
    size_t ln = strlen(lit);
    size_t i;
    if (ln == 0 || n < ln) return 0;
    for (i = 0; i + ln <= n; i++) {
        if (eq_lit(s + i, ln, lit)) return 1;
    }
    return 0;
}

static int alnum_c(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static int label_ok(const char *s, size_t n) {
    size_t i;
    if (n < 1 || n > 63) return 0;
    if (s[0] == '-' || s[n - 1] == '-') return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(alnum_c(c) || c == '-')) return 0;
    }
    return 1;
}

static int host_name_ok(const char *s, size_t n) {
    size_t i, lab = 0;
    int dots = 0;
    if (n < 1 || n > 253) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '.') {
            if (lab == 0) return 0;
            lab = 0;
            dots++;
            continue;
        }
        if (!(alnum_c(c) || c == '-')) return 0;
        if (++lab > 63) return 0;
    }
    return lab > 0 && dots > 0;
}

static int dotted_quad(const char *s, size_t n) {
    int parts = 0;
    size_t i = 0;
    if (n == 0 || n > 15) return 0;
    while (i < n && parts < 4) {
        unsigned v = 0;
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

static int gofile_host(const char *host, size_t n) {
    if (eq_lit(host, n, "gofile.me")) return 1;
    if (n >= 11 && host[n - 10] == '.' && eq_lit(host + (n - 9), 9, "gofile.me")) return 1;
    return 0;
}

/* 1 and the id written when the host is id.quickconnect.to or id.region.quickconnect.to. */
static int qc_id_from_host(const char *host, size_t n, char *id, size_t id_n) {
    const char *lab[5];
    size_t ln[5];
    int count = 0;
    size_t i = 0;
    const char *src;
    size_t sn;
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
    if (count == 3 && eq_lit(lab[1], ln[1], "quickconnect") && eq_lit(lab[2], ln[2], "to")) {
        src = lab[0];
        sn = ln[0];
    } else if (count == 4 && eq_lit(lab[2], ln[2], "quickconnect") && eq_lit(lab[3], ln[3], "to") &&
               label_ok(lab[1], ln[1])) {
        src = lab[0];
        sn = ln[0];
    } else {
        return 0;
    }
    if (!label_ok(src, sn) || sn + 1 > id_n) return 0;
    memcpy(id, src, sn);
    id[sn] = 0;
    return 1;
}

static int tail_ok(const char *p) {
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

static int code_from_path(const char *path, char *code, size_t code_n) {
    const char *p;
    size_t n = 0, i;
    if (!path || path[0] != '/') return 0;
    if (strncmp(path, "/photo/mo/sharing/", 18) == 0) p = path + 18;
    else if (strncmp(path, "/mo/sharing/", 12) == 0) p = path + 12;
    else return 0;
    while (p[n] && p[n] != '/' && p[n] != '?' && p[n] != '#') n++;
    if (n < 6 || n > 64 || n + 1 > code_n) return 0;
    for (i = 0; i < n; i++) {
        if (!alnum_c((unsigned char)p[i])) return 0;
    }
    if (!tail_ok(p + n)) return 0;
    memcpy(code, p, n);
    code[n] = 0;
    return 1;
}

int pf_share_url_classify(const char *url, char *qc_id, size_t qc_n,
                          char *sharing_id, size_t sharing_n,
                          char *host_out, size_t host_n) {
    const char *auth, *auth_end, *hostport, *path, *host;
    char port[8];
    char qc[64];
    char code[65];
    size_t n, hlen;
    int user = 0, scheme = 0, https = 0, saw_port = 0;

    if (qc_id && qc_n > 0) qc_id[0] = 0;
    if (sharing_id && sharing_n > 0) sharing_id[0] = 0;
    if (host_out && host_n > 0) host_out[0] = 0;
    if (!url || !qc_id || qc_n < 64 || !sharing_id || sharing_n < 65)
        return PF_SHARE_URL_BAD;

    n = strlen(url);
    if (n == 0 || n > 256 || !ascii_printable(url, n)) return PF_SHARE_URL_BAD;
    {
        const char *sep = strstr(url, "://");
        if (sep) {
            scheme = 1;
            https = eq_lit(url, (size_t)(sep - url), "https");
            auth = sep + 3;
        } else {
            auth = url;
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
            user = 1;
            hostport = at + 1;
        } else {
            hostport = auth;
        }
    }
    if (hostport >= auth_end || hostport[0] == '[') return PF_SHARE_URL_BAD;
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
            size_t pn = (size_t)(auth_end - colon - 1);
            host = hostport;
            hlen = (size_t)(colon - hostport);
            saw_port = 1;
            if (pn == 0 || pn >= sizeof port) return PF_SHARE_URL_BAD;
            memcpy(port, colon + 1, pn);
            port[pn] = 0;
        } else {
            host = hostport;
            hlen = (size_t)(auth_end - hostport);
        }
    }
    if (hlen == 0 || hlen > 253) return PF_SHARE_URL_BAD;
    if (gofile_host(host, hlen)) return PF_SHARE_URL_GOFILE;
    if (user || !scheme || !https) return PF_SHARE_URL_BAD;
    if (saw_port && strcmp(port, "443") != 0) return PF_SHARE_URL_BAD;
    if (dotted_quad(host, hlen)) return PF_SHARE_URL_BAD;
    if (qc_id_from_host(host, hlen, qc, sizeof qc)) {
        if (!path || !code_from_path(path, code, sizeof code)) return PF_SHARE_URL_BAD;
        if (host_out && hlen + 1 > host_n) return PF_SHARE_URL_BAD;
        memcpy(qc_id, qc, strlen(qc) + 1);
        memcpy(sharing_id, code, strlen(code) + 1);
        if (host_out) {
            memcpy(host_out, host, hlen);
            host_out[hlen] = 0;
        }
        return PF_SHARE_URL_OK;
    }
    if (has_lit(host, hlen, "quickconnect")) return PF_SHARE_URL_BAD;
    if (host_name_ok(host, hlen)) return PF_SHARE_URL_NOT_SUPPORTED;
    return PF_SHARE_URL_BAD;
}

pf_link_status_t pf_share_link_normalize(const char *raw, pf_share_link_t *out) {
    char buf[257];
    const char *s;
    size_t n, b = 0;
    int has_scheme = 0;
    size_t i;
    int code;
    if (out) memset(out, 0, sizeof *out);
    if (!raw || !out) return PF_LINK_BAD;
    s = raw;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n' || s[n - 1] == '\r'))
        n--;
    if (n == 0) return PF_LINK_BAD;
    for (i = 0; i + 2 < n; i++) {
        if (s[i] == ':' && s[i + 1] == '/' && s[i + 2] == '/') {
            has_scheme = 1;
            break;
        }
    }
    if (!has_scheme) {
        if (n + 8 > 256) return PF_LINK_BAD;
        memcpy(buf, "https://", 8);
        b = 8;
    }
    if (b + n > 256) return PF_LINK_BAD;
    memcpy(buf + b, s, n);
    buf[b + n] = 0;
    code = pf_share_url_classify(buf, out->qc_id, sizeof out->qc_id,
                                 out->code, sizeof out->code,
                                 out->host, sizeof out->host);
    if (code != PF_SHARE_URL_OK) {
        memset(out, 0, sizeof *out);
        if (code == PF_SHARE_URL_GOFILE) return PF_LINK_GOFILE;
        if (code == PF_SHARE_URL_NOT_SUPPORTED) return PF_LINK_NOT_SUPPORTED;
        return PF_LINK_BAD;
    }
    snprintf(out->url, sizeof out->url, "%s", buf);
    return PF_LINK_OK;
}
