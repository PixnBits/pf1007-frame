#define _GNU_SOURCE
#include "catalog.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int ends_with(const char *s, const char *suf) {
    size_t n, m;
    if (!s || !suf) return 0;
    n = strlen(s);
    m = strlen(suf);
    return n >= m && strcmp(s + n - m, suf) == 0;
}

static void json_field(const char *json, const char *key, char *out, size_t n) {
    char pat[80];
    const char *p;
    size_t i = 0;
    if (!out || n == 0) return;
    out[0] = 0;
    if (!json || !key) return;
    snprintf(pat, sizeof pat, "\"%s\":\"", key);
    p = strstr(json, pat);
    if (!p) return;
    p += strlen(pat);
    while (*p && *p != '"' && i + 1 < n) out[i++] = *p++;
    out[i] = 0;
}

static int load_one(const char *dir, const char *stem, pf_cat_photo_t *out) {
    char js_path[512];
    char buf[2048];
    FILE *f;
    size_t n;
    if (!dir || !stem || !stem[0] || !out) return -1;
    snprintf(out->land, sizeof out->land, "%s/%s.land.jpg", dir, stem);
    snprintf(out->port, sizeof out->port, "%s/%s.port.jpg", dir, stem);
    if (access(out->land, R_OK) != 0) return -1;
    if (access(out->port, R_OK) != 0) out->port[0] = 0;
    snprintf(js_path, sizeof js_path, "%s/%s.json", dir, stem);
    f = fopen(js_path, "rb");
    if (!f) {
        size_t n = strlen(stem);
        if (n >= sizeof out->file) return -1;
        memcpy(out->file, stem, n + 1);
        out->album[0] = 0;
        out->when[0] = 0;
        return 0;
    }
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    if (strstr(buf, "\"error\"")) return -1;
    json_field(buf, "file", out->file, sizeof out->file);
    json_field(buf, "album", out->album, sizeof out->album);
    json_field(buf, "datetime_original", out->when, sizeof out->when);
    if (!out->file[0]) {
        size_t n = strlen(stem);
        if (n >= sizeof out->file) return -1;
        memcpy(out->file, stem, n + 1);
    }
    return 0;
}

int pf_catalog_load(const char *dir, pf_cat_photo_t *out, int cap, int *n) {
    struct dirent **names = NULL;
    int i, dn, got = 0;
    if (n) *n = 0;
    if (!dir || cap < 0 || (cap > 0 && !out)) return -1;
    dn = scandir(dir, &names, NULL, alphasort);
    if (dn < 0) return 0;
    for (i = 0; i < dn; i++) {
        char stem[256];
        size_t len;
        const char *name = names[i]->d_name;
        if (got < cap && ends_with(name, ".json") && name[0] != '.') {
            len = strlen(name) - 5;
            if (len > 0 && len < sizeof stem) {
                memcpy(stem, name, len);
                stem[len] = 0;
                if (load_one(dir, stem, &out[got]) == 0) got++;
            }
        }
        free(names[i]);
    }
    free(names);
    if (n) *n = got;
    return 0;
}
