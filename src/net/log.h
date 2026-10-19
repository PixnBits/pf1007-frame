#ifndef PF_NET_LOG_H
#define PF_NET_LOG_H

#include <stddef.h>

/* Log line. Never pass a password, a sharing_sid, a cookie, or a request body. */
void pf_logf(const char *fmt, ...);
void pf_log_set(void (*fn)(const char *line, void *ud), void *ud);
void pf_wipe(void *p, size_t n);

#endif
