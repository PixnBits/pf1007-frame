#ifndef PF_WORKER_H
#define PF_WORKER_H

#include "decoder.h"

#include <stddef.h>

/* 1280*800*4 == 800*1280*4. One plane. */
enum { PF_PHOTO_FRAME_BYTES = 1280 * 800 * 4 };

/* 3 slots (current, next, prev) × 2 orientations × 2 planes
   (logical rendition and the panel-oriented frame). */
enum {
    PF_PHOTO_SLOTS = 3,
    PF_PHOTO_ORIS = 2,
    PF_PHOTO_PLANES = 2,
    PF_PHOTO_CACHE_BUDGET = PF_PHOTO_SLOTS * PF_PHOTO_ORIS * PF_PHOTO_PLANES * PF_PHOTO_FRAME_BYTES
};

typedef struct pf_worker pf_worker_t;

typedef struct {
    int ready;
    int ok;
    int w, h, stride;
    int ms;
    const uint8_t *px;
    const uint8_t *panel;
    int panel_w, panel_h, panel_stride;
    char error[32];
} pf_worker_frame_t;

/* ops decode on a pthread, never the LVGL thread. max_w/max_h size each
   logical buffer; production passes 1280 and 800 (4 MB). NULL on alloc failure.
   The worker thread lowers itself to nice 10. Steady state is
   PF_PHOTO_CACHE_BUDGET bytes, not a scratch buffer. */
pf_worker_t *pf_worker_create(const pf_decoder_ops_t *ops, int max_w, int max_h);
void pf_worker_destroy(pf_worker_t *w);

/* slot 0 current, 1 next, 2 prev. path NULL clears that orientation's slot.
   portrait selects the decode cap: 800x1280 or 1280x800. The other
   orientation's cache for this slot is left in place. A request whose
   pixels are already cached does not decode again. */
/* 1 when a decode was queued. 0 when the slot already holds path, or the
   arguments are unusable. A hit does not rotate or decode again. */
int pf_worker_request(pf_worker_t *w, int slot, const char *path, int portrait);

/* 1 when a new result is waiting for the slot's active orientation.
   The pointers stay valid until the next request on that slot and orientation. */
int pf_worker_take(pf_worker_t *w, int slot, pf_worker_frame_t *out);

/* 1 when this slot already holds path in that orientation. Does not decode. */
int pf_worker_cached(pf_worker_t *w, int slot, int portrait, const char *path,
                     pf_worker_frame_t *out);

const char *pf_worker_last_path(const pf_worker_t *w);

/* eventfd written when a slot is published. -1 if it could not be created. */
int pf_worker_notify_fd(const pf_worker_t *w);
void pf_worker_drain(pf_worker_t *w);

/* 1 while a decode scratch buffer is allocated. Steady state is 0: the scratch
   is freed into the slot before the wake, so it is not an extra frame buffer. */
int pf_worker_scratch_held(pf_worker_t *w);

/* Bytes held by the slot cache. Never above PF_PHOTO_CACHE_BUDGET. */
size_t pf_worker_allocated(const pf_worker_t *w);

/* Nice value applied to the worker thread. 10 after a successful setpriority. */
int pf_worker_nice(const pf_worker_t *w);

#endif
