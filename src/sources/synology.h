#ifndef PF_SYNOLOGY_H
#define PF_SYNOLOGY_H

/* Relay-only Synology Photos share-link fetcher.
   The password is read from a mode-0600 file and wiped after each sync.
   States are written to synology.state for a later UI. This module does
   not draw that UI. */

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
    PF_SY_FAIL = 10
};

typedef struct {
    char sharing_id[64];
    char password[256];
    int refresh_s; /* 0 -> 900 */
    char ntp[3][128];
    int n_ntp;
    int allow_public_resolver; /* off unless the file says 1 */
    char resolver[128];
    /* Test and deploy overrides. Empty means the production default. */
    char qc_host[256];
    int https_port; /* 0 -> 443 */
    int ntp_port;   /* 0 -> 123 */
    char ca_path[512];
    char resolv_path[512];
    char photo_dir[512];
    int (*cancel)(void);
} pf_sy_cfg;

/* Zeroes cfg, then reads the file. Refuses without reading the bytes when
   the file is not mode 0600. Returns PF_SY_OK or an error state. */
int pf_synology_load_file(const char *path, pf_sy_cfg *cfg);

/* One pass. Wipes cfg->password before returning. Does not retry a
   wrong password. Error 101 re-logins once. */
int pf_synology_sync_once(pf_sy_cfg *cfg);

/* Off the UI thread. A missing config file waits; it does not open a socket.
   config_dir is the pf_config directory (the file is secrets/synology.conf). */
void pf_synology_service_start(const char *config_dir, const char *photo_dir);
void pf_synology_service_stop(void);

const char *pf_synology_state_name(int st);

#endif
