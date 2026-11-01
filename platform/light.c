#define _POSIX_C_SOURCE 200809L
#include "light.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    PF_LIGHT_ROOT = 400,
    PF_LIGHT_PATH = 512,
    PF_LIGHT_WIN = 5,
    PF_LIGHT_SAMPLE_MS = 1000,
    PF_LIGHT_FAILS = 5,
    PF_LIGHT_DEADBAND = 4
};

struct pf_light {
    int fake;
    int raw;
    int night;
    int miss_logged;
    char root[PF_LIGHT_ROOT];
    int win[PF_LIGHT_WIN];
    int nwin;
    int head;
    int fail_run;
    int have_good;
    int have_ema;
    int ema_q;
    int published;
    int have_published;
    int64_t last_ms;
};

static int iabs(int v) { return v < 0 ? -v : v; }

static int day_curve(int raw) {
    if (raw <= 7) return 50;
    if (raw >= 51) return 100;
    if (raw <= 42) return 50 + (raw - 7) * 20 / 35;
    return 70 + (raw - 42) * 30 / 9;
}

static int curve_percent(int raw, int night) {
    int p;
    if (raw < 0) return night ? 35 : 80;
    p = day_curve(raw);
    if (night) {
        if (p > 35) p = 35;
        if (p < 8) p = 8;
    }
    return p;
}

static int no_reading(const pf_light_t *l) { return l->night ? 35 : 80; }

static void clear_window(pf_light_t *l) {
    l->nwin = 0;
    l->head = 0;
    l->have_ema = 0;
    l->have_good = 0;
    l->fail_run = 0;
}

static void publish_curve(pf_light_t *l) {
    int raw_r;
    int pct;
    if (!l->have_ema) return;
    raw_r = (l->ema_q + 128) / 256;
    if (raw_r < 0) raw_r = 0;
    if (raw_r > 63) raw_r = 63;
    pct = curve_percent(raw_r, l->night);
    if (!l->have_published || iabs(pct - l->published) >= PF_LIGHT_DEADBAND) {
        l->published = pct;
        l->have_published = 1;
    }
}

static void publish_fallback(pf_light_t *l) {
    clear_window(l);
    l->published = no_reading(l);
    l->have_published = 1;
}

pf_light_t *pf_light_fake(void) {
    pf_light_t *l = (pf_light_t *)calloc(1, sizeof *l);
    if (!l) return NULL;
    l->fake = 1;
    l->raw = -1;
    l->night = 1;
    l->last_ms = -1;
    return l;
}

pf_light_t *pf_light_sysfs(const char *root) {
    pf_light_t *l;
    const char *r = (root && root[0]) ? root : "/sys";
    if (strlen(r) >= PF_LIGHT_ROOT) return NULL;
    l = (pf_light_t *)calloc(1, sizeof *l);
    if (!l) return NULL;
    l->fake = 0;
    l->raw = -1;
    l->night = 1;
    l->last_ms = -1;
    memcpy(l->root, r, strlen(r) + 1);
    return l;
}

void pf_light_free(pf_light_t *l) { free(l); }

void pf_light_set_raw(pf_light_t *l, int raw) {
    if (l) l->raw = raw;
}

void pf_light_set_night(pf_light_t *l, int night) {
    int n;
    if (!l) return;
    n = night ? 1 : 0;
    if (l->night == n) return;
    l->night = n;
    if (!l->have_good) {
        if (l->have_published) l->published = no_reading(l);
        return;
    }
    publish_curve(l);
}

int pf_light_raw(const pf_light_t *l) { return l ? l->raw : -1; }

int pf_light_percent(const pf_light_t *l) {
    if (!l) return -1;
    return curve_percent(l->raw, l->night);
}

int pf_light_output(const pf_light_t *l) {
    if (!l) return -1;
    if (!l->have_published) return no_reading(l);
    return l->published;
}

int pf_light_level_percent(int brightness, int sensor_pct) {
    if (brightness == 1) return 40;
    if (brightness == 2) return 70;
    if (brightness == 3) return 90;
    return sensor_pct;
}

static int join2(char *dst, size_t n, const char *a, const char *b) {
    int w = snprintf(dst, n, "%s/%s", a, b);
    if (w < 0 || (size_t)w >= n) return -1;
    return 0;
}

static int iio_index(const char *name, int *idx) {
    const char *p;
    int v = 0;
    if (!name || strncmp(name, "iio:device", 10) != 0) return -1;
    p = name + 10;
    if (!*p || strlen(p) > 4) return -1;
    for (; *p; p++) {
        if (*p < '0' || *p > '9') return -1;
        v = v * 10 + (*p - '0');
    }
    if (idx) *idx = v;
    return 0;
}

static int read_file(const char *path, char *buf, size_t cap, size_t *out_n) {
    int fd;
    ssize_t n;
    struct stat st;
    if (!path || !buf || cap < 2) return -1;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return -1;
    }
    do {
        n = read(fd, buf, cap);
    } while (n < 0 && errno == EINTR);
    close(fd);
    if (n < 0 || (size_t)n >= cap) return -1;
    if (out_n) *out_n = (size_t)n;
    return 0;
}

static int name_is_light(const char *buf, size_t n) {
    static const char want[] = "pf1007-lradc-light";
    const size_t w = sizeof want - 1;
    if (n > 0 && buf[n - 1] == '\n') n--;
    if (n != w) return 0;
    return memcmp(buf, want, w) == 0;
}

static int parse_raw(const char *buf, size_t n, int *out) {
    size_t i;
    int v = 0;
    if (n > 0 && buf[n - 1] == '\n') n--;
    if (n < 1 || n > 2) return -1;
    for (i = 0; i < n; i++) {
        if (buf[i] < '0' || buf[i] > '9') return -1;
        v = v * 10 + (buf[i] - '0');
    }
    if (v > 63) return -1;
    if (out) *out = v;
    return 0;
}

static void log_miss(pf_light_t *l) {
    if (l->miss_logged) return;
    l->miss_logged = 1;
    fprintf(stderr, "pf1007: light sensor unavailable\n");
}

static int read_sysfs(pf_light_t *l) {
    char dir[PF_LIGHT_PATH];
    char path[PF_LIGHT_PATH];
    char best[32];
    char nbuf[32];
    DIR *d;
    struct dirent *de;
    int best_idx = -1;
    size_t nn = 0;
    int raw = -1;
    if (join2(dir, sizeof dir, l->root, "bus/iio/devices") != 0) return -1;
    d = opendir(dir);
    if (!d) {
        log_miss(l);
        return -1;
    }
    while ((de = readdir(d)) != NULL) {
        int idx = 0;
        int w;
        if (iio_index(de->d_name, &idx) != 0) continue;
        w = snprintf(path, sizeof path, "%s/%s/name", dir, de->d_name);
        if (w < 0 || w >= (int)sizeof path) continue;
        nn = 0;
        if (read_file(path, nbuf, sizeof nbuf, &nn) != 0) continue;
        if (!name_is_light(nbuf, nn)) continue;
        if (best_idx >= 0 && idx >= best_idx) continue;
        if (strlen(de->d_name) >= sizeof best) continue;
        best_idx = idx;
        memcpy(best, de->d_name, strlen(de->d_name) + 1);
    }
    closedir(d);
    if (best_idx < 0) {
        log_miss(l);
        return -1;
    }
    {
        int w = snprintf(path, sizeof path, "%s/%s/in_voltage0_raw", dir, best);
        if (w < 0 || w >= (int)sizeof path) return -1;
    }
    nn = 0;
    if (read_file(path, nbuf, sizeof nbuf, &nn) != 0) return -1;
    if (parse_raw(nbuf, nn, &raw) != 0) return -1;
    return raw;
}

int pf_light_read(pf_light_t *l) {
    int raw;
    if (!l) return -1;
    if (l->fake) return l->raw;
    raw = read_sysfs(l);
    l->raw = raw;
    return raw;
}

static void push_sample(pf_light_t *l, int raw) {
    l->win[l->head] = raw;
    l->head = (l->head + 1) % PF_LIGHT_WIN;
    if (l->nwin < PF_LIGHT_WIN) l->nwin++;
}

static int median_win(const pf_light_t *l) {
    int tmp[PF_LIGHT_WIN];
    int i, j, n;
    n = l->nwin;
    if (n <= 0) return -1;
    if (n > PF_LIGHT_WIN) n = PF_LIGHT_WIN;
    for (i = 0; i < n; i++) {
        int idx = (l->head - n + i) % PF_LIGHT_WIN;
        if (idx < 0) idx += PF_LIGHT_WIN;
        tmp[i] = l->win[idx];
    }
    for (i = 1; i < n; i++) {
        int x = tmp[i];
        j = i;
        while (j > 0 && tmp[j - 1] > x) {
            tmp[j] = tmp[j - 1];
            j--;
        }
        tmp[j] = x;
    }
    return tmp[n / 2];
}

static void ema_push(pf_light_t *l, int med) {
    int target = med * 256;
    if (!l->have_ema) {
        l->ema_q = target;
        l->have_ema = 1;
        return;
    }
    l->ema_q += (target - l->ema_q) / 4;
}

int pf_light_sample(pf_light_t *l, int64_t now_ms) {
    int raw;
    int med;
    if (!l) return -1;
    if (l->last_ms >= 0 && now_ms >= l->last_ms &&
        now_ms - l->last_ms < PF_LIGHT_SAMPLE_MS)
        return pf_light_output(l);
    l->last_ms = now_ms;
    raw = pf_light_read(l);
    l->raw = raw;
    if (raw < 0 || raw > 63) {
        l->raw = -1;
        l->fail_run++;
        if (l->have_good && l->fail_run < PF_LIGHT_FAILS) return pf_light_output(l);
        publish_fallback(l);
        return l->published;
    }
    l->fail_run = 0;
    push_sample(l, raw);
    med = median_win(l);
    if (med < 0) {
        publish_fallback(l);
        return l->published;
    }
    ema_push(l, med);
    l->have_good = 1;
    publish_curve(l);
    return l->published;
}
