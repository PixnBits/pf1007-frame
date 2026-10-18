#ifndef PF_FB_PRESENT_H
#define PF_FB_PRESENT_H

#include "lvgl.h"

#include <stdint.h>

/* Copy one PARTIAL flush into a portrait framebuffer.
   src is the partial draw buffer: pixel (area->x1, area->y1) is src[0].
   Rotation 270 maps logical (lx, ly) to panel (hor-1-ly, lx), hor = 800.
   RGB is copied as LVGL stored it, including the pad byte.
   Returns 0, or -1 if the arguments are unusable or the rotate buffer
   cannot be grown. An empty area returns 0. */
int pf_present_area(lv_display_t *disp, const lv_area_t *area, const uint8_t *src,
                    uint8_t *fb, int fb_w, int fb_h, int fb_stride);

#endif
