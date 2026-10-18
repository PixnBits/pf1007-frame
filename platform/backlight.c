#define _POSIX_C_SOURCE 200809L
#include "backlight.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct pf_backlight {
    int fake;
    int max;
    int level;
    int power;
    int cap_pct;
    char base[512];
};

static int read_int_file(const char *path, int *out) {
    FILE *f;
    int v = 0;
    f = fopen(path, "r");
    if (!f) return -1;
    if (fscanf(f, "%d", &v) != 1) { fclose(f); return -1; }
    fclose(f);
    if (out) *out = v;
    return 0;
}

static int write_int_file(const char *path, int v) {
    FILE *f;
    f = fopen(path, "w");
    if (!f) return -1;
    if (fprintf(f, "%d\n", v) < 0) { fclose(f); return -1; }
    if (fclose(f) != 0) return -1;
    return 0;
}

static int join(char *dst, size_t n, const char *base, const char *name) {
    int w = snprintf(dst, n, "%s/%s", base, name);
    if (w < 0 || (size_t)w >= n) return -1;
    return 0;
}

int pf_backlight_get_level(pf_backlight_t *b);

pf_backlight_t *pf_backlight_fake(int max_brightness) {
    pf_backlight_t *b = (pf_backlight_t *)calloc(1, sizeof *b);
    if (!b) return NULL;
    b->fake = 1;
    b->max = max_brightness > 0 ? max_brightness : 10;
    b->level = b->max;
    b->power = 0;
    b->cap_pct = 100;
    return b;
}

pf_backlight_t *pf_backlight_sysfs(const char *base) {
    pf_backlight_t *b;
    char path[640];
    int maxv = 0;
    const char *root = base && base[0] ? base : "/sys/class/backlight/backlight";
    if (join(path, sizeof path, root, "max_brightness") != 0) return NULL;
    if (read_int_file(path, &maxv) != 0 || maxv < 1) return NULL;
    b = (pf_backlight_t *)calloc(1, sizeof *b);
    if (!b) return NULL;
    snprintf(b->base, sizeof b->base, "%s", root);
    b->max = maxv;
    b->fake = 0;
    b->cap_pct = 100;
    if (pf_backlight_get_level(b) < 0) b->level = maxv;
    if (join(path, sizeof path, root, "bl_power") == 0)
        read_int_file(path, &b->power);
    return b;
}

void pf_backlight_free(pf_backlight_t *b) { free(b); }

int pf_backlight_max(const pf_backlight_t *b) { return b ? b->max : -1; }

/* Half-down. Half-up maps both 35% and 40% of a 10-step backlight to level 4. */
static int pct_to_level(int percent, int max) {
    if (max < 1 || percent <= 0) return 0;
    if (percent >= 100) return max;
    return (percent * max) / 100;
}

static int cap_level(const pf_backlight_t *b) {
    int cap;
    if (!b || b->max < 1) return 0;
    cap = pct_to_level(b->cap_pct, b->max);
    if (cap < 0) cap = 0;
    if (cap > b->max) cap = b->max;
    return cap;
}

void pf_backlight_set_cap_percent(pf_backlight_t *b, int percent) {
    if (!b) return;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    b->cap_pct = percent;
    pf_backlight_set_level(b, b->level);
}

int pf_backlight_cap_percent(const pf_backlight_t *b) { return b ? b->cap_pct : -1; }

int pf_backlight_set_percent(pf_backlight_t *b, int percent) {
    int level;
    if (!b) return -1;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    level = pct_to_level(percent, b->max);
    return pf_backlight_set_level(b, level);
}

int pf_backlight_set_level(pf_backlight_t *b, int level) {
    char path[640];
    int cap;
    if (!b) return -1;
    if (level < 0) level = 0;
    if (level > b->max) level = b->max;
    cap = cap_level(b);
    if (level > cap) level = cap;
    b->level = level;
    if (b->fake) return 0;
    if (join(path, sizeof path, b->base, "brightness") != 0) return -1;
    return write_int_file(path, level);
}

int pf_backlight_get_level(pf_backlight_t *b) {
    char path[640];
    int v = 0;
    if (!b) return -1;
    if (b->fake) return b->level;
    if (join(path, sizeof path, b->base, "brightness") != 0) return -1;
    if (read_int_file(path, &v) != 0) return -1;
    b->level = v;
    return v;
}

static int set_power(pf_backlight_t *b, int power) {
    char path[640];
    if (!b) return -1;
    b->power = power;
    if (b->fake) return 0;
    if (join(path, sizeof path, b->base, "bl_power") != 0) return -1;
    return write_int_file(path, power);
}

int pf_backlight_blank(pf_backlight_t *b) { return set_power(b, 4); }

int pf_backlight_unblank(pf_backlight_t *b) { return set_power(b, 0); }

int pf_backlight_power(const pf_backlight_t *b) {
    char path[640];
    int v = 0;
    if (!b) return -1;
    if (b->fake) return b->power;
    if (join(path, sizeof path, b->base, "bl_power") != 0) return -1;
    if (read_int_file(path, &v) != 0) return b->power;
    return v;
}
