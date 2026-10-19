#define _GNU_SOURCE
#include "ca.h"

#include "clock.h"
#include "log.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mbedtls/platform_time.h"
#include "mbedtls/sha256.h"
#include "mbedtls/x509_crt.h"

/* sha256 of third_party/certs/ca-certificates-20260601.crt, pinned in LOCK. */
static const unsigned char k_ca_sha[32] = {
    0x80, 0xee, 0xdd, 0x80, 0x8e, 0x4c, 0xbd, 0x6f,
    0xd4, 0x2e, 0x12, 0x5d, 0xa2, 0xea, 0x22, 0x5f,
    0xd1, 0x36, 0x5d, 0x8e, 0x29, 0xed, 0xef, 0x8b,
    0xcc, 0x45, 0xff, 0x8b, 0xc7, 0x04, 0x4c, 0xe2
};

enum { CA_CAP = 256 * 1024 };

static const mbedtls_x509_crt_profile k_profile = {
    MBEDTLS_X509_ID_FLAG(MBEDTLS_MD_SHA256) |
        MBEDTLS_X509_ID_FLAG(MBEDTLS_MD_SHA384) |
        MBEDTLS_X509_ID_FLAG(MBEDTLS_MD_SHA512),
    MBEDTLS_X509_ID_FLAG(MBEDTLS_PK_RSA) |
        MBEDTLS_X509_ID_FLAG(MBEDTLS_PK_ECKEY) |
        MBEDTLS_X509_ID_FLAG(MBEDTLS_PK_ECDSA) |
        MBEDTLS_X509_ID_FLAG(MBEDTLS_PK_RSASSA_PSS),
    MBEDTLS_X509_ID_FLAG(MBEDTLS_ECP_DP_SECP256R1) |
        MBEDTLS_X509_ID_FLAG(MBEDTLS_ECP_DP_SECP384R1) |
        MBEDTLS_X509_ID_FLAG(MBEDTLS_ECP_DP_SECP521R1),
    2048
};

#if !defined(PF_TARGET_FRAME)
static int g_hook;
static const char *g_hook_path;
static unsigned char g_hook_sha[32];
static int g_hook_have_sha;
static int g_hook_count;
#endif

static char g_last[512];

static mbedtls_time_t pf_mbedtls_time(mbedtls_time_t *tloc) {
    time_t now = pf_clock_now();
    if (tloc) *tloc = (mbedtls_time_t)now;
    return (mbedtls_time_t)now;
}

static void pf_ca_ctor(void) __attribute__((constructor));
static void pf_ca_ctor(void) { pf_ca_install_time(); }

void pf_ca_install_time(void) {
    mbedtls_platform_set_time(pf_mbedtls_time);
}

const struct mbedtls_x509_crt_profile *pf_ca_profile(void) {
    return &k_profile;
}

void pf_ca_test_hook(const char *path, const unsigned char sha[32], int count) {
#if defined(PF_TARGET_FRAME)
    (void)path;
    (void)sha;
    (void)count;
#else
    if (!path || !path[0]) {
        g_hook = 0;
        g_hook_path = NULL;
        g_hook_have_sha = 0;
        g_hook_count = 0;
        return;
    }
    g_hook = 1;
    g_hook_path = path;
    g_hook_have_sha = sha != NULL;
    if (sha) memcpy(g_hook_sha, sha, 32);
    g_hook_count = count;
#endif
}

const char *pf_ca_active_path(void) {
#if !defined(PF_TARGET_FRAME)
    if (g_hook && g_hook_path && g_hook_path[0]) return g_hook_path;
#endif
    return PF_CA_PATH;
}

const char *pf_ca_last_path(void) { return g_last; }

int pf_ca_expected_count(void) {
#if !defined(PF_TARGET_FRAME)
    if (g_hook && g_hook_count > 0) return g_hook_count;
#endif
    return PF_CA_EXPECTED;
}

static int sha_eq(const unsigned char *a, const unsigned char *b) {
    unsigned diff = 0;
    int i;
    for (i = 0; i < 32; i++) diff |= (unsigned)(a[i] ^ b[i]);
    return diff == 0;
}

static const unsigned char *expected_sha(void) {
#if !defined(PF_TARGET_FRAME)
    if (g_hook && g_hook_have_sha) return g_hook_sha;
#endif
    return k_ca_sha;
}

static int crt_count(const mbedtls_x509_crt *crt) {
    int n = 0;
    while (crt && crt->raw.p) {
        n++;
        if (n > 10000) return -1;
        crt = crt->next;
    }
    return n;
}

int pf_ca_chain_ok(const void *crt, int parse_rc) {
    int n;
    if (!crt || parse_rc != 0) return -1;
    n = crt_count((const mbedtls_x509_crt *)crt);
    if (n != pf_ca_expected_count()) return -1;
    return 0;
}

int pf_ca_read(unsigned char **out, size_t *out_n) {
    const char *path = pf_ca_active_path();
    int fd;
    struct stat st;
    unsigned char *buf = NULL;
    unsigned char dig[32];
    mbedtls_x509_crt crt;
    size_t n;
    int rc, count;
    FILE *f;
    if (out) *out = NULL;
    if (out_n) *out_n = 0;
    g_last[0] = 0;
    if (!out || !out_n || !path || !path[0]) return -1;
    snprintf(g_last, sizeof g_last, "%s", path);
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        pf_logf("ca bundle unreadable");
        return -1;
    }
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        (unsigned long long)st.st_size > CA_CAP) {
        close(fd);
        pf_logf("ca bundle unreadable");
        return -1;
    }
    buf = (unsigned char *)malloc((size_t)st.st_size + 1);
    if (!buf) {
        close(fd);
        return -1;
    }
    f = fdopen(fd, "rb");
    if (!f) {
        close(fd);
        free(buf);
        return -1;
    }
    n = fread(buf, 1, (size_t)st.st_size, f);
    fclose(f);
    if (n != (size_t)st.st_size) {
        free(buf);
        pf_logf("ca bundle unreadable");
        return -1;
    }
    buf[n] = 0;
    if (mbedtls_sha256(buf, n, dig, 0) != 0 || !sha_eq(dig, expected_sha())) {
        free(buf);
        pf_logf("ca bundle hash mismatch");
        return -2;
    }
    mbedtls_x509_crt_init(&crt);
    pf_ca_install_time();
    rc = mbedtls_x509_crt_parse(&crt, buf, n + 1);
    count = crt_count(&crt);
    mbedtls_x509_crt_free(&crt);
    if (rc != 0 || count != pf_ca_expected_count()) {
        free(buf);
        pf_logf("ca bundle count %d expected %d", count, pf_ca_expected_count());
        return -3;
    }
    *out = buf;
    *out_n = n + 1;
    return 0;
}

int pf_ca_verify_pem(const unsigned char *chain, size_t chain_len,
                     const unsigned char *trust, size_t trust_len,
                     const char *hostname, uint32_t *flags) {
    mbedtls_x509_crt crt, ca;
    uint32_t fl = 0;
    int rc, pr;
    if (flags) *flags = ~0u;
    if (!chain || chain_len < 16 || !trust || trust_len < 16 || !hostname || !hostname[0])
        return -1;
    pf_ca_install_time();
    mbedtls_x509_crt_init(&crt);
    mbedtls_x509_crt_init(&ca);
    pr = mbedtls_x509_crt_parse(&crt, chain, chain_len);
    if (pr != 0 || !crt.raw.p) {
        mbedtls_x509_crt_free(&crt);
        mbedtls_x509_crt_free(&ca);
        return -1;
    }
    pr = mbedtls_x509_crt_parse(&ca, trust, trust_len);
    if (pr != 0 || !ca.raw.p) {
        mbedtls_x509_crt_free(&crt);
        mbedtls_x509_crt_free(&ca);
        return -1;
    }
    rc = mbedtls_x509_crt_verify_with_profile(&crt, &ca, NULL, &k_profile, hostname,
                                              &fl, NULL, NULL);
    if (flags) *flags = fl;
    mbedtls_x509_crt_free(&crt);
    mbedtls_x509_crt_free(&ca);
    if (rc != 0 && fl == 0) return -1;
    return fl == 0 ? 0 : -1;
}
