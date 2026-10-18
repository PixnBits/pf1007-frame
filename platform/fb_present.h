#ifndef PF_FB_PRESENT_H
#define PF_FB_PRESENT_H

#include "lvgl.h"

#include <stdint.h>

/* Copy panel-oriented pixels into the framebuffer. area is already in
   framebuffer coordinates and src[0] is pixel (area->x1, area->y1).
   This never rotates. RGB is copied as stored, including the pad byte.
   Returns 0, or -1 if the arguments are unusable. An empty area returns 0.
   pf_present_rotate_calls stays 0: the present itself does not rotate. */
int pf_present_area(lv_display_t *disp, const lv_area_t *area, const uint8_t *src,
                    uint8_t *fb, int fb_w, int fb_h, int fb_stride);

/* Logical flush. When the display rotation is not 0, rotate that rect once
   into a side buffer (the compose step), then pf_present_area. Rotation 0
   is already a copy. Chrome and the screenshot framebuffer path use this so
   the panel RGB matches the previous present. */
int pf_present_logical(lv_display_t *disp, const lv_area_t *area, const uint8_t *src,
                       uint8_t *fb, int fb_w, int fb_h, int fb_stride);

/* Rotates performed inside pf_present_area. Always 0. */
unsigned pf_present_rotate_calls(void);

/* One flush of a frame. panel_copy with a panel buffer copies that buffer
   on the last flush of the refresh and does not rotate. Otherwise this is
   pf_present_logical. */
int pf_present_frame(lv_display_t *disp, const lv_area_t *area, const uint8_t *src,
                     uint8_t *fb, int fb_w, int fb_h, int fb_stride,
                     const uint8_t *panel, int panel_stride, int panel_copy);

#endif
