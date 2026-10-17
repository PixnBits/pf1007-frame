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

be_status_t be_wifi_connect(const char *ssid, const char *password) {
    (void)ssid; (void)password;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_wifi_status(int *connected, char *ssid, size_t n) {
    if (connected) *connected = 0;
    if (ssid && n) ssid[0] = 0;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_sources_list(be_source_t *out, int cap, int *n) {
    if (pf_store_sources(out, cap, n) != 0) return BE_ERR;
    return BE_OK;
}

be_status_t be_source_add_synology(const char *qc_id, const char *account,
                                   const char *password, const char *host) {
    (void)qc_id; (void)account; (void)password; (void)host;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_source_add_google(const char *code) {
    (void)code;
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
