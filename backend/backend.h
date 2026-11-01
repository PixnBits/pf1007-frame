#ifndef PF_BACKEND_H
#define PF_BACKEND_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    BE_OK = 0,
    BE_ERR = 1,
    BE_WRONG_PASSWORD = 2,
    BE_UNREACHABLE = 3,
    BE_SELFSIGNED = 4,
    BE_AUTH = 5,
    BE_BAD_INPUT = 6,
    BE_NOT_IMPLEMENTED = 7,
    BE_NOT_FOUND = 8,
    BE_SETUP = 9,
    /* wifi.conf was saved, but the reapply marker could not be touched.
       This is not a wrong password and not a failed join. */
    BE_APPLY = 10,
    /* Associated, but STATUS ssid is not the network this attempt requested. */
    BE_OTHER_NETWORK = 11,
    /* The photo name table cannot hold this removal. */
    BE_LIMIT = 12
} be_status_t;

_Static_assert(BE_APPLY != BE_OTHER_NETWORK, "BE_APPLY and BE_OTHER_NETWORK differ");
_Static_assert(BE_OK < BE_ERR && BE_ERR < BE_WRONG_PASSWORD &&
               BE_WRONG_PASSWORD < BE_UNREACHABLE && BE_UNREACHABLE < BE_SELFSIGNED &&
               BE_SELFSIGNED < BE_AUTH && BE_AUTH < BE_BAD_INPUT &&
               BE_BAD_INPUT < BE_NOT_IMPLEMENTED && BE_NOT_IMPLEMENTED < BE_NOT_FOUND &&
               BE_NOT_FOUND < BE_SETUP && BE_SETUP < BE_APPLY &&
               BE_APPLY < BE_OTHER_NETWORK && BE_OTHER_NETWORK < BE_LIMIT,
               "be_status_t values are distinct");

typedef enum {
    BE_SEC_OPEN = 0,
    BE_SEC_WPA2,
    BE_SEC_WPA3,
    BE_SEC_WPA2_WPA3
} be_sec_t;

typedef struct {
    char ssid[64];
    be_sec_t sec;
    int disabled;
    char reason[64];
} be_wifi_t;

typedef enum {
    BE_SCAN_PASSIVE = 0,
    BE_SCAN_ACTIVE = 1
} be_scan_kind_t;

typedef struct {
    int random_mac;
} be_wifi_caps_t;

typedef struct {
    char ssid[64];
    be_sec_t sec;
    int disabled;
    char reason[64];
    int dbm;
    int hidden;
} be_wifi_ap_t;

/* One scripted BSS. seen_passive / seen_active select which passes list it.
   Hidden SSIDs are never listed. Duplicate SSIDs keep the strongest signal. */
typedef struct {
    char ssid[64];
    be_sec_t sec;
    int dbm;
    int disabled;
    char reason[64];
    int seen_passive;
    int seen_active;
    int hidden;
} be_wifi_script_ap_t;

typedef struct {
    char id[64];
    char kind[16];
    char title[64];
    char host[80];
    int keep_photos;
    int generation;
} be_source_t;

typedef struct {
    int interval_s;
    int shuffle;
    int sleep_scheduled;
    int sleep_off_min;
    int sleep_on_min;
    int dark_off;
    int brightness;
    int theme;
    int setup_done;
    int captions; /* 0 off, 1 briefly, 2 always */
} be_prefs_t;

int be_init(const char *dir);
be_status_t be_wifi_scan(be_wifi_t *out, int cap, int *n);

/* Async scan. A new start supersedes a pass that is still running.
   Passive is receive-only. Active sets the random-MAC flag when the driver
   capability is on. The stub returns BE_NOT_IMPLEMENTED. */
be_status_t be_wifi_caps(be_wifi_caps_t *out);
be_status_t be_wifi_scan_start(int kind, int64_t now_ms);
be_status_t be_wifi_scan_poll(int64_t now_ms, int *done, be_wifi_ap_t *out, int cap, int *n);
int be_wifi_scan_busy(void);
int be_wifi_scan_starts(void);
int be_wifi_random_mac_used(void);
void be_wifi_script_set(const be_wifi_script_ap_t *aps, int n, int duration_ms, int random_mac);
void be_wifi_script_set_error(int on);
be_status_t be_wifi_connect(const char *ssid, const char *password);
/* Join an SSID already in wifi.conf. Keeps that block's psk and key_mgmt.
   Same wait as be_wifi_connect. BE_ERR from the wpa client when it is not saved. */
be_status_t be_wifi_connect_saved(const char *ssid);
be_status_t be_wifi_status(int *connected, char *ssid, size_t n);
/* 1 when this SSID is associated: the link is up, or STATUS reported
   wpa_state=COMPLETED and the ssid line equals this SSID. Saved is not joined. */
int be_wifi_joined(const char *ssid);
/* 1 when secrets/wifi.conf has this SSID. Independent of joined. */
int be_wifi_saved(const char *ssid);
/* Printable SSID from the last COMPLETED STATUS that was not the request.
   0 and a non-empty buffer on success. -1 and an empty buffer when there
   is none, or the bytes are not printable. */
int be_wifi_last_mismatch(char *buf, size_t n);
/* Ask the supplicant for STATUS once. The fake does nothing. */
void be_wifi_refresh(void);

/* Live wpa client. The fake returns a closed fd, busy 0, and drives_link 0.
   connect_take returns 1 when an async attempt has a final status.
   connect_phase is 0 joining, 1 address, 2 clock, or -1.
   forget rewrites the creds file. The fake only clears its own session.
   radio_down is 1 when the control socket is not open.
   next_ms is the soonest client deadline. UINT32_MAX means none. */
int be_wifi_fd(void);
/* Event socket. -1 on the fake. The frame polls it beside be_wifi_fd. */
int be_wifi_mon_fd(void);
void be_wifi_pump(int64_t now_ms);
int be_wifi_connect_busy(void);
int be_wifi_connect_phase(void);
int be_wifi_connect_take(be_status_t *st);
be_status_t be_wifi_forget(const char *ssid);
int be_wifi_link_up(void);
void be_wifi_cancel(void);
int be_wifi_drives_link(void);
int be_wifi_radio_down(void);
/* Volatile wipe of connect buffers. Safe from a signal handler. */
void be_wifi_wipe_secrets(void);
uint32_t be_wifi_next_ms(int64_t now_ms);
be_status_t be_sources_list(be_source_t *out, int cap, int *n);
be_status_t be_source_add_synology(const char *qc_id, const char *account,
                                   const char *password, const char *host);
/* Index and store one fetched rendition. The fake writes it under the photo
   directory. Live and the stub return BE_NOT_IMPLEMENTED. */
be_status_t be_source_fetch_store(const char *id, const char *stem);
be_status_t be_source_check(const char *id);
/* keep_photos 1 leaves the row and does not delete image files.
   keep_photos 0 removes the row and that source's indexed image files.
   Share-link removal is be_source_drop. */
be_status_t be_source_remove(const char *id, int keep_photos);
be_status_t be_prefs_get(be_prefs_t *prefs);
be_status_t be_prefs_set(const be_prefs_t *prefs);
be_status_t be_setup_done(void);

/* Share-link check. Does not write the secret. NONE means the fake uses patterns. */
typedef enum {
    BE_LINK_NONE = 0,
    BE_LINK_OK,
    BE_LINK_NOT_SHARE,
    BE_LINK_UNSUPPORTED,
    BE_LINK_BAD_PASSWORD,
    BE_LINK_INVALID,
    BE_LINK_RELAY,
    BE_LINK_CERT,
    BE_LINK_NO_WIFI,
    BE_LINK_UNREACHABLE,
    BE_LINK_SELFSIGNED,
    /* Clock is not trustworthy yet. Not the same outcome as unreachable. */
    BE_LINK_CLOCK
} be_link_result_t;

typedef enum {
    BE_SYNC_READY = 0,
    BE_SYNC_CHECKING,
    BE_SYNC_SYNCING,
    BE_SYNC_PROBLEM,
    BE_SYNC_FULL
} be_sync_t;

typedef struct {
    be_sync_t sync;
    int has_password;
    char cert[48];
    char status_line[80];
    char subtitle[96];
    char link_tail[96];
    /* Empty means the layout string stays. progress_permille is -1 when unknown. */
    char copy_line[96];
    char photos_line[96];
    char detail[96];
    char progress_count[32];
    int progress_permille;
} be_source_status_t;

be_status_t be_source_check_link(const char *url, const char *password);
/* 1 when the check has a result. Does not write the secret. */
int be_source_check_poll(int64_t now_ms, be_link_result_t *result);
void be_source_check_cancel(void);
/* Writes the secret only after OK for this same url and password. */
be_status_t be_source_add(const char *url, const char *password);
/* 1 when the backend copy of the share password is all zeros. */
int be_source_test_pw_clear(void);
/* Deletes the share secrets before photo cleanup, then the source row.
   keep_photos 1 records the indexed names as kept, rewrites the cache marker,
   and does not delete image files.
   keep_photos 0 also deletes that source's indexed image files.
   A paused photo cleanup leaves the row for the next init. Secrets are
   already gone. BE_LIMIT means the photo name table is full. */
be_status_t be_source_drop(const char *id, int keep_photos);
#ifdef PF_TEST
int be_source_test_drops(void);
#endif
be_status_t be_source_status(const char *id, be_source_status_t *out);

void be_source_script_result(be_link_result_t forced);
void be_source_script_delay(int ms);
void be_source_script_wifi(int up);
void be_source_script_sync(const char *id, be_sync_t state);
/* Fake ready-row photo count. The frame counts the index instead. */
void be_source_script_photos(const char *id, int n);

/* What the last link check actually learned. photos is -1 when unknown.
   Fingerprints are grouped hex, or empty when the check did not produce one.
   pinned stays empty until a saved code exists. */
typedef struct {
    char host[96];
    char album[64];
    int photos;
    char presented[96];
    char pinned[96];
} be_link_facts_t;

void be_source_link_facts(be_link_facts_t *out);
/* Test builds. The frame and the stub ignore the script calls. */
void be_source_script_facts(const char *host, const char *album, int photos,
                            const char *presented, const char *pinned);
/* On-frame and album totals for the storage-full and progress lines.
   total <= 0 leaves those lines empty. */
void be_source_script_full(const char *id, int on_frame, int total);
/* One-shot connect result. -1 restores the normal fake. */
void be_wifi_script_connect(int st);
/* Test builds. The frame and the stub ignore this. The fake delegates to
   the fetcher only when that object is built with PF_SOURCE_LIVE and this is on. */
void be_source_test_use_live(int on);

#endif
