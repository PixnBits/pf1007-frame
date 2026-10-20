#ifndef PF_PRESCALE_H
#define PF_PRESCALE_H

/* Two contain-fit renditions of each JPEG: <=1280x800 and <=800x1280.
   The UI never scales. DCT scale is the smallest M/8 whose oriented output
   is still at least the fit size (the 4000x3000 example). */

int pf_contain_fit(int src_w, int src_h, int box_w, int box_h, int *fit_w, int *fit_h);

/* Contain-fit src into the box and centre it. x/y is the top-left of the fitted rect. */
int pf_letterbox_place(int box_w, int box_h, int src_w, int src_h,
                       int *x, int *y, int *fit_w, int *fit_h);

/* Cache JPEG quality. Default 90. EXIF orientation is baked into the pixels.
   Unless keep-exif is on, the file itself has no orientation tag. */
int pf_prescale_jpeg_quality(void);
void pf_prescale_set_quality(int quality);

/* Default 0. When on, a rendition keeps a patched copy of the source APP1
   Exif. User photos stay off unless a caller sets this. */
void pf_prescale_set_keep_exif(int on);

/* Returns M in 1..8. Writes the contain-fit size after EXIF orientation. */
int pf_prescale_dct_m(int raw_w, int raw_h, int orient, int box_w, int box_h,
                      int *fit_w, int *fit_h);

/* One JPEG. Writes <out_dir>/<stem>.land.jpg, .port.jpg, and .json.
   Returns 0 on a rendition pair, -1 on a bad file (an error sidecar is still written). */
int pf_prescale_file(const char *src, const char *out_dir, const char *stem, const char *album);

/* Error json, temp then rename. No-op when the json is already there. */
int pf_prescale_mark_failed(const char *out_dir, const char *stem, const char *file);

/* .heic / .heif names seen by the last pf_prescale_dir. Not failed photos. */
int pf_prescale_unsupported(void);

/* Scan src_dir (and one level of subfolders). Album is the folder name.
   Skips names ending in .land.jpg / .port.jpg. pause() non-zero stops early.
   Returns 0 if the directory opened, -1 if it did not. */
int pf_prescale_dir(const char *src_dir, const char *out_dir,
                    int (*pause)(void *ud), void *ud, int *wrote, int *failed);

#endif
