#ifndef PF_DECODER_H
#define PF_DECODER_H

#include <stddef.h>
#include <stdint.h>

/* Display-time decode. The UI never scales a widget: this call produces an
   XRGB8888 buffer already at or under max_w x max_h.
   Memory order is LVGL XRGB8888: byte0 blue, byte1 green, byte2 red, byte3 0xFF.

   Pipe backend (not built, no HEIC): a future sandboxed child writes one
   little-endian header then raw RGB:
       uint32 width, uint32 height, uint32 stride
       then height * stride bytes, RGB packed, stride >= width * 3.
   pf_decoder_pipe_ops.open returns -1. Nothing in this tree spawns that child. */

typedef struct pf_decoder pf_decoder_t;

typedef struct pf_decoder_ops {
    const char *name;
    int (*open)(pf_decoder_t *d, const char *path);
    int (*decode)(pf_decoder_t *d, uint8_t *xrgb, int stride,
                  int max_w, int max_h, int *out_w, int *out_h);
    void (*close)(pf_decoder_t *d);
} pf_decoder_ops_t;

struct pf_decoder {
    const pf_decoder_ops_t *ops;
    void *impl;
};

int pf_decoder_open(pf_decoder_t *d, const pf_decoder_ops_t *ops, const char *path);
int pf_decoder_decode(pf_decoder_t *d, uint8_t *xrgb, int stride,
                      int max_w, int max_h, int *out_w, int *out_h);
void pf_decoder_close(pf_decoder_t *d);

extern const pf_decoder_ops_t pf_decoder_jpeg_ops;
extern const pf_decoder_ops_t pf_decoder_pipe_ops;

/* RGB888 helpers used by the pre-scaler. Caller frees *rgb with free. */
int pf_jpeg_decode_rgb(const char *path, int scale_m, uint8_t **rgb, int *w, int *h);
int pf_jpeg_encode_rgb(const char *path, const uint8_t *rgb, int w, int h, int quality);
/* Same encode. app1, when non-NULL, is written as an APP1 marker after JFIF
   and before the scan. app1_n counts payload bytes only (no marker, no length). */
int pf_jpeg_encode_rgb_app1(const char *path, const uint8_t *rgb, int w, int h, int quality,
                            const uint8_t *app1, size_t app1_n);
/* First Exif APP1 payload ("Exif\0\0"...). 0 copied (malloc), 1 absent, -1 error. */
int pf_jpeg_copy_exif(const uint8_t *buf, size_t n, uint8_t **out, size_t *out_n);
int pf_jpeg_size(const char *path, int *w, int *h);

/* Decode to a newly allocated XRGB8888 buffer (byte0 blue). Caller frees *out.
   The result is contain-fit inside max_w x max_h. stride is width*4. */
int pf_jpeg_decode_xrgb(const char *path, int max_w, int max_h,
                        uint8_t **out, int *w, int *h, int *stride);
/* Same fit as pf_jpeg_decode_xrgb. bytes are the JPEG file. Caller frees *out. */
int pf_jpeg_decode_xrgb_mem(const uint8_t *bytes, size_t len, int max_w, int max_h,
                            uint8_t **out, int *w, int *h, int *stride);

#endif
