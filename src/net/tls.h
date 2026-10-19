#ifndef PF_NET_TLS_H
#define PF_NET_TLS_H

#include <stddef.h>
#include <stdint.h>

/* HTTPS client. Verify is always required. The peer name is sent as SNI
   and checked against the certificate. There is no verify-off switch. */

typedef struct pf_tls pf_tls;

typedef struct {
    int fd;
    const char *hostname;
    const unsigned char *ca_pem; /* NUL-terminated PEM bundle */
    size_t ca_pem_len;           /* includes the NUL */
    int (*cancel)(void);
    /* Absolute CLOCK_MONOTONIC deadline in milliseconds. Updated by the caller. */
    const int64_t *deadline_ms;
} pf_tls_opts;

int pf_tls_handshake(pf_tls **out, const pf_tls_opts *opt);
/* 0 and *got > 0: bytes. 0 and *got == 0: peer closed. -1 error. -2 timeout or cancel. */
int pf_tls_read(pf_tls *t, void *buf, size_t n, size_t *got);
int pf_tls_write(pf_tls *t, const void *buf, size_t n);
void pf_tls_free(pf_tls *t);

#endif
