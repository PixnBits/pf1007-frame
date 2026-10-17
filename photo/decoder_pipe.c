#include "decoder.h"

/* Sandboxed HEIC is not built. The ops exist so the worker can be pointed at
   them later. See decoder.h for the pipe header. */

static int pipe_open(pf_decoder_t *d, const char *path) {
    (void)d;
    (void)path;
    return -1;
}

static int pipe_decode(pf_decoder_t *d, uint8_t *xrgb, int stride,
                       int max_w, int max_h, int *out_w, int *out_h) {
    (void)d;
    (void)xrgb;
    (void)stride;
    (void)max_w;
    (void)max_h;
    (void)out_w;
    (void)out_h;
    return -1;
}

static void pipe_close(pf_decoder_t *d) { (void)d; }

const pf_decoder_ops_t pf_decoder_pipe_ops = {
    "pipe",
    pipe_open,
    pipe_decode,
    pipe_close
};
