#include "share_secret.h"

#include "config.h"

#include <stdio.h>
#include <string.h>

static void sanitize(char *dst, size_t n, const char *id) {
    size_t i = 0;
    if (!dst || n == 0) return;
    if (!id) id = "";
    for (; *id && i + 1 < n; id++) {
        char c = *id;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_';
        dst[i++] = ok ? c : '_';
    }
    dst[i] = 0;
}

int pf_share_secret_write(const char *relpath, const char *url, const char *password) {
    char buf[512];
    int n;
    if (!relpath || !relpath[0] || !url) return -1;
    if (!password) password = "";
    if (strlen(url) > 256 || strlen(password) > 64) return -1;
    if (strchr(url, '\n') || strchr(password, '\n')) return -1;
    n = snprintf(buf, sizeof buf, "share_url=%s\npassword=%s\n", url, password);
    if (n < 0 || (size_t)n >= sizeof buf) return -1;
    return pf_config_write(relpath, buf, (size_t)n, 1);
}

int pf_share_secret_read(const char *relpath, char *buf, size_t cap, size_t *out_len) {
    return pf_config_read_private(relpath, buf, cap, out_len);
}

int pf_share_cache_write(const char *id, const char *marker) {
    char rel[128];
    char safe[64];
    if (!id || !id[0] || !marker) return -1;
    sanitize(safe, sizeof safe, id);
    snprintf(rel, sizeof rel, "cache/%s", safe);
    return pf_config_write(rel, marker, strlen(marker), 0);
}

int pf_share_cache_read(const char *id, char *buf, size_t cap) {
    char rel[128];
    char safe[64];
    if (!id || !buf || cap == 0) return -1;
    sanitize(safe, sizeof safe, id);
    snprintf(rel, sizeof rel, "cache/%s", safe);
    return pf_config_read(rel, buf, cap, NULL);
}
