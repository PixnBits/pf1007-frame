/* Compiled against the frame (client) config and not linked.
   A server, DTLS, PSK, or renegotiation define fails the build. */
#include "mbedtls/build_info.h"

#ifndef MBEDTLS_SSL_CLI_C
#error "frame mbedtls config is missing the TLS client"
#endif
#ifndef MBEDTLS_SSL_PROTO_TLS1_2
#error "frame mbedtls config is missing TLS 1.2"
#endif
#ifndef MBEDTLS_SSL_PROTO_TLS1_3
#error "frame mbedtls config is missing TLS 1.3"
#endif
#ifndef MBEDTLS_HAVE_TIME_DATE
#error "frame mbedtls config must check certificate expiry"
#endif
#ifndef MBEDTLS_SSL_SERVER_NAME_INDICATION
#error "frame mbedtls config must send SNI"
#endif
#ifndef MBEDTLS_SHA384_C
#error "frame mbedtls config must verify SHA-384 signatures"
#endif
#ifndef MBEDTLS_SHA512_C
#error "frame mbedtls config must verify SHA-512 signatures"
#endif
#ifndef MBEDTLS_SHA1_C
#error "frame mbedtls config must parse SHA-1 signed roots"
#endif
#ifndef MBEDTLS_ECDSA_C
#error "frame mbedtls config must verify ECDSA certificates"
#endif
#ifndef MBEDTLS_ECP_DP_SECP384R1_ENABLED
#error "frame mbedtls config must include secp384r1"
#endif
#ifndef MBEDTLS_ECP_DP_SECP521R1_ENABLED
#error "frame mbedtls config must include secp521r1"
#endif
#ifndef MBEDTLS_PLATFORM_TIME_ALT
#error "frame mbedtls config must use the pf clock for certificate time"
#endif
#ifdef MBEDTLS_SSL_SRV_C
#error "frame mbedtls config must not include the TLS server"
#endif
#ifdef MBEDTLS_SSL_PROTO_DTLS
#error "frame mbedtls config must not include DTLS"
#endif
#ifdef MBEDTLS_SSL_RENEGOTIATION
#error "frame mbedtls config must not allow renegotiation"
#endif
#ifdef MBEDTLS_KEY_EXCHANGE_PSK_ENABLED
#error "frame mbedtls config must not enable PSK"
#endif
#ifdef MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_PSK_ENABLED
#error "frame mbedtls config must not enable TLS 1.3 PSK"
#endif
#ifdef MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_PSK_EPHEMERAL_ENABLED
#error "frame mbedtls config must not enable TLS 1.3 PSK ephemeral"
#endif
#ifdef MBEDTLS_FS_IO
#error "frame mbedtls config must not read certificates through the mbedtls filesystem API"
#endif

int pf_mbedtls_client_config_checked(void) {
    return 1;
}
