#include "netup.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifdef PF_TEST
static const char *g_resolv;
static const char *g_route;

void pf_net_test_paths(const char *resolv_path, const char *route_path) {
    g_resolv = resolv_path;
    g_route = route_path;
}
#endif

int pf_net_ipv4_literal(const char *s, unsigned char out[4]) {
    int i;
    if (!s || !out) return 0;
    for (i = 0; i < 4; i++) {
        int v = 0;
        int digits = 0;
        if (*s < '0' || *s > '9') return 0;
        if (*s == '0' && s[1] >= '0' && s[1] <= '9') return 0;
        while (*s >= '0' && *s <= '9') {
            v = v * 10 + (*s - '0');
            if (v > 255 || ++digits > 3) return 0;
            s++;
        }
        if (digits < 1) return 0;
        out[i] = (unsigned char)v;
        if (i < 3) {
            if (*s != '.') return 0;
            s++;
        }
    }
    return *s == 0;
}

static int hex_exact(const char *s, int n, unsigned long *out) {
    unsigned long v = 0;
    int i;
    if (!s || (int)strlen(s) != n) return -1;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
        else return -1;
        v = (v << 4) | d;
    }
    *out = v;
    return 0;
}

static int hex_flags(const char *s, unsigned long *out) {
    size_t n, i;
    unsigned long v = 0;
    if (!s) return -1;
    n = strlen(s);
    if (n < 1 || n > 8) return -1;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
        else return -1;
        v = (v << 4) | d;
    }
    *out = v;
    return 0;
}

int pf_route_gateway(const char *path, char *out, size_t n) {
    FILE *f;
    struct stat st;
    char line[192];
    int lines = 0;
    if (!out || n < 16) return -1;
    out[0] = 0;
    if (!path || !path[0]) return -1;
    f = fopen(path, "r");
    if (!f) return -1;
    if (fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 8192) {
        fclose(f);
        return -1;
    }
    while (lines < 64 && fgets(line, sizeof line, f)) {
        char iface[32], dest[16], gw[16], flags[16];
        unsigned long dest_v = 0, gw_v = 0, fl = 0;
        size_t len = strlen(line);
        unsigned char b0, b1, b2, b3;
        char dotted[16];
        lines++;
        if (len + 1 >= sizeof line && line[len - 1] != '\n') {
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n') {
            }
            continue;
        }
        if (len && line[len - 1] == '\n') line[--len] = 0;
        if (len && line[len - 1] == '\r') line[--len] = 0;
        if (sscanf(line, "%31s %15s %15s %15s", iface, dest, gw, flags) != 4) continue;
        if (hex_exact(dest, 8, &dest_v) != 0 || dest_v != 0) continue;
        if (hex_exact(gw, 8, &gw_v) != 0 || gw_v == 0) continue;
        if (hex_flags(flags, &fl) != 0 || (fl & 0x2ul) == 0) continue;
        /* The field is the little-endian uint32 printed in hex. */
        b0 = (unsigned char)(gw_v & 0xffu);
        b1 = (unsigned char)((gw_v >> 8) & 0xffu);
        b2 = (unsigned char)((gw_v >> 16) & 0xffu);
        b3 = (unsigned char)((gw_v >> 24) & 0xffu);
        if (snprintf(dotted, sizeof dotted, "%u.%u.%u.%u", b0, b1, b2, b3) < 0) continue;
        {
            unsigned char chk[4];
            if (!pf_net_ipv4_literal(dotted, chk)) continue;
            if (chk[0] != b0 || chk[1] != b1 || chk[2] != b2 || chk[3] != b3) continue;
        }
        snprintf(out, n, "%s", dotted);
        fclose(f);
        return out[0] ? 0 : -1;
    }
    fclose(f);
    return -1;
}

static int resolv_has_ns(const char *path) {
    FILE *f;
    char line[256];
    int lines = 0;
    struct stat st;
    if (!path || !path[0]) return 0;
    f = fopen(path, "r");
    if (!f) return 0;
    if (fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 4096) {
        fclose(f);
        return 0;
    }
    while (lines < 32 && fgets(line, sizeof line, f)) {
        char *p = line;
        size_t len = strlen(line);
        lines++;
        if (len + 1 >= sizeof line && line[len - 1] != '\n') {
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n') {
            }
            continue;
        }
        while (*p == ' ' || *p == '\t') p++;
        if (strncmp(p, "nameserver", 10) != 0) continue;
        p += 10;
        if (*p != ' ' && *p != '\t') continue;
        while (*p == ' ' || *p == '\t') p++;
        if (*p && *p != '\n' && *p != '\r' && *p != '#') {
            fclose(f);
            return 1;
        }
    }
    fclose(f);
    return 0;
}

const char *pf_net_resolv_path(void) {
#ifdef PF_TEST
    return g_resolv;
#else
    return "/etc/resolv.conf";
#endif
}

static const char *resolv_path(void) {
    return pf_net_resolv_path();
}

static const char *route_path(void) {
#ifdef PF_TEST
    return g_route;
#else
    return "/proc/net/route";
#endif
}

int pf_net_gateway(char *out, size_t n) {
    const char *path = route_path();
    if (!path || !path[0]) return -1;
    return pf_route_gateway(path, out, n);
}

int pf_net_link_up(void) {
    char gw[16];
    if (resolv_has_ns(resolv_path())) return 1;
    if (pf_net_gateway(gw, sizeof gw) == 0 && gw[0]) return 1;
    return 0;
}
