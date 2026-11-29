#include "shot.h"

#include "catalog.h"
#include "decoder.h"
#ifndef PF_SCREENSHOTS
#include "placeholders.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef PF_SCREENSHOTS
/* Fitted photo pixels, XRGB8888, one buffer per letter and orientation. */
static uint8_t *g_fit[3][2];
static int g_fit_w[3][2], g_fit_h[3][2], g_fit_s[3][2];
static int g_fit_ready;

/* Contain-fit sizes from placeholders/fit/README.md. [letter][portrait]. */
static const int k_fit_w[3][2] = {{1200, 800}, {1200, 800}, {533, 800}};
static const int k_fit_h[3][2] = {{800, 533}, {800, 533}, {800, 1200}};

static int fit_png_path(char *dst, size_t n, int which, int portrait) {
    char design[512];
    const char *env = getenv("DESIGN_DIR");
    const char *home;
    if (which < 0 || which > 2) return -1;
    if (env && env[0]) {
        snprintf(design, sizeof design, "%s", env);
    } else {
        home = getenv("HOME");
        if (!home || !home[0]) return -1;
        snprintf(design, sizeof design, "%s/pf1007/design/first-boot-v6.8-full", home);
    }
    snprintf(dst, n, "%s/placeholders/fit/photo-%c-%s.png", design, "ABC"[which],
             portrait ? "port" : "land");
    return 0;
}

static int read_u32_le(FILE *f, unsigned *out) {
    unsigned char b[4];
    if (fread(b, 1, 4, f) != 4) return -1;
    *out = (unsigned)b[0] | ((unsigned)b[1] << 8) | ((unsigned)b[2] << 16) |
           ((unsigned)b[3] << 24);
    return 0;
}

static int load_one_fit(int which, int portrait) {
    char png[640];
    char raw[80];
    FILE *pf;
    FILE *f;
    unsigned w = 0, h = 0;
    size_t nbytes, got;
    uint8_t *buf;
    int ew, eh;
    portrait = portrait ? 1 : 0;
    if (fit_png_path(png, sizeof png, which, portrait) != 0) return -1;
    pf = fopen(png, "rb");
    if (!pf) {
        fprintf(stderr, "pf1007-screens: missing placeholder PNG: %s\n", png);
        return -1;
    }
    fclose(pf);
    snprintf(raw, sizeof raw, "out/fit-photos/%c.%s.rgb", "ABC"[which],
             portrait ? "port" : "land");
    f = fopen(raw, "rb");
    if (!f) {
        fprintf(stderr, "pf1007-screens: missing placeholder PNG: %s\n", png);
        fprintf(stderr, "pf1007-screens: fitted pixels were not written to %s\n", raw);
        return -1;
    }
    ew = k_fit_w[which][portrait];
    eh = k_fit_h[which][portrait];
    if (read_u32_le(f, &w) != 0 || read_u32_le(f, &h) != 0) {
        fprintf(stderr, "pf1007-screens: bad fitted placeholder for %s\n", png);
        fclose(f);
        return -1;
    }
    if ((int)w != ew || (int)h != eh) {
        fprintf(stderr, "pf1007-screens: placeholder PNG %s is %ux%u, want %dx%d\n", png, w, h,
                ew, eh);
        fclose(f);
        return -1;
    }
    nbytes = (size_t)w * (size_t)h * 4u;
    buf = (uint8_t *)malloc(nbytes);
    if (!buf) {
        fclose(f);
        return -1;
    }
    got = fread(buf, 1, nbytes, f);
    fclose(f);
    if (got != nbytes) {
        fprintf(stderr, "pf1007-screens: short read of fitted placeholder %s\n", png);
        free(buf);
        return -1;
    }
    free(g_fit[which][portrait]);
    g_fit[which][portrait] = buf;
    g_fit_w[which][portrait] = (int)w;
    g_fit_h[which][portrait] = (int)h;
    g_fit_s[which][portrait] = (int)w * 4;
    return 0;
}

int pf_shot_prepare(void) {
    int which, portrait;
    if (g_fit_ready) return 0;
    for (which = 0; which < 3; which++) {
        for (portrait = 0; portrait < 2; portrait++) {
            if (load_one_fit(which, portrait) != 0) return -1;
        }
    }
    g_fit_ready = 1;
    return 0;
}

static int load_placeholder(int which, int portrait, pf_photo_frame_t *out) {
    portrait = portrait ? 1 : 0;
    if (!g_fit_ready || which < 0 || which > 2 || !out) return -1;
    out->px = g_fit[which][portrait];
    out->w = g_fit_w[which][portrait];
    out->h = g_fit_h[which][portrait];
    out->stride = g_fit_s[which][portrait];
    return out->px ? 0 : -1;
}
#else
static uint8_t *g_ph[3][2];
static int g_ph_w[3][2], g_ph_h[3][2], g_ph_s[3][2];

int pf_shot_prepare(void) { return 0; }

static int load_placeholder(int which, int portrait, pf_photo_frame_t *out) {
    const uint8_t *jpg;
    size_t n = 0;
    int max_w, max_h;
    portrait = portrait ? 1 : 0;
    if (which < 0 || which > 2 || !out) return -1;
    if (!g_ph[which][portrait]) {
        jpg = pf_placeholder_jpeg(which, portrait, &n);
        if (!jpg || n == 0) return -1;
        max_w = portrait ? 800 : 1280;
        max_h = portrait ? 1280 : 800;
        if (pf_jpeg_decode_xrgb_mem(jpg, n, max_w, max_h, &g_ph[which][portrait],
                                    &g_ph_w[which][portrait], &g_ph_h[which][portrait],
                                    &g_ph_s[which][portrait]) != 0)
            return -1;
    }
    out->px = g_ph[which][portrait];
    out->w = g_ph_w[which][portrait];
    out->h = g_ph_h[which][portrait];
    out->stride = g_ph_s[which][portrait];
    return out->px ? 0 : -1;
}
#endif

static char g_real_dir[512];
static pf_cat_photo_t *g_cat;
static int g_cat_n;
static int g_cat_ready;

typedef struct {
    int used;
    int index;
    int portrait;
    uint8_t *px;
    int w, h, stride;
} shot_cache_t;

static shot_cache_t g_cache[8];
static int g_cache_i;

static int load_real(int index, int portrait, pf_photo_frame_t *out) {
    const char *path;
    int i, max_w, max_h;
    portrait = portrait ? 1 : 0;
    if (!g_cat || g_cat_n < 1 || index < 0) return -1;
    index %= g_cat_n;
    for (i = 0; i < 8; i++) {
        if (g_cache[i].used && g_cache[i].index == index && g_cache[i].portrait == portrait &&
            g_cache[i].px) {
            out->px = g_cache[i].px;
            out->w = g_cache[i].w;
            out->h = g_cache[i].h;
            out->stride = g_cache[i].stride;
            return 0;
        }
    }
    path = portrait && g_cat[index].port[0] ? g_cat[index].port : g_cat[index].land;
    if (!path || !path[0]) return -1;
    max_w = portrait ? 800 : 1280;
    max_h = portrait ? 1280 : 800;
    i = g_cache_i % 8;
    g_cache_i++;
    free(g_cache[i].px);
    memset(&g_cache[i], 0, sizeof g_cache[i]);
    if (pf_jpeg_decode_xrgb(path, max_w, max_h, &g_cache[i].px, &g_cache[i].w, &g_cache[i].h,
                            &g_cache[i].stride) != 0)
        return -1;
    g_cache[i].used = 1;
    g_cache[i].index = index;
    g_cache[i].portrait = portrait;
    out->px = g_cache[i].px;
    out->w = g_cache[i].w;
    out->h = g_cache[i].h;
    out->stride = g_cache[i].stride;
    return 0;
}

static void ensure_catalog(void) {
    if (g_cat_ready || !g_real_dir[0]) return;
    g_cat_ready = 1;
    g_cat = (pf_cat_photo_t *)calloc(256, sizeof *g_cat);
    if (!g_cat) return;
    if (pf_catalog_load(g_real_dir, g_cat, 256, &g_cat_n) != 0) g_cat_n = 0;
}

static int shot_photo(const pf_el_t *el, int portrait, pf_photo_frame_t *out, void *ud) {
    int which;
    (void)ud;
    if (!el || !out || !el->placeholder) return -1;
    which = (int)el->placeholder - 1;
    if (g_real_dir[0]) {
        ensure_catalog();
        if (g_cat_n > 0 && load_real(which < 0 ? 0 : which, portrait, out) == 0) return 0;
    }
    return load_placeholder(which, portrait, out);
}

void pf_shot_use_dir(const char *dir) {
    int i;
    if (!dir || !dir[0]) return;
    if (strcmp(g_real_dir, dir) == 0) return;
    snprintf(g_real_dir, sizeof g_real_dir, "%s", dir);
    free(g_cat);
    g_cat = NULL;
    g_cat_n = 0;
    g_cat_ready = 0;
    for (i = 0; i < 8; i++) {
        free(g_cache[i].px);
        memset(&g_cache[i], 0, sizeof g_cache[i]);
    }
}

void pf_shot_opts(pf_render_opts_t *opt, int night) {
    if (!opt) return;
    memset(opt, 0, sizeof *opt);
    opt->night = night ? 1 : 0;
    opt->photo_for = shot_photo;
    opt->draw_touch = 0;
}

int pf_shot_hides(const pf_layout_t *L, const pf_el_t *el) {
    const char *id;
    const char *name;
    if (!L || !el) return 0;
    id = pf_str(L->id);
    name = pf_str(el->name);
    /* Up-to-date is the base. Busy, alert, the extra lines, Install, and the
       unselected option bars are other states of the same screen. */
    if (id && name && strcmp(id, "32-settings-about") == 0) {
        if (strcmp(name, "update.status[1]") == 0 || strcmp(name, "update.status[2]") == 0)
            return 1;
        if (strcmp(name, "update.status.busy") == 0 || strcmp(name, "update.status.icon") == 0)
            return 1;
        if (strncmp(name, "update.install", 14) == 0) return 1;
        if (strcmp(name, "update.mode[1].bar") == 0 || strcmp(name, "update.mode[2].bar") == 0)
            return 1;
        return 0;
    }
    if (L->portrait) return 0;
    if (!id || strcmp(id, "30-settings") != 0) return 0;
    if (!name || strncmp(name, "clockfmt", 8) != 0) return 0;
    return 1;
}
