#ifndef PF_WIFI_SCHED_H
#define PF_WIFI_SCHED_H

#include "backend.h"

#include <stdint.h>

/* Pre-scan scheduler. No LVGL. The fake backend supplies scripted passes.
   Passive on 01, and on 02/36 when boot lands there. Another passive pass
   10 s after each finish while 01/02/02e/36 is showing. Stops on other
   screens, after a successful connect, and while the screen is off.
   36 still scans after connect. Active only for Scan again and the one
   confirmation before 02e. */

typedef enum {
    PF_WIFI_OTHER = 0,
    PF_WIFI_01,
    PF_WIFI_02,
    PF_WIFI_02E,
    PF_WIFI_36,
    PF_WIFI_04
} pf_wifi_scr_t;

typedef struct pf_wifi_sched pf_wifi_sched_t;

typedef struct {
    char ssid[64];
    be_sec_t sec;
    int disabled;
    char reason[64];
    int dbm;
    int level; /* icon 0..3 */
    int stale;
    int64_t last_seen;
} pf_wifi_row_t;

pf_wifi_sched_t *pf_wifi_sched_new(void);
void pf_wifi_sched_free(pf_wifi_sched_t *s);

void pf_wifi_sched_set_screen(pf_wifi_sched_t *s, int64_t now, pf_wifi_scr_t scr, int screen_off);
void pf_wifi_sched_set_finger(pf_wifi_sched_t *s, int64_t now, int down);
void pf_wifi_sched_page_change(pf_wifi_sched_t *s, int64_t now);
void pf_wifi_sched_scan_again(pf_wifi_sched_t *s, int64_t now);
void pf_wifi_sched_connect_ok(pf_wifi_sched_t *s);
void pf_wifi_sched_tick(pf_wifi_sched_t *s, int64_t now);

int pf_wifi_sched_rows(const pf_wifi_sched_t *s, pf_wifi_row_t *out, int cap);
int pf_wifi_sched_show_list(const pf_wifi_sched_t *s);
int pf_wifi_sched_still_looking(const pf_wifi_sched_t *s);
/* Cache empty or at least 2 minutes old, until the pass (including confirmation) ends. */
int pf_wifi_sched_looking(const pf_wifi_sched_t *s);
/* 0 while looking, including the confirmation before 02e. 1 on 02e and on a fresh list. */
int pf_wifi_sched_scan_enabled(const pf_wifi_sched_t *s);
/* Type a name stays a hit on the looking screen. */
int pf_wifi_sched_type_name_enabled(const pf_wifi_sched_t *s);
/* 02e, looking, scanning, or the list. */
const char *pf_wifi_sched_list_screen(const pf_wifi_sched_t *s);
int pf_wifi_sched_allow_02e(const pf_wifi_sched_t *s);
int pf_wifi_sched_radio_error(const pf_wifi_sched_t *s);
int pf_wifi_sched_scanning(const pf_wifi_sched_t *s);
/* "Still looking for networks", "Looking for Wi-Fi", or NULL. */
const char *pf_wifi_sched_status(const pf_wifi_sched_t *s);
int pf_wifi_level(int dbm);

#endif
