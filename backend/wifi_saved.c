#include "wifi_saved.h"

#include "config.h"

#include <string.h>

static void wipe(void *p, size_t n) {
    volatile unsigned char *b = p;
    size_t i;
    if (!b) return;
    for (i = 0; i < n; i++) b[i] = 0;
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void to_hex(char *dst, const unsigned char *s, size_t n) {
    static const char *h = "0123456789abcdef";
    size_t i;
    for (i = 0; i < n; i++) {
        dst[i * 2] = h[s[i] >> 4];
        dst[i * 2 + 1] = h[s[i] & 15];
    }
    dst[n * 2] = 0;
}

static int hex_eq(const char *field, const char *want) {
    size_t i, n;
    if (!field || !want) return 0;
    n = strlen(want);
    if (strlen(field) != n) return 0;
    for (i = 0; i < n; i++) {
        int a = hexval((unsigned char)field[i]);
        int b = hexval((unsigned char)want[i]);
        if (a < 0 || b < 0 || a != b) return 0;
    }
    return 1;
}

/* 0 when hex decodes to 1–32 octets with no embedded NUL. */
static int decode_ssid(const char *hex, char *out, size_t out_n) {
    size_t n, i;
    unsigned char raw[32];
    if (!hex || !out || out_n < 2) return -1;
    n = strlen(hex);
    if (n == 0 || (n & 1) || n / 2 > 32) return -1;
    for (i = 0; i < n; i += 2) {
        int a = hexval((unsigned char)hex[i]);
        int b = hexval((unsigned char)hex[i + 1]);
        if (a < 0 || b < 0) return -1;
        raw[i / 2] = (unsigned char)((a << 4) | b);
        if (raw[i / 2] == 0) return -1;
    }
    if (n / 2 >= out_n) return -1;
    memcpy(out, raw, n / 2);
    out[n / 2] = 0;
    wipe(raw, sizeof raw);
    return 0;
}

static int read_conf(char *buf, size_t cap) {
    size_t len = 0;
    if (pf_config_read("secrets/wifi.conf", buf, cap, &len) != 0) return -1;
    if (len + 1 < cap) buf[len] = 0;
    else buf[cap - 1] = 0;
    return 0;
}

int pf_wifi_conf_has_ssid(const char *ssid) {
    char buf[4096];
    char hex[68];
    char *save = NULL;
    char *line;
    size_t n;
    int hit = 0;
    if (!ssid || !ssid[0]) return 0;
    n = strlen(ssid);
    if (n < 1 || n > 32) return 0;
    to_hex(hex, (const unsigned char *)ssid, n);
    if (read_conf(buf, sizeof buf) != 0) {
        wipe(buf, sizeof buf);
        wipe(hex, sizeof hex);
        return 0;
    }
    line = strtok_r(buf, "\n", &save);
    while (line) {
        if (strncmp(line, "ssid_hex=", 9) == 0 && hex_eq(line + 9, hex)) {
            hit = 1;
            break;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    wipe(buf, sizeof buf);
    wipe(hex, sizeof hex);
    return hit;
}

int pf_wifi_conf_first_ssid(char *out, size_t n) {
    char buf[4096];
    char *save = NULL;
    char *line;
    int rc = -1;
    if (out && n) out[0] = 0;
    if (!out || n < 2) return -1;
    if (read_conf(buf, sizeof buf) != 0) {
        wipe(buf, sizeof buf);
        return -1;
    }
    line = strtok_r(buf, "\n", &save);
    while (line) {
        if (strncmp(line, "ssid_hex=", 9) == 0 && decode_ssid(line + 9, out, n) == 0) {
            rc = 0;
            break;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    wipe(buf, sizeof buf);
    return rc;
}
