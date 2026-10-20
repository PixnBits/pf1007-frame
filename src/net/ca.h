#ifndef PF_NET_CA_H
#define PF_NET_CA_H

#include <stddef.h>
#include <stdint.h>

/* Production bundle. The fetcher opens this path only.
   A test build may point pf_ca_test_hook at another file. The frame
   image ignores that hook. */
#define PF_CA_PATH "/usr/share/pf1007/pf1007-ca.pem"
#define PF_CA_EXPECTED 121

/* 0 and *out set (NUL included in *out_n). -1 unreadable. -2 hash.
   -3 count. The caller frees *out. */
int pf_ca_read(unsigned char **out, size_t *out_n);

/* Path the next read will open. */
const char *pf_ca_active_path(void);
/* Path the last read attempted. Empty until the first read. */
const char *pf_ca_last_path(void);

/* Expected certificate count for the active source. */
int pf_ca_expected_count(void);

/* 0 when parse_rc is 0 and the chain length is the expected count. */
int pf_ca_chain_ok(const void *crt, int parse_rc);

/* Install mbedtls_time so certificate checks use pf_clock_now. */
void pf_ca_install_time(void);

struct mbedtls_x509_crt_profile;
const struct mbedtls_x509_crt_profile *pf_ca_profile(void);

/* Offline verify. PEM lengths include the terminating NUL.
   flags is the mbedtls verify bitset. 0 and flags 0 means the chain
   is trusted for hostname under the profile. */
int pf_ca_verify_pem(const unsigned char *chain, size_t chain_len,
                     const unsigned char *trust, size_t trust_len,
                     const char *hostname, uint32_t *flags);

/* Host tests only. path NULL clears the hook. sha NULL keeps the compiled
   hash. count 0 keeps PF_CA_EXPECTED. Ignored in the frame image. */
void pf_ca_test_hook(const char *path, const unsigned char sha[32], int count);

#endif
