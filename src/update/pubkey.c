#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "pubkey.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mbedtls/bignum.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/ecp.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/platform_util.h"

struct pf_upd_key {
    mbedtls_pk_context pk;
    int usable;
    int placeholder;
};

static int has_marker(const unsigned char *b, size_t n) {
    const char *m = PF_UPD_KEY_PLACEHOLDER;
    size_t ml = sizeof PF_UPD_KEY_PLACEHOLDER - 1;
    size_t i;
    if (n < ml) return 0;
    for (i = 0; i + ml <= n; i++) {
        if (memcmp(b + i, m, ml) == 0) return 1;
    }
    return 0;
}

int pf_upd_key_load(const char *path, pf_upd_key **out) {
    unsigned char buf[4097];
    pf_upd_key *k;
    struct stat st;
    size_t got = 0;
    int fd;
    if (out) *out = NULL;
    if (!out || !path || !path[0]) return PF_UPD_NOKEY;
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT ? PF_UPD_NOFILE : PF_UPD_NOKEY;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        (uint64_t)st.st_size > 4096) {
        close(fd);
        return PF_UPD_NOKEY;
    }
    while (got < (size_t)st.st_size) {
        ssize_t r = read(fd, buf + got, (size_t)st.st_size - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            mbedtls_platform_zeroize(buf, sizeof buf);
            return PF_UPD_NOKEY;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got != (size_t)st.st_size) {
        mbedtls_platform_zeroize(buf, sizeof buf);
        return PF_UPD_NOKEY;
    }
    buf[got] = 0;
    k = (pf_upd_key *)calloc(1, sizeof *k);
    if (!k) {
        mbedtls_platform_zeroize(buf, sizeof buf);
        return PF_UPD_NOKEY;
    }
    mbedtls_pk_init(&k->pk);
    if (has_marker(buf, got)) {
        k->placeholder = 1;
        k->usable = 0;
        mbedtls_platform_zeroize(buf, sizeof buf);
        *out = k;
        return PF_UPD_OK;
    }
    if (mbedtls_pk_parse_public_key(&k->pk, buf, got + 1) != 0) {
        mbedtls_pk_free(&k->pk);
        free(k);
        mbedtls_platform_zeroize(buf, sizeof buf);
        return PF_UPD_NOKEY;
    }
    mbedtls_platform_zeroize(buf, sizeof buf);
    {
        mbedtls_ecp_keypair *ec = mbedtls_pk_ec(k->pk);
        /* mutation-anchor: key-pin-p256 */
        if (!ec || mbedtls_pk_get_type(&k->pk) != MBEDTLS_PK_ECKEY ||
            mbedtls_ecp_keypair_get_group_id(ec) != MBEDTLS_ECP_DP_SECP256R1) {
            /* mutation-anchor: key-pin-p256-end */
            mbedtls_pk_free(&k->pk);
            free(k);
            return PF_UPD_NOKEY;
        }
    }
    k->usable = 1;
    *out = k;
    return PF_UPD_OK;
}

/* Strict DER length. Short form only when the value fits in one byte.
   0x81 <n> with n < 128 is the non-minimal BER form and is refused. */
static int der_len(const unsigned char **pp, const unsigned char *end, size_t *out) {
    const unsigned char *p = *pp;
    unsigned char b;
    if (p >= end) return -1;
    b = *p++;
    if (b == 0x80) return -1;
    if (b < 0x80) {
        *out = b;
        *pp = p;
        return 0;
    }
    if (b != 0x81 || p >= end) return -1;
    /* mutation-anchor: sig-reject-nonminimal-der */
    if (p[0] < 0x80) return -1;
    /* mutation-anchor: sig-reject-nonminimal-der-end */
    *out = p[0];
    *pp = p + 1;
    return 0;
}

static int der_mpi(const unsigned char **pp, const unsigned char *end, mbedtls_mpi *x) {
    const unsigned char *p;
    size_t len = 0;
    if (*pp >= end || **pp != 0x02) return -1;
    (*pp)++;
    if (der_len(pp, end, &len) != 0) return -1;
    p = *pp;
    if (len < 1 || p + len > end) return -1;
    if ((p[0] & 0x80) != 0) return -1;
    if (p[0] == 0x00 && (len == 1 || (p[1] & 0x80) == 0)) return -1;
    if (mbedtls_mpi_read_binary(x, p, len) != 0) return -1;
    *pp = p + len;
    return 0;
}

int pf_upd_key_usable(const pf_upd_key *k) {
    return k && k->usable && !k->placeholder;
}

int pf_upd_key_placeholder(const pf_upd_key *k) {
    return k && k->placeholder;
}

void pf_upd_key_free(pf_upd_key *k) {
    if (!k) return;
    mbedtls_pk_free(&k->pk);
    free(k);
}

int pf_upd_sig_ok(const pf_upd_key *key, const unsigned char hash[32], const void *sig,
                  size_t sig_len) {
    mbedtls_ecp_keypair *ec;
    mbedtls_ecp_group grp;
    mbedtls_ecp_point Q;
    mbedtls_mpi r, s, half;
    const unsigned char *p, *end;
    size_t seq_len = 0;
    int rc = -1;
    int ok = 0;
    if (!pf_upd_key_usable(key) || !hash || !sig || sig_len == 0 || sig_len > PF_UPD_SIG_MAX)
        return 0;
    ec = mbedtls_pk_ec(*(mbedtls_pk_context *)&key->pk);
    if (!ec) return 0;
    p = (const unsigned char *)sig;
    end = p + sig_len;
    if (*p++ != 0x30) return 0;
    if (der_len(&p, end, &seq_len) != 0 || p + seq_len != end) return 0;
    mbedtls_ecp_group_init(&grp);
    mbedtls_ecp_point_init(&Q);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    mbedtls_mpi_init(&half);
    if (der_mpi(&p, end, &r) != 0 || der_mpi(&p, end, &s) != 0 || p != end) goto done;
    if (mbedtls_ecp_export(ec, &grp, NULL, &Q) != 0) goto done;
    if (mbedtls_mpi_cmp_int(&r, 1) < 0 || mbedtls_mpi_cmp_int(&s, 1) < 0) goto done;
    if (mbedtls_mpi_cmp_mpi(&r, &grp.N) >= 0 || mbedtls_mpi_cmp_mpi(&s, &grp.N) >= 0) goto done;
    if (mbedtls_mpi_copy(&half, &grp.N) != 0 || mbedtls_mpi_shift_r(&half, 1) != 0) goto done;
    /* mutation-anchor: sig-reject-high-s */
    if (mbedtls_mpi_cmp_mpi(&s, &half) > 0) goto done;
    /* mutation-anchor: sig-reject-high-s-end */
    /* mutation-anchor: upd-sig-verify */
    rc = mbedtls_ecdsa_verify(&grp, hash, 32, &Q, &r, &s);
    /* mutation-anchor: upd-sig-verify-end */
    ok = (rc == 0);
done:
    mbedtls_ecp_group_free(&grp);
    mbedtls_ecp_point_free(&Q);
    mbedtls_mpi_free(&r);
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&half);
    return ok;
}
