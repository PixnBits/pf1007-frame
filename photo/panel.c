#include "panel.h"

#include "prescale.h"
#include "rotate270.h"

#include <stdlib.h>
#include <string.h>

static unsigned g_calls;

unsigned pf_panel_place_calls(void) { return g_calls; }

int pf_panel_place(const uint8_t *src, int sw, int sh, int src_stride, int portrait,
                   uint8_t *panel, int panel_stride) {
    int screen_w, screen_h, x, y, fw, fh, row;
    const int panel_w = 800;
    const int panel_h = 1280;
    if (!src || !panel || sw < 1 || sh < 1 || src_stride < sw * 4 || panel_stride < panel_w * 4)
        return 0;
    g_calls++;
    screen_w = portrait ? panel_w : panel_h;
    screen_h = portrait ? panel_h : panel_w;
    if (pf_letterbox_place(screen_w, screen_h, sw, sh, &x, &y, &fw, &fh) != 0) return 0;
    /* LVGL scales when the bitmap is not already the placed size. That would
       not match a 1:1 place, so the caller presents through the logical rotate. */
    if (fw != sw || fh != sh) return 0;
    if (x < 0 || y < 0 || x + sw > screen_w || y + sh > screen_h) return 0;
    if (portrait) {
        memset(panel, 0, (size_t)panel_stride * (size_t)panel_h);
        for (row = 0; row < sh; row++) {
            uint8_t *d = panel + (size_t)(y + row) * (size_t)panel_stride + (size_t)x * 4u;
            memcpy(d, src + (size_t)row * (size_t)src_stride, (size_t)sw * 4u);
        }
        return 1;
    }
    {
        uint8_t *logical;
        int lstride = screen_w * 4;
        logical = (uint8_t *)calloc((size_t)screen_h, (size_t)lstride);
        if (!logical) return 0;
        for (row = 0; row < sh; row++) {
            memcpy(logical + (size_t)(y + row) * (size_t)lstride + (size_t)x * 4u,
                   src + (size_t)row * (size_t)src_stride, (size_t)sw * 4u);
        }
        memset(panel, 0, (size_t)panel_stride * (size_t)panel_h);
        if (pf_rotate270_argb8888(logical, panel, screen_w, screen_h, lstride, panel_stride) != 1) {
            free(logical);
            return 0;
        }
        free(logical);
        return 1;
    }
}
