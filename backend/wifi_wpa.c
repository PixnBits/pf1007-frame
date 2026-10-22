#include "backend.h"
#ifdef PF_DEV_HOOK
#include "dev_hook.h"
#endif
#include "source_live.h"
#include "store.h"
#include "wpa_ctrl.h"

#include <stdio.h>
#include <string.h>

static pf_wpa_t *g_wpa;
static int64_t g_now;

static pf_wpa_t *wpa(void) {
    if (!g_wpa) g_wpa = pf_wpa_new();
    return g_wpa;
}

int be_init(const char *dir) {
    pf_store_init(dir);
    wpa();
    pf_wpa_set_paths(g_wpa, NULL, NULL, NULL);
    return g_wpa ? 0 : -1;
}

be_status_t be_wifi_scan(be_wifi_t *out, int cap, int *n) {
    return pf_wpa_scan_cache(wpa(), out, cap, n);
}

be_status_t be_wifi_caps(be_wifi_caps_t *out) {
    if (out) out->random_mac = 0;
    return BE_OK;
}

be_status_t be_wifi_scan_start(int kind, int64_t now_ms) {
    g_now = now_ms;
#ifdef PF_DEV_HOOK
    if (pf_dev_fault_wifi() == PF_DEV_WIFI_RADIO) return BE_ERR;
#endif
    return pf_wpa_scan_start(wpa(), kind, now_ms);
}

be_status_t be_wifi_scan_poll(int64_t now_ms, int *done, be_wifi_ap_t *out, int cap, int *n) {
    g_now = now_ms;
    pf_wpa_pump(wpa(), now_ms);
#ifdef PF_DEV_HOOK
    {
        char ssid[64];
        int sec = 0, hidden = 0, rows = 0;
        if (pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows)) {
            (void)pf_wpa_scan_poll(wpa(), now_ms, done, out, cap, n);
            if (done) *done = 1;
            if (n) *n = 0;
            if (rows > 0 && out && cap > 0) {
                memset(&out[0], 0, sizeof out[0]);
                snprintf(out[0].ssid, sizeof out[0].ssid, "%s", ssid);
                out[0].sec = (be_sec_t)sec;
                out[0].hidden = hidden;
                if (n) *n = 1;
            }
            return BE_OK;
        }
    }
#endif
    return pf_wpa_scan_poll(wpa(), now_ms, done, out, cap, n);
}

int be_wifi_scan_busy(void) { return pf_wpa_scan_busy(wpa()); }
int be_wifi_scan_starts(void) { return pf_wpa_scan_starts(wpa()); }
int be_wifi_random_mac_used(void) { return 0; }

void be_wifi_script_set(const be_wifi_script_ap_t *aps, int n, int duration_ms, int random_mac) {
    (void)aps;
    (void)n;
    (void)duration_ms;
    (void)random_mac;
}

void be_wifi_script_set_error(int on) { (void)on; }

be_status_t be_wifi_connect(const char *ssid, const char *password) {
    return pf_wpa_connect(wpa(), ssid, password, g_now);
}

be_status_t be_wifi_status(int *connected, char *ssid, size_t n) {
#ifdef PF_DEV_HOOK
    /* fault wifi joined: report the association without a wpa handshake. */
    if (pf_dev_fault_wifi() == PF_DEV_WIFI_JOINED) {
        if (connected) *connected = 1;
        if (ssid && n) {
            ssid[0] = 0;
            pf_dev_fault_wifi_joined(ssid, n);
        }
        return BE_OK;
    }
#endif
    return pf_wpa_status(wpa(), connected, ssid, n);
}

int be_wifi_fd(void) { return pf_wpa_fd(wpa()); }
int be_wifi_mon_fd(void) { return pf_wpa_mon_fd(wpa()); }

void be_wifi_pump(int64_t now_ms) {
    g_now = now_ms;
    pf_wpa_pump(wpa(), now_ms);
}

int be_wifi_connect_busy(void) { return pf_wpa_connect_busy(wpa()); }
int be_wifi_connect_phase(void) { return pf_wpa_connect_phase(wpa()); }

int be_wifi_connect_take(be_status_t *st) {
    int r = pf_wpa_connect_take(wpa(), st);
#ifdef PF_DEV_HOOK
    if (r && pf_dev_fault_wifi() == PF_DEV_WIFI_NO_DHCP && st) *st = BE_UNREACHABLE;
#endif
    return r;
}

be_status_t be_wifi_forget(const char *ssid) { return pf_wpa_forget(wpa(), ssid); }

int be_wifi_link_up(void) {
#ifdef PF_DEV_HOOK
    if (pf_dev_fault_wifi() == PF_DEV_WIFI_JOINED) return 1;
    if (pf_dev_fault_wifi() == PF_DEV_WIFI_DOWN) return 0;
#endif
    return pf_wpa_link_up(wpa());
}

void be_wifi_cancel(void) { pf_wpa_connect_cancel(wpa(), g_now); }

int be_wifi_drives_link(void) { return 1; }
int be_wifi_radio_down(void) {
#ifdef PF_DEV_HOOK
    if (pf_dev_fault_wifi() == PF_DEV_WIFI_RADIO) return 1;
#endif
    return pf_wpa_radio_down(wpa());
}

void be_wifi_wipe_secrets(void) { pf_wpa_wipe_secrets(g_wpa); }

uint32_t be_wifi_next_ms(int64_t now_ms) { return pf_wpa_next_ms(wpa(), now_ms); }

be_status_t be_sources_list(be_source_t *out, int cap, int *n) {
    if (pf_store_sources(out, cap, n) != 0) return BE_ERR;
    return BE_OK;
}

be_status_t be_source_add_synology(const char *qc_id, const char *account,
                                   const char *password, const char *host) {
    (void)qc_id;
    (void)account;
    (void)password;
    (void)host;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_source_check(const char *id) {
    (void)id;
    return BE_NOT_IMPLEMENTED;
}

be_status_t be_source_remove(const char *id, int keep_photos) {
    (void)id;
    (void)keep_photos;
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
    return pf_source_live_check_link(url, password);
}

int be_source_check_poll(int64_t now_ms, be_link_result_t *result) {
    return pf_source_live_check_poll(now_ms, result);
}

void be_source_check_cancel(void) { pf_source_live_check_cancel(); }

be_status_t be_source_add(const char *url, const char *password) {
    return pf_source_live_add(url, password);
}

be_status_t be_source_drop(const char *id, int keep_photos) {
    return pf_source_live_drop(id, keep_photos);
}

be_status_t be_source_status(const char *id, be_source_status_t *out) {
    return pf_source_live_status(id, out);
}

void be_source_test_use_live(int on) { (void)on; }

int be_source_test_pw_clear(void) { return pf_source_live_test_pw_clear(); }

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
