#include "type.h"

#include "fonts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ARENA_N 65536
#define JOB_N 192
#define CP_N 512
/* Private-use slots filled from GSUB 'liga' by tools/kern_flatten.py.
   Literata publishes T+h. Source Sans publishes f+f and f+t. */
#define PF_CP_LIGA_TH 0xE000u
#define PF_CP_LIGA_FF 0xE001u
#define PF_CP_LIGA_FT 0xE002u

typedef struct {
    const lv_font_t *font;
    int x, y;
    uint32_t color;
    uint32_t miss;
    int off;
} pf_job_t;

typedef struct {
    int x1, y1, x2, y2;
    int any;
} pf_ink_t;

static void draw_job(lv_event_t *e);
static lv_obj_t *make_layer(lv_obj_t *scr, int x, int y, int w, int h, lv_event_cb_t cb, void *ud);

static char g_arena[ARENA_N];
static int g_arena_n;
static pf_job_t g_jobs[JOB_N];
static int g_job_n;

void pf_type_begin(void) {
    g_arena_n = 0;
    g_job_n = 0;
}

int pf_type_can_add(int jobs, int bytes) {
    if (jobs < 0 || bytes < 0) return 0;
    if (jobs > JOB_N || bytes > ARENA_N) return 0;
    if (g_job_n > JOB_N - jobs) return 0;
    if (g_arena_n > ARENA_N - bytes) return 0;
    return 1;
}

static uint32_t utf8_next(const char **ps) {
    const unsigned char *p = (const unsigned char *)*ps;
    uint32_t cp;
    if (!p || !p[0]) return 0;
    if (p[0] < 0x80) {
        *ps = (const char *)(p + 1);
        return p[0];
    }
    if ((p[0] & 0xE0) == 0xC0 && p[1]) {
        cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        *ps = (const char *)(p + 2);
        return cp;
    }
    if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
        cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        *ps = (const char *)(p + 3);
        return cp;
    }
    *ps = (const char *)(p + 1);
    return p[0];
}

static int fmt_font(const lv_font_t *font) {
    return font && font->dsc && font->get_glyph_dsc == lv_font_get_glyph_dsc_fmt_txt;
}

static uint32_t gid_of(const lv_font_t *font, uint32_t cp) {
    lv_font_glyph_dsc_t gd;
    if (!cp || !lv_font_get_glyph_dsc(font, &gd, cp, 0)) return 0;
    return gd.gid.index;
}

static int8_t kern_value(const lv_font_t *font, uint32_t left, uint32_t right) {
    const lv_font_fmt_txt_dsc_t *fd;
    if (!left || !right || !fmt_font(font)) return 0;
    fd = (const lv_font_fmt_txt_dsc_t *)font->dsc;
    if (!fd->kern_dsc) return 0;
    if (fd->kern_classes) {
        const lv_font_fmt_txt_kern_classes_t *kc = fd->kern_dsc;
        uint8_t lc = kc->left_class_mapping[left];
        uint8_t rc = kc->right_class_mapping[right];
        if (!lc || !rc) return 0;
        if (lc > kc->left_class_cnt || rc > kc->right_class_cnt) return 0;
        return kc->class_pair_values[(lc - 1) * kc->right_class_cnt + (rc - 1)];
    }
    {
        const lv_font_fmt_txt_kern_pair_t *kp = fd->kern_dsc;
        uint32_t i;
        if (kp->glyph_ids_size == 0) {
            const uint8_t *ids = kp->glyph_ids;
            for (i = 0; i < kp->pair_cnt; i++) {
                if (ids[i * 2] == left && ids[i * 2 + 1] == right) return kp->values[i];
            }
        } else if (kp->glyph_ids_size == 1) {
            const uint16_t *ids = kp->glyph_ids;
            for (i = 0; i < kp->pair_cnt; i++) {
                if (ids[i * 2] == left && ids[i * 2 + 1] == right) return kp->values[i];
            }
        }
    }
    return 0;
}

int32_t pf_type_adv_q4(const lv_font_t *font, uint32_t cp, uint32_t next) {
    const lv_font_fmt_txt_dsc_t *fd;
    uint32_t gid, gid_n, use;
    int32_t adv, kv;
    if (!font || !cp) return 0;
    use = cp;
    gid = gid_of(font, cp);
    if (!gid) {
        use = '?';
        gid = gid_of(font, '?');
        if (!gid) return 0;
    }
    if (!fmt_font(font)) {
        lv_font_glyph_dsc_t gd;
        if (!lv_font_get_glyph_dsc(font, &gd, use, 0)) return 0;
        return (int32_t)gd.adv_w << 4;
    }
    fd = (const lv_font_fmt_txt_dsc_t *)font->dsc;
    adv = (int32_t)fd->glyph_dsc[gid].adv_w;
    gid_n = gid_of(font, next);
    if (!gid_n && next) gid_n = gid_of(font, '?');
    kv = ((int32_t)kern_value(font, gid, gid_n) * (int32_t)fd->kern_scale) >> 4;
    adv += kv;
    if (adv < 0) adv = 0;
    return adv;
}

static void ink_add(pf_ink_t *b, int x1, int y1, int x2, int y2) {
    if (!b || x2 < x1 || y2 < y1) return;
    if (!b->any) {
        b->x1 = x1;
        b->y1 = y1;
        b->x2 = x2;
        b->y2 = y2;
        b->any = 1;
        return;
    }
    if (x1 < b->x1) b->x1 = x1;
    if (y1 < b->y1) b->y1 = y1;
    if (x2 > b->x2) b->x2 = x2;
    if (y2 > b->y2) b->y2 = y2;
}

/* Same bitmap box lv_draw_character uses, so the object clip does not shave ink. */
static void ink_glyph(pf_ink_t *ink, const lv_font_t *font, uint32_t cp,
                      int x, int y, int32_t pen) {
    lv_font_glyph_dsc_t gd;
    int px, x1, y1;
    if (!ink || !lv_font_get_glyph_dsc(font, &gd, cp, 0)) return;
    if (!gd.box_w || !gd.box_h) return;
    px = x + (int)((pen + 8) >> 4);
    x1 = px + (int)gd.ofs_x;
    y1 = y + (int)font->line_height - (int)font->base_line - (int)gd.box_h - (int)gd.ofs_y;
    ink_add(ink, x1, y1, x1 + (int)gd.box_w - 1, y1 + (int)gd.box_h - 1);
}

/* Two source characters become one liga glyph when that PUA slot is in the
   font. The caller then kerns the ligature, not the first component. */
static int liga_take(const lv_font_t *font, uint32_t cp, uint32_t next, uint32_t *out) {
    if (cp == 'T' && next == 'h' && gid_of(font, PF_CP_LIGA_TH)) {
        *out = PF_CP_LIGA_TH;
        return 2;
    }
    if (cp == 'f' && next == 'f' && gid_of(font, PF_CP_LIGA_FF)) {
        *out = PF_CP_LIGA_FF;
        return 2;
    }
    if (cp == 'f' && next == 't' && gid_of(font, PF_CP_LIGA_FT)) {
        *out = PF_CP_LIGA_FT;
        return 2;
    }
    *out = cp;
    return 1;
}

static int32_t walk(const lv_font_t *font, const char *text, int draw,
                    int x, int y, uint32_t color, uint32_t miss,
                    lv_layer_t *layer, pf_ink_t *ink) {
    uint32_t raw[CP_N];
    uint32_t draw_cp[CP_N];
    uint32_t draw_col[CP_N];
    int n = 0;
    int cn = 0;
    int i;
    int32_t pen = 0;
    const char *p;
    if (!font || !text) return 0;
    p = text;
    while (*p && n < CP_N) {
        uint32_t cp = utf8_next(&p);
        if (!cp) break;
        raw[n++] = cp;
    }
    /* Resolve ligatures before measuring, so the glyph before a ligature
       kerns against the ligature and the ligature kerns against what follows. */
    i = 0;
    while (i < n && cn < CP_N) {
        uint32_t cp = raw[i];
        uint32_t next = (i + 1 < n) ? raw[i + 1] : 0;
        uint32_t out;
        int take = liga_take(font, cp, next, &out);
        int missing = gid_of(font, out) == 0;
        draw_cp[cn] = missing ? (uint32_t)'?' : out;
        draw_col[cn] = missing ? miss : color;
        cn++;
        i += take;
    }
    for (i = 0; i < cn; i++) {
        uint32_t next = (i + 1 < cn) ? draw_cp[i + 1] : 0;
        uint32_t cp = draw_cp[i];
        int32_t adv = pf_type_adv_q4(font, cp, next);
        lv_point_t pt;
        if (gid_of(font, cp)) {
            if (draw && layer) {
                /* lv_draw_letter subtracts a rotation pivot (ascent, half advance)
                   even at angle 0. The label path does not. */
                lv_draw_label_dsc_t dsc;
                lv_draw_label_dsc_init(&dsc);
                dsc.font = font;
                dsc.color = lv_color_hex(draw_col[i]);
                dsc.opa = LV_OPA_COVER;
                pt.x = x + ((pen + 8) >> 4);
                pt.y = y;
                lv_draw_character(layer, &dsc, &pt, cp);
            }
            if (ink) ink_glyph(ink, font, cp, x, y, pen);
        }
        pen += adv;
    }
    return pen;
}

int32_t pf_type_width_q4(const lv_font_t *font, const char *text) {
    return walk(font, text, 0, 0, 0, 0, 0, NULL, NULL);
}

int pf_type_width_px(const lv_font_t *font, const char *text) {
    int32_t q = pf_type_width_q4(font, text);
    return (int)((q + 8) >> 4);
}

void pf_type_metrics(const lv_font_t *font, const char *text, pf_type_metrics_t *out) {
    pf_ink_t ink;
    int asc;
    int32_t q;
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!font || !text || !text[0]) return;
    /* y = -(line_height - base_line) puts the bitmap box on the baseline:
       top = -(box_h + ofs_y), exclusive bottom = -ofs_y. */
    asc = (int)font->line_height - (int)font->base_line;
    memset(&ink, 0, sizeof ink);
    q = walk(font, text, 0, 0, -asc, 0, 0, NULL, &ink);
    out->valid = 1;
    out->advance = (int)((q + 8) >> 4);
    if (!ink.any) {
        out->right = out->advance;
        return;
    }
    out->top = ink.y1;
    out->bottom = ink.y2 + 1;
    out->right = ink.x2 + 1;
}

/* -1 and no write when the arena or the job table cannot take this string.
   n stays size_t so a long string cannot wrap an int add. */
static int stash(const char *text) {
    int off;
    size_t n;
    if (!text) text = "";
    n = strlen(text) + 1;
    if (g_job_n < 0 || g_job_n >= JOB_N) return -1;
    if (g_arena_n < 0 || (size_t)g_arena_n > (size_t)ARENA_N) return -1;
    if (n > (size_t)ARENA_N - (size_t)g_arena_n) return -1;
    off = g_arena_n;
    memcpy(g_arena + off, text, n);
    g_arena_n += (int)n;
    return off;
}

static int queue(const lv_font_t *font, const char *text, int x, int y,
                 uint32_t color, uint32_t miss) {
    int off;
    pf_job_t *j;
    if (g_job_n < 0 || g_job_n >= JOB_N) return -1;
    off = stash(text);
    if (off < 0) return -1;
    j = &g_jobs[g_job_n];
    j->font = font;
    j->x = x;
    j->y = y;
    j->color = color;
    j->miss = miss;
    j->off = off;
    return g_job_n++;
}

lv_obj_t *pf_type_add(lv_obj_t *scr, const lv_font_t *font, const char *text,
                      int x, int y, uint32_t color, uint32_t miss_color) {
    pf_ink_t ink;
    int idx, w, h;
    if (!text || !text[0] || !font || !scr) return NULL;
    memset(&ink, 0, sizeof ink);
    walk(font, text, 0, x, y, color, miss_color, NULL, &ink);
    if (!ink.any) return NULL;
    /* One pixel of slack so the clip edge does not drop a bitmap row. */
    ink.x1 -= 1;
    ink.y1 -= 1;
    ink.x2 += 1;
    ink.y2 += 1;
    idx = queue(font, text, x, y, color, miss_color);
    if (idx < 0) return NULL;
    w = ink.x2 - ink.x1 + 1;
    h = ink.y2 - ink.y1 + 1;
    return make_layer(scr, ink.x1, ink.y1, w, h, draw_job, (void *)(intptr_t)idx);
}

static void draw_job(lv_event_t *e) {
    intptr_t idx = (intptr_t)lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    pf_job_t *j;
    if (!layer || idx < 0 || idx >= g_job_n) return;
    j = &g_jobs[idx];
    walk(j->font, g_arena + j->off, 1, j->x, j->y, j->color, j->miss, layer, NULL);
}

static lv_obj_t *make_layer(lv_obj_t *scr, int x, int y, int w, int h, lv_event_cb_t cb, void *ud) {
    lv_obj_t *o;
    if (!scr || w < 1 || h < 1) return NULL;
    o = lv_obj_create(scr);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_add_event_cb(o, cb, LV_EVENT_DRAW_MAIN, ud);
    return o;
}

void pf_type_add_clip(lv_obj_t *scr, const lv_font_t *font, const char *text,
                      int x, int y, uint32_t color, uint32_t miss_color,
                      int cx, int cy, int cw, int ch) {
    int idx;
    if (!text || !text[0] || !font) return;
    idx = queue(font, text, x, y, color, miss_color);
    if (idx < 0) return;
    make_layer(scr, cx, cy, cw, ch, draw_job, (void *)(intptr_t)idx);
}

void pf_type_flush(lv_obj_t *scr) {
    /* Each line already has its object. Kept so callers stay in paint order. */
    (void)scr;
}

#ifdef PF_TEST
int pf_type_has(const char *needle) {
    int i;
    if (!needle || !needle[0] || g_job_n < 1) return 0;
    for (i = 0; i < g_job_n && i < JOB_N; i++) {
        int off = g_jobs[i].off;
        if (off < 0 || off >= g_arena_n || off >= ARENA_N) continue;
        if (strstr(g_arena + off, needle)) return 1;
    }
    return 0;
}

int pf_type_visit(int (*cb)(const char *text, int x1, int y1, int x2, int y2, void *ud),
                  void *ud) {
    int i, n = 0;
    if (g_job_n < 1) return 0;
    for (i = 0; i < g_job_n && i < JOB_N; i++) {
        pf_ink_t ink;
        const char *text;
        int off = g_jobs[i].off;
        if (off < 0 || off >= g_arena_n || off >= ARENA_N) continue;
        text = g_arena + off;
        if (!text[0] || !g_jobs[i].font) continue;
        memset(&ink, 0, sizeof ink);
        walk(g_jobs[i].font, text, 0, g_jobs[i].x, g_jobs[i].y,
             g_jobs[i].color, g_jobs[i].miss, NULL, &ink);
        if (!ink.any) continue;
        ink.x1 -= 1;
        ink.y1 -= 1;
        ink.x2 += 1;
        ink.y2 += 1;
        n++;
        if (cb && cb(text, ink.x1, ink.y1, ink.x2, ink.y2, ud)) return -1;
    }
    return n;
}

int pf_type_bounds_test(void) {
    char exact[CP_N + 1];
    char longer[CP_N + 65];
    char *big;
    char *over;
    const lv_font_t *font = &pf_font_code;
    int32_t w_full, w_over, w_short;
    int arena, jobs, i, fails = 0;

    memset(exact, 'A', CP_N);
    exact[CP_N] = 0;
    memset(longer, 'A', sizeof longer - 1);
    longer[sizeof longer - 1] = 0;
    w_full = pf_type_width_q4(font, exact);
    w_over = pf_type_width_q4(font, longer);
    exact[CP_N - 1] = 0;
    w_short = pf_type_width_q4(font, exact);
    if (!(w_full > 0 && w_full > w_short && w_over == w_full)) {
        fprintf(stderr, "type: codepoint clamp full %d short %d over %d\n",
                (int)w_full, (int)w_short, (int)w_over);
        fails++;
    }

    pf_type_begin();
    big = (char *)malloc((size_t)ARENA_N);
    if (!big) {
        fprintf(stderr, "type: bounds arena alloc\n");
        return 1;
    }
    memset(big, 'B', (size_t)ARENA_N - 1);
    big[ARENA_N - 1] = 0;
    if (queue(font, big, 0, 0, 0, 0) < 0 || g_arena_n != ARENA_N || g_job_n != 1) {
        fprintf(stderr, "type: arena fill arena %d jobs %d\n", g_arena_n, g_job_n);
        fails++;
    }
    arena = g_arena_n;
    jobs = g_job_n;
    if (queue(font, "Z", 0, 0, 0, 0) >= 0 || g_arena_n != arena || g_job_n != jobs) {
        fprintf(stderr, "type: arena overflow wrote arena %d jobs %d\n", g_arena_n, g_job_n);
        fails++;
    }
    free(big);

    pf_type_begin();
    over = (char *)malloc((size_t)ARENA_N + 8);
    if (!over) {
        fprintf(stderr, "type: bounds oversize alloc\n");
        pf_type_begin();
        return 1;
    }
    memset(over, 'C', (size_t)ARENA_N + 7);
    over[ARENA_N + 7] = 0;
    if (queue(font, over, 0, 0, 0, 0) >= 0 || g_arena_n != 0 || g_job_n != 0) {
        fprintf(stderr, "type: oversize string wrote arena %d jobs %d\n", g_arena_n, g_job_n);
        fails++;
    }
    free(over);

    pf_type_begin();
    for (i = 0; i < JOB_N; i++) {
        if (queue(font, "j", 0, 0, 0, 0) < 0) fails++;
    }
    if (g_job_n != JOB_N) {
        fprintf(stderr, "type: job fill %d\n", g_job_n);
        fails++;
    }
    arena = g_arena_n;
    if (queue(font, "j", 0, 0, 0, 0) >= 0 || g_job_n != JOB_N || g_arena_n != arena) {
        fprintf(stderr, "type: job overflow wrote arena %d jobs %d\n", g_arena_n, g_job_n);
        fails++;
    }

    pf_type_begin();
    if (fails) fprintf(stderr, "type bounds %d failures\n", fails);
    else printf("type bounds ok\n");
    return fails ? 1 : 0;
}
#endif

/* |width - HarfBuzz| <= 0.25 px. hb64 is the VF advance sum in 1/64 px. */
static int near_hb(const char *what, int32_t q, int hb64) {
    int d = (int)q * 4 - hb64;
    if (d < 0) d = -d;
    if (d > 16) {
        fprintf(stderr, "type: %s q4 %d (%d/64 px) vs harfbuzz %d/64\n",
                what, (int)q, (int)q * 4, hb64);
        return 1;
    }
    return 0;
}

static int no_kern(const char *what, const lv_font_t *font) {
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)font->dsc;
    if (fd && fd->kern_dsc) {
        fprintf(stderr, "type: %s font has a kern table\n", what);
        return 1;
    }
    return 0;
}

int pf_type_self_test(void) {
    const lv_font_fmt_txt_dsc_t *body;
    int32_t q_av, q_a, pen, per, adv;
    int once, i, fails = 0;
    const char *long_s =
        "Photo sources and their downloaded photos are kept on this frame always.";
    const char *p;
    lv_font_glyph_dsc_t gd;

    body = (const lv_font_fmt_txt_dsc_t *)pf_font_body.dsc;
    if (!body || !body->kern_dsc || body->kern_scale == 0) {
        fprintf(stderr, "type: body font has no kerning\n");
        fails++;
    }
    if (!lv_font_get_glyph_dsc(&pf_font_room, &gd, '?', 0)) {
        fprintf(stderr, "type: room font has no '?'\n");
        fails++;
    }
    if (!lv_font_get_glyph_dsc(&pf_font_room_2, &gd, '?', 0)) {
        fprintf(stderr, "type: room-2 font has no '?'\n");
        fails++;
    }
    if (lv_font_get_glyph_dsc(&pf_font_room, &gd, 0x00E9, 0)) {
        fprintf(stderr, "type: room font unexpectedly has U+00E9\n");
        fails++;
    }
    q_a = pf_type_adv_q4(&pf_font_title, 'A', 0);
    q_av = pf_type_adv_q4(&pf_font_title, 'A', 'V');
    if (!(q_av < q_a)) {
        fprintf(stderr, "type: title AV kern %d vs %d\n", (int)q_av, (int)q_a);
        fails++;
    }
    if (!(pf_type_width_px(&pf_font_title, "AV") <
          pf_type_width_px(&pf_font_title, "A") + pf_type_width_px(&pf_font_title, "V"))) {
        fprintf(stderr, "type: title AV width\n");
        fails++;
    }
    if (!(pf_type_width_px(&pf_font_room, "Pa") <
          pf_type_width_px(&pf_font_room, "P") + pf_type_width_px(&pf_font_room, "a"))) {
        fprintf(stderr, "type: room Pa width\n");
        fails++;
    }
    if (!(pf_type_width_px(&pf_font_room, "Ta") <
          pf_type_width_px(&pf_font_room, "T") + pf_type_width_px(&pf_font_room, "a"))) {
        fprintf(stderr, "type: room Ta width\n");
        fails++;
    }
    pen = 0;
    per = 0;
    p = long_s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        uint32_t next = 0;
        if (*p) {
            const char *q = p;
            next = utf8_next(&q);
        }
        adv = pf_type_adv_q4(&pf_font_body, cp, next);
        per += (adv + 8) >> 4;
        pen += adv;
    }
    once = (int)((pen + 8) >> 4);
    if (once != pf_type_width_px(&pf_font_body, long_s)) {
        fprintf(stderr, "type: one-round width %d vs %d\n", once, pf_type_width_px(&pf_font_body, long_s));
        fails++;
    }
    if (once == (int)per) {
        fprintf(stderr, "type: 60-char body still rounds each advance (%d)\n", once);
        fails++;
    }
    {
        /* HarfBuzz on the Literata VF, opsz 33 wght 400, at 44 px: 75.781 px. */
        int the = pf_type_width_px(&pf_font_title_s, "The");
        int parts = pf_type_width_px(&pf_font_title_s, "T") +
                    pf_type_width_px(&pf_font_title_s, "h") +
                    pf_type_width_px(&pf_font_title_s, "e");
        if (the < 75 || the > 77) {
            fprintf(stderr, "type: title-s The liga width %d\n", the);
            fails++;
        }
        fails += near_hb("title-s The", pf_type_width_q4(&pf_font_title_s, "The"), 4850);
        if (!(the < parts - 4)) {
            fprintf(stderr, "type: title-s The %d is not the ligature (parts %d)\n", the, parts);
            fails++;
        }
        if (!lv_font_get_glyph_dsc(&pf_font_title_s, &gd, PF_CP_LIGA_TH, 0) ||
            !lv_font_get_glyph_dsc(&pf_font_title, &gd, PF_CP_LIGA_TH, 0) ||
            !lv_font_get_glyph_dsc(&pf_font_display, &gd, PF_CP_LIGA_TH, 0)) {
            fprintf(stderr, "type: Literata cut is missing U+E000\n");
            fails++;
        }
        if (lv_font_get_glyph_dsc(&pf_font_body, &gd, PF_CP_LIGA_TH, 0)) {
            fprintf(stderr, "type: body font has a Th ligature\n");
            fails++;
        }
        if (lv_font_get_glyph_dsc(&pf_font_title, &gd, PF_CP_LIGA_FF, 0) ||
            lv_font_get_glyph_dsc(&pf_font_title, &gd, PF_CP_LIGA_FT, 0)) {
            fprintf(stderr, "type: Literata title has a Source Sans ligature\n");
            fails++;
        }
        if (!lv_font_get_glyph_dsc(&pf_font_body, &gd, PF_CP_LIGA_FF, 0) ||
            !lv_font_get_glyph_dsc(&pf_font_body, &gd, PF_CP_LIGA_FT, 0) ||
            !lv_font_get_glyph_dsc(&pf_font_meta, &gd, PF_CP_LIGA_FT, 0) ||
            !lv_font_get_glyph_dsc(&pf_font_label, &gd, PF_CP_LIGA_FF, 0) ||
            !lv_font_get_glyph_dsc(&pf_font_action, &gd, PF_CP_LIGA_FF, 0)) {
            fprintf(stderr, "type: Source Sans cut is missing f_f or f_t\n");
            fails++;
        }
        /* HarfBuzz on SourceSans3 VF. after is f_t, Shuffle is f_f. */
        fails += near_hb("meta after", pf_type_width_q4(&pf_font_meta, "after"), 3948);
        fails += near_hb("body after", pf_type_width_q4(&pf_font_body, "after"), 4194);
        fails += near_hb("label Shuffle", pf_type_width_q4(&pf_font_label, "Shuffle"), 6916);
        fails += near_hb("meta off-again",
                         pf_type_width_q4(&pf_font_meta,
                                          "It turns off again 5 minutes after the last touch."),
                         39660);
        /* fi and fl are not ligatures. ffi is f_f plus i, which is what this
           font's liga table does (it has no f_f_i). */
        if (pf_type_width_q4(&pf_font_body, "fi") !=
            pf_type_adv_q4(&pf_font_body, 'f', 'i') + pf_type_adv_q4(&pf_font_body, 'i', 0)) {
            fprintf(stderr, "type: body fi was ligated\n");
            fails++;
        }
        if (pf_type_width_q4(&pf_font_body, "fl") !=
            pf_type_adv_q4(&pf_font_body, 'f', 'l') + pf_type_adv_q4(&pf_font_body, 'l', 0)) {
            fprintf(stderr, "type: body fl was ligated\n");
            fails++;
        }
        if (pf_type_width_q4(&pf_font_body, "ffi") !=
            pf_type_adv_q4(&pf_font_body, PF_CP_LIGA_FF, 'i') +
                pf_type_adv_q4(&pf_font_body, 'i', 0)) {
            fprintf(stderr, "type: body ffi is not f_f + i\n");
            fails++;
        }
        fails += no_kern("code", &pf_font_code);
        fails += no_kern("code_l", &pf_font_code_l);
        fails += no_kern("preview", &pf_font_preview);
    }
#ifdef PF_TEST
    if (pf_type_bounds_test() != 0) fails++;
#endif
    (void)i;
    if (fails) fprintf(stderr, "type self-test %d failures\n", fails);
    else printf("type ok\n");
    return fails ? 1 : 0;
}
