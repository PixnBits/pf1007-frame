#include "fb_present.h"

#include <stdlib.h>
#include <string.h>

static uint8_t *g_rot;
static size_t g_rot_cap;

static int clip_to_fb(lv_area_t *out, const lv_area_t *area, int fb_w, int fb_h) {
    out->x1 = area->x1 < 0 ? 0 : area->x1;
    out->y1 = area->y1 < 0 ? 0 : area->y1;
    out->x2 = area->x2 > fb_w - 1 ? fb_w - 1 : area->x2;
    out->y2 = area->y2 > fb_h - 1 ? fb_h - 1 : area->y2;
    return out->x1 <= out->x2 && out->y1 <= out->y2;
}

int pf_present_area(lv_display_t *disp, const lv_area_t *area, const uint8_t *src,
                    uint8_t *fb, int fb_w, int fb_h, int fb_stride)
{
    lv_color_format_t cf;
    uint32_t px_size;
    int32_t src_w, src_h;
    uint32_t src_stride, dest_stride;
    lv_display_rotation_t rot;
    lv_area_t rotated, clipped;
    const uint8_t *color;
    int32_t x_off, y_off, row_bytes, y;

    if (!disp || !area || !src || !fb || fb_w < 1 || fb_h < 1 || fb_stride < 1) return -1;
    src_w = lv_area_get_width(area);
    src_h = lv_area_get_height(area);
    if (src_w < 1 || src_h < 1) return 0;
    cf = lv_display_get_color_format(disp);
    px_size = lv_color_format_get_size(cf);
    if (px_size == 0) return -1;
    src_stride = lv_draw_buf_width_to_stride((uint32_t)src_w, cf);
    if (src_stride == 0) return -1;

    rot = lv_display_get_rotation(disp);
    rotated = *area;
    color = src;
    dest_stride = src_stride;
    if (rot != LV_DISPLAY_ROTATION_0) {
        size_t need;
        lv_display_rotate_area(disp, &rotated);
        dest_stride = lv_draw_buf_width_to_stride((uint32_t)lv_area_get_width(&rotated), cf);
        if (dest_stride == 0) return -1;
        need = (size_t)dest_stride * (size_t)lv_area_get_height(&rotated);
        if (need == 0) return -1;
        if (g_rot_cap < need) {
            uint8_t *grown = (uint8_t *)realloc(g_rot, need);
            if (!grown) return -1;
            g_rot = grown;
            g_rot_cap = need;
        }
        lv_draw_rotate(src, g_rot, src_w, src_h, (int32_t)src_stride, (int32_t)dest_stride, rot, cf);
        color = g_rot;
    }

    if (!clip_to_fb(&clipped, &rotated, fb_w, fb_h)) return 0;

    x_off = clipped.x1 - rotated.x1;
    y_off = clipped.y1 - rotated.y1;
    row_bytes = lv_area_get_width(&clipped) * (int32_t)px_size;
    if (row_bytes < 1) return 0;
    if ((size_t)clipped.x1 * px_size + (size_t)row_bytes > (size_t)fb_stride) return -1;
    color += (size_t)y_off * dest_stride + (size_t)x_off * px_size;
    for (y = clipped.y1; y <= clipped.y2; y++) {
        uint8_t *dst = fb + (size_t)y * (size_t)fb_stride + (size_t)clipped.x1 * px_size;
        memcpy(dst, color, (size_t)row_bytes);
        color += dest_stride;
    }
    return 0;
}
