#ifndef PF_UPDATE_FETCH_H
#define PF_UPDATE_FETCH_H

#include <stddef.h>
#include <stdint.h>

/* One check and, when the signed manifest is newer, one download.
   Paths and the TLS target come from the config. NULL host, repo, and
   allow_hosts select the production values. port 0 is 443. A zero
   timeout selects the production limit (connect 10s, stall 30s,
   manifest total 60s, payload total 20 min). */

enum {
    PF_UPF_OK = 0,
    PF_UPF_CLOCK = 1,
    PF_UPF_BUSY = 2,
    PF_UPF_HTTP = 3,
    PF_UPF_REDIRECT = 4,
    PF_UPF_NOTFOUND = 5,
    PF_UPF_LIMIT = 6,
    PF_UPF_BADSIG = 7,
    PF_UPF_NOKEY = 8,
    PF_UPF_HASH = 9,
    PF_UPF_SIZE = 10,
    PF_UPF_TRUNC = 11,
    PF_UPF_OLD = 12,
    PF_UPF_FLOOR = 13,
    PF_UPF_MINFROM = 14,
    PF_UPF_BAD = 15,
    PF_UPF_BOARD = 16,
    PF_UPF_TAG = 17,
    PF_UPF_PARSE = 18,
    PF_UPF_UNNUMBERED = 19,
    PF_UPF_NOFILE = 20,
    PF_UPF_REJECTED = 21,
    PF_UPF_IO = 22,
    PF_UPF_CANCEL = 23,
    PF_UPF_SPACE = 24,
    PF_UPF_JUMP = 25,
    PF_UPF_STALE = 26,
    PF_UPF_ISSUED = 27
};

#ifdef PF_TEST
/* 0 and *free_bytes set. Non-zero is an I/O error. NULL uses statvfs. */
void pf_update_test_space_free(int (*fn)(const char *path, uint64_t *free_bytes));
#endif

enum { PF_UPF_PHASE_CHECK = 1, PF_UPF_PHASE_DOWNLOAD = 2 };

typedef struct {
    const char *update_dir;
    const char *floor_dir;
    const char *pubkey_path;
    const char *build_file; /* NULL -> running build 0 */
    char target_slot;       /* inactive slot, 'a' or 'b' */
    const char *host;
    int port;
    const char *const *allow_hosts;
    const char *repo;
    const char *resolv_path; /* NULL -> pf_net_resolv_path() */
    int connect_ms;
    int read_ms;
    int manifest_total_ms;
    int payload_total_ms;
    int (*cancel)(void);
    void (*phase)(int phase, void *ctx);
    void *phase_ctx;
} pf_upd_fetch_cfg;

typedef struct {
    int code;
    char version[40];
    uint32_t build;
    int staged;
    unsigned char manifest_sha[32];
    int have_sha;
} pf_upd_fetch_result;

int pf_upd_fetch(const pf_upd_fetch_cfg *cfg, pf_upd_fetch_result *out);
const char *pf_upd_fetch_str(int code);

#endif
