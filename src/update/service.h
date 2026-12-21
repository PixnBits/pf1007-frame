#ifndef PF_UPDATE_SERVICE_H
#define PF_UPDATE_SERVICE_H

#include "sched.h"

#include <stdint.h>
#include <sys/types.h>

/* Update checker. Same non-root rule as the clock thread. Settings are
   two files in the pf_config directory, not prefs.txt:
   update_check (default 1) and update_tap_install (default 0).
   A missing or garbage file is the default. The thread does not call
   pf_config_set_dir. */

enum {
    PF_UPD_ST_UNSUPPORTED = 0,
    PF_UPD_ST_DISABLED = 1,
    PF_UPD_ST_UPTODATE = 2,
    PF_UPD_ST_CHECKING = 3,
    PF_UPD_ST_DOWNLOADING = 4,
    PF_UPD_ST_READY = 5,
    PF_UPD_ST_INSTALLING = 6,
    PF_UPD_ST_FAILED = 7,
    PF_UPD_ST_ROLLED_BACK = 8
};

typedef struct {
    int state;
    char version[40];
    uint32_t build;
    int64_t last_check;
    int error; /* a PF_UPF_* code, or 0 */
} pf_update_status_t;

typedef struct {
    const char *update_dir;  /* NULL -> /data/update */
    const char *floor_dir;   /* NULL -> /data/var/lib/pf1007 */
    const char *pubkey_path; /* NULL -> /usr/share/pf1007/update-pub.pem */
    const char *build_file;  /* NULL -> /etc/pf1007-build */
    const char *cmdline_path; /* NULL -> /proc/cmdline */
    const char *resolv_path;
    const char *host; /* NULL -> github.com */
    int port;         /* 0 -> 443 */
    const char *const *allow_hosts;
    const char *repo; /* NULL -> PixnBits/pf1007-frame */
    int connect_ms;
    int read_ms;
    int manifest_total_ms;
    int payload_total_ms;
    /* NULL asks for a reboot through pf_priv_request. Tests pass a callback. */
    int (*install_reboot)(void *ctx);
    void *install_ctx;
} pf_update_svc_cfg;

int pf_update_service_allowed(uid_t uid);
/* config_dir must be non-empty. The second start is a no-op. */
void pf_update_service_start(const char *config_dir);
void pf_update_service_start_cfg(const char *config_dir, const pf_update_svc_cfg *cfg);
void pf_update_service_stop(void);

int pf_update_status(pf_update_status_t *out);
void pf_update_check_now(void);
void pf_update_request_install(void);
int pf_update_settings_get(pf_upd_settings *out);
int pf_update_settings_set(const pf_upd_settings *in);
/* Records rollback_ack for the current notice. 0 on success. */
int pf_update_clear_rollback(void);
/* Running version and PF_BUILD_NUM from the build file. Not the offer. */
int pf_update_running(char *ver, size_t n, uint32_t *build);
/* Release builds keep these weak no-ops. The dev hook supplies the strong ones. */
int pf_update_dev_apply(pf_update_status_t *st);
int pf_update_dev_reboot_blocked(void);

/* 1 when the UI is past the splash and not in first-boot setup.
   The weak default is 1. The installer is a separate binary. */
int pf_app_update_idle(void);
/* Monotonic milliseconds since the last touch or key. The weak default
   is PF_UPD_TOUCH_IDLE_MS, so a binary that does not link the UI is idle.
   The UI returns 0 until an input has been seen. */
int64_t pf_app_ms_since_input(void);

#ifdef PF_TEST
void pf_update_test_wait_hook(void (*fn)(int ms));
void pf_update_test_idle_hook(int (*fn)(void));
/* Negative clears the override. Otherwise this age replaces the UI clock. */
void pf_update_test_input_age(int64_t ms);
/* NULL clears the override and the next start draws pf_random again. */
void pf_update_test_jitter(const unsigned char j[8]);
void pf_update_test_cancel(void);
void pf_update_test_history(int *out, int cap, int *n);
void pf_update_test_history_clear(void);
/* Stops nothing. Copies st over the published status. NULL zeroes it.
   Not in the frame or frame-dev binaries. */
void pf_update_test_status(const pf_update_status_t *st);
#endif

#endif
