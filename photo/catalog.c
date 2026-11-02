#define _GNU_SOURCE
#include "catalog.h"

#include "source_photos.h"

#include <dirent.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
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
    if (access(out->port, R_OK) != 0) return -1;
    snprintf(js_path, sizeof js_path, "%s/%s.json", dir, stem);
    f = fopen(js_path, "rb");
    if (!f) return -1;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    if (strstr(buf, "\"error\"")) return -1;
    json_field(buf, "file", out->file, sizeof out->file);
    json_field(buf, "album", out->album, sizeof out->album);
    json_field(buf, "datetime_original", out->when, sizeof out->when);
    if (!out->file[0]) {
        size_t len = strlen(stem);
        if (len >= sizeof out->file) return -1;
        memcpy(out->file, stem, len + 1);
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
    if (got < cap) {
        char sources[512];
        struct dirent **ids = NULL;
        struct stat st;
        int nd, w;
        w = snprintf(sources, sizeof sources, "%s/sources", dir);
        if (w > 0 && (size_t)w < sizeof sources && lstat(sources, &st) == 0 && S_ISDIR(st.st_mode)) {
            nd = scandir(sources, &ids, NULL, alphasort);
            if (nd < 0) ids = NULL;
            if (nd > 0) {
                for (i = 0; i < nd; i++) {
                    char sub[768];
                    struct dirent **files = NULL;
                    int nf, j;
                    const char *id = ids[i]->d_name;
                    size_t idn = strlen(id);
                    int token = idn >= 1 && idn <= 63;
                    size_t k;
                    for (k = 0; token && k < idn; k++) {
                        char c = id[k];
                        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                 (c >= '0' && c <= '9') || c == '-' || c == '_';
                        if (!ok) token = 0;
                    }
                    if (!token) {
                        free(ids[i]);
                        continue;
                    }
                    w = snprintf(sub, sizeof sub, "%s/%s", sources, id);
                    if (w < 0 || (size_t)w >= sizeof sub || lstat(sub, &st) != 0 || !S_ISDIR(st.st_mode)) {
                        free(ids[i]);
                        continue;
                    }
                    nf = scandir(sub, &files, NULL, alphasort);
                    if (nf < 0) {
                        free(ids[i]);
                        continue;
                    }
                    for (j = 0; j < nf && got < cap; j++) {
                        char stem[256];
                        size_t len;
                        const char *fname = files[j]->d_name;
                        if (ends_with(fname, ".json") && fname[0] != '.' &&
                            pf_source_photos_named(dir, fname)) {
                            len = strlen(fname) - 5;
                            if (len > 0 && len < sizeof stem) {
                                memcpy(stem, fname, len);
                                stem[len] = 0;
                                if (load_one(sub, stem, &out[got]) == 0) got++;
                            }
                        }
                        free(files[j]);
                    }
                    for (; j < nf; j++) free(files[j]);
                    free(files);
                    free(ids[i]);
                }
                free(ids);
            } else if (ids) {
                free(ids);
            }
        }
    }
    if (n) *n = got;
    return 0;
}

static uint64_t file_size(const char *path) {
    struct stat st;
    if (!path || !path[0] || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
    if (st.st_size < 0) return 0;
    return (uint64_t)st.st_size;
}

int pf_dir_usage(const char *dir, int *n_out, uint64_t *bytes) {
    pf_cat_photo_t *items;
    int n = 0, i;
    uint64_t sum = 0;
    if (n_out) *n_out = 0;
    if (bytes) *bytes = 0;
    if (!dir || !dir[0]) return 0;
    items = (pf_cat_photo_t *)calloc(256, sizeof *items);
    if (!items) return -1;
    if (pf_catalog_load(dir, items, 256, &n) != 0) {
        free(items);
        return -1;
    }
    for (i = 0; i < n; i++) {
        sum += file_size(items[i].land);
        sum += file_size(items[i].port);
    }
    if (n_out) *n_out = n;
    if (bytes) *bytes = sum;
    free(items);
    return 0;
}

uint64_t pf_usage_free(uint64_t fs_avail, uint64_t fs_total, uint64_t sample_bytes) {
    uint64_t sum = fs_avail + sample_bytes;
    if (sum < fs_avail) sum = UINT64_MAX;
    if (sum > fs_total) return fs_total;
    return sum;
}

#if !defined(PF_TARGET_FRAME)
static int g_usage_hook;
static int g_usage_n;
static uint64_t g_usage_saved, g_usage_free, g_usage_total;
#endif

void pf_saved_usage_test_hook(int on, int saved_n, uint64_t saved_bytes, uint64_t free_bytes,
                              uint64_t total_bytes) {
#if defined(PF_TARGET_FRAME)
    (void)on;
    (void)saved_n;
    (void)saved_bytes;
    (void)free_bytes;
    (void)total_bytes;
#else
    g_usage_hook = on ? 1 : 0;
    g_usage_n = saved_n;
    g_usage_saved = saved_bytes;
    g_usage_free = free_bytes;
    g_usage_total = total_bytes;
#endif
}

int pf_saved_usage(const char *user, const char *defaults, int *saved_n, uint64_t *saved_bytes,
                   uint64_t *free_bytes, uint64_t *total_bytes) {
    struct statvfs sv;
#if !defined(PF_TARGET_FRAME)
    if (g_usage_hook) {
        if (saved_n) *saved_n = g_usage_n;
        if (saved_bytes) *saved_bytes = g_usage_saved;
        if (free_bytes) *free_bytes = g_usage_free;
        if (total_bytes) *total_bytes = g_usage_total;
        return 0;
    }
#endif
    struct stat su, sd;
    const char *fsdir;
    int sn = 0;
    uint64_t sample_b = 0;
    uint64_t saved_b = 0;
    int sn_user = 0;
    if (saved_n) *saved_n = 0;
    if (saved_bytes) *saved_bytes = 0;
    if (free_bytes) *free_bytes = 0;
    if (total_bytes) *total_bytes = 0;
    if (user && user[0]) {
        if (pf_dir_usage(user, &sn_user, &saved_b) != 0) return -1;
    }
    if (saved_n) *saved_n = sn_user;
    if (saved_bytes) *saved_bytes = saved_b;
    if (defaults && defaults[0] && pf_dir_usage(defaults, &sn, &sample_b) != 0) return -1;
    fsdir = (user && user[0]) ? user : defaults;
    if (!fsdir || !fsdir[0] || statvfs(fsdir, &sv) != 0) return -1;
    if (total_bytes) *total_bytes = (uint64_t)sv.f_blocks * (uint64_t)sv.f_frsize;
    if (free_bytes) {
        uint64_t avail = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
        uint64_t total = (uint64_t)sv.f_blocks * (uint64_t)sv.f_frsize;
        int same = 0;
        if (sample_b && user && user[0] && defaults && defaults[0] &&
            stat(user, &su) == 0 && stat(defaults, &sd) == 0 && su.st_dev == sd.st_dev)
            same = 1;
        *free_bytes = pf_usage_free(avail, total, same ? sample_b : 0);
    }
    return 0;
}

static void fmt_size(uint64_t b, char *out, size_t n) {
    if (b >= 1000000000ull) {
        uint64_t tenths = (b + 50000000ull) / 100000000ull;
        snprintf(out, n, "%" PRIu64 ".%" PRIu64 " GB", tenths / 10, tenths % 10);
    } else {
        uint64_t tenths = (b + 50000ull) / 100000ull;
        snprintf(out, n, "%" PRIu64 ".%" PRIu64 " MB", tenths / 10, tenths % 10);
    }
}

static void fmt_commas(unsigned long n, char *out, size_t cap) {
    char tmp[32];
    size_t i, len, j = 0;
    snprintf(tmp, sizeof tmp, "%lu", n);
    len = strlen(tmp);
    for (i = 0; i < len && j + 2 < cap; i++) {
        if (i > 0 && (len - i) % 3 == 0) out[j++] = ',';
        out[j++] = tmp[i];
    }
    if (j < cap) out[j] = 0;
    else if (cap) out[cap - 1] = 0;
}

int pf_about_format(int saved_n, uint64_t saved_bytes, uint64_t free_bytes, uint64_t total_bytes,
                    char *saved, size_t saved_nbuf, char *space, size_t space_nbuf) {
    char count[32], sb[32], fb[32], tb[32];
    if (!saved || saved_nbuf < 8 || !space || space_nbuf < 8) return -1;
    if (saved_n < 0) saved_n = 0;
    fmt_commas((unsigned long)saved_n, count, sizeof count);
    fmt_size(saved_bytes, sb, sizeof sb);
    fmt_size(free_bytes, fb, sizeof fb);
    fmt_size(total_bytes, tb, sizeof tb);
    snprintf(saved, saved_nbuf, "%s (%s)", count, sb);
    snprintf(space, space_nbuf, "%s free of %s", fb, tb);
    return 0;
}
