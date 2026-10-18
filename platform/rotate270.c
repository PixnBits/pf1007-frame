#include "rotate270.h"

static unsigned g_calls;

unsigned pf_rotate270_calls(void) { return g_calls; }

/* Source row y, column x lands at dest row x, column (src_h - 1 - y).
   Tiles are 32 so a source tile stays hot while the transpose writes. */
int pf_rotate270_argb8888(const void *src_v, void *dst_v, int32_t src_w, int32_t src_h,
                          int32_t src_stride_b, int32_t dst_stride_b) {
    g_calls++;
    const uint32_t *src = (const uint32_t *)src_v;
    uint32_t *dst = (uint32_t *)dst_v;
    int32_t src_stride, dst_stride, y0;
    if (!src || !dst || src_w < 1 || src_h < 1) return 1;
    if ((src_stride_b | dst_stride_b) & 3) return 0;
    src_stride = src_stride_b >> 2;
    dst_stride = dst_stride_b >> 2;
    for (y0 = 0; y0 < src_h; y0 += 32) {
        int32_t y1 = y0 + 32;
        int32_t x0;
        if (y1 > src_h) y1 = src_h;
        for (x0 = 0; x0 < src_w; x0 += 32) {
            int32_t x1 = x0 + 32;
            int32_t y;
            if (x1 > src_w) x1 = src_w;
            for (y = y0; y < y1; y++) {
                const uint32_t *srow = src + (int32_t)y * src_stride + x0;
                int32_t col = src_h - y - 1;
                int32_t x;
                for (x = x0; x < x1; x++)
                    dst[(int32_t)x * dst_stride + col] = srow[x - x0];
            }
        }
    }
    return 1;
}
