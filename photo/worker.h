#ifndef PF_WORKER_H
#define PF_WORKER_H

#include "decoder.h"

#include <stddef.h>

/* 1280*800*4 == 800*1280*4. One plane. */
enum { PF_PHOTO_FRAME_BYTES = 1280 * 800 * 4 };

/* 3 slots (shown, next, prev) × the current orientation only × 2 planes
   (logical rendition and the panel-oriented frame). The other orientation
   is decoded into those same planes when the frame rotates. The shown
   logical buffer and its panel are the current slot, not a second copy.
   Standing pixel bytes are the budget. A landscape place may calloc one
   more frame and free it before the UI wakes. Both totals stay at or
   under PF_PHOTO_PIXEL_MAX. */
enum {
    PF_PHOTO_SLOTS = 3,
    PF_PHOTO_ORIS = 1,
    PF_PHOTO_PLANES = 2,
    PF_PHOTO_CACHE_BUDGET = PF_PHOTO_SLOTS * PF_PHOTO_ORIS * PF_PHOTO_PLANES * PF_PHOTO_FRAME_BYTES,
    PF_PHOTO_PIXEL_MAX = 32000000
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
   The worker thread lowers itself to nice 10. Decode writes the slot
   directly: there is no scratch allocation. Steady state is
   PF_PHOTO_CACHE_BUDGET bytes.
   The UI thread is not pinned. When more than one CPU is online the worker
   excludes the CPU sched_getcpu reported on the creating thread. One CPU
   is a no-op. sched_getcpu and sched_setaffinity failures are logged once
   and ignored. A UI thread that later migrates can share a core. No /sys
   write. */
pf_worker_t *pf_worker_create(const pf_decoder_ops_t *ops, int max_w, int max_h);
void pf_worker_destroy(pf_worker_t *w);

/* slot 0, 1, or 2. path NULL clears the slot. portrait selects the decode
   cap: 800x1280 or 1280x800. Each slot holds one orientation. A request for
   the other orientation decodes into the same planes. A request whose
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

/* 1 while a decode is in progress. Pixels land in the slot. Steady state is
   0, and the value is not an extra frame buffer. */
int pf_worker_scratch_held(pf_worker_t *w);

/* Bytes held by the slot cache. Never above PF_PHOTO_CACHE_BUDGET. */
size_t pf_worker_allocated(const pf_worker_t *w);

/* Nice value applied to the worker thread. 10 after a successful setpriority. */
int pf_worker_nice(const pf_worker_t *w);

/* CPU the creating thread reported. -1 until a worker has been created. */
int pf_worker_ui_cpu(void);

/* ncpu > 0 fakes _SC_NPROCESSORS_ONLN. ui_cpu >= 0 fakes the creating
   thread's CPU. fn replaces sched_setaffinity; NULL calls the real one.
   ncpu 0 and ui_cpu < 0 and fn NULL is the device path. */
void pf_worker_test_set_affinity(int ncpu, int ui_cpu,
                                 int (*fn)(int pid, size_t cpusetsize, const void *mask));
int pf_worker_test_affinity_calls(void);
/* 1 when the last mask includes cpu. */
int pf_worker_test_affinity_has(int cpu);
/* How many CPUs the last mask contained. */
int pf_worker_test_affinity_nset(void);
int pf_worker_test_pin_done(const pf_worker_t *w);
/* Hold the worker after it takes a job and before it writes the slot.
   0 releases it. Destroy releases it so join cannot block. */
void pf_worker_test_stall(int on);

/* 1 when a running worker has not stamped liveness within limit_ms.
   No worker is not stale. The idle thread stamps every 2 s. A decode
   stamps at entry and exit. Longer than the limit is fatal: the process
   restarts, the worker is not replaced in place. */
int pf_worker_live_stale(int64_t now_ms, int64_t limit_ms);
/* 1 after a UI-thread lock waited a full second. */
int pf_worker_wedged(void);
void pf_worker_test_set_live(int64_t ms, int on);
void pf_worker_test_wedge(int on);

#endif
