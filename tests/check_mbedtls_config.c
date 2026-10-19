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
