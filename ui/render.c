#include "render.h"

#include "shot.h"
#include "fonts.h"
#include "icons_gen.h"
#include "room_chip.h"
#include "specbits.h"
#include "standin.h"
#include "type.h"

#include "theme.h"
#include "prescale.h"
#include "trace.h"

#include "src/misc/cache/instance/lv_image_cache.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The caller passes opts on the stack. Event callbacks run later, from
   lv_indev_read, so the struct itself has to outlive pf_render_layout.
   Function pointers inside it already point at static functions. */
static pf_render_opts_t g_opt_store;
static const pf_render_opts_t *g_opt;
static const pf_layout_t *g_layout;
static lv_image_dsc_t g_photo_dsc[4];
static int g_photo_n;
static lv_obj_t *g_photo_img;
static int g_photo_w, g_photo_h;
static int g_panel_copy;
static int g_live_caret_x = -1;
static uint8_t *g_standin_px[2];
static lv_image_dsc_t g_standin_dsc[2];
static lv_obj_t *g_hold_clip;
static int g_hold_track_w;
static int g_hold_fill_px;
/* Last pf_render_layout. Cleared at the start of every layout, then set
   only when draw_hold_panel paints a live hold. */
static int g_hold_geom_on;
static int g_hold_gx, g_hold_gy, g_hold_tx, g_hold_ty, g_hold_tw, g_hold_th;
static lv_obj_t *g_btn_clip;
static int g_btn_track_w;
static int g_btn_fill_px;
static lv_obj_t *g_dot_ov[8];
static int g_dot_sz[8];
static int g_dot_n;
static int g_dot_frame;
static lv_timer_t *g_dot_timer;
static lv_obj_t *g_pause_img;
static lv_area_t g_pause_area;
static int g_pause_side;
static int g_pause_level;
/* Room chips (20c, 20p, 20s, 20w, 20x). The halo is the layout panel plus
   this ring. Save-under and the partial flush use that rect, not a tuned size. */
#define PF_ROOM_RING 8
static lv_obj_t *g_chip_obj[16];
static int g_chip_n;
static lv_area_t g_chip_area;
static int g_room_base;

/* In-place updates. Slots are filled by pf_render_layout and cleared when
   that tree, or the type arena, is no longer the live screen. */
#define PF_SLOT_N 192
#define PF_TEXT_CAP 224
#define PF_INV_N 48
typedef struct {
    int kind; /* 0 nothing, 1 draw, 2 ellipsis, 3 too long to track */
    const lv_font_t *font;
    const char *s;
    const pf_el_t *ul;
    int x, y, asc;
    uint32_t rgb, miss;
    int len;
    char buf[PF_TEXT_CAP];
} pf_text_id;
static lv_obj_t *g_slot_obj[PF_SLOT_N];
static char g_slot_str[PF_SLOT_N][PF_TEXT_CAP];
static const lv_font_t *g_slot_font[PF_SLOT_N];
static int g_slot_x[PF_SLOT_N];
static int g_slot_y[PF_SLOT_N];
static uint32_t g_slot_rgb[PF_SLOT_N];
static uint32_t g_slot_miss[PF_SLOT_N];
static lv_obj_t *g_bar_obj[PF_SLOT_N];
static uint8_t g_bar_on[PF_SLOT_N];
static lv_obj_t *g_synth_obj[PF_SLOT_N];
static lv_obj_t *g_caret_obj;
static int g_caret_x;
static int g_caret_n;
static lv_obj_t *g_prev_bg;
static lv_obj_t *g_prev_tx;
static char g_prev_str[64];
static int g_prev_x, g_prev_y, g_prev_w, g_prev_h;
static int g_track_i = -1;
#ifdef PF_TEST
/* Box y last used for the Colors label and its second line.
   -1 when the last full layout did not draw that element.
   An in-place patch updates a drawn element and leaves the other. */
static int g_theme_label_y = -1;
static int g_theme_value_y = -1;
#endif
static int g_text_complex;
static int g_patch_ok;
static lv_obj_t *g_patch_scr;
static uint64_t g_struct_sig;
static void patch_reset(void);
static uint64_t struct_sig(const pf_layout_t *L, const pf_render_opts_t *opt);
static int el_hidden(const pf_el_t *e);

static void note_clear(int idx) {
    if (idx < 0 || idx >= PF_SLOT_N) return;
    g_slot_obj[idx] = NULL;
    g_slot_font[idx] = NULL;
    g_slot_x[idx] = 0;
    g_slot_y[idx] = 0;
    g_slot_rgb[idx] = 0;
    g_slot_miss[idx] = 0;
    g_slot_str[idx][0] = 0;
}

static void note_text(int idx, lv_obj_t *obj, const pf_text_id *id) {
    if (idx < 0 || idx >= PF_SLOT_N || !id || id->kind != 1 || !obj || !id->s) {
        note_clear(idx);
        return;
    }
    if (id->len < 0 || id->len >= PF_TEXT_CAP) {
        g_text_complex = 1;
        note_clear(idx);
        return;
    }
    g_slot_obj[idx] = obj;
    g_slot_font[idx] = id->font;
    g_slot_x[idx] = id->x;
    g_slot_y[idx] = id->y;
    g_slot_rgb[idx] = id->rgb;
    g_slot_miss[idx] = id->miss;
    memcpy(g_slot_str[idx], id->s, (size_t)id->len + 1);
}

static int name_is(const pf_el_t *e, const char *want) {
    const char *s = pf_str(e->name);
    return s && want && strcmp(s, want) == 0;
}

static int name_ends(const pf_el_t *e, const char *suf) {
    const char *s = pf_str(e->name);
    size_t n, m;
    if (!s || !suf) return 0;
    n = strlen(s);
    m = strlen(suf);
    return n >= m && strcmp(s + n - m, suf) == 0;
}

static lv_obj_t *make_rect(lv_obj_t *parent, int x, int y, int w, int h,
                           uint32_t bg, int bg_opa, int radius,
                           uint32_t border, int border_w) {
    lv_obj_t *o;
    if (w < 1 || h < 1) return NULL;
    o = lv_obj_create(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, (lv_opa_t)bg_opa, 0);
    lv_obj_set_style_border_width(o, border_w, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(border), 0);
    lv_obj_set_style_border_opa(o, border_w ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_outline_width(o, 0, 0);
    return o;
}

static lv_obj_t *draw_fill(lv_obj_t *parent, int x, int y, int w, int h,
                           int permille, uint32_t track, uint32_t fill, int radius) {
    lv_obj_t *outer;
    lv_obj_t *clip;
    int fw;
    outer = make_rect(parent, x, y, w, h, track, LV_OPA_COVER, radius, 0, 0);
    if (!outer) return NULL;
    lv_obj_set_style_clip_corner(outer, true, 0);
    if (permille <= 0) return NULL;
    fw = (w * permille + 500) / 1000;
    if (fw < 1) fw = 1;
    if (fw > w) fw = w;
    clip = make_rect(outer, 0, 0, fw, h, track, LV_OPA_TRANSP, 0, 0, 0);
    if (!clip) return NULL;
    make_rect(clip, 0, 0, w, h, fill, LV_OPA_COVER, radius, 0, 0);
    return clip;
}

static uint32_t col_or(int id, int fallback) {
    if (id < 0 || id > 16) return pf_theme_color(fallback);
    return pf_theme_color(id);
}

static int pressed_key(const pf_layout_t *L) {
    int i;
    int cx = 0;
    int have = 0;
    int best = -1;
    int best_y = -32768;
    if (g_opt && g_opt->live_keys) return -1;
    for (i = 0; i < L->n; i++) {
        if (L->els[i].kind != PF_EL_KEY_PREVIEW) continue;
        cx = L->els[i].x + L->els[i].w / 2;
        have = 1;
        break;
    }
    if (!have) return -1;
    for (i = 0; i < L->n; i++) {
        const pf_el_t *e = &L->els[i];
        int kcx;
        int d;
        if (e->kind != PF_EL_KEY) continue;
        kcx = e->x + e->w / 2;
        d = kcx - cx;
        if (d < 0) d = -d;
        if (d <= 8 && e->y >= best_y) {
            best_y = e->y;
            best = i;
        }
    }
    return best;
}

static const pf_el_t *find_name(const char *name) {
    int i;
    if (!g_layout || !name) return NULL;
    for (i = 0; i < g_layout->n; i++) {
        if (name_is(&g_layout->els[i], name)) return &g_layout->els[i];
    }
    return NULL;
}

static const char *review_text(const pf_el_t *e, const char *s) {
    static char buf[2];
    const char *nm;
    if (!g_opt || !g_opt->review_case || !s || !s[0] || s[1]) return s;
    if (s[0] < 'a' || s[0] > 'z') return s;
    nm = pf_str(e->name);
    if (!nm || strncmp(nm, "key.", 4) != 0 || !strstr(nm, ".label")) return s;
    buf[0] = (char)(s[0] - 'a' + 'A');
    buf[1] = 0;
    return buf;
}

/* Geometry shared with the in-place patch. Kind 2 is the field ellipsis,
   which creates objects draw_text does not track. */
/* Landscape Colors is stored on the two-line row. Day and Night hide
   theme.value, and the label drops 18 px onto the single-line row
   (33: 402 -> 420, 08: 594 -> 612). Portrait keeps the layout y. */
static int theme_label_nudge(const pf_el_t *e) {
    const pf_el_t *value;
    if (!e || !g_layout || g_layout->portrait) return 0;
    if (!name_is(e, "theme.label")) return 0;
    value = find_name("theme.value");
    if (!value || !el_hidden(value)) return 0;
    return 18;
}

static int plan_ink(const pf_el_t *e, const char *s, pf_text_id *id) {
    const lv_font_t *font;
    int wpx, x, asc, color;
    pf_type_metrics_t met;
    memset(id, 0, sizeof *id);
    if (!e || !s || !s[0]) return 0;
    s = review_text(e, s);
    font = pf_font_for_style(e->style);
    if (!font || !s || !s[0]) return 0;
    wpx = pf_type_width_px(font, s);
    asc = (int)font->line_height - (int)font->base_line;
    if (e->anchor == PF_ANCHOR_MS) x = e->at_x - wpx / 2;
    else if (e->anchor == PF_ANCHOR_RS) x = e->at_x - wpx;
    else if (e->anchor == PF_ANCHOR_LS) x = e->at_x;
    else x = e->x;
    id->font = font;
    id->asc = asc;
    id->s = s;
    if (name_is(e, "field.value") && g_opt && g_opt->caret_live) {
        const pf_el_t *ul = find_name("field.underline");
        int tx = x, cx = x + wpx + 2, ell = 0;
        if (ul) pf_caret_place(x, wpx, ul->x, ul->w, &tx, &cx, &ell);
        else pf_caret_place(x, wpx, x, 0, &tx, &cx, &ell);
        x = tx;
        g_live_caret_x = cx;
        id->ul = ul;
        if (ell && ul) {
            id->kind = 2;
            id->x = x;
            return 2;
        }
    }
    memset(&met, 0, sizeof met);
    pf_type_metrics(font, s, &met);
    /* No bitmap: pf_type_add would return NULL and paint nothing. */
    if (!met.valid || (met.top == 0 && met.bottom == 0)) return 0;
    id->x = x;
    {
        int nudge = theme_label_nudge(e);
        id->y = (e->anchor ? e->at_y - asc : e->y) + nudge;
#ifdef PF_TEST
        if (name_is(e, "theme.label")) g_theme_label_y = (int)e->y + nudge;
        else if (name_is(e, "theme.value")) g_theme_value_y = (int)e->y;
#endif
    }
    color = (int)e->color;
    if (g_opt && g_opt->action_off && g_opt->action_off(e, g_opt->click_ud))
        color = PF_C_TEXT_3;
    if (g_opt && g_opt->text_color) {
        int tc = g_opt->text_color(e, g_opt->click_ud);
        if (tc >= 0) color = tc;
    }
    id->rgb = col_or(color, PF_C_TEXT);
    id->miss = pf_theme_color(PF_C_TEXT_3);
    id->len = (int)strlen(s);
    if (id->len >= PF_TEXT_CAP) {
        id->kind = 3;
        return 3;
    }
    memcpy(id->buf, s, (size_t)id->len + 1);
    id->s = id->buf;
    id->kind = 1;
    return 1;
}

static lv_obj_t *draw_field_ellipsis(lv_obj_t *scr, const pf_el_t *e, const pf_text_id *id) {
    int ew, clip_x, clip_w;
    const pf_el_t *ul = id->ul;
    g_text_complex = 1;
    if (g_track_i >= 0) note_clear(g_track_i);
    if (!ul || !id->font || !id->s) return NULL;
    ew = pf_type_width_px(id->font, "…");
    if (ew < 1) ew = 1;
    clip_x = ul->x + ew;
    clip_w = ul->w - ew;
    if (clip_w < 1) { clip_x = ul->x; clip_w = ul->w; }
    make_rect(scr, ul->x, e->at_y - id->asc, ew, (int)id->font->line_height,
              pf_theme_color(PF_C_BG), LV_OPA_COVER, 0, 0, 0);
    pf_type_add_clip(scr, id->font, id->s, id->x, e->at_y - id->asc,
                     pf_theme_color(PF_C_TEXT), pf_theme_color(PF_C_TEXT_3),
                     clip_x, e->at_y - id->asc, clip_w, (int)id->font->line_height);
    pf_type_add(scr, id->font, "…", ul->x, e->at_y - id->asc,
                pf_theme_color(PF_C_TEXT_3), pf_theme_color(PF_C_TEXT_3));
    return NULL;
}

static lv_obj_t *draw_text(lv_obj_t *scr, const pf_el_t *e, const char *s) {
    pf_text_id id;
    lv_obj_t *o;
    int kind = plan_ink(e, s, &id);
    if (kind == 0) {
        if (g_track_i >= 0) note_clear(g_track_i);
        return NULL;
    }
    if (kind == 2) return draw_field_ellipsis(scr, e, &id);
    o = pf_type_add(scr, id.font, id.s, id.x, id.y, id.rgb, id.miss);
    if (kind == 3) {
        g_text_complex = 1;
        if (g_track_i >= 0) note_clear(g_track_i);
        return o;
    }
    if (g_track_i >= 0) note_text(g_track_i, o, &id);
    return o;
}

static const char *el_text(const pf_el_t *e) {
    const char *s = pf_str(e->text);
    const char *rep;
    if (g_opt && g_opt->text_for) {
        rep = g_opt->text_for(e, s, g_opt->text_ud);
        if (rep) return rep;
    }
    return s;
}

static int option_state(const pf_el_t *e) {
    if (!g_opt || !g_opt->option_on) return -1;
    return g_opt->option_on(e, g_opt->click_ud);
}

static void on_clicked(lv_event_t *e) {
    const pf_el_t *el = lv_event_get_user_data(e);
    if (g_opt && g_opt->on_click && el) g_opt->on_click(el, g_opt->click_ud);
}

static void on_pressed(lv_event_t *e) {
    const pf_el_t *el = lv_event_get_user_data(e);
    lv_obj_t *hit = lv_event_get_target(e);
    lv_obj_t *inset = hit ? lv_obj_get_user_data(hit) : NULL;
    if (inset && g_opt) {
        lv_obj_set_style_bg_color(inset, lv_color_hex(pf_theme_color(PF_C_ACCENT_2)), 0);
    }
    if (g_opt && g_opt->on_press && el) g_opt->on_press(el, g_opt->click_ud);
}

static void on_released(lv_event_t *e) {
    const pf_el_t *el = lv_event_get_user_data(e);
    lv_obj_t *hit = lv_event_get_target(e);
    lv_obj_t *inset = hit ? lv_obj_get_user_data(hit) : NULL;
    if (inset && g_opt) {
        lv_obj_set_style_bg_color(inset, lv_color_hex(pf_theme_color(PF_C_ACCENT)), 0);
    }
    if (g_opt && g_opt->on_release && el) g_opt->on_release(el, g_opt->click_ud);
}

static void on_lost(lv_event_t *e) {
    const pf_el_t *el = lv_event_get_user_data(e);
    lv_obj_t *hit = lv_event_get_target(e);
    lv_obj_t *inset = hit ? lv_obj_get_user_data(hit) : NULL;
    if (inset && g_opt) {
        lv_obj_set_style_bg_color(inset, lv_color_hex(pf_theme_color(PF_C_ACCENT)), 0);
    }
    if (g_opt && g_opt->on_cancel && el) g_opt->on_cancel(el, g_opt->click_ud);
}

static uint32_t press_color(const pf_el_t *el) {
    if (el->kind == PF_EL_BUTTON && el->variant == PF_VAR_PRIMARY) return pf_theme_color(PF_C_ACCENT_2);
    if (el->kind == PF_EL_KEY && el->variant == PF_VAR_ACT) return pf_theme_color(PF_C_ACCENT_2);
    if (el->target == 6) return pf_theme_color(PF_C_SURFACE); /* text-action */
    if (el->kind == PF_EL_HIT && el->target == 1) {
        int checked = (el->flags & PF_F_CHECKED) ? 1 : 0;
        if (g_opt && g_opt->box_checked) {
            int v = g_opt->box_checked(el, g_opt->click_ud);
            if (v >= 0) checked = v;
        }
        if (checked) return pf_theme_color(PF_C_ACCENT_2);
    }
    return pf_theme_color(PF_C_SURFACE_2);
}

static void draw_boot_mark(lv_obj_t *scr, const pf_el_t *e) {
    uint32_t oc = pf_theme_color(PF_C_TEXT_3);
    uint32_t ic = pf_theme_color(PF_C_ACCENT);
    int x = e->x;
    int y = e->y;
    /* 192 square, outer stroke 12, inner 104 stroke 8 inset 44. No anti-alias. */
    make_rect(scr, x, y, 192, 12, oc, LV_OPA_COVER, 0, 0, 0);
    make_rect(scr, x, y + 180, 192, 12, oc, LV_OPA_COVER, 0, 0, 0);
    make_rect(scr, x, y + 12, 12, 168, oc, LV_OPA_COVER, 0, 0, 0);
    make_rect(scr, x + 180, y + 12, 12, 168, oc, LV_OPA_COVER, 0, 0, 0);
    make_rect(scr, x + 44, y + 44, 104, 8, ic, LV_OPA_COVER, 0, 0, 0);
    make_rect(scr, x + 44, y + 140, 104, 8, ic, LV_OPA_COVER, 0, 0, 0);
    make_rect(scr, x + 44, y + 52, 8, 88, ic, LV_OPA_COVER, 0, 0, 0);
    make_rect(scr, x + 140, y + 52, 8, 88, ic, LV_OPA_COVER, 0, 0, 0);
}

/* Photo thirds. A pressed fill is the device's blue rectangle (spec §20). */
static int photo_zone(const pf_el_t *el) {
    return name_is(el, "zone.prev") || name_is(el, "zone.centre") ||
           name_is(el, "zone.next");
}

static void add_hit(lv_obj_t *scr, const pf_el_t *el, lv_obj_t *inset) {
    lv_obj_t *o;
    int interactive;
    /* Recovery hold is the whole screen. A press fill would cover B0. */
    if (el->kind == PF_EL_HIT && el->target == 8) return;
    if (g_opt && g_opt->hit_off && g_opt->hit_off(el, g_opt->click_ud)) return;
    interactive = g_opt && (g_opt->on_click || g_opt->on_press);
    if (!interactive) return;
    if (el->kind == PF_EL_BUTTON && el->variant == PF_VAR_HOLD) {
        /* The fill is the feedback. A tap must not activate it. */
        o = make_rect(scr, el->x, el->y, el->w, el->h, 0, LV_OPA_TRANSP, 0, 0, 0);
        if (!o) return;
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(o, on_pressed, LV_EVENT_PRESSED, (void *)el);
        lv_obj_add_event_cb(o, on_released, LV_EVENT_RELEASED, (void *)el);
        lv_obj_add_event_cb(o, on_lost, LV_EVENT_PRESS_LOST, (void *)el);
        return;
    }
    o = make_rect(scr, el->x, el->y, el->w, el->h, 0, LV_OPA_TRANSP, 0, 0, 0);
    if (!o) return;
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    if (inset) lv_obj_set_user_data(o, inset);
    if (photo_zone(el)) {
        /* No drawable style in any state. PARTIAL flush would copy a
           pressed bg over the photo. Focus and scroll must not invalidate. */
        lv_obj_remove_style_all(o);
        /* Width and height are styles. Put the hit rect back after the clear. */
        lv_obj_set_pos(o, el->x, el->y);
        lv_obj_set_size(o, el->w, el->h);
        lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICK_FOCUSABLE);
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(o, on_pressed, LV_EVENT_PRESSED, (void *)el);
        lv_obj_add_event_cb(o, on_released, LV_EVENT_RELEASED, (void *)el);
        lv_obj_add_event_cb(o, on_lost, LV_EVENT_PRESS_LOST, (void *)el);
        lv_obj_add_event_cb(o, on_clicked, LV_EVENT_CLICKED, (void *)el);
        return;
    }
    /* The wide symbols key is one hit. Its pressed fill is the zone cell. */
    if (!(el->kind == PF_EL_KEY && el->variant == PF_VAR_ACT) &&
        !(g_opt && g_opt->symbols && name_is(el, "key.space") && el->w > 200)) {
        lv_obj_set_style_bg_color(o, lv_color_hex(press_color(el)), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_radius(o, el->kind == PF_EL_BUTTON ? 6 : 0, LV_STATE_PRESSED);
    }
    if (el->kind == PF_EL_KEY) {
        lv_obj_add_event_cb(o, on_pressed, LV_EVENT_PRESSED, (void *)el);
        lv_obj_add_event_cb(o, on_released, LV_EVENT_RELEASED, (void *)el);
        lv_obj_add_event_cb(o, on_lost, LV_EVENT_PRESS_LOST, (void *)el);
        return;
    }
    lv_obj_add_event_cb(o, on_pressed, LV_EVENT_PRESSED, (void *)el);
    lv_obj_add_event_cb(o, on_released, LV_EVENT_RELEASED, (void *)el);
    lv_obj_add_event_cb(o, on_lost, LV_EVENT_PRESS_LOST, (void *)el);
    lv_obj_add_event_cb(o, on_clicked, LV_EVENT_CLICKED, (void *)el);
    /* option target: LV_STATE_CHECKED on the selected slot only. */
    if (el->target == 4) {
        int on = option_state(el);
        if (on < 0) on = (el->flags & PF_F_SELECTED) ? 1 : 0;
        if (on) lv_obj_add_state(o, LV_STATE_CHECKED);
        else lv_obj_remove_state(o, LV_STATE_CHECKED);
    }
}

static int screen_is(const char *id) {
    const char *s = g_layout ? pf_str(g_layout->id) : NULL;
    return s && id && strcmp(s, id) == 0;
}

/* Sample slot 2 (and 36's current row) is a disabled element, not a hit.
   A live row in that slot is tappable when hit_off says so. Automatic on
   screen 34 is the same kind of row. Screenshot opts leave hit_off NULL,
   so those elements stay non-targets. */
static int promote_disabled(const pf_el_t *e) {
    const char *name;
    if (!e || e->kind != PF_EL_DISABLED || !g_opt || !g_opt->hit_off) return 0;
    name = pf_str(e->name);
    if (!name) return 0;
    /* page.prev is a disabled sample on page 1. Page 2 makes it a hit. */
    if (screen_is("30-settings")) {
        if (strcmp(name, "page.prev") != 0 && strcmp(name, "page.next") != 0) return 0;
        return g_opt->hit_off(e, g_opt->click_ud) ? 0 : 1;
    }
    if (screen_is("34-settings-rotation") && strcmp(name, "rot[0]") == 0)
        return g_opt->hit_off(e, g_opt->click_ud) ? 0 : 1;
    /* 05e Continue is a disabled sample. Setup makes it a hit. A hidden
       Continue (settings) is skipped before this. Screenshots leave hit_off
       NULL, so the pinned control stays inert. */
    if (screen_is("05e-sources-empty") && strcmp(name, "continue") == 0)
        return g_opt->hit_off(e, g_opt->click_ud) ? 0 : 1;
    if (!screen_is("02-wifi-list") && !screen_is("02-wifi-list-scanning") &&
        !screen_is("36-settings-wifi"))
        return 0;
    if (strncmp(name, "net[", 4) != 0 && strcmp(name, "page.prev") != 0 &&
        strcmp(name, "page.next") != 0)
        return 0;
    return g_opt->hit_off(e, g_opt->click_ud) ? 0 : 1;
}

static int standin_frame(int portrait, pf_photo_frame_t *fr) {
    const uint8_t *rgb;
    int w, h, i, n;
    uint8_t *px;
    portrait = portrait ? 1 : 0;
    rgb = pf_standin_rgb(portrait, &w, &h);
    if (!rgb || w < 1 || h < 1) return -1;
    if (!g_standin_px[portrait]) {
        px = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
        if (!px) return -1;
        n = w * h;
        for (i = 0; i < n; i++) {
            px[i * 4 + 0] = rgb[i * 3 + 2];
            px[i * 4 + 1] = rgb[i * 3 + 1];
            px[i * 4 + 2] = rgb[i * 3 + 0];
            px[i * 4 + 3] = 0xff;
        }
        g_standin_px[portrait] = px;
        memset(&g_standin_dsc[portrait], 0, sizeof g_standin_dsc[portrait]);
        g_standin_dsc[portrait].header.magic = LV_IMAGE_HEADER_MAGIC;
        g_standin_dsc[portrait].header.cf = LV_COLOR_FORMAT_XRGB8888;
        g_standin_dsc[portrait].header.w = (uint32_t)w;
        g_standin_dsc[portrait].header.h = (uint32_t)h;
        g_standin_dsc[portrait].header.stride = (uint32_t)w * 4u;
        g_standin_dsc[portrait].data_size = (uint32_t)w * (uint32_t)h * 4u;
        g_standin_dsc[portrait].data = px;
    }
    fr->px = g_standin_dsc[portrait].data;
    fr->w = w;
    fr->h = h;
    fr->stride = w * 4;
    return 0;
}

static lv_obj_t *blit_frame(lv_obj_t *scr, int x, int y, int fw, int fh, lv_image_dsc_t *dsc) {
    lv_obj_t *img = lv_image_create(scr);
    int iw = (int)dsc->header.w;
    int ih = (int)dsc->header.h;
    lv_image_set_src(img, dsc);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    if (iw > 0 && ih > 0 && fw > 0 && fh > 0 && (fw != iw || fh != ih)) {
        uint32_t sx = (uint32_t)((fw * 256 + iw / 2) / iw);
        uint32_t sy = (uint32_t)((fh * 256 + ih / 2) / ih);
        if (sx < 1) sx = 1;
        if (sy < 1) sy = 1;
        lv_image_set_pivot(img, iw / 2, ih / 2);
        lv_image_set_scale_x(img, sx);
        lv_image_set_scale_y(img, sy);
        lv_obj_set_pos(img, x - (iw - fw) / 2, y - (ih - fh) / 2);
    } else {
        lv_obj_set_pos(img, x, y);
    }
    return img;
}

static void draw_photo(lv_obj_t *scr, const pf_el_t *e, int portrait) {
    pf_photo_frame_t fr;
    lv_image_dsc_t *dsc;
    if (screen_is("10-settings-hold")) {
        if (standin_frame(portrait, &fr) == 0) {
            blit_frame(scr, e->x, e->y, fr.w, fr.h, &g_standin_dsc[portrait ? 1 : 0]);
            return;
        }
    }
    memset(&fr, 0, sizeof fr);
    if (e->placeholder && g_opt && g_opt->photo_for &&
        g_opt->photo_for(e, portrait, &fr, g_opt->photo_ud) == 0 &&
        fr.px && fr.w > 0 && fr.h > 0 && g_photo_n < 4) {
        int x = e->x, y = e->y, fw = fr.w, fh = fr.h;
        dsc = &g_photo_dsc[g_photo_n++];
        memset(dsc, 0, sizeof *dsc);
        dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
        dsc->header.cf = LV_COLOR_FORMAT_XRGB8888;
        dsc->header.w = (uint32_t)fr.w;
        dsc->header.h = (uint32_t)fr.h;
        dsc->header.stride = (uint32_t)(fr.stride > 0 ? fr.stride : fr.w * 4);
        dsc->data_size = dsc->header.stride * dsc->header.h;
        dsc->data = fr.px;
        /* Screenshot placeholders are already the element size and sit on the
           design rect. Any other rendition is contain-fit and centred on the
           screen, with the black letterbox behind it. */
        if (!(fr.w == e->w && fr.h == e->h) && g_layout &&
            pf_letterbox_place(g_layout->w, g_layout->h, fr.w, fr.h, &x, &y, &fw, &fh) == 0) {
            g_photo_img = blit_frame(scr, x, y, fw, fh, dsc);
        } else {
            g_photo_img = blit_frame(scr, e->x, e->y, fr.w, fr.h, dsc);
        }
        g_photo_w = fr.w;
        g_photo_h = fr.h;
        return;
    }
    make_rect(scr, e->x, e->y, e->w, e->h, 0x002C3642, LV_OPA_COVER, 0, 0, 0);
}

static int letterbox(const pf_layout_t *layout) {
    int i;
    const char *id;
    for (i = 0; i < layout->n; i++) {
        if (layout->els[i].kind == PF_EL_PHOTO && layout->els[i].placeholder) return 1;
    }
    id = pf_str(layout->id);
    return id && strcmp(id, "10-settings-hold") == 0;
}

static lv_obj_t *new_screen(int w, int h) {
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_size(scr, w, h);
    lv_obj_set_pos(scr, 0, 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_radius(scr, 0, 0);
    lv_obj_set_style_border_width(scr, 0, 0);
    lv_obj_set_style_shadow_width(scr, 0, 0);
    lv_obj_set_style_bg_color(scr, lv_color_hex(pf_theme_color(PF_C_BG)), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_screen_load(scr);
    return scr;
}

static int box_is_checked(const pf_el_t *e) {
    int v;
    if (g_opt && g_opt->box_checked) {
        v = g_opt->box_checked(e, g_opt->click_ud);
        if (v >= 0) return v;
    }
    return (e->flags & PF_F_CHECKED) ? 1 : 0;
}

static int hold_perm(const pf_el_t *e) {
    int v;
    if (g_opt && g_opt->hold_permille) {
        v = g_opt->hold_permille(e, g_opt->click_ud);
        if (v >= 0) return v;
    }
    return (e->flags & PF_F_PROGRESS) ? e->aux : 0;
}

static int progress_perm(const pf_el_t *e) {
    int v;
    if (g_opt && g_opt->progress_override) {
        v = g_opt->progress_permille;
        if (v < 0) v = 0;
        if (v > 1000) v = 1000;
        return v;
    }
    return (e->flags & PF_F_PROGRESS) ? e->aux : 0;
}

/* Design paints at int((x0+x1)/2 - size/2). layout.json stores round(). */
static int trunc_center(int x, int w, int size) {
    return (x * 2 + w - size) / 2;
}

static const pf_el_t *icon_parent_key(const pf_el_t *e) {
    const char *nm = pf_str(e->name);
    char buf[64];
    const char *suf;
    size_t n;
    if (!nm || strncmp(nm, "key.", 4) != 0) return NULL;
    suf = strstr(nm, ".icon");
    if (!suf || suf[5] != 0) return NULL;
    n = (size_t)(suf - nm);
    if (n == 0 || n >= sizeof buf) return NULL;
    memcpy(buf, nm, n);
    buf[n] = 0;
    return find_name(buf);
}

/* Status icon: trunc(at_x - fractional width - 40), not the rounded layout x. */
static int status_icon_x(const pf_el_t *e, int fallback) {
    const char *nm = pf_str(e->name);
    char buf[80];
    const char *suf;
    size_t n;
    const pf_el_t *st;
    const char *text;
    const lv_font_t *font;
    int32_t q4;
    if (!nm) return fallback;
    suf = strstr(nm, ".status-icon");
    if (!suf || suf[12] != 0) return fallback;
    n = (size_t)(suf - nm);
    if (n + 8 >= sizeof buf) return fallback;
    memcpy(buf, nm, n);
    memcpy(buf + n, ".status", 8);
    st = find_name(buf);
    if (!st || st->anchor != PF_ANCHOR_RS) return fallback;
    text = el_text(st);
    font = pf_font_for_style(st->style);
    if (!text || !text[0] || !font) return fallback;
    q4 = pf_type_width_q4(font, text);
    return (int)((((int32_t)st->at_x - 40) * 16 - q4) / 16);
}

static lv_obj_t *place_icon(lv_obj_t *scr, const pf_el_t *e, int icon, int size, int level, int color) {
    const lv_image_dsc_t *dsc;
    const pf_el_t *key;
    lv_obj_t *img;
    int x, y, sx;
    dsc = pf_icon_dsc(icon, size, level);
    if (!dsc) return NULL;
    key = icon_parent_key(e);
    if (key) {
        x = trunc_center(key->x, key->w, (int)dsc->header.w);
        y = trunc_center(key->y, key->h, (int)dsc->header.h);
    } else {
        x = e->x;
        y = e->y;
        sx = status_icon_x(e, -100000);
        if (sx != -100000) x = sx;
        else if ((int)dsc->header.w != e->w || (int)dsc->header.h != e->h) {
            x += (e->w - (int)dsc->header.w) / 2;
            y += (e->h - (int)dsc->header.h) / 2;
        }
    }
    img = lv_image_create(scr);
    lv_image_set_src(img, dsc);
    lv_obj_set_pos(img, x, y);
    lv_obj_set_style_image_recolor(img, lv_color_hex(col_or(color, PF_C_TEXT)), 0);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return img;
}

/* Live busy-dot overlay. Explicit size so a frame change does not mark the
   parent layout dirty, and no pad or shadow past the glyph. */
static void pin_icon(lv_obj_t *img, int w, int h) {
    if (!img || w < 1 || h < 1) return;
    lv_obj_set_size(img, w, h);
    lv_obj_set_style_pad_all(img, 0, 0);
    lv_obj_set_style_border_width(img, 0, 0);
    lv_obj_set_style_outline_width(img, 0, 0);
    lv_obj_set_style_shadow_width(img, 0, 0);
    lv_obj_set_style_bg_opa(img, LV_OPA_TRANSP, 0);
    lv_obj_set_clickable(img, false);
}

static int el_hidden(const pf_el_t *e) {
    if (!e) return 0;
    if (g_opt && g_opt->hide_el)
        return g_opt->hide_el(e, g_opt->click_ud) ? 1 : 0;
    /* make screenshots and --screen leave hide_el NULL. Day and night share this. */
    return pf_shot_hides(g_layout, e);
}

static int icon_id_for(const pf_el_t *e) {
    int v;
    if (g_opt && g_opt->icon_id) {
        v = g_opt->icon_id(e, g_opt->click_ud);
        if (v >= 0) return v;
    }
    return e->icon;
}

static int icon_level_for(const pf_el_t *e) {
    if (g_opt && g_opt->icon_level) {
        int v = g_opt->icon_level(e, g_opt->click_ud);
        if (v >= 0) {
            if ((e->icon == PF_ICON_WIFI || e->icon == PF_ICON_WIFI_OFF) && v > 3) return 3;
            return v;
        }
    }
    if (e->icon == PF_ICON_WIFI || e->icon == PF_ICON_WIFI_OFF) {
        if (e->level > 3) return 3;
        return e->level;
    }
    if (e->icon == PF_ICON_SHIFT && g_opt && g_opt->shift_filled) return 1;
    /* 0..2 are the single busy-dot frames. Screenshots want the all-three mask. */
    if (e->icon == PF_ICON_DOTS) return 255;
    return 0;
}

static int icon_color_for(const pf_el_t *e) {
    int c;
    if (g_opt && g_opt->icon_color) {
        c = g_opt->icon_color(e, g_opt->click_ud);
        if (c >= 0) return c;
    }
    return e->color;
}

static void dots_stop(void) {
    if (g_dot_timer) {
        lv_timer_delete(g_dot_timer);
        g_dot_timer = NULL;
    }
    g_dot_n = 0;
    g_dot_frame = 0;
    g_hold_clip = NULL;
    g_hold_track_w = 0;
    g_hold_fill_px = 0;
    g_btn_clip = NULL;
    g_btn_track_w = 0;
    g_btn_fill_px = 0;
}

static void dots_cb(lv_timer_t *tm) {
    int i;
    (void)tm;
    g_dot_frame = (g_dot_frame + 1) % 3;
    for (i = 0; i < g_dot_n; i++) {
        const lv_image_dsc_t *dsc;
        if (!g_dot_ov[i]) continue;
        dsc = pf_icon_dsc(PF_ICON_DOTS, g_dot_sz[i], g_dot_frame);
        if (dsc) lv_image_set_src(g_dot_ov[i], dsc);
    }
}

static void arm_dots(void) {
    if (g_dot_n <= 0 || g_dot_timer) return;
    g_dot_timer = lv_timer_create(dots_cb, 500, NULL);
}

/* Live two-finger panel. Screenshot 10 keeps the layout panel. */
static void draw_hold_panel(lv_obj_t *scr) {
    pf_el_t lab;
    lv_obj_t *outer;
    lv_obj_t *clip;
    int x, y, fw;
    if (!g_opt || !g_opt->hold_live) return;
    x = g_opt->hold_x;
    y = g_opt->hold_y;
    make_rect(scr, x - 8, y - 8, 616, 168, pf_theme_color(PF_C_BG), LV_OPA_COVER, 16, 0, 0);
    make_rect(scr, x, y, 600, 152, pf_theme_color(PF_C_SURFACE), LV_OPA_COVER, 8,
              pf_theme_color(PF_C_LINE), 2);
    memset(&lab, 0, sizeof lab);
    lab.anchor = PF_ANCHOR_MS;
    lab.at_x = x + 300;
    lab.at_y = y + 72;
    lab.style = PF_STYLE_TITLE_S;
    lab.color = PF_C_TEXT;
    draw_text(scr, &lab, (g_opt->hold_title && g_opt->hold_title[0])
                             ? g_opt->hold_title
                             : "Keep holding for Settings");
    g_hold_track_w = 536;
    fw = g_opt->hold_fill_px;
    if (fw < 0) fw = 0;
    if (fw > 536) fw = 536;
    outer = make_rect(scr, x + 32, y + 110, 536, 10, pf_theme_color(PF_C_SURFACE_2),
                      LV_OPA_COVER, 5, 0, 0);
    if (!outer) return;
    g_hold_geom_on = 1;
    g_hold_gx = x;
    g_hold_gy = y;
    g_hold_tx = x + 32;
    g_hold_ty = y + 110;
    g_hold_tw = 536;
    g_hold_th = 10;
    lv_obj_set_style_clip_corner(outer, true, 0);
    if (fw < 1) return;
    clip = make_rect(outer, 0, 0, fw, 10, pf_theme_color(PF_C_SURFACE_2), LV_OPA_TRANSP, 0, 0, 0);
    if (!clip) return;
    make_rect(clip, 0, 0, 536, 10, pf_theme_color(PF_C_ACCENT_2), LV_OPA_COVER, 5, 0, 0);
    g_hold_clip = clip;
    g_hold_fill_px = fw;
}

/* 06k has no symbols layout. The wide space cell splits into ` / space / |. */
static void draw_symbol_space_split(lv_obj_t *scr) {
    const pf_el_t *key;
    const pf_el_t *lab_el;
    pf_el_t lab;
    pf_el_t icon;
    int third, mid0, mid1;
    if (!g_opt || !g_opt->symbols) return;
    key = find_name("key.space");
    if (!key || key->kind != PF_EL_KEY || key->w <= 200) return;
    third = key->w / 3;
    mid0 = key->x + third;
    mid1 = key->x + 2 * third;
    lab_el = find_name("key.space.label");
    memset(&lab, 0, sizeof lab);
    lab.anchor = PF_ANCHOR_MS;
    lab.style = PF_STYLE_KEY;
    lab.color = PF_C_TEXT;
    lab.at_y = (lab_el && lab_el->anchor) ? lab_el->at_y : key->y + key->h / 2 + 15;
    lab.at_x = key->x + third / 2;
    draw_text(scr, &lab, "`");
    lab.at_x = mid1 + (key->x + key->w - mid1) / 2;
    draw_text(scr, &lab, "|");
    memset(&icon, 0, sizeof icon);
    icon.x = trunc_center(mid0, mid1 - mid0, 40);
    icon.y = trunc_center(key->y, key->h, 40);
    icon.w = 40;
    icon.h = 40;
    place_icon(scr, &icon, PF_ICON_SPACE, 40, 255, PF_C_TEXT);
}

/* Grow or shrink a clip. set_width only marks layout dirty; the refresh
   would then invalidate the whole clip. Settle layout while invalidation
   is off, then flush the columns between the old and new edges, plus at
   most 2 px on each side. The strip stays inside the track: a hold button
   is its own track, so a tick must not paint the whole button or anything
   outside it. */
static void apply_fill(lv_obj_t *clip, int track_w, int *cur, int fill_px) {
    lv_display_t *disp;
    lv_obj_t *track;
    lv_area_t track_area;
    lv_area_t strip;
    int old, lo, hi;
    if (!clip || track_w < 1 || !cur) return;
    if (fill_px < 0) fill_px = 0;
    if (fill_px > track_w) fill_px = track_w;
    old = lv_obj_is_hidden(clip) ? 0 : (int)lv_obj_get_width(clip);
    if (fill_px == old) {
        *cur = fill_px;
        return;
    }
    disp = lv_obj_get_display(clip);
    if (disp) lv_display_enable_invalidation(disp, false);
    if (fill_px < 1)
        lv_obj_set_hidden(clip, true);
    else {
        lv_obj_set_hidden(clip, false);
        lv_obj_set_width(clip, fill_px);
    }
    lv_obj_update_layout(clip);
    if (disp) lv_display_enable_invalidation(disp, true);
    *cur = fill_px;
    track = lv_obj_get_parent(clip);
    if (!track) {
        lv_obj_invalidate(clip);
        lv_refr_now(NULL);
        return;
    }
    lo = old < fill_px ? old : fill_px;
    hi = old > fill_px ? old : fill_px;
    lv_obj_get_coords(track, &track_area);
    strip.x1 = track_area.x1 + lo - 2;
    strip.x2 = track_area.x1 + hi + 1;
    if (strip.x1 < track_area.x1) strip.x1 = track_area.x1;
    if (strip.x2 > track_area.x2) strip.x2 = track_area.x2;
    strip.y1 = track_area.y1;
    strip.y2 = track_area.y2;
    if (strip.x1 <= strip.x2)
        lv_obj_invalidate_area(track, &strip);
    lv_refr_now(NULL);
}

void pf_render_hold_fill(int fill_px) {
    apply_fill(g_hold_clip, g_hold_track_w, &g_hold_fill_px, fill_px);
}

void pf_render_btn_fill(int fill_px) {
    apply_fill(g_btn_clip, g_btn_track_w, &g_btn_fill_px, fill_px);
}

int pf_render_panel_copy(void) { return g_panel_copy; }

int pf_render_hold_geom(int *x, int *y, int *track_x, int *track_y,
                        int *track_w, int *track_h) {
    if (!g_hold_geom_on) return 0;
    if (x) *x = g_hold_gx;
    if (y) *y = g_hold_gy;
    if (track_x) *track_x = g_hold_tx;
    if (track_y) *track_y = g_hold_ty;
    if (track_w) *track_w = g_hold_tw;
    if (track_h) *track_h = g_hold_th;
    return 1;
}

int pf_render_same_photo(const uint8_t *px, int w, int h, int stride) {
    const char *id = g_layout ? pf_str(g_layout->id) : NULL;
    lv_obj_t *scr;
    const void *src;
    if (!id || strcmp(id, "20-slideshow") != 0) return 0;
    if (!g_photo_img || !px || w != g_photo_w || h != g_photo_h || w < 1 || h < 1) return 0;
    scr = lv_screen_active();
    if (!scr) return 0;
    src = lv_image_get_src(g_photo_img);
    if (src) {
        lv_image_dsc_t *dsc = (lv_image_dsc_t *)src;
        if (dsc->data != px) {
            dsc->data = px;
            dsc->header.w = (uint32_t)w;
            dsc->header.h = (uint32_t)h;
            dsc->header.stride = (uint32_t)(stride > 0 ? stride : w * 4);
            dsc->data_size = dsc->header.stride * dsc->header.h;
        }
        lv_image_cache_drop(src);
    }
    PF_TRACE(pf_trace_transition_start());
    lv_obj_invalidate(scr);
    lv_refr_now(NULL);
    PF_TRACE(pf_trace_transition_end());
    g_panel_copy = 1;
    return 1;
}

void pf_render_pause_play(int play) {
    const lv_image_dsc_t *dsc;
    lv_display_t *disp;
    lv_obj_t *scr;
    if (!g_pause_img) return;
    dsc = pf_icon_dsc(play ? PF_ICON_PLAY : PF_ICON_PAUSE, g_pause_side, g_pause_level);
    if (!dsc) return;
    disp = lv_obj_get_display(g_pause_img);
    /* set_src must not dirty the screen. The flush is the control rect. */
    if (disp) lv_display_enable_invalidation(disp, false);
    lv_image_set_src(g_pause_img, dsc);
    if (disp) lv_display_enable_invalidation(disp, true);
    scr = lv_obj_get_screen(g_pause_img);
    if (scr) lv_obj_invalidate_area(scr, &g_pause_area);
    lv_refr_now(NULL);
}

void pf_render_blank(int w, int h) {
    patch_reset();
    dots_stop();
    pf_theme_set(1);
    new_screen(w, h);
}

static int room_chip_id(const char *id) {
    return id && (strcmp(id, "20c-caption") == 0 ||
                  strcmp(id, "20p-paused") == 0 ||
                  strcmp(id, "20s-sync-problem") == 0 ||
                  strcmp(id, "20w-no-wifi") == 0 ||
                  strcmp(id, "20x-sample-photos") == 0);
}

static int bare_slide_id(const char *id) {
    return id && strcmp(id, "20-slideshow") == 0;
}

static int room_family_id(const char *id) {
    return bare_slide_id(id) || room_chip_id(id);
}

/* The first overlay panel on a room-chip screen. Other screens keep the
   generic panel loop, including the tap band. */
static const pf_el_t *room_chip_panel(const pf_layout_t *L) {
    int i;
    const char *id;
    if (!L) return NULL;
    id = pf_str(L->id);
    if (!room_chip_id(id)) return NULL;
    for (i = 0; i < L->n; i++) {
        if (L->els[i].kind == PF_EL_PANEL && (L->els[i].flags & PF_F_OVERLAY))
            return &L->els[i];
    }
    return NULL;
}

/* Panel, and every icon and text on that screen. These screens have no
   other icons or text, so one builder owns the whole chip. */
static int chip_member(const pf_layout_t *L, const pf_el_t *e) {
    if (!e || !room_chip_panel(L)) return 0;
    if (e->kind == PF_EL_PANEL && (e->flags & PF_F_OVERLAY)) return 1;
    if (e->kind == PF_EL_ICON || e->kind == PF_EL_TEXT) return 1;
    return 0;
}

static void keep_chip(lv_obj_t *o) {
    if (!o || g_chip_n >= (int)(sizeof g_chip_obj / sizeof g_chip_obj[0])) return;
    g_chip_obj[g_chip_n++] = o;
}

static int area_live(const lv_area_t *a) {
    return a && a->x2 >= a->x1 && a->y2 >= a->y1;
}

static void area_union(lv_area_t *d, const lv_area_t *a, const lv_area_t *b) {
    int ao = area_live(a);
    int bo = area_live(b);
    if (!ao && !bo) {
        d->x1 = 0;
        d->y1 = 0;
        d->x2 = -1;
        d->y2 = -1;
        return;
    }
    if (!ao) {
        *d = *b;
        return;
    }
    if (!bo) {
        *d = *a;
        return;
    }
    d->x1 = a->x1 < b->x1 ? a->x1 : b->x1;
    d->y1 = a->y1 < b->y1 ? a->y1 : b->y1;
    d->x2 = a->x2 > b->x2 ? a->x2 : b->x2;
    d->y2 = a->y2 > b->y2 ? a->y2 : b->y2;
}

static int chip_text_live(const pf_layout_t *L) {
    const char *id = L ? pf_str(L->id) : NULL;
    if (!g_opt || !g_opt->text_for || !id) return 0;
    return strcmp(id, "20c-caption") == 0 ||
           strcmp(id, "20s-sync-problem") == 0 ||
           strcmp(id, "20w-no-wifi") == 0 ||
           strcmp(id, "20x-sample-photos") == 0;
}

/* Live strings. text_for often returns one static buffer, so each line is
   copied before the next lookup. Screenshots leave text_for NULL and stay
   on the layout panel below. */
static int draw_fitted_chip(lv_obj_t *scr, const pf_layout_t *L, const pf_el_t *panel) {
    const pf_el_t *bits[16];
    char stash[PF_ROOM_LINES][PF_ROOM_SEGS][PF_ROOM_TEXT];
    pf_room_line_t lines[PF_ROOM_LINES];
    pf_room_geom_t g;
    const pf_el_t *icon = NULL;
    const char *id;
    int n = 0, i, j, nlines = 0, last_y = 0, have = 0;
    int cap, reserve;
    if (!chip_text_live(L) || !panel) return 0;
    for (i = 0; i < L->n && n < 16; i++) {
        const pf_el_t *e = &L->els[i];
        if (e->kind == PF_EL_ICON && e->icon != PF_ICON_NONE) {
            if (!icon) icon = e;
            continue;
        }
        if (e->kind != PF_EL_TEXT || e->style == PF_STYLE_PREVIEW) continue;
        bits[n++] = e;
    }
    for (i = 1; i < n; i++) {
        const pf_el_t *key = bits[i];
        j = i;
        while (j > 0) {
            const pf_el_t *p = bits[j - 1];
            int below = (int)key->at_y > (int)p->at_y + 16;
            int same = (int)key->at_y >= (int)p->at_y - 16 &&
                       (int)key->at_y <= (int)p->at_y + 16;
            if (below || (same && key->at_x >= p->at_x)) break;
            bits[j] = bits[j - 1];
            j--;
        }
        bits[j] = key;
    }
    memset(lines, 0, sizeof lines);
    for (i = 0; i < n; i++) {
        const char *t = el_text(bits[i]);
        pf_room_seg_t *seg;
        int li;
        if (!t || !t[0]) continue;
        if (!have || (int)bits[i]->at_y - last_y > 16 || last_y - (int)bits[i]->at_y > 16) {
            if (nlines >= PF_ROOM_LINES) break;
            nlines++;
            last_y = bits[i]->at_y;
            have = 1;
        }
        li = nlines - 1;
        if (lines[li].n >= PF_ROOM_SEGS) continue;
        seg = &lines[li].seg[lines[li].n];
        snprintf(stash[li][lines[li].n], PF_ROOM_TEXT, "%s", t);
        seg->text = stash[li][lines[li].n];
        seg->style = (int)bits[i]->style;
        lines[li].n++;
    }
    if (nlines < 1) return 0;
    id = pf_str(L->id);
    reserve = id && strcmp(id, "20c-caption") == 0;
    cap = L->w >= 1280 ? 1216 : L->w - 64;
    if (cap < 64) cap = 64;
    if (pf_room_chip_fit(panel->x, panel->y + panel->h, cap, icon != NULL, reserve,
                         lines, nlines, &g) != 0)
        return 0;
    keep_chip(make_rect(scr, g.x - PF_ROOM_RING, g.y - PF_ROOM_RING,
                        g.w + PF_ROOM_RING * 2, g.h + PF_ROOM_RING * 2,
                        pf_theme_color(PF_C_BG), LV_OPA_COVER, 16, 0, 0));
    keep_chip(make_rect(scr, g.x, g.y, g.w, g.h,
                        pf_theme_color(PF_C_SURFACE), LV_OPA_COVER, 8,
                        pf_theme_color(PF_C_LINE), 2));
    if (icon && g.has_icon) {
        pf_el_t ic = *icon;
        int side = 64;
        ic.x = (int16_t)g.icon_x;
        ic.y = (int16_t)g.icon_y;
        ic.w = 64;
        ic.h = 64;
        keep_chip(place_icon(scr, &ic, icon->icon, side, icon_level_for(icon),
                             icon_color_for(icon)));
    }
    for (i = 0; i < g.nlines; i++) {
        for (j = 0; j < g.nseg[i]; j++) {
            pf_el_t tmp;
            memset(&tmp, 0, sizeof tmp);
            tmp.kind = PF_EL_TEXT;
            tmp.style = (uint8_t)g.style[i][j];
            tmp.color = PF_C_TEXT;
            tmp.anchor = PF_ANCHOR_LS;
            tmp.at_x = (int16_t)g.seg_x[i][j];
            tmp.at_y = (int16_t)g.baseline[i];
            keep_chip(draw_text(scr, &tmp, g.text[i][j]));
        }
    }
    g_chip_area.x1 = g.x - PF_ROOM_RING;
    g_chip_area.y1 = g.y - PF_ROOM_RING;
    g_chip_area.x2 = g.x + g.w - 1 + PF_ROOM_RING;
    g_chip_area.y2 = g.y + g.h - 1 + PF_ROOM_RING;
    return 1;
}

/* Halo, surface, glyphs, and lines. Absolute layout coordinates, same paint
   as the generic loops, so a full screenshot stays on the design pixels. */
static void draw_room_chip(lv_obj_t *scr, const pf_layout_t *L) {
    const pf_el_t *p;
    int i;
    g_chip_n = 0;
    g_chip_area.x1 = 0;
    g_chip_area.y1 = 0;
    g_chip_area.x2 = -1;
    g_chip_area.y2 = -1;
    p = room_chip_panel(L);
    if (!p) return;
    if (draw_fitted_chip(scr, L, p)) return;
    /* Live caption with no line. The design panel would be an empty box. */
    {
        const char *id = pf_str(L->id);
        if (chip_text_live(L) && id && strcmp(id, "20c-caption") == 0) return;
    }
    keep_chip(make_rect(scr, p->x - PF_ROOM_RING, p->y - PF_ROOM_RING,
                        p->w + PF_ROOM_RING * 2, p->h + PF_ROOM_RING * 2,
                        pf_theme_color(PF_C_BG), LV_OPA_COVER, 16, 0, 0));
    keep_chip(make_rect(scr, p->x, p->y, p->w, p->h,
                        pf_theme_color(PF_C_SURFACE), LV_OPA_COVER, 8,
                        pf_theme_color(PF_C_LINE), 2));
    for (i = 0; i < L->n; i++) {
        const pf_el_t *e = &L->els[i];
        int side;
        if (e->kind != PF_EL_ICON || e->icon == PF_ICON_NONE) continue;
        side = e->w > e->h ? e->w : e->h;
        keep_chip(place_icon(scr, e, e->icon, side, icon_level_for(e), icon_color_for(e)));
    }
    for (i = 0; i < L->n; i++) {
        const pf_el_t *e = &L->els[i];
        pf_el_t tmp;
        int on;
        if (e->kind != PF_EL_TEXT || e->style == PF_STYLE_PREVIEW) continue;
        on = option_state(e);
        tmp = *e;
        if (on == 1) {
            tmp.style = PF_STYLE_ACTION;
            tmp.color = PF_C_TEXT;
        } else if (on == 0) {
            tmp.style = PF_STYLE_BODY;
            tmp.color = PF_C_TEXT_2;
        }
        keep_chip(draw_text(scr, &tmp, el_text(&tmp)));
    }
    g_chip_area.x1 = p->x - PF_ROOM_RING;
    g_chip_area.y1 = p->y - PF_ROOM_RING;
    g_chip_area.x2 = p->x + p->w - 1 + PF_ROOM_RING;
    g_chip_area.y2 = p->y + p->h - 1 + PF_ROOM_RING;
}

int pf_render_room_chip(const pf_layout_t *layout, const uint8_t *px, int w, int h) {
    const char *id;
    lv_obj_t *scr;
    lv_display_t *disp;
    lv_area_t old, uni;
    int i;
    if (!g_room_base || !layout || !g_photo_img) return 0;
    if (w != g_photo_w || h != g_photo_h || w < 1 || h < 1) return 0;
    id = pf_str(layout->id);
    if (!room_family_id(id)) return 0;
    /* Hold copy uses the type arena. A chip rebuild would drop those jobs. */
    if (g_opt && g_opt->hold_live) return 0;
    scr = lv_screen_active();
    if (!scr) return 0;
    if (px) {
        const void *src = lv_image_get_src(g_photo_img);
        const lv_image_dsc_t *dsc;
        if (!src) return 0;
        dsc = (const lv_image_dsc_t *)src;
        if (dsc->data != px) return 0;
    }
    if (layout == g_layout) return 1;
    old = g_chip_area;
    disp = lv_obj_get_display(scr);
    /* Creating a rect invalidates its default 0,0 box before the layout
       position sticks. That would flush the photo corner. Build the chip
       quietly, then invalidate only the old and new save-under. */
    if (disp) lv_display_enable_invalidation(disp, false);
    for (i = 0; i < g_chip_n; i++) {
        if (g_chip_obj[i]) lv_obj_delete(g_chip_obj[i]);
        g_chip_obj[i] = NULL;
    }
    g_chip_n = 0;
    g_layout = layout;
    /* Chip-family screens have no other text, so the job arena can restart.
       Tracked text jobs from the previous tree are no longer valid. */
    patch_reset();
    pf_type_begin();
    draw_room_chip(scr, layout);
    /* set_pos only marks layout dirty. The refresh would then invalidate the
       widgets' old box as well as the chip. Settle while invalidation is off. */
    lv_obj_update_layout(scr);
    if (disp) lv_display_enable_invalidation(disp, true);
    area_union(&uni, &old, &g_chip_area);
    if (area_live(&uni)) lv_obj_invalidate_area(scr, &uni);
    g_panel_copy = bare_slide_id(id) ? 1 : 0;
    g_room_base = 1;
    lv_refr_now(NULL);
    return 1;
}

void pf_render_layout(const pf_layout_t *layout, const pf_render_opts_t *opt) {
    lv_obj_t *scr;
    lv_obj_t *act_inset = NULL;
    int i;
    int pressed;
    int night = 1;
    if (!layout) return;
    PF_TRACE(pf_trace_transition_start());
    patch_reset();
    dots_stop();
    pf_type_begin();
    if (opt) night = opt->night;
    {
        const char *lid = pf_str(layout->id);
        /* B0/B1/B2 are night in both screenshot themes. Day references match night. */
        if (lid && lid[0] == 'B') night = 1;
    }
    if (opt) {
        g_opt_store = *opt;
        g_opt = &g_opt_store;
    } else {
        g_opt = NULL;
    }
    g_layout = layout;
    g_photo_n = 0;
    g_photo_img = NULL;
    g_photo_w = 0;
    g_photo_h = 0;
    g_panel_copy = 0;
    g_hold_geom_on = 0;
    g_live_caret_x = -1;
    g_pause_img = NULL;
    g_chip_n = 0;
    g_room_base = 0;
    g_chip_area.x1 = 0;
    g_chip_area.y1 = 0;
    g_chip_area.x2 = -1;
    g_chip_area.y2 = -1;
    pf_theme_set(night);
    scr = new_screen(layout->w, layout->h);
    if (letterbox(layout))
        lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    pressed = pressed_key(layout);

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (el_hidden(e)) continue;
        if (e->kind == PF_EL_PHOTO) {
            draw_photo(scr, e, layout->portrait);
        } else if (e->kind == PF_EL_TOUCH && opt && opt->draw_touch) {
            make_rect(scr, e->x, e->y, e->w, e->h,
                      0x00FFFFFF, 40, LV_RADIUS_CIRCLE, 0x00FFFFFF, 3);
        }
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (el_hidden(e)) continue;
        if (e->kind != PF_EL_PANEL) continue;
        if (chip_member(layout, e)) continue;
        if (name_is(e, "tap-band")) {
            lv_obj_t *band;
            make_rect(scr, e->x, e->y - 10, e->w, 10,
                      pf_theme_color(PF_C_BG), LV_OPA_COVER, 0, 0, 0);
            band = make_rect(scr, e->x, e->y, e->w, e->h,
                             pf_theme_color(PF_C_SURFACE), LV_OPA_COVER, 0,
                             pf_theme_color(PF_C_LINE), 2);
            if (band) lv_obj_set_style_border_side(band, LV_BORDER_SIDE_TOP, 0);
            continue;
        }
        if (e->flags & PF_F_OVERLAY) {
            make_rect(scr, e->x - 8, e->y - 8, e->w + 16, e->h + 16,
                      pf_theme_color(PF_C_BG), LV_OPA_COVER, 16, 0, 0);
        }
        make_rect(scr, e->x, e->y, e->w, e->h,
                  pf_theme_color(PF_C_SURFACE), LV_OPA_COVER, 8,
                  pf_theme_color(PF_C_LINE), 2);
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (el_hidden(e)) continue;
        int perm;
        int off = g_opt && g_opt->action_off && g_opt->action_off(e, g_opt->click_ud);
        if (e->kind == PF_EL_BUTTON && e->variant == PF_VAR_PRIMARY) {
            make_rect(scr, e->x, e->y, e->w, e->h,
                      pf_theme_color(off ? PF_C_SURFACE_2 : PF_C_ACCENT), LV_OPA_COVER, 6, 0, 0);
        } else if (e->kind == PF_EL_BUTTON && e->variant == PF_VAR_HOLD) {
            lv_obj_t *clip;
            perm = hold_perm(e);
            clip = draw_fill(scr, e->x, e->y, e->w, e->h, perm,
                             pf_theme_color(PF_C_HOLD), pf_theme_color(PF_C_HOLD_2), 6);
            if (clip && g_opt && g_opt->hold_permille &&
                g_opt->hold_permille(e, g_opt->click_ud) >= 0) {
                g_btn_clip = clip;
                g_btn_track_w = e->w;
                g_btn_fill_px = lv_obj_get_width(clip);
            }
        } else if (e->kind == PF_EL_KEY && e->variant == PF_VAR_MOD) {
            make_rect(scr, e->x, e->y, e->w, e->h,
                      pf_theme_color(PF_C_SURFACE), LV_OPA_COVER, 0, 0, 0);
        } else if (e->kind == PF_EL_KEY && e->variant == PF_VAR_CHAR && i == pressed) {
            make_rect(scr, e->x, e->y, e->w, e->h,
                      pf_theme_color(PF_C_SURFACE_2), LV_OPA_COVER, 0, 0, 0);
        } else if (e->kind == PF_EL_KEY && e->variant == PF_VAR_ACT && !off) {
            act_inset = make_rect(scr, e->x + 8, e->y + 8, e->w - 16, e->h - 16,
                                  pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 6, 0, 0);
        }
    }
    if (g_opt && g_opt->press_w > 0 && g_opt->press_h > 0) {
        make_rect(scr, g_opt->press_x, g_opt->press_y, g_opt->press_w, g_opt->press_h,
                  pf_theme_color(PF_C_SURFACE_2), LV_OPA_COVER, 0, 0, 0);
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (el_hidden(e)) continue;
        int perm;
        int skip_bar = 0;
        if (e->kind == PF_EL_BAR) {
            int on = option_state(e);
            if (on == 0) skip_bar = 1;
        }
        if (skip_bar) continue;
        if (e->kind == PF_EL_CARET) continue;
        if (e->kind == PF_EL_RULE || e->kind == PF_EL_BAR) {
            int c = e->kind == PF_EL_RULE ? PF_C_LINE : PF_C_ACCENT;
            lv_obj_t *bar = make_rect(scr, e->x, e->y, e->w, e->h,
                                     col_or(e->color, c), LV_OPA_COVER, 0, 0, 0);
            if (e->kind == PF_EL_BAR && i < PF_SLOT_N) {
                g_bar_obj[i] = bar;
                g_bar_on[i] = bar ? 1 : 0;
            }
        } else if (e->kind == PF_EL_BOX) {
            if (box_is_checked(e)) {
                make_rect(scr, e->x, e->y, e->w, e->h,
                          pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 4, 0, 0);
            } else {
                make_rect(scr, e->x, e->y, e->w, e->h, 0, LV_OPA_TRANSP, 4,
                          pf_theme_color(PF_C_TEXT_2), 2);
            }
        } else if (e->kind == PF_EL_PROGRESS) {
            perm = progress_perm(e);
            draw_fill(scr, e->x, e->y, e->w, e->h, perm,
                      pf_theme_color(PF_C_SURFACE_2), pf_theme_color(PF_C_ACCENT), 0);
        } else if (e->kind == PF_EL_HOLDBAR || e->kind == PF_EL_PROGRESSBAR) {
            perm = (e->flags & PF_F_PROGRESS) ? e->aux : 0;
            draw_fill(scr, e->x, e->y, e->w, e->h, perm,
                      pf_theme_color(PF_C_SURFACE_2), pf_theme_color(PF_C_ACCENT_2),
                      e->h / 2);
        } else if (e->kind == PF_EL_IMAGE) {
            draw_boot_mark(scr, e);
        }
    }

    /* Hits sit under glyphs so a press fill does not cover the label. */
    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (el_hidden(e)) continue;
        lv_obj_t *inset = NULL;
        if (e->kind != PF_EL_HIT && e->kind != PF_EL_BUTTON && e->kind != PF_EL_KEY &&
            !promote_disabled(e))
            continue;
        if (e->kind == PF_EL_KEY && e->variant == PF_VAR_ACT) inset = act_inset;
        add_hit(scr, e, inset);
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (el_hidden(e)) continue;
        int side;
        int color;
        int icon;
        if (e->kind != PF_EL_ICON || e->icon == PF_ICON_NONE) continue;
        if (chip_member(layout, e)) continue;
        if (g_opt && g_opt->symbols && name_is(e, "key.shift.icon")) {
            pf_el_t lab = *e;
            lab.anchor = PF_ANCHOR_MS;
            lab.at_x = e->x + e->w / 2;
            lab.at_y = e->y + e->h / 2 + 12;
            lab.style = PF_STYLE_KEYMOD;
            lab.color = PF_C_TEXT_2;
            draw_text(scr, &lab, "abc");
            continue;
        }
        side = e->w > e->h ? e->w : e->h;
        color = icon_color_for(e);
        icon = icon_id_for(e);
        if (name_is(e, "tap.pause.icon")) {
            const pf_el_t *hit = find_name("tap.pause");
            if (g_opt && g_opt->pause_is_play) icon = PF_ICON_PLAY;
            g_pause_side = side;
            g_pause_level = icon_level_for(e);
            g_pause_img = place_icon(scr, e, icon, side, g_pause_level, color);
            if (hit) {
                g_pause_area.x1 = hit->x;
                g_pause_area.y1 = hit->y;
                g_pause_area.x2 = hit->x + hit->w - 1;
                g_pause_area.y2 = hit->y + hit->h - 1;
            } else {
                g_pause_area.x1 = e->x;
                g_pause_area.y1 = e->y;
                g_pause_area.x2 = e->x + e->w - 1;
                g_pause_area.y2 = e->y + e->h - 1;
            }
            continue;
        }
        if (icon == PF_ICON_DOTS && g_opt && g_opt->dots_live) {
            lv_obj_t *ov;
            place_icon(scr, e, PF_ICON_DOTS, side, 255, PF_C_TEXT_3);
            ov = place_icon(scr, e, PF_ICON_DOTS, side, g_dot_frame, PF_C_ACCENT);
            if (ov && g_dot_n < 8) {
                const lv_image_dsc_t *dsc = pf_icon_dsc(PF_ICON_DOTS, side, g_dot_frame);
                if (dsc) pin_icon(ov, (int)dsc->header.w, (int)dsc->header.h);
                g_dot_ov[g_dot_n] = ov;
                g_dot_sz[g_dot_n] = side;
                g_dot_n++;
            }
            continue;
        }
        place_icon(scr, e, icon, side, icon_level_for(e), color);
    }

    if (g_opt && g_opt->wifi_mark_n > 0) {
        int m;
        int nmark = g_opt->wifi_mark_n;
        if (nmark > 8) nmark = 8;
        for (m = 0; m < nmark; m++) {
            pf_el_t mark;
            int side;
            memset(&mark, 0, sizeof mark);
            mark.kind = PF_EL_ICON;
            mark.x = g_opt->wifi_mark[m].x;
            mark.y = g_opt->wifi_mark[m].y;
            mark.w = g_opt->wifi_mark[m].w > 0 ? g_opt->wifi_mark[m].w : 32;
            mark.h = g_opt->wifi_mark[m].h > 0 ? g_opt->wifi_mark[m].h : 32;
            mark.icon = g_opt->wifi_mark[m].icon;
            mark.color = g_opt->wifi_mark[m].color;
            side = mark.w > mark.h ? mark.w : mark.h;
            place_icon(scr, &mark, mark.icon, side, 0, mark.color);
        }
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (el_hidden(e)) continue;
        pf_el_t tmp;
        int on;
        if (e->kind == PF_EL_BOX && box_is_checked(e)) {
            pf_el_t mark = *e;
            mark.w = 32;
            mark.h = 32;
            mark.x = e->x + 4;
            mark.y = e->y + 4;
            mark.color = PF_C_ON_ACCENT;
            place_icon(scr, &mark, PF_ICON_CHECK, 32, 0, PF_C_ON_ACCENT);
        }
        if (e->kind != PF_EL_TEXT || e->style == PF_STYLE_PREVIEW) continue;
        if (chip_member(layout, e)) continue;
        on = option_state(e);
        tmp = *e;
        if (on == 1) {
            tmp.style = PF_STYLE_ACTION;
            tmp.color = PF_C_TEXT;
        } else if (on == 0) {
            tmp.style = PF_STYLE_BODY;
            tmp.color = PF_C_TEXT_2;
        }
        g_track_i = i;
        draw_text(scr, &tmp, el_text(&tmp));
        g_track_i = -1;
    }

    /* A live selection that the layout did not mark still needs its bar. */
    if (g_opt && g_opt->option_on) {
        for (i = 0; i < layout->n; i++) {
            const pf_el_t *e = &layout->els[i];
            if (el_hidden(e)) continue;
        if (el_hidden(e)) continue;
            const char *nm;
            const char *br;
            int j, have = 0;
            size_t glen;
            if (e->kind != PF_EL_TEXT || !name_ends(e, ".label")) continue;
            if (option_state(e) != 1) continue;
            nm = pf_str(e->name);
            br = nm ? strchr(nm, '[') : NULL;
            if (!br || br == nm) continue;
            glen = (size_t)(br - nm);
            for (j = 0; j < layout->n; j++) {
                const char *bn;
                const char *bb;
                if (layout->els[j].kind != PF_EL_BAR) continue;
                bn = pf_str(layout->els[j].name);
                bb = bn ? strchr(bn, '[') : NULL;
                if (!bb || (size_t)(bb - bn) != glen || strncmp(bn, nm, glen) != 0) continue;
                if (option_state(&layout->els[j]) == 1) have = 1;
            }
            if (have) continue;
            {
                lv_obj_t *bar = make_rect(scr, e->x, e->at_y + 14, e->w, 3,
                                          pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 0, 0, 0);
                if (i < PF_SLOT_N) g_synth_obj[i] = bar;
            }
        }
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (el_hidden(e)) continue;
        int x;
        if (e->kind != PF_EL_CARET) continue;
        x = (g_live_caret_x >= 0) ? g_live_caret_x : e->x;
        g_caret_n++;
        g_caret_obj = make_rect(scr, x, e->y, e->w, e->h,
                                col_or(e->color, PF_C_ACCENT), LV_OPA_COVER, 0, 0, 0);
        g_caret_x = x;
        if (g_caret_n > 1) g_text_complex = 1;
    }

    if (!(g_opt && g_opt->live_keys)) {
        for (i = 0; i < layout->n; i++) {
            const pf_el_t *e = &layout->els[i];
            if (el_hidden(e)) continue;
        if (el_hidden(e)) continue;
            if (e->kind != PF_EL_KEY_PREVIEW) continue;
            make_rect(scr, e->x, e->y, e->w, e->h,
                      pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 8, 0, 0);
        }
        for (i = 0; i < layout->n; i++) {
            const pf_el_t *e = &layout->els[i];
            if (el_hidden(e)) continue;
        if (el_hidden(e)) continue;
            if (e->kind != PF_EL_TEXT || e->style != PF_STYLE_PREVIEW) continue;
            draw_text(scr, e, el_text(e));
        }
    } else if (g_opt->preview && g_opt->preview[0] && g_opt->preview_w > 0) {
        pf_el_t lab;
        memset(&lab, 0, sizeof lab);
        lab.anchor = PF_ANCHOR_MS;
        lab.at_x = g_opt->preview_x + g_opt->preview_w / 2;
        lab.at_y = g_opt->preview_y + g_opt->preview_h / 2 + 18;
        lab.style = PF_STYLE_PREVIEW;
        lab.color = PF_C_ON_ACCENT;
        g_prev_bg = make_rect(scr, g_opt->preview_x, g_opt->preview_y,
                              g_opt->preview_w, g_opt->preview_h,
                              pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 8, 0, 0);
        g_prev_tx = draw_text(scr, &lab, g_opt->preview);
        g_prev_x = g_opt->preview_x;
        g_prev_y = g_opt->preview_y;
        g_prev_w = g_opt->preview_w;
        g_prev_h = g_opt->preview_h;
        if (g_opt->preview) {
            size_t n = strlen(g_opt->preview);
            if (n >= sizeof g_prev_str) n = sizeof g_prev_str - 1;
            memcpy(g_prev_str, g_opt->preview, n);
            g_prev_str[n] = 0;
        }
    }
    draw_symbol_space_split(scr);
    draw_room_chip(scr, layout);
    draw_hold_panel(scr);
    pf_type_flush(scr);
    arm_dots();
    {
        const char *lid = pf_str(layout->id);
        g_room_base = room_family_id(lid);
        g_panel_copy = lid && strcmp(lid, "20-slideshow") == 0 && !(g_opt && g_opt->hold_live);
    }
    g_patch_scr = scr;
    g_struct_sig = struct_sig(layout, g_opt);
    g_patch_ok = (!g_text_complex && layout->n > 0 && layout->n <= PF_SLOT_N) ? 1 : 0;
    lv_refr_now(NULL);
    PF_TRACE(pf_trace_transition_end());
}

static void patch_reset(void) {
    memset(g_slot_obj, 0, sizeof g_slot_obj);
    memset(g_slot_str, 0, sizeof g_slot_str);
    memset(g_slot_font, 0, sizeof g_slot_font);
    memset(g_slot_x, 0, sizeof g_slot_x);
    memset(g_slot_y, 0, sizeof g_slot_y);
    memset(g_slot_rgb, 0, sizeof g_slot_rgb);
    memset(g_slot_miss, 0, sizeof g_slot_miss);
    memset(g_bar_obj, 0, sizeof g_bar_obj);
    memset(g_bar_on, 0, sizeof g_bar_on);
    memset(g_synth_obj, 0, sizeof g_synth_obj);
    g_caret_obj = NULL;
    g_caret_x = 0;
    g_caret_n = 0;
    g_prev_bg = NULL;
    g_prev_tx = NULL;
    g_prev_str[0] = 0;
    g_prev_x = g_prev_y = g_prev_w = g_prev_h = 0;
    g_track_i = -1;
    g_text_complex = 0;
    g_patch_ok = 0;
    g_patch_scr = NULL;
    g_struct_sig = 0;
#ifdef PF_TEST
    g_theme_label_y = -1;
    g_theme_value_y = -1;
#endif
}

static uint64_t fnv_byte(uint64_t h, unsigned char c) {
    h ^= c;
    h *= 1099511628211ull;
    return h;
}

static uint64_t fnv_u64(uint64_t h, uint64_t v) {
    int i;
    for (i = 0; i < 8; i++) h = fnv_byte(h, (unsigned char)(v >> (i * 8)));
    return h;
}

static uint64_t fnv_str(uint64_t h, const char *s) {
    if (!s) return fnv_byte(h, 0);
    while (*s) h = fnv_byte(h, (unsigned char)*s++);
    return fnv_byte(h, 0);
}

static int forced_night(const pf_layout_t *L, const pf_render_opts_t *opt) {
    int night = opt ? opt->night : 1;
    const char *lid = L ? pf_str(L->id) : NULL;
    if (lid && lid[0] == 'B') night = 1;
    return night ? 1 : 0;
}

static uint64_t struct_sig(const pf_layout_t *L, const pf_render_opts_t *opt) {
    uint64_t h = 14695981039346656037ull;
    int i;
    h = fnv_u64(h, (uint64_t)(uintptr_t)L);
    if (!L) return h;
    h = fnv_u64(h, (uint64_t)L->w);
    h = fnv_u64(h, (uint64_t)L->h);
    h = fnv_u64(h, (uint64_t)L->portrait);
    h = fnv_u64(h, (uint64_t)L->n);
    h = fnv_u64(h, (uint64_t)forced_night(L, opt));
    if (!opt) return h;
    h = fnv_u64(h, (uint64_t)opt->draw_touch);
    h = fnv_u64(h, (uint64_t)opt->live_keys);
    h = fnv_u64(h, (uint64_t)opt->shift_filled);
    h = fnv_u64(h, (uint64_t)opt->symbols);
    h = fnv_u64(h, (uint64_t)opt->caret_live);
    h = fnv_u64(h, (uint64_t)opt->review_case);
    h = fnv_u64(h, (uint64_t)opt->dots_live);
    h = fnv_u64(h, (uint64_t)opt->pause_is_play);
    h = fnv_u64(h, (uint64_t)opt->hold_live);
    h = fnv_u64(h, (uint64_t)opt->hold_x);
    h = fnv_u64(h, (uint64_t)opt->hold_y);
    h = fnv_u64(h, (uint64_t)opt->hold_fill_px);
    h = fnv_str(h, opt->hold_title);
    h = fnv_u64(h, (uint64_t)opt->press_x);
    h = fnv_u64(h, (uint64_t)opt->press_y);
    h = fnv_u64(h, (uint64_t)opt->press_w);
    h = fnv_u64(h, (uint64_t)opt->press_h);
    h = fnv_u64(h, (uint64_t)opt->progress_override);
    h = fnv_u64(h, (uint64_t)opt->progress_permille);
    h = fnv_u64(h, (uint64_t)opt->wifi_mark_n);
    {
        int n = opt->wifi_mark_n;
        if (n > 8) n = 8;
        if (n < 0) n = 0;
        for (i = 0; i < n; i++) {
            h = fnv_u64(h, (uint64_t)opt->wifi_mark[i].x);
            h = fnv_u64(h, (uint64_t)opt->wifi_mark[i].y);
            h = fnv_u64(h, (uint64_t)opt->wifi_mark[i].w);
            h = fnv_u64(h, (uint64_t)opt->wifi_mark[i].h);
            h = fnv_u64(h, opt->wifi_mark[i].icon);
            h = fnv_u64(h, opt->wifi_mark[i].color);
        }
    }
    for (i = 0; i < L->n && i < PF_SLOT_N; i++) {
        const pf_el_t *e = &L->els[i];
        h = fnv_u64(h, (uint64_t)el_hidden(e));
        if (e->kind == PF_EL_ICON) {
            h = fnv_u64(h, (uint64_t)icon_id_for(e));
            h = fnv_u64(h, (uint64_t)icon_level_for(e));
            h = fnv_u64(h, (uint64_t)icon_color_for(e));
        }
        if (e->kind == PF_EL_BOX) h = fnv_u64(h, (uint64_t)box_is_checked(e));
        if (g_opt && g_opt->action_off)
            h = fnv_u64(h, (uint64_t)g_opt->action_off(e, g_opt->click_ud));
        if (e->kind == PF_EL_BUTTON && e->variant == PF_VAR_HOLD)
            h = fnv_u64(h, (uint64_t)hold_perm(e));
        if (e->kind == PF_EL_HIT || e->kind == PF_EL_BUTTON || e->kind == PF_EL_KEY) {
            int off = g_opt && g_opt->hit_off && g_opt->hit_off(e, g_opt->click_ud);
            h = fnv_u64(h, (uint64_t)(off ? 1 : 0));
        }
        if (e->kind == PF_EL_PROGRESS || e->kind == PF_EL_HOLDBAR ||
            e->kind == PF_EL_PROGRESSBAR)
            h = fnv_u64(h, (uint64_t)progress_perm(e));
    }
    return h;
}

static int text_same(int idx, const pf_text_id *id) {
    if (idx < 0 || idx >= PF_SLOT_N || !id) return 0;
    if (id->kind == 0)
        return g_slot_obj[idx] == NULL && g_slot_str[idx][0] == 0;
    if (id->kind != 1 || !g_slot_obj[idx] || !id->s) return 0;
    if (g_slot_font[idx] != id->font) return 0;
    if (g_slot_x[idx] != id->x || g_slot_y[idx] != id->y) return 0;
    if (g_slot_rgb[idx] != id->rgb || g_slot_miss[idx] != id->miss) return 0;
    return strcmp(g_slot_str[idx], id->s) == 0;
}

static void style_option(const pf_el_t *e, pf_el_t *tmp) {
    int on = option_state(e);
    *tmp = *e;
    if (on == 1) {
        tmp->style = PF_STYLE_ACTION;
        tmp->color = PF_C_TEXT;
    } else if (on == 0) {
        tmp->style = PF_STYLE_BODY;
        tmp->color = PF_C_TEXT_2;
    }
}

static int bar_kept(const pf_el_t *e) {
    if (!e || e->kind != PF_EL_BAR || el_hidden(e)) return 0;
    return option_state(e) != 0;
}

static int synth_needed(const pf_layout_t *L, int i) {
    const pf_el_t *e;
    const char *nm, *br;
    size_t glen;
    int j;
    if (!L || i < 0 || i >= L->n) return 0;
    e = &L->els[i];
    if (el_hidden(e) || e->kind != PF_EL_TEXT || !name_ends(e, ".label")) return 0;
    if (option_state(e) != 1) return 0;
    nm = pf_str(e->name);
    br = nm ? strchr(nm, '[') : NULL;
    if (!br || br == nm) return 0;
    glen = (size_t)(br - nm);
    for (j = 0; j < L->n; j++) {
        const char *bn, *bb;
        if (L->els[j].kind != PF_EL_BAR) continue;
        bn = pf_str(L->els[j].name);
        bb = bn ? strchr(bn, '[') : NULL;
        if (!bb || (size_t)(bb - bn) != glen || strncmp(bn, nm, glen) != 0) continue;
        if (option_state(&L->els[j]) == 1) return 0;
    }
    return 1;
}

static int layout_caret_x(const pf_layout_t *L) {
    int i;
    if (!L) return g_caret_x;
    for (i = 0; i < L->n; i++) {
        if (L->els[i].kind == PF_EL_CARET && !el_hidden(&L->els[i]))
            return L->els[i].x;
    }
    return g_caret_x;
}

static int push_area(lv_area_t *areas, int *n, lv_obj_t *obj) {
    lv_area_t a;
    if (!obj) return 1;
    if (*n >= PF_INV_N) return 0;
    lv_obj_get_coords(obj, &a);
    areas[*n] = a;
    *n += 1;
    return 1;
}

int pf_render_patch(const pf_layout_t *layout, const pf_render_opts_t *opt) {
    lv_obj_t *scr;
    lv_display_t *disp;
    int i, nchg = 0, jobs = 0, bytes = 0, areas = 0;
    int caret_move = 0, caret_want = 0, prev_move = 0;
    int chg[PF_SLOT_N];
    const char *np = "";
    int px = 0, py = 0, pw = 0, ph = 0;
    if (!g_patch_ok || !layout || !opt || !g_patch_scr) return 0;
    if (layout != g_layout || opt->photo_for) return 0;
    scr = lv_screen_active();
    if (scr != g_patch_scr) return 0;
    if (struct_sig(layout, opt) != g_struct_sig) return 0;
    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        pf_el_t tmp;
        pf_text_id id;
        const char *raw;
        int kind;
        if (el_hidden(e) || e->kind != PF_EL_TEXT || e->style == PF_STYLE_PREVIEW)
            continue;
        if (chip_member(layout, e)) continue;
        style_option(e, &tmp);
        raw = el_text(&tmp);
        if (name_is(e, "field.value") && g_opt && g_opt->caret_live && (!raw || !raw[0]))
            g_live_caret_x = -1;
        kind = plan_ink(&tmp, raw, &id);
        if (kind == 2 || kind == 3) return 0;
        if (text_same(i, &id)) continue;
        if (kind == 1 && !g_slot_obj[i]) return 0;
        if (kind == 1) {
            jobs++;
            bytes += id.len + 1;
            areas += 2;
        } else if (g_slot_obj[i]) {
            areas += 1;
        } else {
            continue;
        }
        if (nchg >= PF_SLOT_N) return 0;
        chg[nchg++] = i;
    }
    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        int want, shown;
        if (e->kind != PF_EL_BAR || el_hidden(e)) continue;
        want = bar_kept(e);
        shown = g_bar_obj[i] && g_bar_on[i];
        if (want && !g_bar_obj[i]) return 0;
        if (want == shown) continue;
        areas += 1;
    }
    for (i = 0; i < layout->n; i++) {
        int need = synth_needed(layout, i);
        int have = g_synth_obj[i] != NULL;
        if (need == have) continue;
        areas += 1;
    }
    if (g_caret_obj) {
        caret_want = g_live_caret_x >= 0 ? g_live_caret_x : layout_caret_x(layout);
        if (caret_want != g_caret_x) {
            caret_move = 1;
            areas += 2;
        }
    }
    if (opt->live_keys && opt->preview && opt->preview[0] && opt->preview_w > 0) {
        np = opt->preview;
        px = opt->preview_x;
        py = opt->preview_y;
        pw = opt->preview_w;
        ph = opt->preview_h;
    }
    if (np[0] && strlen(np) >= sizeof g_prev_str) return 0;
    prev_move = strcmp(g_prev_str, np) != 0 || g_prev_x != px || g_prev_y != py ||
                g_prev_w != pw || g_prev_h != ph;
    if (prev_move) {
        if (np[0]) {
            jobs++;
            bytes += (int)strlen(np) + 1;
            areas += 2;
        }
        if (g_prev_bg) areas += 1;
        if (g_prev_tx) areas += 1;
    }
    if (areas > PF_INV_N || !pf_type_can_add(jobs, bytes)) return 0;
    g_opt_store = *opt;
    g_opt = &g_opt_store;
    if (nchg == 0 && !caret_move && !prev_move && areas == 0) return 1;
    disp = lv_obj_get_display(scr);
    if (!disp) return 0;
    {
        lv_area_t olda[PF_INV_N];
        lv_obj_t *newer[PF_INV_N];
        int nold = 0, nnew = 0, overflow = 0;
        lv_display_enable_invalidation(disp, false);
        for (i = 0; i < nchg; i++) {
            int idx = chg[i];
            const pf_el_t *e = &layout->els[idx];
            pf_el_t tmp;
            lv_obj_t *old = g_slot_obj[idx];
            lv_obj_t *o;
            int at = -1;
            style_option(e, &tmp);
            if (old) {
                at = (int)lv_obj_get_index(old);
                if (!push_area(olda, &nold, old)) overflow = 1;
                lv_obj_delete(old);
                g_slot_obj[idx] = NULL;
            }
            g_track_i = idx;
            o = draw_text(scr, &tmp, el_text(&tmp));
            g_track_i = -1;
            if (o && at >= 0) lv_obj_move_to_index(o, at);
            if (o) {
                if (nnew < PF_INV_N) newer[nnew++] = o;
                else overflow = 1;
            }
        }
        for (i = 0; i < layout->n; i++) {
            const pf_el_t *e = &layout->els[i];
            int want, shown;
            if (e->kind != PF_EL_BAR || el_hidden(e) || !g_bar_obj[i]) continue;
            want = bar_kept(e);
            shown = g_bar_on[i] ? 1 : 0;
            if (want == shown) continue;
            if (!push_area(olda, &nold, g_bar_obj[i])) overflow = 1;
            lv_obj_set_hidden(g_bar_obj[i], want ? false : true);
            g_bar_on[i] = want ? 1 : 0;
            if (want && nnew < PF_INV_N) newer[nnew++] = g_bar_obj[i];
        }
        for (i = 0; i < layout->n; i++) {
            const pf_el_t *e = &layout->els[i];
            int need = synth_needed(layout, i);
            if (need && !g_synth_obj[i]) {
                lv_obj_t *bar = make_rect(scr, e->x, e->at_y + 14, e->w, 3,
                                          pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 0, 0, 0);
                if (g_caret_obj && bar)
                    lv_obj_move_to_index(bar, lv_obj_get_index(g_caret_obj));
                g_synth_obj[i] = bar;
                if (bar && nnew < PF_INV_N) newer[nnew++] = bar;
                else if (!bar) overflow = 1;
            } else if (!need && g_synth_obj[i]) {
                if (!push_area(olda, &nold, g_synth_obj[i])) overflow = 1;
                lv_obj_delete(g_synth_obj[i]);
                g_synth_obj[i] = NULL;
            }
        }
        if (caret_move && g_caret_obj) {
            if (!push_area(olda, &nold, g_caret_obj)) overflow = 1;
            lv_obj_set_x(g_caret_obj, caret_want);
            g_caret_x = caret_want;
            if (nnew < PF_INV_N) newer[nnew++] = g_caret_obj;
        }
        if (prev_move) {
            int at = -1;
            pf_el_t lab;
            if (g_prev_bg) {
                at = (int)lv_obj_get_index(g_prev_bg);
                if (!push_area(olda, &nold, g_prev_bg)) overflow = 1;
            }
            if (g_prev_tx && !push_area(olda, &nold, g_prev_tx)) overflow = 1;
            if (g_prev_tx) lv_obj_delete(g_prev_tx);
            if (g_prev_bg) lv_obj_delete(g_prev_bg);
            g_prev_bg = NULL;
            g_prev_tx = NULL;
            g_prev_str[0] = 0;
            g_prev_x = g_prev_y = g_prev_w = g_prev_h = 0;
            if (np[0]) {
                memset(&lab, 0, sizeof lab);
                lab.anchor = PF_ANCHOR_MS;
                lab.at_x = px + pw / 2;
                lab.at_y = py + ph / 2 + 18;
                lab.style = PF_STYLE_PREVIEW;
                lab.color = PF_C_ON_ACCENT;
                g_prev_bg = make_rect(scr, px, py, pw, ph,
                                      pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 8, 0, 0);
                g_prev_tx = draw_text(scr, &lab, np);
                if (at >= 0 && g_prev_bg) lv_obj_move_to_index(g_prev_bg, at);
                if (at >= 0 && g_prev_tx) lv_obj_move_to_index(g_prev_tx, at + 1);
                memcpy(g_prev_str, np, strlen(np) + 1);
                g_prev_x = px;
                g_prev_y = py;
                g_prev_w = pw;
                g_prev_h = ph;
                if (g_prev_bg && nnew < PF_INV_N) newer[nnew++] = g_prev_bg;
                if (g_prev_tx && nnew < PF_INV_N) newer[nnew++] = g_prev_tx;
            }
        }
        lv_obj_update_layout(scr);
        lv_display_enable_invalidation(disp, true);
        if (overflow) {
            lv_obj_invalidate(scr);
        } else {
            for (i = 0; i < nold; i++) lv_obj_invalidate_area(scr, &olda[i]);
            for (i = 0; i < nnew; i++) {
                lv_area_t a;
                if (!newer[i]) continue;
                lv_obj_get_coords(newer[i], &a);
                lv_obj_invalidate_area(scr, &a);
            }
        }
        lv_refr_now(NULL);
    }
    if (g_text_complex) g_patch_ok = 0;
    return 1;
}

#ifdef PF_TEST
int pf_render_test_theme_y(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "theme.label") == 0) return g_theme_label_y;
    if (strcmp(name, "theme.value") == 0) return g_theme_value_y;
    return -1;
}
#endif
