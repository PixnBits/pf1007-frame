/* Decode one JPEG to a raw XRGB file: uint32le width, height, stride, then pixels.
   Host and armhf builds of this file must write the same bytes. */
#include "decoder.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int put_u32(FILE *f, uint32_t v) {
    unsigned char b[4];
    b[0] = (unsigned char)(v & 255u);
    b[1] = (unsigned char)((v >> 8) & 255u);
    b[2] = (unsigned char)((v >> 16) & 255u);
    b[3] = (unsigned char)((v >> 24) & 255u);
    return fwrite(b, 1, 4, f) == 4 ? 0 : -1;
}

int main(int argc, char **argv) {
    uint8_t *px = NULL;
    int w = 0, h = 0, stride = 0;
    FILE *f;
    if (argc != 3) {
        fprintf(stderr, "usage: jpeg_pixels <in.jpg> <out.raw>\n");
        return 2;
    }
    if (pf_jpeg_decode_xrgb(argv[1], 1280, 800, &px, &w, &h, &stride) != 0 || !px) {
        fprintf(stderr, "decode failed %s\n", argv[1]);
        return 1;
    }
    f = fopen(argv[2], "wb");
    if (!f) {
        perror(argv[2]);
        free(px);
        return 1;
    }
    if (put_u32(f, (uint32_t)w) != 0 || put_u32(f, (uint32_t)h) != 0 ||
        put_u32(f, (uint32_t)stride) != 0 ||
        fwrite(px, 1, (size_t)stride * (size_t)h, f) != (size_t)stride * (size_t)h) {
        fprintf(stderr, "write failed %s\n", argv[2]);
        fclose(f);
        free(px);
        return 1;
    }
    fclose(f);
    free(px);
    return 0;
}
