#ifndef PF_CATALOG_H
#define PF_CATALOG_H

/* One pf1007-prescale output: <stem>.land.jpg, <stem>.port.jpg, <stem>.json. */

typedef struct {
    char file[96];
    char album[64];
    char when[32];
    char land[512];
    char port[512];
} pf_cat_photo_t;

/* Sorted by stem. Skips an error sidecar and a stem with no landscape rendition.
   Missing directory yields *n = 0 and return 0. -1 if dir is NULL or cap is invalid. */
int pf_catalog_load(const char *dir, pf_cat_photo_t *out, int cap, int *n);

#endif
