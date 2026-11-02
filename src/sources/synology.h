#ifndef PF_SYNOLOGY_H
#define PF_SYNOLOGY_H

#include "share_link.h"

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct stat;

/* Relay-only Synology Photos share-link fetcher.
   The password is read from a mode-0600 file and wiped after each sync.
   States other than a closed clock are written to synology.state.
   PF_SY_CLOCK_CLOSED is returned and logged. It does not write the file.
   This module does not query SNTP and does not draw the UI.
   The clock runner in src/net/timesync.c steps the clock. */

enum {
    PF_SY_OK = 0,
    PF_SY_NEED_CONFIG = 1,
    PF_SY_BAD_CONFIG = 2,
    PF_SY_NO_RESOLVER = 3,
    PF_SY_CLOCK_CLOSED = 4,
    PF_SY_WRONG_PASSWORD = 5,
    PF_SY_AUTH_FAILED = 6,
    PF_SY_TLS_FAILED = 7,
    PF_SY_UNREACHABLE = 8,
    PF_SY_CANCELLED = 9,
    PF_SY_FAIL = 10,
    PF_SY_NOT_SUPPORTED = 11,
    PF_SY_GOFILE = 12,
    PF_SY_STORAGE_FULL = 13,
    PF_SY_RELAY = 14
};

/* Free space kept back on the photo volume, and the photo store budget.
   A new rendition pair needs PF_STORAGE_ITEM_BUDGET under both limits.
   Nothing already stored is deleted to make room. */
#define PF_STORAGE_RESERVE_BYTES (200u * 1024u * 1024u)
#define PF_STORAGE_QUOTA_BYTES (1024u * 1024u * 1024u)
#define PF_STORAGE_ITEM_BUDGET (8u * 1024u * 1024u)

/* Parser results live in share_link.h (PF_SHARE_URL_*). Not written to
   synology.state as these numbers; load_file maps them onto the PF_SY_* states. */

typedef struct {
    char qc_id[64];       /* QuickConnect ID from the share-link host, 1–63 */
    char sharing_id[65];  /* share code from /mo/sharing/, 6–64 */
    char password[65];    /* optional, at most 64; empty is a real password */
    int refresh_s; /* 0 -> 900 */
    /* Clock runner reads these when ntp.conf has no host. This fetcher
       does not query SNTP. */
    char ntp[3][128];
    int n_ntp;
    int allow_public_resolver; /* off unless the file says 1 */
    char resolver[128];
    /* Test and deploy overrides. Empty means the production default. */
    char qc_host[256];
#ifdef PF_TEST
    /* Test dial override. Empty builds <qc id>.<region>.quickconnect.to.
       Not a config-file key. The shipped build has no field and no bypass. */
    char relay_host[256];
#endif
    int https_port; /* 0 -> 443 */
    int ntp_port;   /* 0 -> 123. Test dial only. Not a file key. Unused for queries. */
    char resolv_path[512];
    char photo_dir[512];
    int (*cancel)(void);
    /* Optional album= from the secret file. Empty when the share name
       was never stored. Not a required key. */
    char album_name[64];
} pf_sy_cfg;

/* Zeroes cfg, then reads the file. Refuses without reading the bytes when
   the file is not mode 0600. The production keys are share_url and an
   optional password. Returns PF_SY_OK or an error state. */
int pf_synology_load_file(const char *path, pf_sy_cfg *cfg);

/* Name stored on downloaded photos. album= when it was saved, otherwise
   the QuickConnect id. Never the word "synology". Empty when neither is set. */
const char *pf_synology_catalog_album(const pf_sy_cfg *cfg);
/* Photo total from the last list, or -1 when the list did not say. */
int pf_synology_last_total(void);

/* Split a Synology Photos share URL into the QuickConnect ID and the share
   code. https only. The host is <id>.quickconnect.to or
   <id>.<region>.quickconnect.to. The path contains /mo/sharing/<code> or
   /photo/mo/sharing/<code>. Query and fragment are ignored. Zeroes both
   outputs on failure and does not log the URL. qc_n must be at least 64
   and sharing_n at least 65. */
int pf_synology_parse_share_url(const char *url, char *qc_id, size_t qc_n,
                                char *sharing_id, size_t sharing_n);

/* 1 when host is exactly <qc_id>.<region or region plus 1–2 digits>.quickconnect.to.
   ASCII case-insensitive. A label "direct", empty or non-LDH qc_id or
   region, and a trailing dot are 0. Region "direct" is 0. */
int pf_synology_relay_redirect_ok(const char *host, const char *qc_id,
                                  const char *region);

/* One pass. Wipes cfg->password before returning. Does not retry a
   wrong password. Error 101 re-logins once. Does not query SNTP.
   When the clock is not ready, returns PF_SY_CLOCK_CLOSED and does
   not open a socket. */
int pf_synology_sync_once(pf_sy_cfg *cfg);

/* Off the UI thread. A missing config file waits; it does not open a socket.
   Does not query SNTP. config_dir is the pf_config directory
   (the file is secrets/synology.conf). */
void pf_synology_service_start(const char *config_dir, const char *photo_dir);
void pf_synology_service_stop(void);

/* 1 when uid is not 0. pf1007-ui is required to run as a non-root uid.
   The frame main uses this before starting the fetcher thread. */
int pf_synology_fetcher_allowed(uid_t uid);

const char *pf_synology_state_name(int st);

/* 0 when s is 1..max_len of [A-Za-z0-9_-]. max_len is at most 128. */
int pf_synology_id_token(const char *s, size_t max_len);

/* Stem is "sy-" plus the id. The id must already be a token. */
int pf_synology_stem_from_id(const char *id, char *out, size_t n);

/* Unlink the three rendition names for id inside dir. Refuses any id that
   is not a token, and any name that is not a single component. */
int pf_synology_unlink_stem(const char *dir, const char *id);

/* Load synology.index. Rows whose id or cache key is not a token are
   counted and not used. Renditions of the kept rows are unlinked by the
   stem rebuilt from the id. Returns the drop count, or -1 if dir cannot
   be opened. */
int pf_synology_forget_index(const char *dir);

/* Parse a list object. kept is how many items passed the id checks.
   dropped counts items whose id or cache key did not. */
int pf_synology_count_list(const char *json, size_t n, int *kept, int *dropped);

/* 1 when st is a regular 0600 file owned by uid. */
int pf_config_file_ok(const struct stat *st, uid_t uid);

/* Host tests. enabled 0 clears the hook. Ignored in the frame image.
   avail is free bytes and used is bytes already in the photo store. */
void pf_synology_storage_test_hook(int enabled, uint64_t avail, uint64_t used);

/* 1 while pf_synology_sync_once is inside a pass. */
int pf_synology_pass_busy(void);
/* Test hook. The frame never calls it. 0 clears the flag. */
void pf_synology_test_busy(int on);

/* Photo directory the service thread was given. -1 when it was not started. */
int pf_synology_copy_photo_dir(char *out, size_t n);

/* Milliseconds until the next pass. clock_ready 0 is 3 s plus 0–4 s of
   jitter. Otherwise refresh_s (clamped to 1–86400, default 900) plus 0–60 s.
   jitter is one random byte. */
int pf_synology_wait_ms(int clock_ready, int refresh_s, unsigned jitter);

#ifdef PF_TEST
/* NULL restores the real 200 ms sleep. The hook is called with the chosen
   delay and the sleep returns at once. The frame build has no hook. */
void pf_synology_test_wait_hook(void (*fn)(int ms));
/* Applied after each successful load on the service thread. Not file keys.
   NULL or 0 leaves that field as the file loaded it. */
void pf_synology_test_dial(const char *resolv_path, const char *qc_host, const char *relay_host,
                           int https_port, int ntp_port);
void pf_synology_test_dial_clear(void);
/* 0 when the stem was indexed. with_images 1 writes the three rendition names. */
int pf_synology_test_index_stem(const char *photo_dir, const char *qc_id, const char *stem,
                               int with_images);
/* 0 when existing sy- files were recorded or the marker was already present. */
int pf_synology_test_backfill(const char *photo_dir, const char *qc_id);
/* 1 makes the next index_stored fail. 0 restores it. */
void pf_synology_test_index_fail(int on);
/* Index then rename staged renditions. 0 published, 1 skipped, -1 error. */
int pf_synology_test_commit_stage(const char *photo_dir, const char *qc_id, const char *stage_name,
                                 const char *stem, int with_images);
#endif

#endif
