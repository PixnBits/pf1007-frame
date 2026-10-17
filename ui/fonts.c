#include "fonts.h"
#include "layout_gen.h"

const lv_font_t *pf_font_for_style(int style) {
    switch (style) {
    case PF_STYLE_DISPLAY: return &pf_font_display;
    case PF_STYLE_TITLE: return &pf_font_title;
    case PF_STYLE_TITLE_S: return &pf_font_title_s;
    case PF_STYLE_LEAD: return &pf_font_lead;
    case PF_STYLE_BODY: return &pf_font_body;
    case PF_STYLE_LABEL: return &pf_font_label;
    case PF_STYLE_META: return &pf_font_meta;
    case PF_STYLE_ACTION: return &pf_font_action;
    case PF_STYLE_KEY: return &pf_font_key;
    case PF_STYLE_KEYMOD: return &pf_font_keymod;
    case PF_STYLE_PREVIEW: return &pf_font_preview;
    case PF_STYLE_CODE: return &pf_font_code;
    case PF_STYLE_CODE_L: return &pf_font_code_l;
    case PF_STYLE_ROOM: return &pf_font_room;
    case PF_STYLE_ROOM_2: return &pf_font_room_2;
    default: return &pf_font_body;
    }
}
