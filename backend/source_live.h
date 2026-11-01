#ifndef PF_SOURCE_LIVE_H
#define PF_SOURCE_LIVE_H

#include "backend.h"
#include "src/sources/synology.h"

/* Frame share-link backend. The check runs pf_synology_sync_once off the UI
   thread. The secret file is written only by add, after OK.
   Screenshots and the simulator do not link this file. */

be_status_t pf_source_live_check_link(const char *url, const char *password);
int pf_source_live_check_poll(int64_t now_ms, be_link_result_t *result);
void pf_source_live_check_cancel(void);
be_status_t pf_source_live_add(const char *url, const char *password);
be_status_t pf_source_live_drop(const char *id, int keep_photos);
/* Full drop for a valid tombstone found at boot. */
void pf_source_live_recover(const char *id);
be_status_t pf_source_live_status(const char *id, be_source_status_t *out);
/* Host, photo count, and leaf fingerprint from the last check. Album is
   empty: the list JSON has no share name. pinned is empty. */
void pf_source_live_link_facts(be_link_facts_t *out);

#ifdef PF_TEST
/* Test dial overrides: qc_host, relay_host, https_port, ntp_port,
   resolv_path, photo_dir. NULL clears them. A password in over is ignored.
   Host tests only. The shipped frame build does not compile this. */
void pf_source_live_test_point(const pf_sy_cfg *over);
#endif
/* 1 when the pending share password is all zeros. */
int pf_source_live_test_pw_clear(void);

#endif
