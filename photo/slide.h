#ifndef PF_SLIDE_H
#define PF_SLIDE_H

#include "input.h"

#include <stddef.h>
#include <stdint.h>

/* Slideshow policy: zones, the 8 s bar, debounce, prefetch, history of 50,
   loading chip, and the once-per-hour failure chip. No LVGL calls. */

typedef struct pf_slide pf_slide_t;

typedef enum {
    PF_ZONE_NONE = 0,
    PF_ZONE_PREV,
    PF_ZONE_CENTRE,
    PF_ZONE_NEXT
} pf_zone_t;

typedef enum {
    PF_TAP_IGNORED = 0,
    PF_TAP_DROPPED,
    PF_TAP_PREV,
    PF_TAP_NEXT,
    PF_TAP_BAR_SHOW,
    PF_TAP_BAR_HIDE,
    PF_TAP_PAUSE
} pf_tap_result_t;

typedef enum {
    PF_VIEW_PHOTO = 0,
    PF_VIEW_BAR,
    PF_VIEW_LOADING,
    PF_VIEW_WIFI,
    PF_VIEW_SYNC,
    PF_VIEW_FAIL,
    PF_VIEW_PAUSED,
    PF_VIEW_CAPTION,
    PF_VIEW_EMPTY,
    PF_VIEW_SAMPLE
} pf_slide_view_t;

typedef enum {
    PF_GEST_NONE = 0,
    PF_GEST_TAP,
    PF_GEST_SWIPE_NEXT,
    PF_GEST_SWIPE_PREV,
    PF_GEST_CANCEL
} pf_gest_kind_t;

typedef struct {
    int tracking;
    int second;
    int x0, y0, x, y;
    int64_t t0;
} pf_gesture_t;

typedef struct {
    char file[96];
    char album[64];
    char error[32];
    int ms;
} pf_slide_log_t;

pf_slide_t *pf_slide_new(int n);
void pf_slide_free(pf_slide_t *s);

void pf_slide_set_instant(pf_slide_t *s, int on);
void pf_slide_set_portrait(pf_slide_t *s, int portrait);
void pf_slide_set_interval(pf_slide_t *s, int interval_s);
void pf_slide_set_captions(pf_slide_t *s, int mode);
void pf_slide_set_paused(pf_slide_t *s, int paused);
/* Arm the 10 s paused chip. The flag alone does not show 20p. */
void pf_slide_pause_show(pf_slide_t *s, int64_t now);
/* Re-arm that chip while still paused (screen on, a waking touch, leaving Settings). */
void pf_slide_pause_wake(pf_slide_t *s, int64_t now);
/* 1 when this side report repeats the same zone inside the bounce window. */
int pf_slide_side_dup(const pf_slide_t *s, int64_t now, int dir);
/* Record an accepted side step so the bounce window starts. dir +1 or -1. */
void pf_slide_note_side(pf_slide_t *s, int64_t now, int dir);
/* Shuffle uses ids only when on is 1 and an order is installed.
   Otherwise forward and wrap follow catalog order 0..n-1. n<=0 clears. */
void pf_slide_set_shuffle(pf_slide_t *s, int on);
void pf_slide_set_order(pf_slide_t *s, const int *ids, int n);
void pf_slide_set_link(pf_slide_t *s, int wifi_ok, int sync_ok, int64_t now);
/* 20s from the status file. problem 1 shows immediately and stays until
   problem 0. Wi-Fi from pf_slide_set_link still wins while the link is down.
   The 10 s chip is only "Can't show some photos". */
void pf_slide_sync_problem(pf_slide_t *s, int problem, int64_t now);
void pf_slide_set_meta(pf_slide_t *s, int index, const char *file, const char *album);
/* EXIF DateTimeOriginal, "YYYY:MM:DD HH:MM:SS". Empty omits the date line. */
void pf_slide_set_when(pf_slide_t *s, int index, const char *datetime);
const char *pf_slide_album_at(const pf_slide_t *s, int index);
const char *pf_slide_when_at(const pf_slide_t *s, int index);
/* line 0 is the album, line 1 is "July 2024". 0 writes a non-empty line. -1 if empty. */
int pf_slide_caption_line(const pf_slide_t *s, int index, int line, char *out, size_t n);
/* Landscape and portrait rendition paths. Does not change the display name. */
void pf_slide_set_renditions(pf_slide_t *s, int index, const char *land, const char *port);
/* Built-in sample. Drives the 20x chip, the sample bar, and caption suppression. */
void pf_slide_set_sample(pf_slide_t *s, int index, int sample);
int pf_slide_is_sample(const pf_slide_t *s, int index);
int pf_slide_any_sample(const pf_slide_t *s);
int pf_slide_user_count(const pf_slide_t *s);
/* Append. Dedup by landscape path, else by file name. -1 when full.
   A non-sample added while a sample decode is in flight retargets that decode. */
int pf_slide_add(pf_slide_t *s, const char *file, const char *album,
                 const char *land, const char *port, int sample);
/* Drop non-sample photos whose landscape path is not listed.
   The photo on screen stays until the next commit and is not playable.
   A listed path clears that hold. Returns how many were dropped or changed. */
int pf_slide_reconcile(pf_slide_t *s, const char *const *lands, int nlands);
/* Drop non-sample photos whose landscape path is listed, including the one
   on screen. Returns how many were dropped. */
int pf_slide_drop_lands(pf_slide_t *s, const char *const *lands, int nlands);
int pf_slide_retired(const pf_slide_t *s, int index);
/* Arm 20x when none has been shown, or the last one was at least an hour ago.
   A sample already on screen starts the 10 s window immediately.
   A second resume inside that hour does not show the chip. */
void pf_slide_resume(pf_slide_t *s, int64_t now);
/* Slideshow after Settings. Bar hidden, with no interval restart from the
   hide. Drops the finger latch, the queued step, zone-tap debounce, and an
   in-flight decode so time in Settings cannot advance the show.
   Arms one full current interval from now, and a Briefly caption as if the
   photo had just changed. A pause leaves no interval timer.
   The shown photo is kept when it is still playable. A removed one jumps to
   the next playable user photo in catalog order. Returns 1 when none remain
   and the caller should show samples. */
int pf_slide_return_clean(pf_slide_t *s, int64_t now);
/* Restart the 10 s chip from the moment the sample frame is on screen.
   No effect unless this commit is still waiting for that copy, or the
   photo on screen is no longer a sample. */
void pf_slide_note_presented(pf_slide_t *s, int64_t now);
/* 1 when the interval is due, including a one-photo show that would not move. */
int pf_slide_auto_due(const pf_slide_t *s, int64_t now);
void pf_slide_note_cache(pf_slide_t *s, int dir, int id);

int pf_caption_ms(int interval_s, int mode);

/* zone_bottom < 0 means the full height. Thirds are floor splits. */
pf_zone_t pf_zone_at(int logical_w, int zone_bottom, int x, int y);
pf_zone_t pf_zone_for_rot(pf_rot_t rot, int bar_up, int lx, int ly);

pf_tap_result_t pf_slide_zone_tap(pf_slide_t *s, int64_t now, int x, int y);
/* dir +1 next, -1 previous. No zone debounce. Restarts the bar on a real move. */
pf_tap_result_t pf_slide_go(pf_slide_t *s, int64_t now, int dir);
/* which: -1 previous, 0 pause/play, +1 next. Pause works while a photo is loading. */
pf_tap_result_t pf_slide_button(pf_slide_t *s, int64_t now, int which);

/* ok=0 or ms>5000 marks the photo bad and skips in the same direction. */
void pf_slide_decode_done(pf_slide_t *s, int64_t now, int ok, const char *err, int ms);
int pf_slide_tick(pf_slide_t *s, int64_t now);
/* Ms until the next slideshow deadline. UINT32_MAX means none. 0 means due. */
uint32_t pf_slide_next_ms(const pf_slide_t *s, int64_t now);

int pf_slide_loading(const pf_slide_t *s, int64_t now);
pf_slide_view_t pf_slide_view(const pf_slide_t *s, int64_t now);
const char *pf_slide_screen(const pf_slide_t *s, int64_t now);

int pf_slide_count(const pf_slide_t *s);
int pf_slide_index(const pf_slide_t *s);
int pf_slide_back(const pf_slide_t *s);
int pf_slide_shown(const pf_slide_t *s);
/* Next in the current order. Wraps to the first playable photo. */
int pf_slide_prefetch_next(const pf_slide_t *s);
/* Next automatic photo. Wraps. Same target as next while manual wrap is on. */
int pf_slide_prefetch_auto(const pf_slide_t *s);
/* Shown history, then the last playable photo of the current order. */
int pf_slide_prefetch_prev(const pf_slide_t *s);
int pf_slide_bar_up(const pf_slide_t *s, int64_t now);
/* down 1: finger landed on the slideshow. A band that has not been cleared
   yet is latched and its 8 s restarts. down 0: finger-up. The 8 s refreshes
   when that latched band is still up. down -1: drop the contact without a
   new touch, when a two-finger hold takes the gesture. */
void pf_slide_finger(pf_slide_t *s, int64_t now, int down);
int64_t pf_slide_bar_until(const pf_slide_t *s);
int64_t pf_slide_last_zone_ms(const pf_slide_t *s);
int pf_slide_pending(const pf_slide_t *s);
/* Held step while a decode is in flight. 0 none, +1 next, -1 previous. */
int pf_slide_queued(const pf_slide_t *s);
int pf_slide_recode(const pf_slide_t *s);
int pf_slide_cache_next(const pf_slide_t *s);
int pf_slide_cache_prev(const pf_slide_t *s);
int pf_slide_paused(const pf_slide_t *s);
int pf_slide_bad(const pf_slide_t *s, int index);
int pf_slide_log_count(const pf_slide_t *s);
const pf_slide_log_t *pf_slide_log_at(const pf_slide_t *s, int i);
const char *pf_slide_path(const pf_slide_t *s, int index, int portrait);

void pf_gesture_init(pf_gesture_t *g);
pf_gest_kind_t pf_gesture_pointer(pf_gesture_t *g, int64_t t, int x, int y, int down, int n_fingers);

#endif
