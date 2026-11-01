#ifndef PF_BOOT_H
#define PF_BOOT_H

#include <stdint.h>

/* Panel-native B0, 800x1280 XRGB8888, bytes B,G,R,0, X=0.
   Eight axis-aligned bars, no anti-aliasing. stride is bytes per row. */
int pf_b0_paint(uint8_t *dst, int stride);

/* Quick-restart chain. splash_ms is a clock that does not reset on reboot
   (the frame uses CLOCK_REALTIME; CLOCK_BOOTTIME restarts at 0).
   prev_ms < 0 is the first splash. A gap greater than 30000 ms starts a new
   chain at 1. upgrade_available != 0 does not increment and is not recovery.
   Returns 1 when the chain reaches 3 and upgrade_available is 0. */
int pf_quick_step(int upgrade_available, int prev_count, int64_t prev_ms,
                  int64_t now_ms, int *out_count, int64_t *out_ms);

/* ui/upgrade_available (missing is 0) and ui/quick_restarts under the config dir.
   Not fw_printenv. Clear drops the chain after 30 s of this boot. */
int pf_boot_upgrade_available(void);
int pf_boot_quick_begin(int upgrade_available, int64_t now_ms);
void pf_boot_quick_clear(void);
/* 1 when this process incremented the counter, has not cleared it, and
   CLOCK_BOOTTIME is at least 30 s. A splash that already ended still clears. */
int pf_boot_quick_clear_due(int armed, int already_cleared, int64_t boot_ms);
/* Screen after the splash. recovery wins, and only when upgrade did not
   suppress the counter. Otherwise 20, 20e, or 01. */
const char *pf_boot_landing(int recovery, int setup_done, int have_photos);

/* Splash session. mono is CLOCK_MONOTONIC. boot is CLOCK_BOOTTIME.
   B1 at first frame + 1 s if not ready. B2 when boot >= 18 s.
   Two fingers anywhere for 10 s (150 ms drop debounce). Motion does not cancel.
   A third finger still cancels. The splash stays up to 15 s only while a hold
   runs, and does not wait when nobody is touching it. */
typedef struct pf_splash pf_splash_t;

typedef enum {
    PF_SPLASH_B0 = 0,
    PF_SPLASH_B1,
    PF_SPLASH_B2,
    PF_SPLASH_DONE,
    PF_SPLASH_RECOVERY
} pf_splash_phase_t;

pf_splash_t *pf_splash_new(void);
void pf_splash_free(pf_splash_t *s);
void pf_splash_begin(pf_splash_t *s, int64_t t_mono);
/* Hold the splash on B1 after load finishes. begin() clears it.
   A two-finger recovery hold still reaches recovery. */
void pf_splash_set_boothold(pf_splash_t *s, int on);
void pf_splash_fingers(pf_splash_t *s, int64_t t_mono, int id, int x, int y, int down);
void pf_splash_tick(pf_splash_t *s, int64_t t_mono, int64_t t_boot, int load_done);
pf_splash_phase_t pf_splash_phase(const pf_splash_t *s);
const char *pf_splash_screen(const pf_splash_t *s);
int pf_splash_hold_live(const pf_splash_t *s);
void pf_splash_hold_geom(const pf_splash_t *s, int64_t now, int screen_w, int screen_h,
                         int *x, int *y, int *fill);
/* UINT32_MAX when the splash is not waiting on a timer. */
uint32_t pf_splash_next_ms(const pf_splash_t *s, int64_t t_mono, int64_t t_boot);

#endif
