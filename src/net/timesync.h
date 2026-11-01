#ifndef PF_NET_TIMESYNC_H
#define PF_NET_TIMESYNC_H

#include <sys/types.h>

/* Clock sync. One thread, independent of the photo fetcher.
   Steps go through pf_sntp_sync and pf1007-timeset. This module does not
   call clock_settime. CAP_SYS_TIME stays on the helper, so uid 0 does not
   start the thread (same rule as the fetcher).

   Hosts, first match: <config>/ntp.conf (ntp=, optional ntp_port=) when
   that file is a regular mode-0600 file owned by this uid and lists a host;
   otherwise ntp= lines from <config>/secrets/synology.conf under the same
   mode and owner checks; otherwise 0.pool.ntp.org, 1.pool.ntp.org, and
   2.pool.ntp.org. If that pass does not return ok or unchanged, the
   default gateway is queried twice. synology.conf is not required.
   A missing file is the pool. A file that fails the mode, owner, or
   name checks is not used.

   While the clock is not ready, the link is down, or the pass did not
   settle, wait 3 s plus 0–4 s. After a pass that leaves the clock ready,
   wait 900 s plus 0–60 s. Sleep in 200 ms slices. If the link was down
   when the wait started and pf_net_link_up becomes true, the wait ends.
   Start does nothing when the thread is already running. Stop joins.
   Cancel is noticed. No busy loop. */

/* 1 when uid is not 0. */
int pf_timesync_allowed(uid_t uid);

/* config_dir is the pf_config directory. It does not have to contain
   secrets/synology.conf. A second call while the thread is running
   does nothing. */
void pf_timesync_service_start(const char *config_dir);
void pf_timesync_service_stop(void);

/* settled 0 is 3 s plus 0–4 s. settled 1 is 900 s plus 0–60 s.
   jitter is one random byte. */
int pf_timesync_wait_ms(int settled, unsigned jitter);

#ifdef PF_TEST
/* NULL restores the real 200 ms sleep. The hook is called with the
   chosen delay and the sleep returns at once. The frame build has no hook. */
void pf_timesync_test_wait_hook(void (*fn)(int ms));
/* Port override for the mock. 0 clears it. Not a config-file key. */
void pf_timesync_test_dial(int ntp_port);
void pf_timesync_test_dial_clear(void);
/* Ask the running thread to leave after the current pass. Does not join. */
void pf_timesync_test_cancel(void);
#endif

#endif
