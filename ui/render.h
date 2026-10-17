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
} pf_render_opts_t;

/* Replace the active screen with this layout. opts NULL means night, no input. */
void pf_render_layout(const pf_layout_t *layout, const pf_render_opts_t *opt);
void pf_render_blank(int w, int h);
void pf_render_kit(int w, int h);

#endif
