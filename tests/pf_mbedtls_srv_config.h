/**
 * Test-binary config only. The frame image uses src/net/pf_mbedtls_config.h,
 * which does not define MBEDTLS_SSL_SRV_C. This header adds the server
 * so the in-process mock can complete a TLS handshake. It is not installed
 * on the device and is not linked into pf1007-ui.
 */
#ifndef PF_MBEDTLS_SRV_CONFIG_H
#define PF_MBEDTLS_SRV_CONFIG_H

#include "../src/net/pf_mbedtls_config.h"

#define MBEDTLS_SSL_SRV_C

/* Host tests generate a throwaway P-256 key and write PEM and DER.
   The frame config parses and verifies only. */
#define MBEDTLS_PK_WRITE_C
#define MBEDTLS_PEM_WRITE_C

#endif
