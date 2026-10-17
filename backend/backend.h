#ifndef PF_BACKEND_H
#define PF_BACKEND_H

#include <stddef.h>

typedef enum {
    BE_OK = 0,
    BE_ERR = 1,
    BE_WRONG_PASSWORD = 2,
    BE_UNREACHABLE = 3,
    BE_SELFSIGNED = 4,
    BE_AUTH = 5,
    BE_BAD_INPUT = 6,
    BE_NOT_IMPLEMENTED = 7,
    BE_NOT_FOUND = 8
} be_status_t;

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

typedef struct {
    char id[64];
    char kind[16];
    char title[64];
    char host[80];
    int keep_photos;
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
be_status_t be_wifi_connect(const char *ssid, const char *password);
be_status_t be_wifi_status(int *connected, char *ssid, size_t n);
be_status_t be_sources_list(be_source_t *out, int cap, int *n);
be_status_t be_source_add_synology(const char *qc_id, const char *account,
                                   const char *password, const char *host);
be_status_t be_source_add_google(const char *code);
be_status_t be_source_check(const char *id);
be_status_t be_source_remove(const char *id, int keep_photos);
be_status_t be_prefs_get(be_prefs_t *prefs);
be_status_t be_prefs_set(const be_prefs_t *prefs);
be_status_t be_setup_done(void);

#endif
