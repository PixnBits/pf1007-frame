#include "render.h"

#include "fonts.h"
#include "icons_gen.h"
#include "theme.h"

/* SPEC §3 gallery. There is no layout.json screen for this. */
static lv_obj_t *chip(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg, int radius) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

static void label_at(lv_obj_t *parent, int x, int y, const char *s, const lv_font_t *font, uint32_t color) {
    lv_obj_t *lb = lv_label_create(parent);
    lv_label_set_text(lb, s);
    lv_obj_set_pos(lb, x, y);
    lv_obj_set_style_text_font(lb, font, 0);
    lv_obj_set_style_text_color(lb, lv_color_hex(color), 0);
    lv_obj_set_style_pad_all(lb, 0, 0);
    lv_obj_set_style_bg_opa(lb, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(lb, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
}

void pf_render_kit(int w, int h) {
    lv_obj_t *scr;
    uint32_t text;
    uint32_t accent;
    uint32_t line;
    int y;
    int portrait = h > w;
    pf_theme_set(1);
    scr = lv_obj_create(NULL);
    lv_obj_set_size(scr, w, h);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_radius(scr, 0, 0);
    lv_obj_set_style_border_width(scr, 0, 0);
    lv_obj_set_style_bg_color(scr, lv_color_hex(pf_theme_color(PF_C_BG)), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_screen_load(scr);

    text = pf_theme_color(PF_C_TEXT);
    accent = pf_theme_color(PF_C_ACCENT);
    line = pf_theme_color(PF_C_LINE);
    y = portrait ? 48 : 40;
    label_at(scr, 48, y, "Welcome", &pf_font_display, text);
    y += 96;
    label_at(scr, 48, y, "Title", &pf_font_title, text);
    y += portrait ? 80 : 72;
    label_at(scr, 48, y, "Body copy for the component kit.", &pf_font_body, text);
    y += 56;
    chip(scr, 48, y, portrait ? 400 : 320, 96, accent, 6);
    label_at(scr, 120, y + 28, "Let's start", &pf_font_action, pf_theme_color(PF_C_ON_ACCENT));
    y += 120;
    label_at(scr, 48, y, "Scan again", &pf_font_action, accent);
    chip(scr, 48, y + 36, 150, 2, line, 0);
    y += 64;
    chip(scr, 48, y, 40, 40, 0, 4);
    {
        lv_obj_t *box = lv_obj_get_child(scr, -1);
        lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(box, 2, 0);
        lv_obj_set_style_border_color(box, lv_color_hex(pf_theme_color(PF_C_TEXT_2)), 0);
    }
    label_at(scr, 104, y + 4, "Keep downloaded photos", &pf_font_body, text);
    y += 72;
    chip(scr, 48, y, portrait ? 680 : 536, 10, pf_theme_color(PF_C_SURFACE_2), 5);
    chip(scr, 48, y, (portrait ? 680 : 536) * 55 / 100, 10, pf_theme_color(PF_C_ACCENT_2), 5);
    y += 40;
    {
        const lv_image_dsc_t *dsc = pf_icon_dsc(PF_ICON_WIFI, 40, 2);
        const lv_image_dsc_t *off = pf_icon_dsc(PF_ICON_WIFI_OFF, 40, 2);
        lv_obj_t *img;
        if (off) {
            img = lv_image_create(scr);
            lv_image_set_src(img, off);
            lv_obj_set_pos(img, 48, y);
            lv_obj_set_style_image_recolor(img, lv_color_hex(line), 0);
            lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
        }
        if (dsc) {
            img = lv_image_create(scr);
            lv_image_set_src(img, dsc);
            lv_obj_set_pos(img, 48, y);
            lv_obj_set_style_image_recolor(img, lv_color_hex(pf_theme_color(PF_C_TEXT_2)), 0);
            lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
        }
        label_at(scr, 104, y + 2, "Home Wi-Fi", &pf_font_label, text);
    }
    lv_refr_now(NULL);
}
