#ifndef PF_PNG_JPEG_H
#define PF_PNG_JPEG_H

/* PNG is recognised and then refused.
   LVGL's vendored lodepng is compiled only when LV_USE_LODEPNG is on, and
   that fork returns an lv_draw_buf rather than raw pixels. Turning it on
   would also register an image decoder from lv_init. There is no other
   pinned PNG decoder. A JPEG thumbnail body never reaches this function:
   the fetcher decides from the response bytes. A real PNG body is skipped
   and the caller logs why. Returns -1. jpeg_path is unused. */
int pf_png_file_to_jpeg(const char *png_path, const char *jpeg_path);

#endif
