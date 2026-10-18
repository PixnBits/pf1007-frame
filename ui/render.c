#include "render.h"

#include "fonts.h"
#include "icons_gen.h"

#include "theme.h"

#include <string.h>

static const pf_render_opts_t *g_opt;
static const pf_layout_t *g_layout;
static lv_image_dsc_t g_photo_dsc[4];
static int g_photo_n;
static int g_live_caret_x = -1;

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

static void draw_fill(lv_obj_t *parent, int x, int y, int w, int h,
                      int permille, uint32_t track, uint32_t fill, int radius) {
    lv_obj_t *outer;
    lv_obj_t *clip;
    int fw;
    outer = make_rect(parent, x, y, w, h, track, LV_OPA_COVER, radius, 0, 0);
    if (!outer) return;
    lv_obj_set_style_clip_corner(outer, true, 0);
    if (permille <= 0) return;
    fw = (w * permille + 500) / 1000;
    if (fw < 1) fw = 1;
    if (fw > w) fw = w;
    clip = make_rect(outer, 0, 0, fw, h, track, LV_OPA_TRANSP, 0, 0, 0);
    if (!clip) return;
    make_rect(clip, 0, 0, w, h, fill, LV_OPA_COVER, radius, 0, 0);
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

static uint32_t first_cp(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    if (!p || !p[0]) return 0;
    if (p[0] < 0x80) return p[0];
    if ((p[0] & 0xE0) == 0xC0 && p[1]) return ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
    if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2])
        return ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
    return p[0];
}

static int glyph_ofs_x(const lv_font_t *font, const char *s) {
    lv_font_glyph_dsc_t gd;
    uint32_t cp = first_cp(s);
    if (!cp || !lv_font_get_glyph_dsc(font, &gd, cp, 0)) return 0;
    return gd.ofs_x;
}

static const pf_el_t *find_name(const char *name) {
    int i;
    if (!g_layout || !name) return NULL;
    for (i = 0; i < g_layout->n; i++) {
        if (name_is(&g_layout->els[i], name)) return &g_layout->els[i];
    }
    return NULL;
}

static void draw_text(lv_obj_t *scr, const pf_el_t *e, const char *s) {
    const lv_font_t *font;
    lv_point_t sz;
    lv_obj_t *lb;
    int x;
    int y;
    int asc;
    int color;
    if (!s || !s[0]) return;
    font = pf_font_for_style(e->style);
    lv_text_get_size(&sz, s, font, 0, 0, 10000, LV_TEXT_FLAG_NONE);
    asc = (int)font->line_height - (int)font->base_line;
    if (e->anchor == PF_ANCHOR_MS) x = e->at_x - sz.x / 2;
    else if (e->anchor == PF_ANCHOR_RS) x = e->at_x - sz.x;
    else if (e->anchor == PF_ANCHOR_LS) {
        x = e->at_x;
        /* Layout ink is e->x. LVGL's ink starts at the pen plus ofs_x.
           Shift only field values, and only by that bearing. */
        if (name_ends(e, ".value")) x = e->x - glyph_ofs_x(font, s);
    } else x = e->x;
    if (name_is(e, "field.value") && g_opt && g_opt->caret_live) {
        const pf_el_t *ul = find_name("field.underline");
        g_live_caret_x = x + sz.x + 2;
        if (ul && sz.x > ul->w - 8) {
            x = ul->x + ul->w - 8 - sz.x;
            g_live_caret_x = ul->x + ul->w - 3;
        }
    }
    y = e->anchor ? e->at_y - asc : e->y;
    color = (int)e->color;
    if (g_opt && g_opt->action_off && g_opt->action_off(e, g_opt->click_ud))
        color = PF_C_TEXT_3;
    lb = lv_label_create(scr);
    lv_label_set_text(lb, s);
    lv_obj_set_pos(lb, x, y);
    lv_obj_set_style_text_font(lb, font, 0);
    lv_obj_set_style_text_color(lb, lv_color_hex(col_or(color, PF_C_TEXT)), 0);
    lv_obj_set_style_text_opa(lb, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(lb, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(lb, 0, 0);
    lv_obj_remove_flag(lb, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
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

static void add_hit(lv_obj_t *scr, const pf_el_t *el, lv_obj_t *inset) {
    lv_obj_t *o;
    int interactive;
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
    if (!(el->kind == PF_EL_KEY && el->variant == PF_VAR_ACT)) {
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
}

static void draw_photo(lv_obj_t *scr, const pf_el_t *e, int portrait) {
    pf_photo_frame_t fr;
    lv_obj_t *img;
    lv_image_dsc_t *dsc;
    memset(&fr, 0, sizeof fr);
    if (e->placeholder && g_opt && g_opt->photo_for &&
        g_opt->photo_for(e, portrait, &fr, g_opt->photo_ud) == 0 &&
        fr.px && fr.w > 0 && fr.h > 0 && g_photo_n < 4) {
        dsc = &g_photo_dsc[g_photo_n++];
        memset(dsc, 0, sizeof *dsc);
        dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
        dsc->header.cf = LV_COLOR_FORMAT_XRGB8888;
        dsc->header.w = (uint32_t)fr.w;
        dsc->header.h = (uint32_t)fr.h;
        dsc->header.stride = (uint32_t)(fr.stride > 0 ? fr.stride : fr.w * 4);
        dsc->data_size = dsc->header.stride * dsc->header.h;
        dsc->data = fr.px;
        img = lv_image_create(scr);
        lv_image_set_src(img, dsc);
        lv_obj_set_pos(img, e->x, e->y);
        lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        return;
    }
    make_rect(scr, e->x, e->y, e->w, e->h, 0x002C3642, LV_OPA_COVER, 0, 0, 0);
}

static int letterbox(const pf_layout_t *layout) {
    int i;
    for (i = 0; i < layout->n; i++) {
        if (layout->els[i].kind == PF_EL_PHOTO && layout->els[i].placeholder) return 1;
    }
    return 0;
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

static void place_icon(lv_obj_t *scr, const pf_el_t *e, int icon, int size, int level, int color) {
    const lv_image_dsc_t *dsc;
    lv_obj_t *img;
    int x, y;
    dsc = pf_icon_dsc(icon, size, level);
    if (!dsc) return;
    x = e->x;
    y = e->y;
    if ((int)dsc->header.w != e->w || (int)dsc->header.h != e->h) {
        x += (e->w - (int)dsc->header.w) / 2;
        y += (e->h - (int)dsc->header.h) / 2;
    }
    img = lv_image_create(scr);
    lv_image_set_src(img, dsc);
    lv_obj_set_pos(img, x, y);
    lv_obj_set_style_image_recolor(img, lv_color_hex(col_or(color, PF_C_TEXT)), 0);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
}

static int icon_level_for(const pf_el_t *e) {
    if (e->icon == PF_ICON_WIFI || e->icon == PF_ICON_WIFI_OFF) {
        if (e->level > 3) return 3;
        return e->level;
    }
    if (e->icon == PF_ICON_SHIFT && g_opt && g_opt->shift_filled) return 1;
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

void pf_render_blank(int w, int h) {
    pf_theme_set(1);
    new_screen(w, h);
}

void pf_render_layout(const pf_layout_t *layout, const pf_render_opts_t *opt) {
    lv_obj_t *scr;
    lv_obj_t *act_inset = NULL;
    int i;
    int pressed;
    int night = 1;
    if (!layout) return;
    if (opt) night = opt->night;
    g_opt = opt;
    g_layout = layout;
    g_photo_n = 0;
    g_live_caret_x = -1;
    pf_theme_set(night);
    scr = new_screen(layout->w, layout->h);
    if (letterbox(layout))
        lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    pressed = pressed_key(layout);

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (e->kind == PF_EL_PHOTO) {
            draw_photo(scr, e, layout->portrait);
        } else if (e->kind == PF_EL_TOUCH && opt && opt->draw_touch) {
            make_rect(scr, e->x, e->y, e->w, e->h,
                      0x00FFFFFF, 40, LV_RADIUS_CIRCLE, 0x00FFFFFF, 3);
        }
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (e->kind != PF_EL_PANEL) continue;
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
        int perm;
        int off = g_opt && g_opt->action_off && g_opt->action_off(e, g_opt->click_ud);
        if (e->kind == PF_EL_BUTTON && e->variant == PF_VAR_PRIMARY) {
            make_rect(scr, e->x, e->y, e->w, e->h,
                      pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 6, 0, 0);
        } else if (e->kind == PF_EL_BUTTON && e->variant == PF_VAR_HOLD) {
            perm = hold_perm(e);
            draw_fill(scr, e->x, e->y, e->w, e->h, perm,
                      pf_theme_color(PF_C_HOLD), pf_theme_color(PF_C_HOLD_2), 6);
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

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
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
            make_rect(scr, e->x, e->y, e->w, e->h, col_or(e->color, c), LV_OPA_COVER, 0, 0, 0);
        } else if (e->kind == PF_EL_BOX) {
            if (box_is_checked(e)) {
                make_rect(scr, e->x, e->y, e->w, e->h,
                          pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 4, 0, 0);
            } else {
                make_rect(scr, e->x, e->y, e->w, e->h, 0, LV_OPA_TRANSP, 4,
                          pf_theme_color(PF_C_TEXT_2), 2);
            }
        } else if (e->kind == PF_EL_PROGRESS) {
            perm = (e->flags & PF_F_PROGRESS) ? e->aux : 0;
            draw_fill(scr, e->x, e->y, e->w, e->h, perm,
                      pf_theme_color(PF_C_SURFACE_2), pf_theme_color(PF_C_ACCENT), 0);
        } else if (e->kind == PF_EL_HOLDBAR || e->kind == PF_EL_PROGRESSBAR) {
            perm = (e->flags & PF_F_PROGRESS) ? e->aux : 0;
            draw_fill(scr, e->x, e->y, e->w, e->h, perm,
                      pf_theme_color(PF_C_SURFACE_2), pf_theme_color(PF_C_ACCENT_2),
                      e->h / 2);
        }
    }

    /* Hits sit under glyphs so a press fill does not cover the label. */
    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        lv_obj_t *inset = NULL;
        if (e->kind != PF_EL_HIT && e->kind != PF_EL_BUTTON && e->kind != PF_EL_KEY) continue;
        if (e->kind == PF_EL_KEY && e->variant == PF_VAR_ACT) inset = act_inset;
        add_hit(scr, e, inset);
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        int side;
        int color;
        if (e->kind != PF_EL_ICON || e->icon == PF_ICON_NONE) continue;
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
        place_icon(scr, e, e->icon, side, icon_level_for(e), color);
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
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
        on = option_state(e);
        tmp = *e;
        if (on == 1) {
            tmp.style = PF_STYLE_ACTION;
            tmp.color = PF_C_TEXT;
        } else if (on == 0) {
            tmp.style = PF_STYLE_BODY;
            tmp.color = PF_C_TEXT_2;
        }
        draw_text(scr, &tmp, el_text(&tmp));
    }

    /* A live selection that the layout did not mark still needs its bar. */
    if (g_opt && g_opt->option_on) {
        for (i = 0; i < layout->n; i++) {
            const pf_el_t *e = &layout->els[i];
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
            make_rect(scr, e->x, e->at_y + 14, e->w, 3,
                      pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 0, 0, 0);
        }
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        int x;
        if (e->kind != PF_EL_CARET) continue;
        x = (g_live_caret_x >= 0) ? g_live_caret_x : e->x;
        make_rect(scr, x, e->y, e->w, e->h, col_or(e->color, PF_C_ACCENT), LV_OPA_COVER, 0, 0, 0);
    }

    if (!(g_opt && g_opt->live_keys)) {
        for (i = 0; i < layout->n; i++) {
            const pf_el_t *e = &layout->els[i];
            if (e->kind != PF_EL_KEY_PREVIEW) continue;
            make_rect(scr, e->x, e->y, e->w, e->h,
                      pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 8, 0, 0);
        }
        for (i = 0; i < layout->n; i++) {
            const pf_el_t *e = &layout->els[i];
            if (e->kind != PF_EL_TEXT || e->style != PF_STYLE_PREVIEW) continue;
            draw_text(scr, e, el_text(e));
        }
    } else if (g_opt->preview && g_opt->preview[0] && g_opt->preview_w > 0) {
        pf_el_t lab;
        memset(&lab, 0, sizeof lab);
        make_rect(scr, g_opt->preview_x, g_opt->preview_y, g_opt->preview_w, g_opt->preview_h,
                  pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 8, 0, 0);
        lab.anchor = PF_ANCHOR_MS;
        lab.at_x = g_opt->preview_x + g_opt->preview_w / 2;
        lab.at_y = g_opt->preview_y + g_opt->preview_h / 2 + 18;
        lab.style = PF_STYLE_PREVIEW;
        lab.color = PF_C_ON_ACCENT;
        draw_text(scr, &lab, g_opt->preview);
    }
    lv_refr_now(NULL);
}
