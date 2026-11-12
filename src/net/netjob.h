#ifndef PF_NET_NETJOB_H
#define PF_NET_NETJOB_H

/* One TLS job at a time. The mutex is not recursive: trylock from the
   thread that already holds it fails, and busy is then 1. unlock is
   only valid after a trylock that returned 0. */

/* 0 when this thread holds the job. -1 when another job holds it. */
int pf_netjob_trylock(void);
void pf_netjob_unlock(void);
/* 1 when any thread holds the job, including the caller. */
int pf_netjob_busy(void);

#endif
