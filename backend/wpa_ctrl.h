#ifndef PF_WPA_CTRL_H
#define PF_WPA_CTRL_H

#include "backend.h"

#include <stddef.h>
#include <stdint.h>

/* wpa_supplicant control client. Not a listening socket.
   One outstanding command. The UI thread only calls pump(). */

typedef struct pf_wpa pf_wpa_t;

typedef struct {
    unsigned char ssid[33];
    int ssid_len;
    int hidden;
    int freq;
    int dbm;
    char flags[160];
    char bssid[20];
    be_sec_t sec;
    int disabled;
    char reason[64];
} pf_wpa_bss_t;

pf_wpa_t *pf_wpa_new(void);
void pf_wpa_free(pf_wpa_t *w);
/* NULL on a path keeps $PF_WPA_CTRL / $PF_RUN_DIR / $PF_RESOLV_CONF or the default. */
void pf_wpa_set_paths(pf_wpa_t *w, const char *ctrl, const char *run, const char *resolv);

int pf_wpa_fd(const pf_wpa_t *w);
/* Event socket. ATTACH lives here. -1 until the control path is open. */
int pf_wpa_mon_fd(const pf_wpa_t *w);
void pf_wpa_pump(pf_wpa_t *w, int64_t now_ms);
uint32_t pf_wpa_next_ms(const pf_wpa_t *w, int64_t now_ms);

be_status_t pf_wpa_scan_start(pf_wpa_t *w, int kind, int64_t now_ms);
be_status_t pf_wpa_scan_poll(pf_wpa_t *w, int64_t now_ms, int *done,
                             be_wifi_ap_t *out, int cap, int *n);
be_status_t pf_wpa_scan_cache(const pf_wpa_t *w, be_wifi_t *out, int cap, int *n);
int pf_wpa_scan_busy(const pf_wpa_t *w);
int pf_wpa_scan_starts(const pf_wpa_t *w);

/* Queues a trial connect. BE_OK means the attempt started, not that it joined.
   The passphrase is kept only until the attempt ends. It is not logged. */
be_status_t pf_wpa_connect(pf_wpa_t *w, const char *ssid, const char *password, int64_t now_ms);
/* Join an SSID already in wifi.conf. The stored psk and key_mgmt stay.
   Same wait and rollback as pf_wpa_connect. BE_ERR when the block is absent,
   and the file is not rewritten. */
be_status_t pf_wpa_connect_saved(pf_wpa_t *w, const char *ssid, int64_t now_ms);
int pf_wpa_connect_busy(const pf_wpa_t *w);
/* 0 joining, 1 address, 2 clock, -1 idle. */
int pf_wpa_connect_phase(const pf_wpa_t *w);
/* 1 when the attempt finished. Does not clear the result until called. */
int pf_wpa_connect_take(pf_wpa_t *w, be_status_t *st);
void pf_wpa_connect_cancel(pf_wpa_t *w, int64_t now_ms);

be_status_t pf_wpa_status(const pf_wpa_t *w, int *connected, char *ssid, size_t n);
/* Rewrites wifi.conf without this SSID, then touches wpa-reapply. */
be_status_t pf_wpa_forget(pf_wpa_t *w, const char *ssid);
int pf_wpa_link_up(const pf_wpa_t *w);
int pf_wpa_radio_down(const pf_wpa_t *w);
const char *pf_wpa_client_path(const pf_wpa_t *w);

/* 0 parsed a BSS. -1 header, short line, or SSID longer than 32 bytes.
   Hidden (empty SSID) still returns 0 with hidden=1. */
int pf_wpa_parse_bss_line(const char *line, pf_wpa_bss_t *out);

/* One CTRL-EVENT-SSID-TEMP-DISABLED line, <N> prefix already removed.
   reason points into ev. ambiguous means the fields are not trusted. */
typedef struct {
    unsigned char ssid[64];
    int ssid_len;
    int ssid_ok;
    int had_escape;
    int nonprint;
    int fails_present;
    int fails;
    const char *reason;
    int reason_len;
    int ambiguous;
} pf_wpa_temp_disabled_t;

int pf_wpa_parse_temp_disabled(const char *ev, pf_wpa_temp_disabled_t *out);

/* Control socket path after set_paths. Default is /run/wpa_supplicant/wlan0. */
const char *pf_wpa_ctrl_path(const pf_wpa_t *w);
/* 1 when the link names this SSID, or the last STATUS query is
   wpa_state=COMPLETED and its ssid line equals this SSID. Not merely saved. */
int pf_wpa_already(const pf_wpa_t *w, const char *ssid);
/* 1 when wifi.conf has this SSID. */
int pf_wpa_saved(const pf_wpa_t *w, const char *ssid);
/* Printable SSID from the last COMPLETED STATUS that was not the request.
   0 copies it. -1 leaves buf empty when there is none or a byte is not printable. */
int pf_wpa_other_ssid(const pf_wpa_t *w, char *buf, size_t n);
/* Queue one STATUS when the command socket is open. */
void pf_wpa_refresh(pf_wpa_t *w);

/* Async-signal-safe. Volatile stores only. NULL is a no-op. */
void pf_wpa_wipe_secrets(pf_wpa_t *w);
#ifdef PF_TEST
/* How many saved-key buffers have been wiped after a hex write. */
int pf_wpa_test_set_wipes(void);
/* Successful wifi.conf + reapply touches. A rollback touch is not counted. */
int pf_wpa_test_applies(void);
/* Fill conn_psk, the in-flight command, and the queue with non-zero bytes. */
void pf_wpa_test_plant_secrets(pf_wpa_t *w);
/* 1 when every byte of those buffers is zero. */
int pf_wpa_test_secrets_clear(const pf_wpa_t *w);
/* Feed one STATUS reply; returns sta_completed, copies sta_ssid. */
int pf_wpa_test_status_sta(pf_wpa_t *w, const char *msg, char *ssid, size_t n);
/* Mark a join in progress without writing wifi.conf. len is clamped to 32. */
void pf_wpa_test_arm_connect(pf_wpa_t *w, const void *ssid, int len);
/* One monitor line, including an optional <N> prefix. */
void pf_wpa_test_on_event(pf_wpa_t *w, const char *msg, int64_t now);
#endif

#endif
