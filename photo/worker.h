#ifndef PF_WORKER_H
#define PF_WORKER_H

#include "decoder.h"

/* 1280*800*4 == 800*1280*4. Four of these is the steady-state budget. */
enum { PF_PHOTO_FRAME_BYTES = 1280 * 800 * 4 };

typedef struct pf_worker pf_worker_t;

typedef struct {
    int ready;
    int ok;
    int w, h, stride;
    int ms;
    const uint8_t *px;
    char error[32];
} pf_worker_frame_t;

/* ops decode on a pthread, never the LVGL thread. max_w/max_h size each
   buffer; production passes 1280 and 800 (4 MB). NULL on alloc failure. */
pf_worker_t *pf_worker_create(const pf_decoder_ops_t *ops, int max_w, int max_h);
void pf_worker_destroy(pf_worker_t *w);

/* slot 0 current, 1 next, 2 prev. path NULL clears the slot.
   portrait selects the decode cap: 800x1280 or 1280x800. */
void pf_worker_request(pf_worker_t *w, int slot, const char *path, int portrait);

/* 1 when a new result is waiting. The pointer stays valid until the next
   request on that slot. */
int pf_worker_take(pf_worker_t *w, int slot, pf_worker_frame_t *out);
const char *pf_worker_last_path(const pf_worker_t *w);

/* eventfd written when a slot is published. -1 if it could not be created. */
int pf_worker_notify_fd(const pf_worker_t *w);
void pf_worker_drain(pf_worker_t *w);

/* 1 while a decode scratch buffer is allocated. Steady state is 0: the scratch
   is freed into the slot before the wake, so it is not a fifth frame buffer. */
int pf_worker_scratch_held(pf_worker_t *w);

#endif
