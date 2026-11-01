#ifndef PF_SHOW_H
#define PF_SHOW_H

#include "decoder.h"
#include "slide.h"

#include <stdint.h>

/* Slideshow over a prescale directory. No LVGL.
   pump applies a finished decode and the new frame before it returns,
   so the loading chip and the photo swap are one refresh. */

typedef struct pf_show pf_show_t;

/* 0 welcome, 1 slideshow, 2 empty.
   Slideshow when the user directory or the built-in defaults have renditions.
   20e is only when setup is done and both counts are 0. */
int pf_boot_choice(int setup_done, int nuser, int ndefaults);

/* PF_DEFAULTS_DIR, or /usr/share/pf1007/defaults. */
const char *pf_defaults_dir(void);
/* 1 when the directory has at least one rendition. Missing is 0. */
int pf_dir_has_photos(const char *dir);
/* origin: 0 none, 1 user directory, 2 defaults. */
int pf_show_pick(int setup_done, const char *user_dir, const char *defaults_dir, int *origin);

/* ops NULL uses the JPEG decoder. A missing directory is an empty show, not an error.
   NULL only when memory or the worker cannot be created. */
pf_show_t *pf_show_open(const char *dir, const pf_decoder_ops_t *ops);
void pf_show_close(pf_show_t *sh);

pf_slide_t *pf_show_slide(pf_show_t *sh);
int pf_show_count(const pf_show_t *sh);
/* Mark every photo currently in the show. Used for built-in defaults. */
void pf_show_set_samples(pf_show_t *sh, int on);
/* Append renditions from dir. Dedup by landscape path. Does not change the photo on screen.
   Returns how many photos were added. */
int pf_show_offer(pf_show_t *sh, const char *dir);
/* Drop user photos the directory no longer has, and invalidate decode slots
   for those paths. The frame already on screen stays until the next change.
   A missing directory drops every user photo. */
int pf_show_sync(pf_show_t *sh, const char *dir);
/* Drop these landscape paths now, including the photo on screen and the
   prefetched neighbour. Samples stay. Clears a shown frame for a dropped path. */
void pf_show_drop_lands(pf_show_t *sh, const char *const *lands, int nlands);
/* When set, pump does not start the sample chip. pf_show_presented does,
   after the frame has been flushed. Prefetch of the neighbour photos waits
   until pf_show_arm_prefetch, which runs after that present. */
void pf_show_defer_present(pf_show_t *sh, int on);
void pf_show_presented(pf_show_t *sh, int64_t now);
/* Start the neighbour prefetch. Call only after the present has finished. */
void pf_show_arm_prefetch(pf_show_t *sh, int64_t now);
unsigned pf_show_decode_requests(const pf_show_t *sh);
int pf_show_index(const pf_show_t *sh);

int pf_show_pump(pf_show_t *sh, int64_t now);
/* 1 landscape (1280x800 cap), or portrait renditions (800x1280 cap).
   Drops the show's slot metadata. The other orientation is not cached;
   the next pump decodes it once. */
void pf_show_set_portrait(pf_show_t *sh, int portrait);
/* Cache planes plus any show-owned copy of the shown frame. The shown
   logical buffer and panel alias the current slot, so this is the budget
   once the worker exists. Above PF_PHOTO_PIXEL_MAX is a failure. */
size_t pf_show_pixel_bytes(const pf_show_t *sh);
/* 1 while a decode is in progress. The slot is the only buffer. */
int pf_show_scratch_held(pf_show_t *sh);
/* 1 when a slot has been requested and not yet applied. The worker may
   not be holding scratch yet. */
int pf_show_inflight(const pf_show_t *sh);
/* 1 when the cache is exactly PF_PHOTO_CACHE_BUDGET, no decode is in
   progress, and each distinct neighbour (next, and previous when it is a
   different photo) is cached in panel orientation. */
int pf_show_cache_bound(pf_show_t *sh);
/* Wait for the worker eventfd. Does not apply the result. */
int pf_show_wait(const pf_show_t *sh, int timeout_ms);
int pf_show_notify_fd(const pf_show_t *sh);
void pf_show_drain(pf_show_t *sh);

pf_tap_result_t pf_show_tap(pf_show_t *sh, int64_t now, int x, int y);
pf_tap_result_t pf_show_go(pf_show_t *sh, int64_t now, int dir);
pf_tap_result_t pf_show_button(pf_show_t *sh, int64_t now, int which);

const char *pf_show_screen(const pf_show_t *sh, int64_t now);
int pf_show_loading(const pf_show_t *sh, int64_t now);
uint32_t pf_show_next_ms(const pf_show_t *sh, int64_t now);

/* 0 and fills the current frame. -1 when no photo is on screen yet. */
int pf_show_frame(const pf_show_t *sh, const uint8_t **px, int *w, int *h, int *stride);
/* 0 and fills the panel-oriented copy (800x1280). -1 when that copy is not ready.
   The present then copies these bytes. A miss falls back to the logical rotate. */
int pf_show_panel(const pf_show_t *sh, const uint8_t **px, int *w, int *h, int *stride);

#endif
