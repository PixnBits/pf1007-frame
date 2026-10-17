#ifndef PF_PNGWRITE_H
#define PF_PNGWRITE_H

#include <stddef.h>
#include <stdint.h>

/* RGB bytes, row-major, no padding. Writes a zlib stored-block PNG. */
int pf_png_write(const char *path, const uint8_t *rgb, int w, int h);

/* XRGB8888 little-endian pixels (R in bits 16..23) with a byte stride. */
int pf_png_write_xrgb(const char *path, const uint8_t *px, int w, int h, int stride);

#endif
