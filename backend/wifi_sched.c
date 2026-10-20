#include "wifi_sched.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PF_WIFI_CAP 32
#define PF_WIFI_FRESH_MS 120000
#define PF_WIFI_CADENCE_MS 10000

struct pf_wifi_sched {
    pf_wifi_scr_t scr;
    int screen_off;
    int finger;
    int campaign_stopped;
    int pass_on;
    int pass_kind;
    int have_cache;
    int64_t cache_ms;
    int64_t next_at;
    int64_t last_now;
    int view_pending;
    int scan_again;
    int resort_when_active_done;
    int pending_rebuild;
    int passive_empty;
    int confirm_empty;
    int confirm_done;
    int confirm_inflight;
    int radio_error;
    pf_wifi_row_t rows[PF_WIFI_CAP];
    int nrows;
};

static const char *g_sort_first;

int pf_wifi_level(int dbm) {
    if (dbm >= -55) return 3;
    if (dbm >= -67) return 2;
    if (dbm >= -75) return 1;
    return 0;
}

pf_wifi_sched_t *pf_wifi_sched_new(void) {
    return (pf_wifi_sched_t *)calloc(1, sizeof(pf_wifi_sched_t));
}

void pf_wifi_sched_free(pf_wifi_sched_t *s) { free(s); }

static int scan_screen(pf_wifi_scr_t scr) {
    return scr == PF_WIFI_01 || scr == PF_WIFI_02 || scr == PF_WIFI_02E || scr == PF_WIFI_36;
}

static int may_scan(const pf_wifi_sched_t *s) {
    if (!s || s->screen_off) return 0;
    if (s->scr == PF_WIFI_36) return 1;
    if (s->campaign_stopped) return 0;
    return scan_screen(s->scr);
}

static int fresh(const pf_wifi_sched_t *s, int64_t now) {
    if (!s->have_cache) return 0;
    if (now < s->cache_ms) return 1;
    return now - s->cache_ms < PF_WIFI_FRESH_MS;
}

static void start_scan(pf_wifi_sched_t *s, int64_t now, int kind) {
    if (be_wifi_scan_start(kind, now) != BE_OK) {
        s->radio_error = 1;
        s->pass_on = 0;
        return;
    }
    s->pass_on = 1;
    s->pass_kind = kind;
    s->next_at = 0;
}

static int find_row(const pf_wifi_sched_t *s, const char *ssid) {
    int i;
    for (i = 0; i < s->nrows; i++) {
        if (strcmp(s->rows[i].ssid, ssid) == 0) return i;
    }
    return -1;
}

static void merge_pass(pf_wifi_sched_t *s, int64_t now, const be_wifi_ap_t *aps, int n) {
    int i;
    for (i = 0; i < n; i++) {
        int at = find_row(s, aps[i].ssid);
        pf_wifi_row_t *row;
        if (at < 0) {
            if (s->nrows >= PF_WIFI_CAP) continue;
            at = s->nrows++;
            memset(&s->rows[at], 0, sizeof s->rows[at]);
            snprintf(s->rows[at].ssid, sizeof s->rows[at].ssid, "%s", aps[i].ssid);
        }
        row = &s->rows[at];
        row->sec = aps[i].sec;
        row->disabled = aps[i].disabled;
        snprintf(row->reason, sizeof row->reason, "%s", aps[i].reason);
        row->dbm = aps[i].dbm;
        row->level = pf_wifi_level(row->dbm);
        row->last_seen = now;
    }
}

static int row_cmp(const void *va, const void *vb) {
    const pf_wifi_row_t *a = va;
    const pf_wifi_row_t *b = vb;
    if (g_sort_first && g_sort_first[0]) {
        int af = strcmp(a->ssid, g_sort_first) == 0;
        int bf = strcmp(b->ssid, g_sort_first) == 0;
        if (af != bf) return bf - af;
    }
    if (a->dbm != b->dbm) return (a->dbm < b->dbm) ? 1 : -1;
    return strcmp(a->ssid, b->ssid);
}

static void rebuild(pf_wifi_sched_t *s, int64_t now) {
    int i, w = 0;
    char ssid[64];
    int connected = 0;
    if (s->finger) {
        s->pending_rebuild = 1;
        return;
    }
    for (i = 0; i < s->nrows; i++) {
        int64_t age = now - s->rows[i].last_seen;
        /* last_seen ahead of now is not a fresh scan. A backwards test
           clock used to keep those rows forever (age < 0). */
        if (age < 0 || age >= 60000) continue;
        if (w != i) s->rows[w] = s->rows[i];
        w++;
    }
    s->nrows = w;
    ssid[0] = 0;
    g_sort_first = NULL;
    if (s->scr == PF_WIFI_36 &&
        be_wifi_status(&connected, ssid, sizeof ssid) == BE_OK && connected && ssid[0])
        g_sort_first = ssid;
    if (s->nrows > 1)
        qsort(s->rows, (size_t)s->nrows, sizeof s->rows[0], row_cmp);
    g_sort_first = NULL;
    s->pending_rebuild = 0;
}

static void on_pass(pf_wifi_sched_t *s, int64_t now, be_status_t st,
                    const be_wifi_ap_t *aps, int n) {
    int kind = s->pass_kind;
    s->pass_on = 0;
    if (st != BE_OK) {
        s->radio_error = 1;
        s->confirm_inflight = 0;
        s->scan_again = 0;
        s->view_pending = 0;
        s->passive_empty = 0;
        s->confirm_empty = 0;
        s->confirm_done = 0;
        s->resort_when_active_done = 0;
        s->next_at = 0;
        return;
    }
    s->radio_error = 0;
    s->have_cache = 1;
    s->cache_ms = now;
    if (n > 0) {
        s->confirm_done = 0;
        s->confirm_empty = 0;
    }
    merge_pass(s, now, aps, n);
    if (kind == BE_SCAN_PASSIVE) {
        s->passive_empty = (n == 0);
        if (n == 0 && may_scan(s) && !(s->confirm_done && s->confirm_empty)) {
            s->confirm_inflight = 1;
            start_scan(s, now, BE_SCAN_ACTIVE);
        } else if (may_scan(s) && !s->pass_on) {
            s->next_at = now + PF_WIFI_CADENCE_MS;
        }
    } else {
        if (s->confirm_inflight) {
            s->confirm_inflight = 0;
            s->confirm_done = 1;
            s->confirm_empty = (n == 0);
        }
        if (s->scan_again) {
            s->scan_again = 0;
            if (s->resort_when_active_done) {
                rebuild(s, now);
                s->resort_when_active_done = 0;
            }
        }
        if (may_scan(s) && !s->pass_on) s->next_at = now + PF_WIFI_CADENCE_MS;
    }
    if (s->view_pending && !s->pass_on) s->view_pending = 0;
}

/* Poll a pass that is still marked running. A finished pass is merged.
   A backend that is no longer scanning and has no result (a replaced
   script, or a scan that vanished) must not block the next one.
   Busy alone is not enough: the result can be waiting in the poll. */
static void settle_pass(pf_wifi_sched_t *s, int64_t now) {
    be_wifi_ap_t aps[PF_WIFI_CAP];
    int n = 0;
    int done = 0;
    be_status_t st;
    if (!s || !s->pass_on) return;
    st = be_wifi_scan_poll(now, &done, aps, PF_WIFI_CAP, &n);
    if (done) on_pass(s, now, st, aps, n);
    else if (!be_wifi_scan_busy()) s->pass_on = 0;
}

void pf_wifi_sched_set_screen(pf_wifi_sched_t *s, int64_t now, pf_wifi_scr_t scr, int screen_off) {
    int was;
    if (!s) return;
    s->last_now = now;
    if (s->scr == scr && s->screen_off == (screen_off ? 1 : 0)) return;
    settle_pass(s, now);
    was = may_scan(s);
    s->scr = scr;
    s->screen_off = screen_off ? 1 : 0;
    if (!may_scan(s)) {
        s->next_at = 0;
        return;
    }
    if (!was) {
        if (scr == PF_WIFI_02 || scr == PF_WIFI_36) s->view_pending = 1;
        rebuild(s, now);
        if (!s->pass_on) start_scan(s, now, BE_SCAN_PASSIVE);
    } else if ((scr == PF_WIFI_02 || scr == PF_WIFI_36) && s->pass_on) {
        s->view_pending = 1;
    }
}

void pf_wifi_sched_set_finger(pf_wifi_sched_t *s, int64_t now, int down) {
    if (!s) return;
    s->last_now = now;
    s->finger = down ? 1 : 0;
    if (!s->finger && s->pending_rebuild) rebuild(s, now);
}

void pf_wifi_sched_page_change(pf_wifi_sched_t *s, int64_t now) {
    if (!s) return;
    s->last_now = now;
    rebuild(s, now);
}

void pf_wifi_sched_scan_again(pf_wifi_sched_t *s, int64_t now) {
    if (!s) return;
    s->last_now = now;
    if (!pf_wifi_sched_scan_enabled(s)) return;
    s->scan_again = 1;
    s->confirm_inflight = 0;
    s->resort_when_active_done = 1;
    s->view_pending = 1;
    rebuild(s, now);
    start_scan(s, now, BE_SCAN_ACTIVE);
}

void pf_wifi_sched_connect_ok(pf_wifi_sched_t *s) {
    if (!s) return;
    s->campaign_stopped = 1;
    s->next_at = 0;
}

void pf_wifi_sched_tick(pf_wifi_sched_t *s, int64_t now) {
    if (!s) return;
    s->last_now = now;
    settle_pass(s, now);
    if (!s->pass_on && s->next_at > 0 && now >= s->next_at && may_scan(s)) {
        s->next_at = 0;
        start_scan(s, now, BE_SCAN_PASSIVE);
    }
}

int pf_wifi_sched_rows(const pf_wifi_sched_t *s, pf_wifi_row_t *out, int cap) {
    int i, n;
    if (!s || !out || cap < 1) return 0;
    n = s->nrows;
    if (n > cap) n = cap;
    for (i = 0; i < n; i++) {
        int64_t age;
        out[i] = s->rows[i];
        out[i].level = pf_wifi_level(out[i].dbm);
        age = s->last_now - out[i].last_seen;
        out[i].stale = age >= 30000;
    }
    return n;
}

int pf_wifi_sched_show_list(const pf_wifi_sched_t *s) {
    return s && fresh(s, s->last_now) && s->nrows > 0;
}

int pf_wifi_sched_allow_02e(const pf_wifi_sched_t *s) {
    return s && !s->radio_error && !s->pass_on && s->passive_empty &&
           s->confirm_done && s->confirm_empty;
}

int pf_wifi_sched_looking(const pf_wifi_sched_t *s) {
    int fr;
    if (!s || s->radio_error || pf_wifi_sched_allow_02e(s)) return 0;
    fr = fresh(s, s->last_now);
    if (fr && s->nrows > 0) return 0;
    if (s->pass_on || s->confirm_inflight || s->view_pending || !fr || s->nrows == 0) return 1;
    return 0;
}

int pf_wifi_sched_scan_enabled(const pf_wifi_sched_t *s) {
    if (!s) return 0;
    if (pf_wifi_sched_looking(s)) return 0;
    return 1;
}

int pf_wifi_sched_type_name_enabled(const pf_wifi_sched_t *s) {
    (void)s;
    return 1;
}

const char *pf_wifi_sched_list_screen(const pf_wifi_sched_t *s) {
    if (!s) return "02-wifi-list";
    if (pf_wifi_sched_allow_02e(s)) return "02e-wifi-none";
    if (pf_wifi_sched_looking(s)) return "02-wifi-list-looking";
    if (pf_wifi_sched_still_looking(s)) return "02-wifi-list-scanning";
    if (pf_wifi_sched_show_list(s)) return "02-wifi-list";
    if (s->pass_on || s->view_pending) return "02-wifi-list-looking";
    return "02-wifi-list";
}

const char *pf_wifi_sched_status(const pf_wifi_sched_t *s) {
    int waiting;
    int fr;
    if (!s || s->radio_error) return NULL;
    fr = fresh(s, s->last_now);
    waiting = s->view_pending || s->scan_again;
    if (waiting && fr && s->nrows > 0) return "Still looking for networks";
    if (pf_wifi_sched_looking(s)) return "Looking for Wi-Fi";
    return NULL;
}

int pf_wifi_sched_still_looking(const pf_wifi_sched_t *s) {
    const char *st = pf_wifi_sched_status(s);
    return st && strcmp(st, "Still looking for networks") == 0;
}

int pf_wifi_sched_radio_error(const pf_wifi_sched_t *s) {
    return s && s->radio_error;
}

int pf_wifi_sched_scanning(const pf_wifi_sched_t *s) {
    return s && s->pass_on;
}
