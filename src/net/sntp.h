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
    /* Empty list uses 0.pool.ntp.org, 1.pool.ntp.org, 2.pool.ntp.org.
       At least two samples must agree before the clock is stepped. */
    const char *hosts[3];
    int n_hosts;
    int port; /* 0 -> 123 */
    const char *resolv_path;
    int allow_explicit;
    const char *explicit_ns;
    int timeout_ms;
    int (*cancel)(void);
    /* 0 or 1 takes one sample from each host. When n_hosts is 1 and this
       is greater than 1, that host is queried this many times (at most 3).
       Two samples must still agree. A list of two or three hosts is unchanged.
       A strict dotted IPv4 host skips DNS. */
    int repeats;
} pf_sntp_cfg;

/* One sample. Same floor, slack, and horizon as SNTP. A step goes through
   pf1007-timeset and stays pending. It does not confirm itself, it does
   not raise the floor, and it does not mark the clock trusted. An
   unchanged clock is not pending. Trust is noted only by pf_sntp_sync. */
int pf_time_apply_sample(time_t unix_s, time_t *stepped_to);

/* Validate leap indicator is not 3 (not synchronised), mode 4, stratum
   1-15, originate echo, non-zero transmit.
   Step only when at least two samples agree, the step passes the floor
   and the horizon, and the skew is more than one second. The step goes
   through pf1007-timeset and stays pending until a verified HTTPS
   handshake confirms it. The saved floor is that verified chain's notBefore,
   not this sample. An unchanged clock is not pending.
   A denied step leaves the clock where it was. PF_SNTP_OK and
   PF_SNTP_UNCHANGED mark the clock trusted for this boot. */
int pf_sntp_sync(const pf_sntp_cfg *cfg, time_t *stepped_to);

#endif
