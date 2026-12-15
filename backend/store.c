#define _POSIX_C_SOURCE 200809L
#include "store.h"

#include "config.h"
#include "source_photos.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

void pf_store_prefs_defaults(be_prefs_t *p) {
    if (!p) return;
    memset(p, 0, sizeof *p);
    p->interval_s = 60;
    p->shuffle = 1;
    p->sleep_scheduled = 1;
    p->sleep_off_min = 22 * 60;
    p->sleep_on_min = 7 * 60;
    p->dark_off = 1;
    p->brightness = 0;
    p->theme = 0;
    p->captions = 1;
}

static void secret_rel(char *dst, size_t n, const char *prefix, const char *id) {
    size_t i = 0;
    int w = snprintf(dst, n, "secrets/%s-", prefix ? prefix : "x");
    if (w < 0) w = 0;
    i = (size_t)w;
    if (!id) id = "";
    for (; *id && i + 1 < n; id++) {
        char c = *id;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_';
        dst[i++] = ok ? c : '_';
    }
    dst[i] = 0;
}

static int kind_is_google(const char *kind) {
    static const char want[] = "google";
    int i;
    if (!kind) return 0;
    for (i = 0; want[i]; i++) {
        char c = kind[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != want[i]) return 0;
    }
    return kind[i] == 0;
}

/* Historical fresh-install line. A file that is only these bytes is cleared.
   A person who stored this exact id, title, host, keep 0, and generation 0
   cannot be told apart from that seed. A real Add a source writes
   generation >= 1. Any other host, keep, generation, or extra line stays. */
static const char k_example_seed[] =
    "example-nas\tsynology\texample-nas\texample-nas.local\t0\t0\n";

static int seed_only(const char *buf, size_t len) {
    return buf && len == sizeof k_example_seed - 1 &&
           memcmp(buf, k_example_seed, len) == 0;
}

static int save_sources(const be_source_t *list, int n) {
    char buf[4096];
    size_t used = 0;
    int i;
    buf[0] = 0;
    for (i = 0; i < n; i++) {
        int w = snprintf(buf + used, sizeof buf - used, "%s\t%s\t%s\t%s\t%d\t%d\n",
                         list[i].id, list[i].kind, list[i].title, list[i].host,
                         list[i].keep_photos, list[i].generation);
        if (w < 0 || used + (size_t)w >= sizeof buf) return -1;
        used += (size_t)w;
    }
    return pf_config_write("sources.txt", buf, used, 0);
}

static int load_sources(be_source_t *out, int cap, int *n) {
    char buf[4096];
    char *line;
    char *save = NULL;
    size_t len = 0;
    int count = 0;
    if (pf_config_read("sources.txt", buf, sizeof buf, &len) != 0) {
        if (n) *n = 0;
        return -1;
    }
    if (seed_only(buf, len)) {
        if (n) *n = 0;
        pf_config_write("sources.txt", "", 0, 0);
        return 0;
    }
    line = strtok_r(buf, "\n", &save);
    while (line) {
        be_source_t s;
        int keep = 0;
        memset(&s, 0, sizeof s);
        {
            char *fields[6];
            int nf = 0;
            char *p = line;
            fields[0] = p;
            for (; *p && nf < 5; p++) {
                if (*p == '\t') {
                    *p = 0;
                    fields[++nf] = p + 1;
                }
            }
            if (nf == 4 || nf == 5) {
                snprintf(s.id, sizeof s.id, "%s", fields[0]);
                snprintf(s.kind, sizeof s.kind, "%s", fields[1]);
                snprintf(s.title, sizeof s.title, "%s", fields[2]);
                snprintf(s.host, sizeof s.host, "%s", fields[3]);
                keep = 0;
                for (p = fields[4]; *p >= '0' && *p <= '9'; p++)
                    keep = keep * 10 + (*p - '0');
                s.keep_photos = keep;
                s.generation = 0;
                if (nf == 5) {
                    int gen = 0;
                    for (p = fields[5]; *p >= '0' && *p <= '9'; p++) {
                        if (gen > (INT_MAX - (*p - '0')) / 10) {
                            gen = INT_MAX;
                            break;
                        }
                        gen = gen * 10 + (*p - '0');
                    }
                    s.generation = gen;
                }
                /* A stored Google source is not a source. The next rewrite drops it. */
                if (!kind_is_google(s.kind)) {
                    if (out && count < cap) out[count] = s;
                    count++;
                }
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    if (n) *n = count < cap || !out ? count : cap;
    if (out && count > cap && n) *n = cap;
    return 0;
}

int pf_store_init(const char *dir) {
    char buf[8];
    be_prefs_t prefs;
    if (dir && dir[0]) pf_config_set_dir(dir);
    if (pf_config_read("prefs.txt", buf, sizeof buf, NULL) != 0) {
        pf_store_prefs_defaults(&prefs);
        pf_store_prefs_set(&prefs);
    }
    /* A missing file is an empty list. Do not plant a NAS that does not exist. */
    if (pf_config_read("sources.txt", buf, sizeof buf, NULL) != 0)
        pf_config_write("sources.txt", "", 0, 0);
    pf_source_photos_recover(); /* BOOT_RECOVER */
    return 0;
}

int pf_store_prefs_get(be_prefs_t *prefs) {
    char buf[1024];
    size_t len = 0;
    char *line;
    char *save = NULL;
    if (!prefs) return -1;
    pf_store_prefs_defaults(prefs);
    if (pf_config_read("prefs.txt", buf, sizeof buf, &len) != 0) return 0;
    line = strtok_r(buf, "\n", &save);
    while (line) {
        char key[64];
        int val = 0;
        if (sscanf(line, "%63[^=]=%d", key, &val) == 2) {
            if (strcmp(key, "interval_s") == 0) prefs->interval_s = val;
            else if (strcmp(key, "shuffle") == 0) prefs->shuffle = val;
            else if (strcmp(key, "sleep_scheduled") == 0) prefs->sleep_scheduled = val;
            else if (strcmp(key, "sleep_off_min") == 0) prefs->sleep_off_min = val;
            else if (strcmp(key, "sleep_on_min") == 0) prefs->sleep_on_min = val;
            else if (strcmp(key, "dark_off") == 0) prefs->dark_off = val;
            else if (strcmp(key, "brightness") == 0) prefs->brightness = val;
            else if (strcmp(key, "theme") == 0) prefs->theme = val;
            else if (strcmp(key, "setup_done") == 0) prefs->setup_done = val;
            else if (strcmp(key, "captions") == 0) prefs->captions = val;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    /* Unknown stays Room in memory. The file is not rewritten here. */
    if (prefs->theme < 0 || prefs->theme > 3) prefs->theme = 0;
    return 0;
}

int pf_store_prefs_set(const be_prefs_t *prefs) {
    char buf[512];
    int n;
    if (!prefs) return -1;
    n = snprintf(buf, sizeof buf,
                 "interval_s=%d\nshuffle=%d\nsleep_scheduled=%d\n"
                 "sleep_off_min=%d\nsleep_on_min=%d\ndark_off=%d\n"
                 "brightness=%d\ntheme=%d\nsetup_done=%d\ncaptions=%d\n",
                 prefs->interval_s, prefs->shuffle, prefs->sleep_scheduled,
                 prefs->sleep_off_min, prefs->sleep_on_min, prefs->dark_off,
                 prefs->brightness, prefs->theme, prefs->setup_done, prefs->captions);
    if (n < 0 || (size_t)n >= sizeof buf) return -1;
    return pf_config_write("prefs.txt", buf, (size_t)n, 0);
}

int pf_store_sources(be_source_t *out, int cap, int *n) {
    return load_sources(out, cap, n);
}

int pf_store_source_find(const char *id, be_source_t *out) {
    be_source_t list[32];
    int n = 0, i;
    if (!id) return -1;
    if (load_sources(list, 32, &n) != 0) return -1;
    for (i = 0; i < n; i++) {
        if (strcmp(list[i].id, id) == 0) {
            if (out) *out = list[i];
            return 0;
        }
    }
    return -1;
}

int pf_store_source_touch_gen(be_source_t *src) {
    be_source_t old;
    if (!src || !src->id[0]) return -1;
    if (pf_source_photos_clear_tomb(src->id) != 0) return -1; /* CLEAR_TOMB_ON_ADD */
    if (pf_store_source_find(src->id, &old) == 0) {
        if (old.generation >= INT_MAX) src->generation = INT_MAX;
        else src->generation = old.generation + 1;
        return 0;
    }
    src->generation = 1;
    return 0;
}

int pf_store_source_upsert(const be_source_t *src) {
    be_source_t list[32];
    int n = 0, i;
    if (!src || !src->id[0]) return -1;
    if (load_sources(list, 32, &n) != 0) n = 0;
    for (i = 0; i < n; i++) {
        if (strcmp(list[i].id, src->id) == 0) {
            list[i] = *src;
            return save_sources(list, n);
        }
    }
    if (n >= 32) return -1;
    list[n++] = *src;
    return save_sources(list, n);
}

int pf_store_source_remove(const char *id) {
    be_source_t list[32];
    int n = 0, i, w = 0;
    if (!id || load_sources(list, 32, &n) != 0) return -1;
    for (i = 0; i < n; i++) {
        if (strcmp(list[i].id, id) == 0) continue;
        list[w++] = list[i];
    }
    if (w == n) return -1;
    return save_sources(list, w);
}

int pf_store_secret_put(const char *prefix, const char *id, const char *value) {
    char rel[192];
    if (!value) value = "";
    secret_rel(rel, sizeof rel, prefix, id);
    return pf_config_write(rel, value, strlen(value), 1);
}

int pf_store_secret_del(const char *prefix, const char *id) {
    char rel[192];
    secret_rel(rel, sizeof rel, prefix, id);
    return pf_config_remove(rel);
}
