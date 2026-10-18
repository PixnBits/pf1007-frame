#ifndef PF_PANEL_H
#define PF_PANEL_H

#include <stdint.h>

/* Place one decoded rendition into the portrait panel (800×1280 XRGB8888).
   Landscape builds the logical 1280×800 letterbox and rotates it once with
   the same 270 the old present used. Portrait letterboxes with no rotate.
   The bitmap must already be the contain-fit size. Returns 1 on success.
   A present of the result is a memcpy and must not call this again. */
int pf_panel_place(const uint8_t *src, int sw, int sh, int src_stride, int portrait,
                   uint8_t *panel, int panel_stride);
unsigned pf_panel_place_calls(void);

#endif
