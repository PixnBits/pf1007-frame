#ifndef PF_PLACEHOLDERS_H
#define PF_PLACEHOLDERS_H

#include <stddef.h>
#include <stdint.h>

/* Built-in screenshot JPEGs. which is 0..2 (A, B, C). portrait is 0 or 1.
   The bytes are the prescaled rendition. NULL if that slot was not generated. */
const uint8_t *pf_placeholder_jpeg(int which, int portrait, size_t *len);

#endif
