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

/* Patched APP1 payload (no marker, no length word) for a rendition.
   Orientation (0x0112) is forced to 1. PixelXDimension / PixelYDimension
   (0xA002 / 0xA003) are updated in place when present. IFD0's next-IFD
   pointer is cleared and the TIFF is truncated so an IFD1 thumbnail is
   dropped. GPS and the other kept IFDs stay at their original offsets.
   0 ok, 1 no Exif payload, -1 error. */
int pf_exif_rendition_app1(const uint8_t *payload, size_t n, int px, int py,
                           uint8_t *out, size_t cap, size_t *out_n);

/* GPS IFD directory followed by its out-of-line values, in address order.
   0 and *out_n set when a GPS IFD exists. 1 when it does not. -1 on error. */
int pf_exif_gps_blob(const uint8_t *jpeg, size_t n, uint8_t *out, size_t cap, size_t *out_n);

/* 1 if the GPS IFD contains tag. 0 if the IFD or the tag is absent. -1 on error. */
int pf_exif_gps_has(const uint8_t *jpeg, size_t n, int tag);

/* 0 when both 0xA002 and 0xA003 are present. 1 if either is absent. -1 on error. */
int pf_exif_pixel_size(const uint8_t *jpeg, size_t n, int *px, int *py);

/* Payload length of the first Exif APP1, not counting the marker or length word.
   0 ok, 1 none, -1 on error. */
int pf_exif_app1_size(const uint8_t *jpeg, size_t n, size_t *payload_n);

#endif
