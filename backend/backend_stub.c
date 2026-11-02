#include "backend.h"
#include "store.h"

#include <stdio.h>
#include <string.h>

int be_init(const char *dir) { return pf_store_init(dir); }

be_status_t be_wifi_scan(be_wifi_t *out, int cap, int *n) {
    (void)out; (void)cap;
    if (n) *n = 0;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_wifi_caps(be_wifi_caps_t *out) {
    if (out) out->random_mac = 0;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_wifi_scan_start(int kind, int64_t now_ms) {
    (void)kind; (void)now_ms;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_wifi_scan_poll(int64_t now_ms, int *done, be_wifi_ap_t *out, int cap, int *n) {
    (void)now_ms; (void)out; (void)cap;
    if (done) *done = 0;
    if (n) *n = 0;
    return BE_NOT_IMPLEMENTED;
}

int be_wifi_scan_busy(void) { return 0; }
int be_wifi_scan_starts(void) { return 0; }
int be_wifi_random_mac_used(void) { return 0; }

void be_wifi_script_set(const be_wifi_script_ap_t *aps, int n, int duration_ms, int random_mac) {
    (void)aps; (void)n; (void)duration_ms; (void)random_mac;
}

void be_wifi_script_set_error(int on) { (void)on; }

be_status_t be_wifi_connect(const char *ssid, const char *password) {
    (void)ssid; (void)password;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_wifi_connect_saved(const char *ssid) {
    (void)ssid;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_wifi_status(int *connected, char *ssid, size_t n) {
    if (connected) *connected = 0;
    if (ssid && n) ssid[0] = 0;
    return BE_NOT_IMPLEMENTED;
}

int be_wifi_joined(const char *ssid) {
    (void)ssid;
    return 0;
}

int be_wifi_saved(const char *ssid) {
    (void)ssid;
    return 0;
}

int be_wifi_last_mismatch(char *buf, size_t n) {
    if (buf && n) buf[0] = 0;
    return -1;
}

void be_wifi_refresh(void) {}

be_status_t be_sources_list(be_source_t *out, int cap, int *n) {
    if (pf_store_sources(out, cap, n) != 0) return BE_ERR;
    return BE_OK;
}

be_status_t be_source_add_synology(const char *qc_id, const char *account,
                                   const char *password, const char *host) {
    (void)qc_id; (void)account; (void)password; (void)host;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_source_check(const char *id) {
    (void)id;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_source_remove(const char *id, int keep_photos) {
    (void)id; (void)keep_photos;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_prefs_get(be_prefs_t *prefs) {
    if (!prefs) return BE_BAD_INPUT;
    return pf_store_prefs_get(prefs) == 0 ? BE_OK : BE_ERR;
}

be_status_t be_prefs_set(const be_prefs_t *prefs) {
    if (!prefs) return BE_BAD_INPUT;
    return pf_store_prefs_set(prefs) == 0 ? BE_OK : BE_ERR;
}

be_status_t be_setup_done(void) {
    be_prefs_t p;
    if (pf_store_prefs_get(&p) != 0) return BE_ERR;
    p.setup_done = 1;
    return pf_store_prefs_set(&p) == 0 ? BE_OK : BE_ERR;
}

be_status_t be_source_check_link(const char *url, const char *password) {
    (void)url;
    (void)password;
    return BE_NOT_IMPLEMENTED;
}

int be_source_check_poll(int64_t now_ms, be_link_result_t *result) {
    (void)now_ms;
    if (result) *result = BE_LINK_NONE;
    return 0;
}

void be_source_check_cancel(void) {}

be_status_t be_source_add(const char *url, const char *password) {
    (void)url;
    (void)password;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_source_drop(const char *id, int keep_photos) {
    (void)id;
    (void)keep_photos;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_source_fetch_store(const char *id, const char *stem) {
    (void)id;
    (void)stem;
    return BE_NOT_IMPLEMENTED;
}

#ifdef PF_TEST
int be_source_test_drops(void) { return 0; }
#endif

be_status_t be_source_status(const char *id, be_source_status_t *out) {
    (void)id;
    if (out) {
        memset(out, 0, sizeof *out);
        out->progress_permille = -1;
    }
    return BE_NOT_IMPLEMENTED;
}

void be_source_script_result(be_link_result_t forced) { (void)forced; }
void be_source_script_delay(int ms) { (void)ms; }
void be_source_script_wifi(int up) { (void)up; }
void be_source_script_sync(const char *id, be_sync_t state) {
    (void)id;
    (void)state;
}

void be_source_script_photos(const char *id, int n) {
    (void)id;
    (void)n;
}

void be_source_link_facts(be_link_facts_t *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->photos = -1;
}

void be_source_script_facts(const char *host, const char *album, int photos,
                            const char *presented, const char *pinned) {
    (void)host;
    (void)album;
    (void)photos;
    (void)presented;
    (void)pinned;
}

void be_source_script_full(const char *id, int on_frame, int total) {
    (void)id;
    (void)on_frame;
    (void)total;
}

void be_wifi_script_connect(int st) { (void)st; }

void be_source_test_use_live(int on) { (void)on; }

int be_source_test_pw_clear(void) { return 1; }
