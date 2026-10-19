#ifndef PF_NET_LOG_H
#define PF_NET_LOG_H

#include <stddef.h>

/* Log line. Never pass a password, a sharing_sid, a cookie, a request body,
   or a share URL. Never log a sharing id next to a password. */
void pf_logf(const char *fmt, ...);
void pf_log_set(void (*fn)(const char *line, void *ud), void *ud);
void pf_wipe(void *p, size_t n);

#endif
