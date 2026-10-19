#ifndef PF_NET_SNTP_H
#define PF_NET_SNTP_H

#include "dns.h"

#include <time.h>

enum {
    PF_SNTP_OK = 0,
    PF_SNTP_UNCHANGED = 1,
    PF_SNTP_DENIED = 2,
    PF_SNTP_IMPLAUSIBLE = 3,
    PF_SNTP_FAIL = 4,
    PF_SNTP_TIMEOUT = 5
};

typedef struct {
    /* Empty host means pool.ntp.org. Up to 3 names, tried in order. */
    const char *hosts[3];
    int n_hosts;
    int port; /* 0 -> 123 */
    const char *resolv_path;
    int allow_explicit;
    const char *explicit_ns;
    int timeout_ms;
    int (*cancel)(void);
} pf_sntp_cfg;

/* Validate mode 4, stratum 1-15, originate echo, non-zero transmit.
   Step the clock only when the skew is more than one second and the
   sample is at or after PF_SOURCE_DATE_EPOCH. A denied clock_settime
   leaves the clock where it was. */
int pf_sntp_sync(const pf_sntp_cfg *cfg, time_t *stepped_to);

#endif
