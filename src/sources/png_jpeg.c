#include "src/sources/png_jpeg.h"

#include <stdio.h>

/* Confirm the file starts with the PNG signature, then refuse it.
   See png_jpeg.h for why the vendored lodepng is not called. */
int pf_png_file_to_jpeg(const char *png_path, const char *jpeg_path) {
    FILE *f;
    unsigned char b[8];
    size_t n;
    (void)jpeg_path;
    if (!png_path) return -1;
    f = fopen(png_path, "rb");
    if (!f) return -1;
    n = fread(b, 1, sizeof b, f);
    fclose(f);
    if (n < 8) return -1;
    if (b[0] != 0x89 || b[1] != 'P' || b[2] != 'N' || b[3] != 'G' ||
        b[4] != 0x0d || b[5] != 0x0a || b[6] != 0x1a || b[7] != 0x0a)
        return -1;
    return -1;
}
