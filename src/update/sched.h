#ifndef PF_UPDATE_SCHED_H
#define PF_UPDATE_SCHED_H

#include <stdint.h>

/* Pure schedule. No clock read and no I/O. The caller passes the time,
   the gates, and 8 jitter bytes from pf_random (NULL is eight zero bytes).
   Bytes 0..3 are a little-endian uint32. 0 maps to 0 ms and 4294967295
   maps to the full span, inclusive. That span is 0..10 min on the first
   check and 0..60 min on a daily interval. Bytes 4..7 are the boot value
   mixed into the install window. The window does not use bytes 0..3.
   A zeroed check_on waits unless check_now is set. A manual check while
   Off still needs the clock, the link, and an idle UI. It offers a staged
   update and does not install it. The product default (check on, tap-only off)
   is applied by the service when the setting is absent, not by a zeroed
   struct here. */

enum {
    PF_UPD_FIRST_MS = 600000,
    PF_UPD_FIRST_JITTER_MS = 600000,
    PF_UPD_DAY_MS = 86400000,
    PF_UPD_DAY_JITTER_MS = 3600000,
    PF_UPD_BACKOFF_15M_MS = 900000,
    PF_UPD_BACKOFF_1H_MS = 3600000,
    PF_UPD_BACKOFF_6H_MS = 21600000,
    /* Automatic install waits until the UI has been quiet this long. */
    PF_UPD_TOUCH_IDLE_MS = 600000
};

typedef enum {
    PF_UPD_WAIT = 0,
    PF_UPD_CHECK,
    PF_UPD_DOWNLOAD,
    PF_UPD_INSTALL_NOW,
    PF_UPD_OFFER_ONLY
} pf_upd_action;

typedef struct {
    int check_on;
    int tap_only;
} pf_upd_settings;

typedef struct {
    int64_t last_check_wall;
    int64_t last_ok_wall;
    int fail_count;
    int64_t next_check_mono; /* 0 means unset, not a deadline */
    int staged_ready;
    unsigned char staged_manifest_hash[32];
    int have_staged_hash;
    unsigned char rejected[32];
    int have_rejected;
} pf_upd_sched_state;

typedef struct {
    int64_t now_mono_ms;
    int64_t now_wall; /* trusted only; the caller already gated it */
    int local_hour;   /* 0..23, anything else is outside the window */
    int local_min;    /* 0..59 */
    int clock_trusted;
    int link_up;
    int sync_busy;
    int ui_idle;
    /* Monotonic milliseconds since the last touch or key. A recent touch
       keeps an automatic install at OFFER_ONLY. A tap is not gated by this. */
    int64_t ms_since_input;
    int check_now; /* bypasses the timer only */
    int tap;
    int need_download;
    pf_upd_settings settings;
    pf_upd_sched_state state;
    const unsigned char *jitter;
} pf_upd_sched_in;

typedef struct {
    pf_upd_action action;
    int64_t wait_ms;
    int64_t next_check_mono;
    int64_t interval_ms;
} pf_upd_sched_out;

void pf_upd_sched(const pf_upd_sched_in *in, pf_upd_sched_out *out);

#endif
