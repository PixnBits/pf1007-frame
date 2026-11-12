#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "netjob.h"

#include <pthread.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

int pf_netjob_trylock(void) {
    if (pthread_mutex_trylock(&g_mu) != 0) return -1;
    return 0;
}

void pf_netjob_unlock(void) { pthread_mutex_unlock(&g_mu); }

int pf_netjob_busy(void) {
    if (pthread_mutex_trylock(&g_mu) != 0) return 1;
    pthread_mutex_unlock(&g_mu);
    return 0;
}
