#ifndef PF_UPDATE_ENVOPS_H
#define PF_UPDATE_ENVOPS_H

#include <stddef.h>

/* U-Boot environment. get copies one value, without a trailing newline.
   set3 writes boot_slot, bootcount, and upgrade_available in one call.
   0 on success, -1 on refusal or failure. A NULL function pointer is
   not called. The real backend is fw_printenv / fw_setenv. Tests pass
   a file-backed fake. A cut during the real write is not simulated:
   the redundant CRC'd store keeps the old value, and the fake does too. */

typedef struct {
    int (*get)(void *ctx, const char *name, char *buf, size_t n);
    int (*set3)(void *ctx, const char *boot_slot, const char *bootcount,
                const char *upgrade_available);
    void *ctx;
} pf_upd_env_ops;

int pf_upd_env_get(const char *name, char *buf, size_t n);
int pf_upd_env_set3(const char *boot_slot, const char *bootcount,
                    const char *upgrade_available);
/* Fills ops with the real backend. ctx is unused. */
void pf_upd_env_real(pf_upd_env_ops *ops);

#endif
