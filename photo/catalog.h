#ifndef PF_CATALOG_H
#define PF_CATALOG_H

#include <stddef.h>
#include <stdint.h>

/* One pf1007-prescale output: <stem>.land.jpg, <stem>.port.jpg, <stem>.json. */

typedef struct {
    char file[96];
    char album[64];
    char when[32];
    char land[512];
    char port[512];
} pf_cat_photo_t;

/* Sorted by stem. A photo is ready only when both renditions exist and the
   json (written last) is present and has no "error".
   Missing directory yields *n = 0 and return 0. -1 if dir is NULL or cap is invalid. */
int pf_catalog_load(const char *dir, pf_cat_photo_t *out, int cap, int *n);

/* Catalog count and the sum of existing .land.jpg and .port.jpg sizes. Sidecars are not counted. */
int pf_dir_usage(const char *dir, int *n, uint64_t *bytes);
/* Free space with sample bytes added back, clamped to the filesystem total. */
uint64_t pf_usage_free(uint64_t fs_avail, uint64_t fs_total, uint64_t sample_bytes_on_same_fs);
/* Saved count and bytes are the user directory only. Sample bytes are added to free space
   only when both directories are on the same device. -1 when statvfs fails. */
int pf_saved_usage(const char *user, const char *defaults, int *saved_n, uint64_t *saved_bytes,
                   uint64_t *free_bytes, uint64_t *total_bytes);
/* Host tests. Ignored in the frame binary. on=0 uses the directories again. */
void pf_saved_usage_test_hook(int on, int saved_n, uint64_t saved_bytes, uint64_t free_bytes,
                              uint64_t total_bytes);
/* "1,284 (3.2 GB)" and "5.1 GB free of 7.3 GB". Decimal units, tenths. MB under 1 GB. */
int pf_about_format(int saved_n, uint64_t saved_bytes, uint64_t free_bytes, uint64_t total_bytes,
                    char *saved, size_t saved_nbuf, char *space, size_t space_nbuf);

#endif
