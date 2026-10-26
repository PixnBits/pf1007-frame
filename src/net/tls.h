#ifndef PF_NET_TLS_H
#define PF_NET_TLS_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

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
/* 1 only when flags is exactly MBEDTLS_X509_BADCERT_NOT_TRUSTED.
   Any other bit, including combined with NOT_TRUSTED, is 0. */
int pf_tls_verify_flags_selfsigned(uint32_t flags);
/* 1 when this thread's last handshake failed verify with only NOT_TRUSTED.
   A timeout or a handshake that never reached verify returns 0. Does not
   change the handshake result. */
int pf_tls_verify_was_selfsigned(void);
/* Leaf SHA-256 from this thread's last handshake verify, even when the
   certificate was not trusted. Display only. Does not change verification.
   grouped needs at least 80 bytes. Returns 0, or -1 when no leaf was seen. */
int pf_tls_leaf_sha256(unsigned char out[32]);
int pf_tls_leaf_grouped(char *out, size_t n);
/* After pf_tls_handshake returned 0. *out is the latest notBefore across
   the leaf and the intermediates mbedtls verified. The trust anchor is
   not included, and a certificate that was sent but is not in that chain
   is not included. Verify flags are checked again and must be 0. Returns
   0, or -1 when that set is empty. */
int pf_tls_chain_not_before(const pf_tls *t, time_t *out);
/* After pf_tls_handshake returned 0. Copies the SHA-256 of each recorded
   non-anchor certificate. Returns the count, or -1 when that set is empty
   or cap is too small. */
int pf_tls_recorded_sha256(const pf_tls *t, unsigned char digs[][32], int cap);
/* 0 and *got > 0: bytes. 0 and *got == 0: peer closed. -1 error. -2 timeout or cancel. */
int pf_tls_read(pf_tls *t, void *buf, size_t n, size_t *got);
int pf_tls_write(pf_tls *t, const void *buf, size_t n);
void pf_tls_free(pf_tls *t);

#endif
