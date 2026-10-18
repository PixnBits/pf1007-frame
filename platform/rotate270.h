#ifndef PF_ROTATE270_H
#define PF_ROTATE270_H

#include <stdint.h>

/* Same pixels as lv_draw_utils.c rotate270_argb8888. Strides are bytes.
   Returns 1 on success. A tiled walk keeps the transpose in cache. */
int pf_rotate270_argb8888(const void *src, void *dst, int32_t src_w, int32_t src_h,
                          int32_t src_stride, int32_t dst_stride);
unsigned pf_rotate270_calls(void);

#endif
