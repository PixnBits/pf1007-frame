#include "render.h"

#include "fonts.h"
#include "icons_gen.h"
#include "theme.h"

#include <string.h>

static const pf_render_opts_t *g_opt;
static lv_image_dsc_t g_photo_dsc[4];
static int g_photo_n;

static int name_is(const pf_el_t *e, const char *want) {
    const char *s = pf_str(e->name);
    return s && want && strcmp(s, want) == 0;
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

static void draw_text(lv_obj_t *scr, const pf_el_t *e, const char *s) {
    const lv_font_t *font;
    lv_point_t sz;
    lv_obj_t *lb;
    int x;
    int y;
    int asc;
    if (!s || !s[0]) return;
    font = pf_font_for_style(e->style);
    lv_text_get_size(&sz, s, font, 0, 0, 10000, LV_TEXT_FLAG_NONE);
    asc = (int)font->line_height - (int)font->base_line;
    if (e->anchor == PF_ANCHOR_MS) x = e->at_x - sz.x / 2;
    else if (e->anchor == PF_ANCHOR_RS) x = e->at_x - sz.x;
    else if (e->anchor == PF_ANCHOR_LS) x = e->at_x;
    else x = e->x;
    y = e->anchor ? e->at_y - asc : e->y;
    lb = lv_label_create(scr);
    lv_label_set_text(lb, s);
    lv_obj_set_pos(lb, x, y);
    lv_obj_set_style_text_font(lb, font, 0);
    lv_obj_set_style_text_color(lb, lv_color_hex(col_or(e->color, PF_C_TEXT)), 0);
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

static void on_clicked(lv_event_t *e) {
    const pf_el_t *el = lv_event_get_user_data(e);
    if (g_opt && g_opt->on_click && el) g_opt->on_click(el, g_opt->click_ud);
}

static void add_hit(lv_obj_t *scr, const pf_el_t *el) {
    lv_obj_t *o;
    if (!g_opt || !g_opt->on_click) return;
    o = make_rect(scr, el->x, el->y, el->w, el->h, 0, LV_OPA_TRANSP, 0, 0, 0);
    if (!o) return;
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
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

void pf_render_blank(int w, int h) {
    pf_theme_set(1);
    new_screen(w, h);
}

void pf_render_layout(const pf_layout_t *layout, const pf_render_opts_t *opt) {
    lv_obj_t *scr;
    int i;
    int pressed;
    int night = 1;
    if (!layout) return;
    if (opt) night = opt->night;
    g_opt = opt;
    g_photo_n = 0;
    pf_theme_set(night);
    scr = new_screen(layout->w, layout->h);
    if (letterbox(layout))
        lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    pressed = pressed_key(layout);

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (e->kind == PF_EL_PHOTO) {
            draw_photo(scr, e, layout->portrait);
        } else if (e->kind == PF_EL_TOUCH) {
            lv_obj_t *o = make_rect(scr, e->x, e->y, e->w, e->h,
                                    0x00FFFFFF, 40, LV_RADIUS_CIRCLE,
                                    0x00FFFFFF, 3);
            (void)o;
        }
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (e->kind != PF_EL_PANEL) continue;
        if (name_is(e, "tap-band")) {
            /* Full-bleed band. layout save_under and the reference PNGs put
               10 px of bg above the panel, then a top-only 2 px line. */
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
        if (e->kind == PF_EL_BUTTON && e->variant == PF_VAR_PRIMARY) {
            make_rect(scr, e->x, e->y, e->w, e->h,
                      pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 6, 0, 0);
        } else if (e->kind == PF_EL_BUTTON && e->variant == PF_VAR_HOLD) {
            perm = (e->flags & PF_F_PROGRESS) ? e->aux : 0;
            draw_fill(scr, e->x, e->y, e->w, e->h, perm,
                      pf_theme_color(PF_C_HOLD), pf_theme_color(PF_C_HOLD_2), 6);
        } else if (e->kind == PF_EL_KEY && e->variant == PF_VAR_MOD) {
            make_rect(scr, e->x, e->y, e->w, e->h,
                      pf_theme_color(PF_C_SURFACE), LV_OPA_COVER, 0, 0, 0);
        } else if (e->kind == PF_EL_KEY && e->variant == PF_VAR_CHAR && i == pressed) {
            make_rect(scr, e->x, e->y, e->w, e->h,
                      pf_theme_color(PF_C_SURFACE_2), LV_OPA_COVER, 0, 0, 0);
        } else if (e->kind == PF_EL_KEY && e->variant == PF_VAR_ACT) {
            make_rect(scr, e->x + 8, e->y + 8, e->w - 16, e->h - 16,
                      pf_theme_color(PF_C_ACCENT), LV_OPA_COVER, 6, 0, 0);
        }
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        int perm;
        if (e->kind == PF_EL_RULE || e->kind == PF_EL_CARET || e->kind == PF_EL_BAR) {
            int c = e->kind == PF_EL_RULE ? PF_C_LINE : PF_C_ACCENT;
            make_rect(scr, e->x, e->y, e->w, e->h, col_or(e->color, c), LV_OPA_COVER, 0, 0, 0);
        } else if (e->kind == PF_EL_BOX) {
            make_rect(scr, e->x, e->y, e->w, e->h, 0, LV_OPA_TRANSP, 4,
                      pf_theme_color(PF_C_TEXT_2), 2);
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

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        const lv_image_dsc_t *dsc;
        lv_obj_t *img;
        int side;
        if (e->kind != PF_EL_ICON || e->icon == PF_ICON_NONE) continue;
        side = e->w > e->h ? e->w : e->h;
        dsc = pf_icon_dsc(e->icon, side);
        if (!dsc) continue;
        img = lv_image_create(scr);
        lv_image_set_src(img, dsc);
        lv_obj_set_pos(img, e->x + (e->w - (int)dsc->header.w) / 2,
                       e->y + (e->h - (int)dsc->header.h) / 2);
        lv_obj_set_style_image_recolor(img, lv_color_hex(col_or(e->color, PF_C_TEXT)), 0);
        lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
        lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    }

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (e->kind != PF_EL_TEXT || e->style == PF_STYLE_PREVIEW) continue;
        draw_text(scr, e, el_text(e));
    }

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

    for (i = 0; i < layout->n; i++) {
        const pf_el_t *e = &layout->els[i];
        if (e->kind == PF_EL_HIT || e->kind == PF_EL_BUTTON || e->kind == PF_EL_KEY)
            add_hit(scr, e);
    }
    lv_refr_now(NULL);
}
