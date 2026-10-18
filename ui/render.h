#ifndef PF_RENDER_H
#define PF_RENDER_H

#include "layout_gen.h"

typedef struct {
    const uint8_t *px;
    int w, h, stride;
} pf_photo_frame_t;

typedef struct pf_render_opts {
    int night;
    const char *(*text_for)(const pf_el_t *el, const char *layout_text, void *ud);
    void *text_ud;
    void (*on_click)(const pf_el_t *el, void *ud);
    void *click_ud;
    /* Return 0 and fill *out to draw a decoded photo. NULL keeps the flat stand-in. */
    int (*photo_for)(const pf_el_t *el, int portrait, pf_photo_frame_t *out, void *ud);
    void *photo_ud;
    /* Screenshot and --screen set draw_touch. The live frame leaves it 0. */
    int draw_touch;
    int live_keys;
    int shift_filled;
    int symbols;
    int caret_live;
    const char *preview;
    int preview_x, preview_y, preview_w, preview_h;
    /* -1 keeps the layout value. */
    int (*hold_permille)(const pf_el_t *el, void *ud);
    int (*box_checked)(const pf_el_t *el, void *ud);
    /* 1 selected, 0 not, -1 use the layout. */
    int (*option_on)(const pf_el_t *el, void *ud);
    int (*hit_off)(const pf_el_t *el, void *ud);
    int (*icon_color)(const pf_el_t *el, void *ud);
    int (*action_off)(const pf_el_t *el, void *ud);
    void (*on_press)(const pf_el_t *el, void *ud);
    void (*on_release)(const pf_el_t *el, void *ud);
    void (*on_cancel)(const pf_el_t *el, void *ud);
} pf_render_opts_t;

/* Replace the active screen with this layout. opts NULL means night, no input. */
void pf_render_layout(const pf_layout_t *layout, const pf_render_opts_t *opt);
void pf_render_blank(int w, int h);
void pf_render_kit(int w, int h);

#endif
