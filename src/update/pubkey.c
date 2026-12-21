#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "pubkey.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "state.h"

#include "mbedtls/base64.h"
#include "mbedtls/bignum.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/ecp.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"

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
    size_t got = 0;
    int missing = 0;
    if (out) *out = NULL;
    if (!out || !path || !path[0]) return PF_UPD_NOKEY;
    if (pf_upd_read_reg(path, buf, 4096, &got, &missing) != 0) return PF_UPD_NOKEY;
    if (missing) return PF_UPD_NOFILE;
    if (got == 0) return PF_UPD_NOKEY;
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
    {
        const char *begin_mark = "-----BEGIN PUBLIC KEY-----";
        size_t begin_len = sizeof "-----BEGIN PUBLIC KEY-----" - 1;
        int begin_hits = 0;
        size_t bi;
        for (bi = 0; bi + begin_len <= got; bi++) {
            if (memcmp(buf + bi, begin_mark, begin_len) == 0) begin_hits++;
        }
        if (begin_hits > 1) {
            mbedtls_pk_free(&k->pk);
            free(k);
            mbedtls_platform_zeroize(buf, sizeof buf);
            return PF_UPD_NOKEY;
        }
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

struct pf_upd_keyset {
    pf_upd_key *key[2];
    int count;
    int own;
    int placeholder;
    uint32_t number;
};

/* 1 when pk is an EC P-256 key. Used for every key in a set. */
static int spki_is_p256(mbedtls_pk_context *pk) {
    mbedtls_ecp_keypair *pair;
    int pinned;
    if (!pk) return 0;
    pair = mbedtls_pk_ec(*pk);
    pinned = pair && mbedtls_pk_get_type(pk) == MBEDTLS_PK_ECKEY &&
             mbedtls_ecp_keypair_get_group_id(pair) == MBEDTLS_ECP_DP_SECP256R1;
    /* mutation-anchor: p256-only-all-keys */
    if (!pinned) return 0;
    /* mutation-anchor: p256-only-all-keys-end */
    return 1;
}

static int is_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int read_capped(const char *path, unsigned char *buf, size_t cap, size_t *n, int *missing) {
    return pf_upd_read_reg(path, buf, cap, n, missing);
}

static int path_present(const char *path) {
    int missing = 0;
    int fd = pf_upd_open_reg(path, &missing);
    if (fd >= 0) close(fd);
    return !missing;
}

static int keys_distinct(const pf_upd_key *a, const pf_upd_key *b);

static int join_floor(char *dst, size_t n, const char *dir, const char *name) {
    int k;
    if (!dst || !dir || !dir[0] || !name || strchr(name, '/')) return -1;
    k = snprintf(dst, n, "%s/%s", dir, name);
    if (k < 0 || (size_t)k >= n) return -1;
    return 0;
}

static pf_upd_key *key_new(void) {
    pf_upd_key *k = (pf_upd_key *)calloc(1, sizeof *k);
    if (!k) return NULL;
    mbedtls_pk_init(&k->pk);
    return k;
}

static int keep_p256(pf_upd_key *k) {
    if (!k || !spki_is_p256(&k->pk)) return -1;
    k->usable = 1;
    return 0;
}

static int pem_one(const unsigned char *b, size_t n, size_t *off, unsigned char *dst, size_t dstcap,
                   size_t *outn) {
    const char *begin = "-----BEGIN PUBLIC KEY-----";
    const char *end = "-----END PUBLIC KEY-----";
    size_t bl = sizeof "-----BEGIN PUBLIC KEY-----" - 1;
    size_t el = sizeof "-----END PUBLIC KEY-----" - 1;
    size_t i = *off;
    size_t bpos, epos = 0;
    while (i < n && is_ws(b[i])) i++;
    if (i >= n) {
        *off = i;
        return 0;
    }
    if (i + bl > n || memcmp(b + i, begin, bl) != 0) return -1;
    bpos = i;
    for (i = bpos + bl; i + el <= n; i++) {
        if (memcmp(b + i, end, el) == 0) {
            epos = i;
            break;
        }
    }
    if (epos == 0) return -1;
    i = epos + el;
    if (i - bpos + 1 > dstcap) return -1;
    memcpy(dst, b + bpos, i - bpos);
    dst[i - bpos] = 0;
    *outn = i - bpos;
    *off = i;
    return 1;
}

int pf_upd_keyset_load(const char *path, pf_upd_keyset **out) {
    unsigned char buf[4097];
    unsigned char pem[4097];
    pf_upd_keyset *ks;
    size_t got = 0, off = 0;
    int missing = 0;
    int pr;
    if (out) *out = NULL;
    if (!out || !path || !path[0]) return PF_UPD_NOKEY;
    if (read_capped(path, buf, 4096, &got, &missing) != 0) return PF_UPD_NOKEY;
    if (missing) return PF_UPD_NOFILE;
    if (got == 0) return PF_UPD_NOKEY;
    ks = (pf_upd_keyset *)calloc(1, sizeof *ks);
    if (!ks) {
        mbedtls_platform_zeroize(buf, sizeof buf);
        return PF_UPD_NOKEY;
    }
    ks->own = 1;
    if (has_marker(buf, got)) {
        ks->placeholder = 1;
        mbedtls_platform_zeroize(buf, sizeof buf);
        *out = ks;
        return PF_UPD_OK;
    }
    for (;;) {
        size_t pn = 0;
        pf_upd_key *k;
        pr = pem_one(buf, got, &off, pem, sizeof pem, &pn);
        if (pr == 0) break;
        if (pr < 0 || ks->count >= 2) {
            pf_upd_keyset_free(ks);
            mbedtls_platform_zeroize(buf, sizeof buf);
            mbedtls_platform_zeroize(pem, sizeof pem);
            return PF_UPD_NOKEY;
        }
        k = key_new();
        if (!k || mbedtls_pk_parse_public_key(&k->pk, pem, pn + 1) != 0 || keep_p256(k) != 0) {
            pf_upd_key_free(k);
            pf_upd_keyset_free(ks);
            mbedtls_platform_zeroize(buf, sizeof buf);
            mbedtls_platform_zeroize(pem, sizeof pem);
            return PF_UPD_NOKEY;
        }
        ks->key[ks->count++] = k;
    }
    while (off < got && is_ws(buf[off])) off++;
    mbedtls_platform_zeroize(buf, sizeof buf);
    mbedtls_platform_zeroize(pem, sizeof pem);
    if (off != got || ks->count < 1) {
        pf_upd_keyset_free(ks);
        return PF_UPD_NOKEY;
    }
    if (ks->count == 2 && !keys_distinct(ks->key[0], ks->key[1])) {
        pf_upd_keyset_free(ks);
        return PF_UPD_NOKEY;
    }
    *out = ks;
    return PF_UPD_OK;
}

int pf_upd_keyset_borrow(const pf_upd_key *key, pf_upd_keyset **out) {
    pf_upd_keyset *ks;
    if (out) *out = NULL;
    if (!out) return PF_UPD_NOKEY;
    ks = (pf_upd_keyset *)calloc(1, sizeof *ks);
    if (!ks) return PF_UPD_NOKEY;
    ks->own = 0;
    if (key && key->placeholder) {
        ks->placeholder = 1;
    } else if (pf_upd_key_usable(key)) {
        ks->key[0] = (pf_upd_key *)key;
        ks->count = 1;
    }
    *out = ks;
    return PF_UPD_OK;
}

void pf_upd_keyset_free(pf_upd_keyset *ks) {
    int i;
    if (!ks) return;
    if (ks->own) {
        for (i = 0; i < ks->count && i < 2; i++) pf_upd_key_free(ks->key[i]);
    }
    free(ks);
}

int pf_upd_keyset_usable(const pf_upd_keyset *ks) {
    return ks && !ks->placeholder && ks->count > 0 && pf_upd_key_usable(ks->key[0]);
}

int pf_upd_keyset_placeholder(const pf_upd_keyset *ks) {
    return ks && ks->placeholder;
}

int pf_upd_keyset_count(const pf_upd_keyset *ks) {
    return ks ? ks->count : 0;
}

uint32_t pf_upd_keyset_number(const pf_upd_keyset *ks) {
    return ks ? ks->number : 0;
}

const pf_upd_key *pf_upd_keyset_primary(const pf_upd_keyset *ks) {
    return (ks && ks->count >= 1) ? ks->key[0] : NULL;
}

const pf_upd_key *pf_upd_keyset_backup(const pf_upd_keyset *ks) {
    return (ks && ks->count >= 2) ? ks->key[1] : NULL;
}

int pf_upd_keyset_sig_ok(const pf_upd_keyset *ks, const unsigned char hash[32], const void *sig,
                         size_t sig_len) {
    int i;
    if (!ks || ks->placeholder || ks->count < 1) return 0;
    /* mutation-anchor: multikey-either-accepts */
    for (i = 0; i < ks->count; i++) {
        if (pf_upd_sig_ok(ks->key[i], hash, sig, sig_len)) return 1;
    }
    /* mutation-anchor: multikey-either-accepts-end */
    return 0;
}

int pf_upd_hash_update(char slot, const void *manifest, size_t n, unsigned char out[32]) {
    mbedtls_sha256_context ctx;
    static const char prefix[] = "PF1007-UPDATE-V2\n";
    char slotln[8];
    int sn;
    if ((slot != 'a' && slot != 'b') || !manifest || n == 0 || n > PF_UPD_MANIFEST_MAX || !out)
        return -1;
    sn = snprintf(slotln, sizeof slotln, "slot=%c\n", slot);
    if (sn != 7) return -1;
    mbedtls_sha256_init(&ctx);
    if (mbedtls_sha256_starts(&ctx, 0) != 0) {
        mbedtls_sha256_free(&ctx);
        return -1;
    }
    /* mutation-anchor: slot-in-signed-bytes */
    if (mbedtls_sha256_update(&ctx, (const unsigned char *)prefix, sizeof prefix - 1) != 0 ||
        mbedtls_sha256_update(&ctx, (const unsigned char *)slotln, (size_t)sn) != 0)
        goto bad;
    /* mutation-anchor: slot-in-signed-bytes-end */
    if (mbedtls_sha256_update(&ctx, (const unsigned char *)manifest, n) != 0 ||
        mbedtls_sha256_finish(&ctx, out) != 0)
        goto bad;
    mbedtls_sha256_free(&ctx);
    return 0;
bad:
    mbedtls_sha256_free(&ctx);
    return -1;
}

int pf_upd_hash_keyset(const void *text, size_t n, unsigned char out[32]) {
    mbedtls_sha256_context ctx;
    static const char prefix[] = "PF1007-KEYSET-V1\n";
    if (!text || n == 0 || n > PF_UPD_KEYSET_MAX || !out) return -1;
    mbedtls_sha256_init(&ctx);
    if (mbedtls_sha256_starts(&ctx, 0) != 0) {
        mbedtls_sha256_free(&ctx);
        return -1;
    }
    if (mbedtls_sha256_update(&ctx, (const unsigned char *)prefix, sizeof prefix - 1) != 0 ||
        mbedtls_sha256_update(&ctx, (const unsigned char *)text, n) != 0 ||
        mbedtls_sha256_finish(&ctx, out) != 0) {
        mbedtls_sha256_free(&ctx);
        return -1;
    }
    mbedtls_sha256_free(&ctx);
    return 0;
}

static int b64_strict(const char *s, size_t n, unsigned char *out, size_t cap, size_t *olen) {
    size_t i;
    int pad = 0;
    if (!s || n == 0 || (n % 4) != 0 || n > 1024) return -1;
    for (i = 0; i < n; i++) {
        char c = s[i];
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                 c == '+' || c == '/';
        if (c == '=') {
            pad++;
            if (pad > 2 || i < n - 2) return -1;
            continue;
        }
        if (pad || !ok) return -1;
    }
    if (mbedtls_base64_decode(out, cap, olen, (const unsigned char *)s, n) != 0) return -1;
    if (*olen == 0 || *olen > 512) return -1;
    return 0;
}

static int parse_u32_span(const char *s, size_t n, uint32_t *out, uint32_t max, int min1) {
    uint64_t v = 0;
    size_t i;
    if (!s || n == 0 || n > 10 || !out) return -1;
    if (s[0] == '0' && n != 1) return -1;
    for (i = 0; i < n; i++) {
        unsigned d;
        if (s[i] < '0' || s[i] > '9') return -1;
        d = (unsigned)(s[i] - '0');
        if (v > (uint64_t)max / 10ull || (v == (uint64_t)max / 10ull && (uint64_t)d > (uint64_t)max % 10ull))
            return -1;
        v = v * 10ull + d;
    }
    if (min1 && v < 1) return -1;
    *out = (uint32_t)v;
    return 0;
}

static int take_eq(const char *s, size_t n, const char *key, const char **val, size_t *vn) {
    size_t k = strlen(key);
    if (n <= k + 1 || memcmp(s, key, k) != 0 || s[k] != '=') return -1;
    *val = s + k + 1;
    *vn = n - (k + 1);
    return 0;
}

static int key_from_der(const unsigned char *der, size_t der_n, pf_upd_key **out) {
    pf_upd_key *k;
    *out = NULL;
    k = key_new();
    if (!k) return -1;
    if (mbedtls_pk_parse_public_key(&k->pk, der, der_n) != 0 || keep_p256(k) != 0) {
        pf_upd_key_free(k);
        return -1;
    }
    *out = k;
    return 0;
}

static int key_from_b64(const char *s, size_t n, pf_upd_key **out) {
    unsigned char der[512];
    size_t der_n = 0;
    *out = NULL;
    if (b64_strict(s, n, der, sizeof der, &der_n) != 0) return -1;
    return key_from_der(der, der_n, out);
}

/* DER SubjectPublicKeyInfo of a P-256 key: fixed 26 byte header, then the
   65 byte uncompressed point. Built from the point so the frame's Mbed TLS
   needs no PK writer or PEM writer. */
static int spki_der_p256(const pf_upd_key *k, unsigned char out[PF_UPD_SPKI_P256_LEN]) {
    static const unsigned char hdr[26] = {
        0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01,
        0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07, 0x03, 0x42, 0x00};
    mbedtls_ecp_keypair *pair;
    mbedtls_ecp_group grp;
    mbedtls_ecp_point q;
    size_t olen = 0;
    int rc = -1;
    if (!k || !spki_is_p256((mbedtls_pk_context *)&k->pk)) return -1;
    pair = mbedtls_pk_ec(k->pk);
    if (!pair) return -1;
    mbedtls_ecp_group_init(&grp);
    mbedtls_ecp_point_init(&q);
    if (mbedtls_ecp_export(pair, &grp, NULL, &q) == 0 &&
        mbedtls_ecp_point_write_binary(&grp, &q, MBEDTLS_ECP_PF_UNCOMPRESSED, &olen, out + 26,
                                       65) == 0 &&
        olen == 65) {
        memcpy(out, hdr, sizeof hdr);
        rc = 0;
    }
    mbedtls_ecp_point_free(&q);
    mbedtls_ecp_group_free(&grp);
    return rc;
}

#ifdef PF_TEST
int pf_upd_key_spki_der(const pf_upd_key *k, unsigned char out[PF_UPD_SPKI_P256_LEN]) {
    return spki_der_p256(k, out);
}
#endif

static int keys_distinct(const pf_upd_key *a, const pf_upd_key *b) {
    unsigned char da[PF_UPD_SPKI_P256_LEN], db[PF_UPD_SPKI_P256_LEN];
    if (!a || !b) return 0;
    if (spki_der_p256(a, da) != 0 || spki_der_p256(b, db) != 0) return 0;
    return memcmp(da, db, PF_UPD_SPKI_P256_LEN) != 0;
}

int pf_upd_keyset_parse(const void *text, size_t n, pf_upd_keyset **out) {
    const char *s;
    pf_upd_keyset *ks;
    size_t i = 0;
    int state = 0;
    if (out) *out = NULL;
    if (!out || !text || n == 0 || n > PF_UPD_KEYSET_MAX) return PF_UPD_PARSE;
    s = (const char *)text;
    if (s[n - 1] != '\n') return PF_UPD_PARSE;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c != '\n' && (c < 0x20 || c > 0x7e)) return PF_UPD_PARSE;
    }
    ks = (pf_upd_keyset *)calloc(1, sizeof *ks);
    if (!ks) return PF_UPD_PARSE;
    ks->own = 1;
    i = 0;
    while (i < n) {
        size_t start = i, len;
        const char *line, *val;
        size_t vn;
        while (i < n && s[i] != '\n') i++;
        if (i >= n) {
            pf_upd_keyset_free(ks);
            return PF_UPD_PARSE;
        }
        line = s + start;
        len = i - start;
        i++;
        if (len == 0 || state > 3) {
            pf_upd_keyset_free(ks);
            return PF_UPD_PARSE;
        }
        if (state == 0) {
            if (len != sizeof "pf1007-keyset-v1" - 1 || memcmp(line, "pf1007-keyset-v1", len) != 0) {
                pf_upd_keyset_free(ks);
                return PF_UPD_PARSE;
            }
            state = 1;
        } else if (state == 1) {
            uint32_t num = 0;
            if (take_eq(line, len, "keyset", &val, &vn) != 0 ||
                parse_u32_span(val, vn, &num, 4294967294u, 1) != 0) {
                pf_upd_keyset_free(ks);
                return PF_UPD_PARSE;
            }
            ks->number = num;
            state = 2;
        } else if (state == 2 || state == 3) {
            const char *want = (state == 2) ? "key1" : "key2";
            pf_upd_key *k = NULL;
            if (take_eq(line, len, want, &val, &vn) != 0 || key_from_b64(val, vn, &k) != 0) {
                pf_upd_keyset_free(ks);
                return PF_UPD_PARSE;
            }
            ks->key[ks->count++] = k;
            state++;
        }
    }
    if (state != 4) {
        pf_upd_keyset_free(ks);
        return PF_UPD_PARSE;
    }
    /* mutation-anchor: keyset-two-distinct */
    if (!keys_distinct(ks->key[0], ks->key[1])) {
        pf_upd_keyset_free(ks);
        return PF_UPD_PARSE;
    }
    /* mutation-anchor: keyset-two-distinct-end */
    *out = ks;
    return PF_UPD_OK;
}

int pf_upd_keyset_object_ok(const pf_upd_keyset *trust, const void *text, size_t n, const void *sig,
                            size_t sig_len, pf_upd_keyset **out) {
    const pf_upd_key *bk;
    unsigned char hash[32];
    pf_upd_keyset *parsed = NULL;
    int rc;
    if (out) *out = NULL;
    /* mutation-anchor: keyset-backup-only */
    bk = (trust && trust->count > 1) ? trust->key[1] : NULL;
    /* mutation-anchor: keyset-backup-only-end */
    if (!bk) return PF_UPD_KEYSET;
    if (!text || n == 0 || n > PF_UPD_KEYSET_MAX || !sig || sig_len == 0 || sig_len > PF_UPD_SIG_MAX)
        return PF_UPD_PARSE;
    if (pf_upd_hash_keyset(text, n, hash) != 0) return PF_UPD_PARSE;
    if (!pf_upd_sig_ok(bk, hash, sig, sig_len)) return PF_UPD_BADSIG;
    rc = pf_upd_keyset_parse(text, n, &parsed);
    if (rc != PF_UPD_OK) return PF_UPD_PARSE;
    /* mutation-anchor: keyset-monotonic */
    if (parsed->number == 0 || parsed->number <= trust->number) {
        pf_upd_keyset_free(parsed);
        return PF_UPD_KEYSET;
    }
    /* mutation-anchor: keyset-monotonic-end */
    if (out) *out = parsed;
    else pf_upd_keyset_free(parsed);
    return PF_UPD_OK;
}

static pf_upd_keyset *persisted_set(const char *floor_dir) {
    char path[512];
    unsigned char text[PF_UPD_KEYSET_MAX];
    unsigned char sig[PF_UPD_SIG_MAX];
    unsigned char sder[PF_UPD_SPKI_P256_LEN + 1];
    unsigned char hash[32];
    pf_upd_keyset *parsed = NULL;
    pf_upd_key *signer = NULL;
    size_t tn = 0, sn = 0, sdn = 0;
    int missing = 0;
    if (join_floor(path, sizeof path, floor_dir, "keyset") != 0) return NULL;
    if (read_capped(path, text, sizeof text, &tn, &missing) != 0 || missing || tn == 0) return NULL;
    if (join_floor(path, sizeof path, floor_dir, "keyset.sig") != 0) return NULL;
    missing = 0;
    if (read_capped(path, sig, sizeof sig, &sn, &missing) != 0 || missing || sn == 0) return NULL;
    if (join_floor(path, sizeof path, floor_dir, "keyset.signer") != 0) return NULL;
    missing = 0;
    if (read_capped(path, sder, sizeof sder, &sdn, &missing) != 0 || missing ||
        sdn != PF_UPD_SPKI_P256_LEN)
        return NULL;
    if (pf_upd_keyset_parse(text, tn, &parsed) != PF_UPD_OK || !parsed || parsed->number == 0) {
        pf_upd_keyset_free(parsed);
        return NULL;
    }
    if (pf_upd_hash_keyset(text, tn, hash) != 0 || key_from_der(sder, sdn, &signer) != 0 ||
        !pf_upd_sig_ok(signer, hash, sig, sn)) {
        pf_upd_key_free(signer);
        pf_upd_keyset_free(parsed);
        return NULL;
    }
    pf_upd_key_free(signer);
    return parsed;
}

static int floor_keyset_present(const char *floor_dir) {
    char path[512];
    if (join_floor(path, sizeof path, floor_dir, "keyset") == 0 && path_present(path)) return 1;
    if (join_floor(path, sizeof path, floor_dir, "keyset.sig") == 0 && path_present(path)) return 1;
    if (join_floor(path, sizeof path, floor_dir, "keyset.signer") == 0 && path_present(path)) return 1;
    return 0;
}

int pf_upd_keyset_load_effective(const char *pinned, const char *floor_dir, pf_upd_keyset **out) {
    pf_upd_keyset *image = NULL;
    pf_upd_keyset *pers = NULL;
    int rc;
    int any = 0;
    if (out) *out = NULL;
    rc = pf_upd_keyset_load(pinned, &image);
    if (rc != PF_UPD_OK) return rc;
    if (floor_dir && floor_dir[0]) any = floor_keyset_present(floor_dir);
    if (any) pers = persisted_set(floor_dir);
    if (pers) {
        pf_upd_keyset_free(image);
        *out = pers;
        return PF_UPD_OK;
    }
    /* mutation-anchor: keyset-corrupt-fails-closed */
    if (any) {
        pf_upd_keyset_free(image);
        return PF_UPD_NOKEY;
    }
    /* mutation-anchor: keyset-corrupt-fails-closed-end */
    *out = image;
    return PF_UPD_OK;
}

int pf_upd_keyset_store(const char *pinned, const char *floor_dir, const pf_upd_keyset *trust,
                        const void *text, size_t n, const void *sig, size_t sig_len) {
    pf_upd_keyset *obj = NULL;
    pf_upd_keyset *disk = NULL;
    unsigned char sder[PF_UPD_SPKI_P256_LEN];
    unsigned char hash[32];
    uint32_t have = 0, num = 0;
    int rc;
    if (!pinned || !floor_dir || !floor_dir[0] || !trust || trust->count < 2 || !trust->key[1])
        return PF_UPD_KEYSET;
    if (!text || n == 0 || n > PF_UPD_KEYSET_MAX || !sig || sig_len == 0 || sig_len > PF_UPD_SIG_MAX)
        return PF_UPD_PARSE;
    rc = pf_upd_keyset_parse(text, n, &obj);
    if (rc != PF_UPD_OK) return PF_UPD_PARSE;
    num = obj->number;
    pf_upd_keyset_free(obj);
    rc = pf_upd_keyset_load_effective(pinned, floor_dir, &disk);
    if (rc != PF_UPD_OK) return rc;
    have = disk ? disk->number : 0;
    pf_upd_keyset_free(disk);
    /* mutation-anchor: keyset-persist-never-lowers */
    if (have != 0 && num <= have) return PF_UPD_KEYSET;
    /* mutation-anchor: keyset-persist-never-lowers-end */
    if (pf_upd_hash_keyset(text, n, hash) != 0 || !pf_upd_sig_ok(trust->key[1], hash, sig, sig_len))
        return PF_UPD_BADSIG;
    if (spki_der_p256(trust->key[1], sder) != 0) return PF_UPD_NOKEY;
    /* signer, then keyset, then keyset.sig. A cut between these renames is a
       partial set: load_effective returns NOKEY until recovery clears them. */
    if (pf_upd_write_atomic(floor_dir, "keyset.signer", sder, sizeof sder) != 0)
        return PF_UPD_NOFILE;
    if (pf_upd_write_atomic(floor_dir, "keyset", text, n) != 0) return PF_UPD_NOFILE;
    if (pf_upd_write_atomic(floor_dir, "keyset.sig", sig, sig_len) != 0) return PF_UPD_NOFILE;
    return PF_UPD_OK;
}
