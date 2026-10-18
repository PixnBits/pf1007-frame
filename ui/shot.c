#include "shot.h"

#include "catalog.h"
#include "decoder.h"
#include "placeholders.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *g_ph[3][2];
static int g_ph_w[3][2], g_ph_h[3][2], g_ph_s[3][2];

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
