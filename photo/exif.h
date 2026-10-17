#ifndef PF_EXIF_H
#define PF_EXIF_H

#include <stddef.h>
#include <stdint.h>

/* Minimal APP1/TIFF reader for Orientation (0x0112) and DateTimeOriginal
   (0x9003). No other tags. orientation is 1 when the tag is absent.
   datetime is an empty string when the tag is absent. Returns 0 when an
   Exif APP1 was found (tags optional), -1 when the file has no Exif. */
int pf_exif_read(const uint8_t *jpeg, size_t n, int *orientation, char *datetime, size_t dt_n);

/* "YYYY:MM:DD HH:MM:SS" -> "July 2024". Returns 0 on success. */
int pf_exif_month_year(const char *datetime, char *out, size_t n);

/* Build an APP1 Exif segment (marker included) for tests and fixtures. */
int pf_exif_app1(int orientation, const char *datetime, uint8_t *out, size_t cap, size_t *out_n);

#endif
