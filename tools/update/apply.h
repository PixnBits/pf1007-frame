#ifndef PF_UPDATE_APPLY_H
#define PF_UPDATE_APPLY_H

#include "envops.h"

#include <stdint.h>

/* Offline apply into the inactive slot. Exit codes match pf1007-apply.
   0 OK, including nothing to do and a cleanup after a finished flip.
   The one-line status file is <parent of staged>/apply.result.
   Nothing-to-do does not write it. */

enum {
    PF_UPA_OK = 0,
    PF_UPA_USAGE = 1,
    PF_UPA_NOTROOT = 2,
    PF_UPA_VERIFY = 3,
    PF_UPA_ENV = 4,
    PF_UPA_ACTIVE = 5,
    PF_UPA_SPACE = 6,
    PF_UPA_IO = 7,
    PF_UPA_ATTEMPTS = 8,
    PF_UPA_READBACK = 9,
    PF_UPA_BUSY = 10,
    PF_UPA_KILLED = 11,
    PF_UPA_NOSLOT = 12
};

typedef struct {
    const char *p1_dir;
    const char *staged_dir;
    const char *floor_dir;
    /* Full path of the new build number. NULL writes pending_build next
       to staged/. Step 9 removes staging and leaves this file. */
    const char *pending_path;
    const char *pubkey_path;
    const char *build_file;
    uint32_t running_build;
    int running_build_set; /* 1: running_build overrides build_file */
    char slot;             /* 'a' or 'b'; 0 reads cmdline_path */
    const char *cmdline_path;
    pf_upd_env_ops env;
    /* NULL writes /proc/sys/vm/drop_caches. Failure is ignored. */
    const char *drop_caches_path;
#ifndef PF_TARGET_FRAME
    /* Non-zero stops before that step's side effects. Steps are 0..9.
       100+file index runs after a .new file is fsynced and before the
       read-back. Return 0 to continue. */
    int (*fault)(void *ctx, int step);
    void *fault_ctx;
    /* 0 and *free_bytes set. Non-zero is IO. NULL uses statvfs. */
    int (*space_free)(void *ctx, uint64_t *free_bytes);
    void *space_ctx;
#endif
} pf_upd_apply_cfg;

int pf_upd_apply(const pf_upd_apply_cfg *cfg);
const char *pf_upd_apply_name(int rc);

#endif
