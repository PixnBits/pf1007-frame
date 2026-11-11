#ifndef PF_TEST_UPD_LOW_S_H
#define PF_TEST_UPD_LOW_S_H
/* Test-only. mbedtls_pk_sign may emit high S. Rewrite to low S so the
   strict verifier accepts a signature the tests just created. */
#include "mbedtls/bignum.h"
#include "mbedtls/ecp.h"

static int pf_test_der_len(const unsigned char **pp, const unsigned char *end, size_t *out) {
    unsigned char b;
    if (*pp >= end) return -1;
    b = *(*pp)++;
    if (b < 0x80) {
        *out = b;
        return 0;
    }
    if (b != 0x81 || *pp >= end) return -1;
    *out = *(*pp)++;
    return 0;
}

static int pf_test_der_int(const unsigned char **pp, const unsigned char *end, mbedtls_mpi *x) {
    const unsigned char *p;
    size_t len = 0;
    if (*pp >= end || **pp != 0x02) return -1;
    (*pp)++;
    if (pf_test_der_len(pp, end, &len) != 0 || len < 1) return -1;
    p = *pp;
    if (p + len > end) return -1;
    if (mbedtls_mpi_read_binary(x, p, len) != 0) return -1;
    *pp = p + len;
    return 0;
}

static int pf_test_put_int(unsigned char *dst, size_t cap, size_t *n, const mbedtls_mpi *v) {
    unsigned char be[48];
    size_t len = mbedtls_mpi_size(v);
    int pad;
    if (len == 0) {
        be[0] = 0;
        len = 1;
    } else {
        if (len > sizeof be) return -1;
        if (mbedtls_mpi_write_binary(v, be, len) != 0) return -1;
    }
    pad = (be[0] & 0x80) != 0;
    if (*n + 2u + (size_t)pad + len > cap) return -1;
    dst[(*n)++] = 0x02;
    dst[(*n)++] = (unsigned char)(pad + len);
    if (pad) dst[(*n)++] = 0x00;
    memcpy(dst + *n, be, len);
    *n += len;
    return 0;
}

static int pf_test_encode_rs(const mbedtls_mpi *r, const mbedtls_mpi *s, unsigned char *out,
                             size_t cap, size_t *out_n) {
    unsigned char body[96];
    size_t bn = 0;
    if (pf_test_put_int(body, sizeof body, &bn, r) != 0) return -1;
    if (pf_test_put_int(body, sizeof body, &bn, s) != 0) return -1;
    if (bn >= 128 || 2 + bn > cap) return -1;
    out[0] = 0x30;
    out[1] = (unsigned char)bn;
    memcpy(out + 2, body, bn);
    *out_n = 2 + bn;
    return 0;
}

/* 0 and *sig_len updated. The values are the low-S pair of the input DER. */
static int pf_test_low_s(mbedtls_pk_context *sk, unsigned char *sig, size_t *sig_len) {
    mbedtls_ecp_keypair *ec;
    mbedtls_ecp_group grp;
    mbedtls_mpi r, s, half;
    const unsigned char *p, *end;
    size_t seq = 0, n = 0;
    unsigned char out[96];
    int rc = -1;
    if (!sk || !sig || !sig_len || *sig_len < 8 || *sig_len > 96) return -1;
    ec = mbedtls_pk_ec(*sk);
    if (!ec) return -1;
    p = sig;
    end = sig + *sig_len;
    if (*p++ != 0x30) return -1;
    if (pf_test_der_len(&p, end, &seq) != 0 || p + seq != end) return -1;
    mbedtls_ecp_group_init(&grp);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    mbedtls_mpi_init(&half);
    if (pf_test_der_int(&p, end, &r) != 0 || pf_test_der_int(&p, end, &s) != 0 || p != end)
        goto done;
    if (mbedtls_ecp_export(ec, &grp, NULL, NULL) != 0) goto done;
    if (mbedtls_mpi_copy(&half, &grp.N) != 0 || mbedtls_mpi_shift_r(&half, 1) != 0) goto done;
    if (mbedtls_mpi_cmp_mpi(&s, &half) > 0) {
        if (mbedtls_mpi_sub_mpi(&s, &grp.N, &s) != 0) goto done;
    }
    /* Caller buffers are at least 96 bytes. *sig_len is the used length. */
    if (pf_test_encode_rs(&r, &s, out, sizeof out, &n) != 0 || n > 96) goto done;
    memcpy(sig, out, n);
    *sig_len = n;
    rc = 0;
done:
    mbedtls_ecp_group_free(&grp);
    mbedtls_mpi_free(&r);
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&half);
    return rc;
}

/* High-S twin of a low-S signature: s' = n - s. */
static int pf_test_high_s(mbedtls_pk_context *sk, const unsigned char *sig, size_t sig_len,
                          unsigned char *out, size_t *out_n) {
    mbedtls_ecp_keypair *ec;
    mbedtls_ecp_group grp;
    mbedtls_mpi r, s;
    const unsigned char *p, *end;
    size_t seq = 0;
    int rc = -1;
    ec = mbedtls_pk_ec(*sk);
    if (!ec) return -1;
    p = sig;
    end = sig + sig_len;
    if (*p++ != 0x30) return -1;
    if (pf_test_der_len(&p, end, &seq) != 0 || p + seq != end) return -1;
    mbedtls_ecp_group_init(&grp);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    if (pf_test_der_int(&p, end, &r) != 0 || pf_test_der_int(&p, end, &s) != 0 || p != end)
        goto done;
    if (mbedtls_ecp_export(ec, &grp, NULL, NULL) != 0) goto done;
    if (mbedtls_mpi_sub_mpi(&s, &grp.N, &s) != 0) goto done;
    if (pf_test_encode_rs(&r, &s, out, 96, out_n) != 0) goto done;
    rc = 0;
done:
    mbedtls_ecp_group_free(&grp);
    mbedtls_mpi_free(&r);
    mbedtls_mpi_free(&s);
    return rc;
}
#endif
