#ifndef PF_FONTS_H
#define PF_FONTS_H

#include "lvgl.h"

extern const lv_font_t pf_font_display;
extern const lv_font_t pf_font_title;
extern const lv_font_t pf_font_title_s;
extern const lv_font_t pf_font_lead;
extern const lv_font_t pf_font_body;
extern const lv_font_t pf_font_label;
extern const lv_font_t pf_font_meta;
extern const lv_font_t pf_font_action;
extern const lv_font_t pf_font_key;
extern const lv_font_t pf_font_keymod;
extern const lv_font_t pf_font_preview;
extern const lv_font_t pf_font_code;
extern const lv_font_t pf_font_code_l;
extern const lv_font_t pf_font_room;
extern const lv_font_t pf_font_room_2;

const lv_font_t *pf_font_for_style(int style);

#endif
