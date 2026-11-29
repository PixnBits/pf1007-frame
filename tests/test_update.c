#define _GNU_SOURCE
#include "src/net/clock.h"
#include "src/update/manifest.h"
#include "src/update/pubkey.h"
#include "src/update/sched.h"
#include "src/update/state.h"
#include "tmp_sweep.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mbedtls/base64.h"
#include "mbedtls/ecp.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "tests/upd_low_s.h"

static int *g_n;
static int *g_fail;

static void arm_hang(void);
static void disarm_hang(void);
static int plant_fifo(const char *path);

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static const char *k_logical[3] = {
    "zImage",
    "sun8i-a33-pf1007-emmc.dtb",
    "uInitrd"
};

static int rng_cb(void *ud, unsigned char *buf, size_t n) {
    (void)ud;
    return pf_random(buf, n);
}

static int make_p256(mbedtls_pk_context *pk) {
    const mbedtls_pk_info_t *info;
    mbedtls_ecp_keypair *ec;
    int rc;
    mbedtls_pk_init(pk);
    info = mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY);
    if (!info) return -1;
    rc = mbedtls_pk_setup(pk, info);
    if (rc != 0) return rc;
    ec = mbedtls_pk_ec(*pk);
    if (!ec) return -1;
    return mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, ec, rng_cb, NULL);
}

static int appendf(char *dst, size_t cap, size_t *n, const char *fmt, ...) {
    va_list ap;
    int k;
    if (*n >= cap) return -1;
    va_start(ap, fmt);
    k = vsnprintf(dst + *n, cap - *n, fmt, ap);
    va_end(ap);
    if (k < 0 || (size_t)k >= cap - *n) return -1;
    *n += (size_t)k;
    return 0;
}

/* Canonical manifest. sizes NULL is 12, 34, 56. hex0/name0/asset0 override
   file 0 only. tail is appended raw. issued_at is required. have_ks adds
   keyset= before the file lines. */
static size_t man_build(char *dst, size_t cap, int with_sde, uint32_t build, uint32_t min_from,
                        const char *board, const char *version, const char *tag,
                        const uint64_t sizes[3], const char *hex0, const char *name0,
                        const char *asset0, const char *tail, uint64_t issued, int have_ks,
                        uint32_t ksnum) {
    char hexdef[65];
    char asset[96];
    size_t n = 0;
    int i;
    uint64_t defsz[3] = {12, 34, 56};
    if (!board) board = "pf1007";
    if (!version) version = "1.2.3";
    if (!tag) tag = "v1.2.3";
    if (!build) build = 7;
    memset(hexdef, 'a', 64);
    hexdef[64] = 0;
    if (appendf(dst, cap, &n, "pf1007-update=1\nboard=%s\nversion=%s\nbuild=%u\nissued_at=%llu\n",
                board, version, build, (unsigned long long)issued) != 0)
        return 0;
    if (with_sde && appendf(dst, cap, &n, "sde=1700000000\n") != 0) return 0;
    if (appendf(dst, cap, &n, "min_from=%u\ntag=%s\n", min_from, tag) != 0) return 0;
    if (have_ks && appendf(dst, cap, &n, "keyset=%u\n", ksnum) != 0) return 0;
    for (i = 0; i < 3; i++) {
        const char *name = (i == 0 && name0) ? name0 : k_logical[i];
        const char *hex = (i == 0 && hex0) ? hex0 : hexdef;
        const char *as;
        uint64_t sz = sizes ? sizes[i] : defsz[i];
        int k;
        if (i == 0 && asset0) {
            as = asset0;
        } else {
            k = snprintf(asset, sizeof asset, "pf1007-b%u-%s", build, name);
            if (k < 0 || (size_t)k >= sizeof asset) return 0;
            as = asset;
        }
        if (appendf(dst, cap, &n, "file %s %s %llu %s\n", name, hex, (unsigned long long)sz, as) != 0)
            return 0;
    }
    if (tail && appendf(dst, cap, &n, "%s", tail) != 0) return 0;
    return n;
}

static size_t man_text(char *dst, size_t cap, int with_sde, uint32_t build, uint32_t min_from,
                       const char *board, const char *version, const char *tag,
                       const uint64_t sizes[3], const char *hex0, const char *name0,
                       const char *asset0, const char *tail) {
    return man_build(dst, cap, with_sde, build, min_from, board, version, tag, sizes, hex0, name0,
                     asset0, tail, 1700000000ull, 0, 0);
}

static int sign_bytes(mbedtls_pk_context *sk, const void *msg, size_t n, unsigned char *sig,
                      size_t *sig_len) {
    unsigned char hash[32];
    int rc = mbedtls_sha256((const unsigned char *)msg, n, hash, 0);
    if (rc != 0) return rc;
    rc = mbedtls_pk_sign(sk, MBEDTLS_MD_SHA256, hash, 32, sig, 128, sig_len, rng_cb, NULL);
    if (rc != 0) return rc;
    return pf_test_low_s(sk, sig, sig_len);
}

static int sign_slot(mbedtls_pk_context *sk, char slot, const void *msg, size_t n,
                     unsigned char *sig, size_t *sig_len) {
    unsigned char hash[32];
    int rc = pf_upd_hash_update(slot, msg, n, hash);
    if (rc != 0) return rc;
    rc = mbedtls_pk_sign(sk, MBEDTLS_MD_SHA256, hash, 32, sig, 128, sig_len, rng_cb, NULL);
    if (rc != 0) return rc;
    return pf_test_low_s(sk, sig, sig_len);
}

static int check_signed(mbedtls_pk_context *sk, pf_upd_key *pub, const void *text, size_t n,
                        const pf_upd_decide *dec, pf_upd_manifest *out) {
    unsigned char sig[128];
    size_t sig_len = 0;
    pf_upd_manifest tmp;
    int rc;
    if (!out) out = &tmp;
    memset(out, 0x5a, sizeof *out);
    rc = sign_slot(sk, 'b', text, n, sig, &sig_len);
    if (rc != 0) {
        fprintf(stderr, "sign %d\n", rc);
        CHECK(rc == 0);
        return -1;
    }
    CHECK(sig_len > 0 && sig_len <= PF_UPD_SIG_MAX);
    if (sig_len == 0 || sig_len > PF_UPD_SIG_MAX) return -1;
    return pf_upd_manifest_check(pub, text, n, sig, sig_len, 'b', dec, out);
}

static int write_file(const char *path, const void *data, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    size_t off = 0;
    if (fd < 0) return -1;
    while (off < n) {
        ssize_t w = write(fd, (const char *)data + off, n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        off += (size_t)w;
    }
    return close(fd) == 0 ? 0 : -1;
}

static int read_all(const char *path, char *dst, size_t cap, size_t *n) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    size_t off = 0;
    if (fd < 0) return -1;
    while (off + 1 < cap) {
        ssize_t r = read(fd, dst + off, cap - 1 - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    close(fd);
    dst[off] = 0;
    if (n) *n = off;
    return 0;
}

static int join2(char *dst, size_t n, const char *a, const char *b) {
    int k = snprintf(dst, n, "%s/%s", a, b);
    return (k < 0 || (size_t)k >= n) ? -1 : 0;
}

static pf_upd_decide mkdec(uint32_t run, uint32_t floor, uint32_t bad) {
    pf_upd_decide d;
    memset(&d, 0, sizeof d);
    d.running_build = run;
    d.floor = floor;
    d.bad_build = bad;
    return d;
}

static void test_manifests(void) {
    mbedtls_pk_context sk, sk2;
    pf_upd_key *pub = NULL, *other = NULL, *ph = NULL, *tmpk = NULL;
    char pem_path[512], miss[512], garb[512], mark[512];
    char text[4600];
    unsigned char pem[512], der[512];
    unsigned char sig[128];
    unsigned char upper[65];
    size_t n, sig_len;
    int have1 = 0, have2 = 0, der_len, rc;
    pf_upd_manifest out;
    pf_upd_decide dec;
    uint64_t sizes[3];
    char root[256];

    mbedtls_pk_init(&sk);
    mbedtls_pk_init(&sk2);
    have1 = 1;
    have2 = 1;
    if (pf_tmp_template(root, sizeof root, "pf1007-upd-XXXXXX") != 0 || !mkdtemp(root)) {
        CHECK(0);
        goto out_keys;
    }
    CHECK(join2(pem_path, sizeof pem_path, root, "pub.pem") == 0);
    CHECK(join2(miss, sizeof miss, root, "missing.pem") == 0);
    CHECK(join2(garb, sizeof garb, root, "garbage.pem") == 0);
    CHECK(join2(mark, sizeof mark, root, "marker.pem") == 0);

    rc = make_p256(&sk);
    if (rc != 0) {
        fprintf(stderr, "keygen %d\n", rc);
        CHECK(rc == 0);
        goto out_keys;
    }
    rc = make_p256(&sk2);
    if (rc != 0) {
        fprintf(stderr, "keygen2 %d\n", rc);
        CHECK(rc == 0);
        goto out_keys;
    }
    rc = mbedtls_pk_write_pubkey_pem(&sk, pem, sizeof pem);
    CHECK(rc == 0);
    der_len = mbedtls_pk_write_pubkey_der(&sk, der, sizeof der);
    CHECK(der_len > 0 && der_len < (int)sizeof der);
    CHECK(write_file(pem_path, pem, strlen((char *)pem)) == 0);
    CHECK(pf_upd_key_load(pem_path, &pub) == PF_UPD_OK);
    CHECK(pf_upd_key_usable(pub) == 1);
    CHECK(pf_upd_key_placeholder(pub) == 0);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    CHECK(n > 0 && text[n - 1] == '\n');
    dec = mkdec(6, 5, 0);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_OK);
    CHECK(strcmp(out.board, "pf1007") == 0);
    CHECK(strcmp(out.version, "1.2.3") == 0);
    CHECK(strcmp(out.tag, "v1.2.3") == 0);
    CHECK(out.build == 7);
    CHECK(out.have_sde == 1 && out.sde == 1700000000ull);
    CHECK(out.min_from == 1);
    CHECK(strcmp(out.file[0].name, "zImage") == 0);
    CHECK(strcmp(out.file[0].asset, "pf1007-b7-zImage") == 0);
    CHECK(out.file[0].size == 12 && out.file[0].sha256[0] == 0xaa && out.file[0].sha256[31] == 0xaa);
    CHECK(strcmp(out.file[1].name, "sun8i-a33-pf1007-emmc.dtb") == 0);
    CHECK(strcmp(out.file[1].asset, "pf1007-b7-sun8i-a33-pf1007-emmc.dtb") == 0);
    CHECK(out.file[1].size == 34);
    CHECK(strcmp(out.file[2].name, "uInitrd") == 0);
    CHECK(strcmp(out.file[2].asset, "pf1007-b7-uInitrd") == 0);
    CHECK(out.file[2].size == 56);
    CHECK(pf_upd_file_match(&out, 0, out.file[0].sha256, 12) == 1);
    CHECK(pf_upd_file_match(&out, 1, out.file[1].sha256, 34) == 1);
    {
        unsigned char dig[32];
        memcpy(dig, out.file[0].sha256, 32);
        dig[3] ^= 0x01;
        CHECK(pf_upd_file_match(&out, 0, dig, 12) == 0);
        CHECK(pf_upd_file_match(&out, 0, out.file[0].sha256, 11) == 0);
        CHECK(pf_upd_file_match(&out, -1, out.file[0].sha256, 12) == 0);
        CHECK(pf_upd_file_match(&out, 3, out.file[0].sha256, 12) == 0);
        CHECK(pf_upd_file_match(NULL, 0, out.file[0].sha256, 12) == 0);
    }
    CHECK(strcmp(pf_upd_err_str(PF_UPD_OK), "OK") == 0);
    CHECK(strcmp(pf_upd_err_str(PF_UPD_BADSIG), "BADSIG") == 0);
    CHECK(strcmp(pf_upd_err_str(99), "ERR") == 0);

    n = man_text(text, sizeof text, 0, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    CHECK(n > 0);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_OK && out.have_sde == 0 && out.sde == 0 && out.build == 7);

    memset(upper, 'A', 64);
    upper[64] = 0;
    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, (char *)upper, NULL, NULL, NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_OK && out.file[0].sha256[0] == 0xaa);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    sig_len = 0;
    CHECK(sign_slot(&sk, 'b', text, n, sig, &sig_len) == 0);
    CHECK(sig_len > 0 && sig_len <= PF_UPD_SIG_MAX);
    text[40] ^= 0x01;
    memset(&out, 0x5a, sizeof out);
    rc = pf_upd_manifest_check(pub, text, n, sig, sig_len, 'b', &dec, &out);
    CHECK(rc == PF_UPD_BADSIG);
    CHECK(out.build == 0 && out.board[0] == 0 && out.file[0].size == 0);

    text[40] ^= 0x01;
    sig[0] ^= 0x01;
    memset(&out, 0x5a, sizeof out);
    rc = pf_upd_manifest_check(pub, text, n, sig, sig_len, 'b', &dec, &out);
    CHECK(rc == PF_UPD_BADSIG && out.build == 0 && out.version[0] == 0);

    CHECK(mbedtls_pk_write_pubkey_pem(&sk2, pem, sizeof pem) == 0);
    CHECK(write_file(pem_path, pem, strlen((char *)pem)) == 0);
    CHECK(pf_upd_key_load(pem_path, &other) == PF_UPD_OK);
    sig[0] ^= 0x01;
    memset(&out, 0x5a, sizeof out);
    rc = pf_upd_manifest_check(other, text, n, sig, sig_len, 'b', &dec, &out);
    CHECK(rc == PF_UPD_BADSIG && out.build == 0);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    CHECK(n > 8);
    rc = check_signed(&sk, pub, text, n / 2, &dec, &out);
    CHECK(rc == PF_UPD_PARSE && out.build == 0);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, "note=no\n");
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE && out.build == 0);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    CHECK(n > 1 && text[n - 1] == '\n');
    rc = check_signed(&sk, pub, text, n - 1, &dec, &out);
    CHECK(rc == PF_UPD_PARSE);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    CHECK(n > 12);
    text[12] = '\r';
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    text[15] = 0;
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    CHECK(n > 16);
    memmove(text + 28, text + 16, n - 16);
    memcpy(text + 16, "board=pf1007\n", 12);
    n += 12;
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    {
        char *at = strstr(text, "min_from=");
        size_t off;
        CHECK(at != NULL);
        off = (size_t)(at - text);
        memmove(at + 6, at, n - off);
        memcpy(at, "foo=1\n", 6);
        n += 6;
    }
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, "../zImage", NULL, NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE);
    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, "pf1007-b7-zImage/x",
                 NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, "gggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggg",
                 NULL, NULL, NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE);

    sizes[0] = 0;
    sizes[1] = 34;
    sizes[2] = 56;
    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, sizes, NULL, NULL, NULL, NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE);

    sizes[0] = (uint64_t)PF_UPD_FILE_MAX + 1ull;
    sizes[1] = 1;
    sizes[2] = 1;
    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, sizes, NULL, NULL, NULL, NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE);

    sizes[0] = PF_UPD_FILE_MAX;
    sizes[1] = 1;
    sizes[2] = 1;
    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, sizes, NULL, NULL, NULL, NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_OK && out.file[0].size == PF_UPD_FILE_MAX);

    sizes[0] = sizes[1] = sizes[2] = 33554432ull;
    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, sizes, NULL, NULL, NULL, NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_OK);

    sizes[0] = sizes[1] = sizes[2] = 41943040ull;
    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, sizes, NULL, NULL, NULL, NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE && out.build == 0);

    n = man_text(text, sizeof text, 1, 7, 1, "pf1007", "1.2.3", "v9.9.9", NULL, NULL, NULL, NULL, NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_TAG && out.build == 7 && strcmp(out.tag, "v9.9.9") == 0);
    CHECK(strcmp(out.version, "1.2.3") == 0);
    CHECK(strcmp(pf_upd_err_str(rc), "TAG") == 0);

    n = man_text(text, sizeof text, 1, 7, 1, "other", NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    if (rc != PF_UPD_BOARD) fprintf(stderr, "FAIL board-checked\n");
    CHECK(rc == PF_UPD_BOARD && strcmp(out.board, "other") == 0 && out.build == 7);

    n = man_text(text, sizeof text, 1, 7, 1, "pf/1007", NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_PARSE && out.board[0] == 0);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    dec = mkdec(7, 0, 0);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_OLD && out.build == 7);
    dec = mkdec(8, 0, 0);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_OLD && out.build == 7);

    dec = mkdec(5, 8, 0);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_FLOOR && out.build == 7);
    dec = mkdec(5, 7, 0);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_FLOOR && out.build == 7);

    dec = mkdec(5, 0, 7);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_BAD && out.build == 7);
    dec = mkdec(5, 0, 9);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_OK && out.build == 7);

    n = man_text(text, sizeof text, 1, 7, 6, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    dec = mkdec(5, 0, 0);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_MINFROM && out.min_from == 6 && out.build == 7);

    n = man_text(text, sizeof text, 1, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    dec = mkdec(0, 100, 0);
    rc = check_signed(&sk, pub, text, n, &dec, &out);
    CHECK(rc == PF_UPD_UNNUMBERED && out.build == 7);

    {
        const char *marker_line = PF_UPD_KEY_PLACEHOLDER "\n";
        CHECK(write_file(mark, marker_line, strlen(marker_line)) == 0);
    }
    CHECK(pf_upd_key_load(mark, &ph) == PF_UPD_OK);
    CHECK(pf_upd_key_placeholder(ph) == 1 && pf_upd_key_usable(ph) == 0);
    dec = mkdec(6, 5, 0);
    memset(&out, 0x5a, sizeof out);
    sig_len = 0;
    CHECK(sign_slot(&sk, 'b', text, n, sig, &sig_len) == 0);
    rc = pf_upd_manifest_check(ph, text, n, sig, sig_len, 'b', &dec, &out);
    CHECK(rc == PF_UPD_NOKEY && out.build == 0 && out.board[0] == 0);
    pf_upd_key_free(ph);
    ph = NULL;
    CHECK(pf_upd_key_load("tests/update/fixtures/update-pub-placeholder.pem", &ph) == PF_UPD_OK);
    CHECK(pf_upd_key_placeholder(ph) == 1 && pf_upd_key_usable(ph) == 0);
    memset(&out, 0x5a, sizeof out);
    rc = pf_upd_manifest_check(ph, text, n, sig, sig_len, 'b', &dec, &out);
    CHECK(rc == PF_UPD_NOKEY && out.build == 0);

    CHECK(pf_upd_key_load(miss, &tmpk) == PF_UPD_NOFILE && tmpk == NULL);
    CHECK(pf_upd_key_load(NULL, &tmpk) == PF_UPD_NOKEY && tmpk == NULL);
    CHECK(write_file(garb, "hello\n", 6) == 0);
    CHECK(pf_upd_key_load(garb, &tmpk) == PF_UPD_NOKEY && tmpk == NULL);

    memset(&out, 0x5a, sizeof out);
    CHECK(pf_upd_manifest_check(pub, "", 0, sig, sig_len, 'b', &dec, &out) == PF_UPD_PARSE);
    CHECK(out.build == 0);
    CHECK(pf_upd_manifest_check(pub, text, 4097, sig, 1, 'b', &dec, &out) == PF_UPD_PARSE);
    CHECK(pf_upd_manifest_check(pub, NULL, 4, sig, sig_len, 'b', &dec, &out) == PF_UPD_PARSE);
    CHECK(pf_upd_manifest_check(pub, text, n, NULL, sig_len, 'b', &dec, &out) == PF_UPD_BADSIG);
    CHECK(pf_upd_manifest_check(pub, text, n, sig, 0, 'b', &dec, &out) == PF_UPD_BADSIG);
    CHECK(pf_upd_manifest_check(pub, text, n, sig, 81, 'b', &dec, &out) == PF_UPD_BADSIG);
    CHECK(pf_upd_manifest_check(pub, text, n, sig, sig_len, 'b', NULL, &out) == PF_UPD_PARSE);
    CHECK(pf_upd_manifest_check(pub, text, n, sig, sig_len, 'b', &dec, NULL) == PF_UPD_PARSE);
    CHECK(strcmp(pf_upd_err_str(PF_UPD_NOFILE), "NOFILE") == 0);
    CHECK(strcmp(pf_upd_err_str(PF_UPD_MINFROM), "MINFROM") == 0);
    CHECK(strcmp(pf_upd_err_str(PF_UPD_UNNUMBERED), "UNNUMBERED") == 0);

out_keys:
    pf_upd_key_free(pub);
    pf_upd_key_free(other);
    pf_upd_key_free(ph);
    pf_upd_key_free(tmpk);
    if (have1) mbedtls_pk_free(&sk);
    if (have2) mbedtls_pk_free(&sk2);
}

static uint32_t load_u32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t jitter_span(uint32_t v, uint32_t span) {
    if (span == 0) return 0;
    return (uint32_t)(((uint64_t)v * (uint64_t)span) / 4294967295ull);
}

static uint32_t window_start(int64_t wall, const unsigned char *j) {
    int64_t day = wall < 0 ? 0 : wall / 86400;
    uint32_t boot = load_u32(j + 4);
    uint32_t mix = (uint32_t)day ^ (uint32_t)((uint64_t)day >> 32) ^ boot;
    return 120u + (mix % 60u);
}

static void sched_ready(pf_upd_sched_in *in) {
    memset(in, 0, sizeof *in);
    in->now_mono_ms = 5000000;
    in->now_wall = 864000;
    in->local_hour = 12;
    in->local_min = 0;
    in->clock_trusted = 1;
    in->link_up = 1;
    in->sync_busy = 0;
    in->ui_idle = 1;
    in->ms_since_input = PF_UPD_TOUCH_IDLE_MS;
    in->settings.check_on = 1;
    in->settings.tap_only = 0;
    in->state.last_check_wall = 10;
    in->state.next_check_mono = 1;
    in->check_now = 1;
}

static pf_upd_action action_at(int64_t wall, int hour, int min, int tap_only, const unsigned char *j) {
    pf_upd_sched_in in;
    pf_upd_sched_out out;
    memset(&in, 0, sizeof in);
    in.now_mono_ms = 1000;
    in.now_wall = wall;
    in.local_hour = hour;
    in.local_min = min;
    in.clock_trusted = 1;
    in.link_up = 1;
    in.ui_idle = 1;
    in.ms_since_input = PF_UPD_TOUCH_IDLE_MS;
    in.settings.check_on = 1;
    in.settings.tap_only = tap_only;
    in.state.staged_ready = 1;
    in.state.last_check_wall = 1;
    in.state.next_check_mono = 1;
    in.jitter = j;
    pf_upd_sched(&in, &out);
    return out.action;
}

static void test_sched(void) {
    pf_upd_sched_in in;
    pf_upd_sched_out out;
    unsigned char j[8];
    unsigned char day_a[1440], day_b[1440], day_c[1440];
    int m, installs, offers;
    uint32_t start;
    int64_t span_j;

    memset(&in, 0, sizeof in);
    memset(j, 0, sizeof j);
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);
    CHECK(out.interval_ms == PF_UPD_FIRST_MS);

    sched_ready(&in);
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_CHECK && out.wait_ms == 0);

    sched_ready(&in);
    in.clock_trusted = 0;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);
    sched_ready(&in);
    in.link_up = 0;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);
    sched_ready(&in);
    in.sync_busy = 1;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);
    sched_ready(&in);
    in.ui_idle = 0;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);
    /* check_now stays set from sched_ready. Off still offers a staged update. */
    sched_ready(&in);
    in.settings.check_on = 0;
    in.state.staged_ready = 1;
    in.local_hour = 2;
    in.local_min = 30;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_OFFER_ONLY);

    /* Off with no manual check does not install or offer on its own. */
    sched_ready(&in);
    in.settings.check_on = 0;
    in.check_now = 0;
    in.state.staged_ready = 1;
    in.local_hour = 2;
    in.local_min = 30;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);

    sched_ready(&in);
    in.settings.check_on = 0;
    in.check_now = 1;
    in.state.staged_ready = 0;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_CHECK);

    sched_ready(&in);
    in.settings.check_on = 0;
    in.check_now = 1;
    in.link_up = 0;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);

    sched_ready(&in);
    in.check_now = 0;
    in.state.next_check_mono = 0;
    in.state.last_check_wall = 0;
    in.state.fail_count = 0;
    in.now_mono_ms = 5000;
    in.jitter = j;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);
    CHECK(out.interval_ms == PF_UPD_FIRST_MS);
    CHECK(out.wait_ms == PF_UPD_FIRST_MS);
    CHECK(out.next_check_mono == 5000 + PF_UPD_FIRST_MS);

    memset(j, 0xff, 4);
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);
    CHECK(out.wait_ms == (int64_t)PF_UPD_FIRST_MS + PF_UPD_FIRST_JITTER_MS);
    CHECK(out.interval_ms == out.wait_ms);
    CHECK(out.next_check_mono == 5000 + out.wait_ms);

    j[0] = 0x00;
    j[1] = 0x00;
    j[2] = 0x00;
    j[3] = 0x80;
    span_j = jitter_span(load_u32(j), PF_UPD_FIRST_JITTER_MS);
    CHECK(span_j > 0 && span_j < PF_UPD_FIRST_JITTER_MS);
    pf_upd_sched(&in, &out);
    CHECK(out.wait_ms == (int64_t)PF_UPD_FIRST_MS + span_j);
    CHECK(out.wait_ms >= PF_UPD_FIRST_MS && out.wait_ms <= (int64_t)PF_UPD_FIRST_MS + PF_UPD_FIRST_JITTER_MS);

    in.check_now = 1;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_CHECK && out.wait_ms == 0);

    memset(j, 0, sizeof j);
    in.check_now = 0;
    in.state.last_check_wall = 50;
    in.state.fail_count = 0;
    in.jitter = j;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);
    CHECK(out.interval_ms == PF_UPD_DAY_MS && out.wait_ms == PF_UPD_DAY_MS);

    memset(j, 0xff, 4);
    pf_upd_sched(&in, &out);
    CHECK(out.wait_ms == (int64_t)PF_UPD_DAY_MS + PF_UPD_DAY_JITTER_MS);
    CHECK(out.interval_ms == out.wait_ms);

    memset(j, 0xff, sizeof j);
    in.state.fail_count = 1;
    pf_upd_sched(&in, &out);
    CHECK(out.interval_ms == PF_UPD_BACKOFF_15M_MS && out.wait_ms == PF_UPD_BACKOFF_15M_MS);
    in.state.fail_count = 2;
    pf_upd_sched(&in, &out);
    CHECK(out.interval_ms == PF_UPD_BACKOFF_1H_MS && out.wait_ms == PF_UPD_BACKOFF_1H_MS);
    in.state.fail_count = 3;
    pf_upd_sched(&in, &out);
    CHECK(out.interval_ms == PF_UPD_BACKOFF_6H_MS && out.wait_ms == PF_UPD_BACKOFF_6H_MS);
    in.state.fail_count = 4;
    memset(j, 0, 4);
    pf_upd_sched(&in, &out);
    CHECK(out.interval_ms == PF_UPD_DAY_MS);
    memset(j, 0xff, 4);
    pf_upd_sched(&in, &out);
    CHECK(out.interval_ms == (int64_t)PF_UPD_DAY_MS + PF_UPD_DAY_JITTER_MS);
    in.state.fail_count = -3;
    in.state.last_check_wall = 0;
    memset(j, 0, sizeof j);
    pf_upd_sched(&in, &out);
    CHECK(out.interval_ms == PF_UPD_FIRST_MS);

    sched_ready(&in);
    in.check_now = 0;
    in.state.next_check_mono = in.now_mono_ms + 999999;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT && out.wait_ms == 999999);
    in.check_now = 1;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_CHECK && out.wait_ms == 0);
    in.clock_trusted = 0;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);
    in.clock_trusted = 1;
    in.link_up = 0;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);

    sched_ready(&in);
    in.check_now = 0;
    in.need_download = 1;
    in.state.next_check_mono = in.now_mono_ms + 999999;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_DOWNLOAD && out.wait_ms == 0);
    in.link_up = 0;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);
    in.link_up = 1;
    in.sync_busy = 1;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);

    memset(j, 0, sizeof j);
    j[4] = 10;
    start = window_start(864000, j);
    CHECK(start == 120);
    installs = 0;
    for (m = 0; m < 1440; m++) {
        pf_upd_action a = action_at(864000, m / 60, m % 60, 0, j);
        day_a[m] = (unsigned char)(a == PF_UPD_INSTALL_NOW);
        if (day_a[m]) installs++;
        if (m >= (int)start && m < (int)start + 120) CHECK(a == PF_UPD_INSTALL_NOW);
        else CHECK(a == PF_UPD_OFFER_ONLY);
    }
    CHECK(installs == 120);
    CHECK(action_at(864000, 0, 0, 0, j) == PF_UPD_OFFER_ONLY);
    CHECK(action_at(864000, 12, 0, 0, j) == PF_UPD_OFFER_ONLY);
    CHECK(action_at(864000, 1, 59, 0, j) == PF_UPD_OFFER_ONLY);
    CHECK(action_at(864000, 2, 0, 0, j) == PF_UPD_INSTALL_NOW);
    CHECK(action_at(864000, 3, 59, 0, j) == PF_UPD_INSTALL_NOW);
    CHECK(action_at(864000, 4, 0, 0, j) == PF_UPD_OFFER_ONLY);
    for (m = 0; m < 1440; m++) {
        day_b[m] = (unsigned char)(action_at(864000 + 1000, m / 60, m % 60, 0, j) == PF_UPD_INSTALL_NOW);
    }
    CHECK(memcmp(day_a, day_b, sizeof day_a) == 0);
    CHECK(window_start(11 * 86400, j) == 121);
    for (m = 0; m < 1440; m++) {
        day_c[m] = (unsigned char)(action_at(11 * 86400, m / 60, m % 60, 0, j) == PF_UPD_INSTALL_NOW);
    }
    CHECK(memcmp(day_a, day_c, sizeof day_a) != 0);
    CHECK(action_at(11 * 86400, 2, 0, 0, j) == PF_UPD_OFFER_ONLY);
    CHECK(action_at(11 * 86400, 2, 1, 0, j) == PF_UPD_INSTALL_NOW);
    CHECK(action_at(864000, 24, 0, 0, j) == PF_UPD_OFFER_ONLY);
    CHECK(action_at(864000, 2, 60, 0, j) == PF_UPD_OFFER_ONLY);

    offers = 0;
    for (m = 0; m < 1440; m++) {
        pf_upd_action a = action_at(864000, m / 60, m % 60, 1, j);
        CHECK(a != PF_UPD_INSTALL_NOW);
        if (a == PF_UPD_OFFER_ONLY) offers++;
    }
    CHECK(offers == 1440);

    sched_ready(&in);
    in.jitter = j;
    in.local_hour = 2;
    in.local_min = 0;
    in.now_wall = 864000;
    in.state.staged_ready = 1;
    in.link_up = 0;
    in.sync_busy = 1;
    in.check_now = 0;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_INSTALL_NOW);
    in.ms_since_input = 60000;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_OFFER_ONLY);
    in.ms_since_input = 11 * 60 * 1000;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_INSTALL_NOW);
    in.ms_since_input = PF_UPD_TOUCH_IDLE_MS;
    in.settings.tap_only = 1;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_OFFER_ONLY);
    in.local_hour = 12;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_OFFER_ONLY);

    memset(&in, 0, sizeof in);
    in.tap = 1;
    in.ui_idle = 1;
    in.state.staged_ready = 1;
    in.settings.tap_only = 1;
    in.settings.check_on = 0;
    in.clock_trusted = 0;
    in.link_up = 0;
    in.local_hour = 12;
    in.jitter = j;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_INSTALL_NOW && out.wait_ms == 0);

    sched_ready(&in);
    in.tap = 1;
    in.ui_idle = 0;
    in.state.staged_ready = 1;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_WAIT);

    sched_ready(&in);
    in.tap = 1;
    in.state.staged_ready = 0;
    pf_upd_sched(&in, &out);
    CHECK(out.action == PF_UPD_CHECK);
}

static void expect_unchanged(const pf_upd_state_paths *p) {
    pf_upd_state poison, got;
    memset(&poison, 0x5a, sizeof poison);
    got = poison;
    CHECK(pf_upd_state_load(p, &got) == -1);
    CHECK(memcmp(&got, &poison, sizeof got) == 0);
}

static void test_state(void) {
    char root[256], upd[512], floor[512], staged[512], buildp[512], path[512];
    pf_upd_state_paths paths;
    pf_upd_state in, got;
    unsigned char dig[32];
    const char *body = "hello-manifest\n";
    char file[128];
    size_t fn = 0;
    int i;

    if (pf_tmp_template(root, sizeof root, "pf1007-upds-XXXXXX") != 0 || !mkdtemp(root)) {
        CHECK(0);
        return;
    }
    CHECK(join2(upd, sizeof upd, root, "update") == 0);
    CHECK(join2(floor, sizeof floor, root, "floor") == 0);
    CHECK(join2(staged, sizeof staged, upd, "staged") == 0);
    CHECK(join2(buildp, sizeof buildp, root, "pf1007-build") == 0);
    CHECK(mkdir(upd, 0755) == 0);
    CHECK(mkdir(floor, 0755) == 0);
    CHECK(mkdir(staged, 0755) == 0);
    memset(&paths, 0, sizeof paths);
    paths.update_dir = upd;
    paths.floor_dir = floor;
    paths.build_file = buildp;

    CHECK(pf_upd_state_load(&paths, &got) == 0);
    CHECK(got.running_build == 0 && got.last_check_wall == 0 && got.fail_count == 0);
    CHECK(got.staged_ready == 0 && got.have_manifest_sha == 0 && got.rejected_hex[0] == 0);
    CHECK(got.rollback_notice == 0 && got.floor == 0 && got.bad_build == 0);

    memset(&in, 0, sizeof in);
    in.last_check_wall = 1700000000;
    in.last_ok_wall = 1700000100;
    in.fail_count = 2;
    in.next_check_mono = 123456789;
    in.rollback_notice = 0;
    in.apply_attempts = 1;
    in.have_attempts_sha = 1;
    memset(in.attempts_sha, 0xab, 32);
    in.floor = 4;
    in.bad_build = 9;
    for (i = 0; i < 64; i++) in.rejected_hex[i] = (i % 2) ? 'b' : 'a';
    in.rejected_hex[64] = 0;
    CHECK(write_file(buildp, "other=1\nPF_BUILD_NUM=42\ncomment\n", strlen("other=1\nPF_BUILD_NUM=42\ncomment\n")) == 0);
    CHECK(join2(path, sizeof path, staged, "READY") == 0);
    CHECK(write_file(path, "1\n", 2) == 0);
    CHECK(join2(path, sizeof path, staged, "update-manifest.txt") == 0);
    CHECK(write_file(path, body, strlen(body)) == 0);
    CHECK(mbedtls_sha256((const unsigned char *)body, strlen(body), dig, 0) == 0);
    CHECK(join2(path, sizeof path, floor, "update.floor") == 0);
    CHECK(write_file(path, "4\n", 2) == 0);
    CHECK(join2(path, sizeof path, floor, "bad_build") == 0);
    CHECK(write_file(path, "9\n", 2) == 0);
    CHECK(pf_upd_state_save(&paths, &in) == 0);
    CHECK(pf_upd_state_load(&paths, &got) == 0);
    CHECK(got.last_check_wall == in.last_check_wall);
    CHECK(got.last_ok_wall == in.last_ok_wall);
    CHECK(got.fail_count == 2 && got.next_check_mono == 123456789);
    CHECK(got.apply_attempts == 1 && got.have_attempts_sha == 1);
    CHECK(memcmp(got.attempts_sha, in.attempts_sha, 32) == 0);
    CHECK(got.floor == 4 && got.bad_build == 9);
    CHECK(got.rollback_notice == 0 && got.staged_ready == 1);
    CHECK(got.running_build == 42);
    CHECK(strcmp(got.rejected_hex, in.rejected_hex) == 0);
    CHECK(got.have_manifest_sha == 1);
    CHECK(memcmp(got.staged_manifest_sha, dig, 32) == 0);

    CHECK(join2(path, sizeof path, upd, "apply.attempts") == 0);
    CHECK(read_all(path, file, sizeof file, &fn) == 0);
    CHECK(fn == 67 && memcmp(file, "1 ", 2) == 0 && file[66] == '\n');
    CHECK(join2(path, sizeof path, floor, "rollback_notice") == 0);
    CHECK(access(path, F_OK) != 0);
    CHECK(join2(path, sizeof path, upd, "rejected") == 0);
    CHECK(read_all(path, file, sizeof file, &fn) == 0 && fn == 65 && file[64] == '\n');
    CHECK(join2(path, sizeof path, upd, "last_check") == 0);
    CHECK(read_all(path, file, sizeof file, &fn) == 0);
    CHECK(strcmp(file, "1700000000\n1700000100\n") == 0);

    CHECK(write_file(buildp, "PF_BUILD_NUM=7", 14) == 0);
    CHECK(pf_upd_state_load(&paths, &got) == 0 && got.running_build == 7);

    CHECK(write_file(buildp, "PF_BUILD_NUM=1\nPF_BUILD_NUM=2\n", strlen("PF_BUILD_NUM=1\nPF_BUILD_NUM=2\n")) == 0);
    expect_unchanged(&paths);
    CHECK(write_file(buildp, "PF_BUILD_NUM=01\n", strlen("PF_BUILD_NUM=01\n")) == 0);
    expect_unchanged(&paths);
    CHECK(write_file(buildp, "PF_BUILD_NUM=3\r\n", 16) == 0);
    expect_unchanged(&paths);

    CHECK(join2(path, sizeof path, floor, "update.floor") == 0);
    CHECK(write_file(path, "nope\n", 5) == 0);
    expect_unchanged(&paths);
    CHECK(write_file(path, "4\n", 2) == 0);

    CHECK(join2(path, sizeof path, upd, "rejected") == 0);
    CHECK(write_file(path, "abc\n", 4) == 0);
    expect_unchanged(&paths);
    {
        char up[66];
        memset(up, 'A', 64);
        up[64] = '\n';
        up[65] = 0;
        CHECK(write_file(path, up, 65) == 0);
    }
    expect_unchanged(&paths);
    CHECK(write_file(path, "", 0) == 0);
    expect_unchanged(&paths);

    CHECK(write_file(buildp, "PF_BUILD_NUM=42\n", 16) == 0);
    in.rejected_hex[0] = 0;
    CHECK(pf_upd_state_save(&paths, &in) == 0);
    CHECK(join2(path, sizeof path, upd, "rejected") == 0);
    CHECK(access(path, F_OK) != 0);
    CHECK(pf_upd_state_load(&paths, &got) == 0);
    CHECK(got.rejected_hex[0] == 0 && got.running_build == 42 && got.floor == 4);

    CHECK(join2(path, sizeof path, floor, "rollback_notice") == 0);
    CHECK(write_file(path, "7\n", 2) == 0);
    CHECK(pf_upd_state_load(&paths, &got) == 0);
    CHECK(got.rollback_notice == 1 && got.have_rollback_build == 1 && got.rollback_build == 7);
    in.rollback_notice = 1;
    in.have_rollback_build = 1;
    in.rollback_build = 7;
    CHECK(pf_upd_state_save(&paths, &in) == 0);
    CHECK(join2(path, sizeof path, upd, "rollback_ack") == 0);
    CHECK(access(path, F_OK) != 0);
    CHECK(pf_upd_state_load(&paths, &got) == 0 && got.rollback_notice == 1);
    in.rollback_notice = 0;
    CHECK(pf_upd_state_save(&paths, &in) == 0);
    CHECK(join2(path, sizeof path, upd, "rollback_ack") == 0);
    CHECK(read_all(path, file, sizeof file, &fn) == 0 && fn == 2 && strcmp(file, "7\n") == 0);
    CHECK(join2(path, sizeof path, floor, "rollback_notice") == 0);
    CHECK(read_all(path, file, sizeof file, &fn) == 0 && strcmp(file, "7\n") == 0);
    CHECK(pf_upd_state_load(&paths, &got) == 0 && got.rollback_notice == 0);

    CHECK(join2(path, sizeof path, staged, "READY") == 0);
    CHECK(unlink(path) == 0);
    CHECK(pf_upd_state_save(&paths, &in) == 0);
    CHECK(access(path, F_OK) != 0);
    CHECK(pf_upd_state_load(&paths, &got) == 0 && got.staged_ready == 0);

    CHECK(join2(path, sizeof path, floor, "rollback_notice") == 0);
    {
        char big[80];
        memset(big, 'x', 65);
        CHECK(write_file(path, big, 65) == 0);
    }
    CHECK(pf_upd_state_load(&paths, &got) == 0 && got.rollback_notice == 0 &&
          got.have_rollback_build == 0);
    CHECK(unlink(path) == 0);
    CHECK(join2(path, sizeof path, upd, "apply.attempts") == 0);
    CHECK(write_file(path, "2\n", 2) == 0);
    CHECK(pf_upd_state_load(&paths, &got) == 0 && got.apply_attempts == 0 &&
          got.have_attempts_sha == 0);

    CHECK(unlink(buildp) == 0);
    CHECK(pf_upd_state_load(&paths, &got) == 0 && got.running_build == 0 && got.floor == 4);
    paths.build_file = NULL;
    CHECK(pf_upd_state_load(&paths, &got) == 0 && got.running_build == 0);

    {
        pf_upd_state poison, kept;
        pf_upd_state_paths bad = paths;
        memset(&poison, 0x5a, sizeof poison);
        kept = poison;
        bad.update_dir = NULL;
        CHECK(pf_upd_state_load(&bad, &kept) == -1);
        CHECK(memcmp(&kept, &poison, sizeof kept) == 0);
        CHECK(pf_upd_state_save(&bad, &in) == -1);
        bad = paths;
        bad.floor_dir = NULL;
        kept = poison;
        CHECK(pf_upd_state_load(&bad, &kept) == -1);
        CHECK(memcmp(&kept, &poison, sizeof kept) == 0);
    }

    {
        char ver[40];
        uint32_t b = 99;
        CHECK(pf_upd_build_file_read("/no/such/pf1007-build", ver, sizeof ver, &b) == 0);
        CHECK(ver[0] == 0 && b == 0);
        CHECK(write_file(buildp, "PF_VERSION=1.0.0\nPF_BUILD_NUM=1\n",
                         strlen("PF_VERSION=1.0.0\nPF_BUILD_NUM=1\n")) == 0);
        CHECK(pf_upd_build_file_read(buildp, ver, sizeof ver, &b) == 0);
        CHECK(strcmp(ver, "1.0.0") == 0 && b == 1);
        CHECK(write_file(buildp, "PF_VERSION=10.10.10.10x\nPF_BUILD_NUM=2\n",
                         strlen("PF_VERSION=10.10.10.10x\nPF_BUILD_NUM=2\n")) == 0);
        CHECK(pf_upd_build_file_read(buildp, ver, sizeof ver, &b) == 0);
        CHECK(ver[0] == 0 && b == 2);
        CHECK(write_file(buildp, "PF_VERSION=1.0.0\nPF_VERSION=1.0.1\nPF_BUILD_NUM=3\n",
                         strlen("PF_VERSION=1.0.0\nPF_VERSION=1.0.1\nPF_BUILD_NUM=3\n")) == 0);
        CHECK(pf_upd_build_file_read(buildp, ver, sizeof ver, &b) == -1);
        CHECK(write_file(buildp, "PF_BUILD_NUM=0\n", 14) == 0);
        CHECK(pf_upd_build_file_read(buildp, ver, sizeof ver, &b) == 0);
        CHECK(ver[0] == 0 && b == 0);
        CHECK(write_file(buildp, "PF_VERSION=1.2.3.4\nPF_BUILD_NUM=9\n",
                         strlen("PF_VERSION=1.2.3.4\nPF_BUILD_NUM=9\n")) == 0);
        CHECK(pf_upd_build_file_read(buildp, ver, sizeof ver, &b) == 0);
        CHECK(strcmp(ver, "1.2.3.4") == 0 && b == 9);
    }
}

static int sentinel_is(const char *path, const char *text) {
    char buf[64];
    size_t n = 0;
    if (read_all(path, buf, sizeof buf, &n) != 0) return 0;
    return n == strlen(text) && memcmp(buf, text, n) == 0;
}

static void test_write_symlinks(void) {
    char root[256], dir[512], real[512], linkdir[512], sent[512], path[512];
    const char *keep = "KEEP\n";
    struct stat st;
    if (pf_tmp_template(root, sizeof root, "pf1007-updw-XXXXXX") != 0 || !mkdtemp(root)) {
        CHECK(0);
        return;
    }
    CHECK(join2(dir, sizeof dir, root, "dir") == 0);
    CHECK(join2(real, sizeof real, root, "real") == 0);
    CHECK(join2(linkdir, sizeof linkdir, root, "linkdir") == 0);
    CHECK(join2(sent, sizeof sent, root, "sentinel") == 0);
    CHECK(mkdir(dir, 0755) == 0);
    CHECK(mkdir(real, 0755) == 0);
    CHECK(write_file(sent, keep, strlen(keep)) == 0);
    CHECK(join2(path, sizeof path, dir, "apply.result") == 0);
    CHECK(symlink(sent, path) == 0);
    CHECK(pf_upd_write_atomic(dir, "apply.result", "OK\n", 3) != 0);
    CHECK(sentinel_is(sent, keep));
    CHECK(lstat(path, &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(join2(path, sizeof path, dir, "apply.attempts") == 0);
    CHECK(symlink(sent, path) == 0);
    CHECK(pf_upd_write_atomic(dir, "apply.attempts", "1\n", 2) != 0);
    CHECK(sentinel_is(sent, keep));
    /* Fresh directory. apply.result from the case above is still a symlink,
       and that check returns before the temp leaf is opened. */
    CHECK(join2(dir, sizeof dir, root, "dir-tmp") == 0);
    CHECK(mkdir(dir, 0755) == 0);
    CHECK(join2(path, sizeof path, dir, ".apply.result.tmp") == 0);
    CHECK(symlink(sent, path) == 0);
    CHECK(pf_upd_write_atomic(dir, "apply.result", "OK\n", 3) != 0);
    CHECK(sentinel_is(sent, keep));
    CHECK(lstat(path, &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(symlink(real, linkdir) == 0);
    CHECK(pf_upd_write_atomic(linkdir, "apply.result", "OK\n", 3) != 0);
    CHECK(join2(path, sizeof path, real, "apply.result") == 0);
    CHECK(access(path, F_OK) != 0);
    CHECK(sentinel_is(sent, keep));
}

/* Throwaway TEST key. RSA-512 public only. Not a release key. */
static const char k_test_ed25519_pem[] =
    "-----BEGIN PUBLIC KEY-----\n"
    "MCowBQYDK2VwAyEAn0OSjWlKMsePNSGGj9yapAdZFZaZavR+TJGa5yqnHmI=\n"
    "-----END PUBLIC KEY-----\n";

static const char k_test_rsa_pem[] =
    "-----BEGIN PUBLIC KEY-----\n"
    "MFwwDQYJKoZIhvcNAQEBBQADSwAwSAJBAJ9O82nUVnsvQIt7u9OBzqEpHYVcz1eq\n"
    "QRn/u8L7rNOl2rkMtxjm8uYX7MXejHd3X3ZPMenaI6QWwAN6usKK1ckCAwEAAQ==\n"
    "-----END PUBLIC KEY-----\n";

static int widen_short_len(const unsigned char *sig, size_t n, unsigned char *out, size_t *out_n) {
    if (n < 6 || n + 1 > 96 || sig[0] != 0x30 || sig[1] >= 0x80 || sig[1] + 1 >= 128) return -1;
    if (sig[2] != 0x02 || sig[3] >= 0x80) return -1;
    out[0] = 0x30;
    out[1] = (unsigned char)(sig[1] + 1);
    out[2] = 0x02;
    out[3] = 0x81;
    out[4] = sig[3];
    memcpy(out + 5, sig + 4, n - 4);
    *out_n = n + 1;
    return 0;
}

static void test_sig_and_ceiling(void) {
    mbedtls_pk_context sk, p384;
    pf_upd_key *pub = NULL, *bad = NULL;
    char root[256], pem_path[512], text[1024];
    unsigned char pem[900], sig[128], high[128], wide[128], hash[32];
    unsigned char msg[] = "sig-edge";
    size_t sig_n = 0, high_n = 0, wide_n = 0, n;
    const unsigned char zero_r[] = {0x30, 0x06, 0x02, 0x01, 0x00, 0x02, 0x01, 0x01};
    const unsigned char zero_s[] = {0x30, 0x06, 0x02, 0x01, 0x01, 0x02, 0x01, 0x00};
    unsigned char trunc[128], trail[128], over[PF_UPD_SIG_MAX + 1];
    pf_upd_manifest out;
    pf_upd_decide dec;
    int rc, have_sk = 0, have_384 = 0;
    const mbedtls_pk_info_t *info;
    mbedtls_ecp_keypair *ec;

    mbedtls_pk_init(&sk);
    mbedtls_pk_init(&p384);
    if (pf_tmp_template(root, sizeof root, "pf1007-upde-XXXXXX") != 0 || !mkdtemp(root)) {
        CHECK(0);
        return;
    }
    CHECK(join2(pem_path, sizeof pem_path, root, "rsa.pem") == 0);
    CHECK(write_file(pem_path, k_test_rsa_pem, strlen(k_test_rsa_pem)) == 0);
    bad = (pf_upd_key *)1;
    CHECK(pf_upd_key_load(pem_path, &bad) == PF_UPD_NOKEY && bad == NULL);

    rc = make_p256(&sk);
    CHECK(rc == 0);
    if (rc != 0) return;
    have_sk = 1;
    CHECK(mbedtls_pk_write_pubkey_pem(&sk, pem, sizeof pem) == 0);
    CHECK(join2(pem_path, sizeof pem_path, root, "p256.pem") == 0);
    CHECK(write_file(pem_path, pem, strlen((char *)pem)) == 0);
    CHECK(pf_upd_key_load(pem_path, &pub) == PF_UPD_OK);
    CHECK(pf_upd_key_usable(pub) == 1);

    info = mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY);
    CHECK(info != NULL);
    rc = mbedtls_pk_setup(&p384, info);
    CHECK(rc == 0);
    if (rc == 0) have_384 = 1;
    ec = mbedtls_pk_ec(p384);
    CHECK(ec != NULL);
    rc = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP384R1, ec, rng_cb, NULL);
    CHECK(rc == 0);
    if (rc == 0 && have_384) {
        CHECK(mbedtls_pk_write_pubkey_pem(&p384, pem, sizeof pem) == 0);
        CHECK(join2(pem_path, sizeof pem_path, root, "p384.pem") == 0);
        CHECK(write_file(pem_path, pem, strlen((char *)pem)) == 0);
        bad = (pf_upd_key *)1;
        CHECK(pf_upd_key_load(pem_path, &bad) == PF_UPD_NOKEY && bad == NULL);
    }

    CHECK(mbedtls_sha256(msg, sizeof msg - 1, hash, 0) == 0);
    CHECK(sign_bytes(&sk, msg, sizeof msg - 1, sig, &sig_n) == 0);
    CHECK(pf_upd_sig_ok(pub, hash, sig, sig_n) == 1);
    CHECK(pf_test_high_s(&sk, sig, sig_n, high, &high_n) == 0);
    CHECK(pf_upd_sig_ok(pub, hash, high, high_n) == 0);
    CHECK(widen_short_len(sig, sig_n, wide, &wide_n) == 0);
    CHECK(pf_upd_sig_ok(pub, hash, wide, wide_n) == 0);
    memcpy(trail, sig, sig_n);
    trail[sig_n] = 0x00;
    CHECK(pf_upd_sig_ok(pub, hash, trail, sig_n + 1) == 0);
    CHECK(pf_upd_sig_ok(pub, hash, zero_r, sizeof zero_r) == 0);
    CHECK(pf_upd_sig_ok(pub, hash, zero_s, sizeof zero_s) == 0);
    memcpy(trunc, sig, sig_n - 1);
    CHECK(pf_upd_sig_ok(pub, hash, trunc, sig_n - 1) == 0);
    memset(over, 0x30, sizeof over);
    CHECK(pf_upd_sig_ok(pub, hash, over, sizeof over) == 0);

    n = man_text(text, sizeof text, 0, 4294967295u, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                 NULL);
    CHECK(n > 0);
    dec = mkdec(4294967294u, 0, 0);
    CHECK(check_signed(&sk, pub, text, n, &dec, &out) == PF_UPD_PARSE);
    n = man_text(text, sizeof text, 0, 4294967294u, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                 NULL);
    CHECK(n > 0);
    dec = mkdec(4294967293u, 0, 0);
    CHECK(check_signed(&sk, pub, text, n, &dec, &out) == PF_UPD_OK);
    CHECK(out.build == 4294967294u);

    pf_upd_key_free(pub);
    if (have_384) mbedtls_pk_free(&p384);
    if (have_sk) mbedtls_pk_free(&sk);
}

static void issued_clock_boom(void) {
    fprintf(stderr, "FAIL issued-at-no-clock\n");
    abort();
}

static int spki_b64(mbedtls_pk_context *pk, char *dst, size_t cap) {
    unsigned char der[256];
    unsigned char b64[400];
    size_t olen = 0;
    int n = mbedtls_pk_write_pubkey_der(pk, der, sizeof der);
    if (n <= 0) return -1;
    if (mbedtls_base64_encode(b64, sizeof b64, &olen, der + sizeof der - n, (size_t)n) != 0)
        return -1;
    if (olen + 1 > cap) return -1;
    memcpy(dst, b64, olen);
    dst[olen] = 0;
    return 0;
}

static size_t keyset_text(char *dst, size_t cap, uint32_t num, const char *k1, const char *k2) {
    int k;
    if (k2 && k2[0])
        k = snprintf(dst, cap, "pf1007-keyset-v1\nkeyset=%u\nkey1=%s\nkey2=%s\n", num, k1, k2);
    else
        k = snprintf(dst, cap, "pf1007-keyset-v1\nkeyset=%u\nkey1=%s\n", num, k1);
    if (k < 0 || (size_t)k >= cap) return 0;
    return (size_t)k;
}

static int sign_ks(mbedtls_pk_context *sk, const void *msg, size_t n, unsigned char *sig,
                   size_t *sig_len) {
    unsigned char hash[32];
    int rc = pf_upd_hash_keyset(msg, n, hash);
    if (rc != 0) return rc;
    rc = mbedtls_pk_sign(sk, MBEDTLS_MD_SHA256, hash, 32, sig, 128, sig_len, rng_cb, NULL);
    if (rc != 0) return rc;
    return pf_test_low_s(sk, sig, sig_len);
}

static int write_pem_list(const char *path, mbedtls_pk_context **pks, int count) {
    char buf[2048];
    size_t off = 0;
    int i;
    for (i = 0; i < count; i++) {
        unsigned char pem[512];
        size_t L;
        if (mbedtls_pk_write_pubkey_pem(pks[i], pem, sizeof pem) != 0) return -1;
        L = strlen((char *)pem);
        if (off + L >= sizeof buf) return -1;
        memcpy(buf + off, pem, L);
        off += L;
    }
    return write_file(path, buf, off);
}

static void test_hardening(void) {
    mbedtls_pk_context skA, skB, skC, skD, skE, p384;
    pf_upd_key *pub = NULL;
    pf_upd_keyset *image = NULL, *one = NULL, *adopted = NULL, *loaded = NULL, *tmp = NULL;
    char root[256], path[512], floor[512], text[2048], text2[2048], bA[400], bB[400], bC[400], bD[400];
    unsigned char sig[128], pem[900];
    size_t n = 0, sig_n = 0, kn = 0;
    int rc, have = 0;
    pf_upd_manifest out;
    pf_upd_decide dec;
    const mbedtls_pk_info_t *info;
    mbedtls_ecp_keypair *ec;
    mbedtls_pk_context *pair[3];

    mbedtls_pk_init(&skA);
    mbedtls_pk_init(&skB);
    mbedtls_pk_init(&skC);
    mbedtls_pk_init(&skD);
    mbedtls_pk_init(&skE);
    mbedtls_pk_init(&p384);
    have = 1;
    if (pf_tmp_template(root, sizeof root, "pf1007-updh-XXXXXX") != 0 || !mkdtemp(root)) {
        CHECK(0);
        goto done;
    }
    CHECK(join2(floor, sizeof floor, root, "floor") == 0);
    CHECK(mkdir(floor, 0755) == 0);
    if (make_p256(&skA) != 0 || make_p256(&skB) != 0 || make_p256(&skC) != 0 || make_p256(&skD) != 0 ||
        make_p256(&skE) != 0) {
        CHECK(0);
        goto done;
    }
    pair[0] = &skA;
    pair[1] = &skB;
    CHECK(join2(path, sizeof path, root, "two.pem") == 0);
    CHECK(write_pem_list(path, pair, 2) == 0);
    CHECK(pf_upd_keyset_load(path, &image) == PF_UPD_OK);
    CHECK(pf_upd_keyset_count(image) == 2);
    CHECK(pf_upd_keyset_number(image) == 0);
    CHECK(pf_upd_keyset_primary(image) != NULL && pf_upd_keyset_backup(image) != NULL);
    CHECK(mbedtls_pk_write_pubkey_pem(&skA, pem, sizeof pem) == 0);
    CHECK(join2(path, sizeof path, root, "a.pem") == 0);
    CHECK(write_file(path, pem, strlen((char *)pem)) == 0);
    CHECK(pf_upd_key_load(path, &pub) == PF_UPD_OK);

    n = man_text(text, sizeof text, 0, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    dec = mkdec(6, 0, 0);
    sig_n = 0;
    CHECK(sign_slot(&skA, 'b', text, n, sig, &sig_n) == 0);
    CHECK(pf_upd_manifest_check_set(image, text, n, sig, sig_n, 'b', &dec, &out) == PF_UPD_OK);
    sig_n = 0;
    CHECK(sign_slot(&skB, 'b', text, n, sig, &sig_n) == 0);
    rc = pf_upd_manifest_check_set(image, text, n, sig, sig_n, 'b', &dec, &out);
    if (rc != PF_UPD_OK) fprintf(stderr, "FAIL multikey-either-accepts\n");
    CHECK(rc == PF_UPD_OK);
    sig_n = 0;
    CHECK(sign_slot(&skE, 'b', text, n, sig, &sig_n) == 0);
    CHECK(pf_upd_manifest_check_set(image, text, n, sig, sig_n, 'b', &dec, &out) == PF_UPD_BADSIG);

    sig_n = 0;
    CHECK(sign_slot(&skA, 'b', text, n, sig, &sig_n) == 0);
    rc = pf_upd_manifest_check(pub, text, n, sig, sig_n, 'b', &dec, &out);
    if (rc != PF_UPD_OK) fprintf(stderr, "FAIL slot-in-signed-bytes\n");
    CHECK(rc == PF_UPD_OK);
    sig_n = 0;
    CHECK(sign_slot(&skA, 'a', text, n, sig, &sig_n) == 0);
    rc = pf_upd_manifest_check(pub, text, n, sig, sig_n, 'b', &dec, &out);
    if (rc != PF_UPD_BADSIG) fprintf(stderr, "FAIL slot-in-signed-bytes\n");
    CHECK(rc == PF_UPD_BADSIG);

    info = mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY);
    CHECK(info != NULL && mbedtls_pk_setup(&p384, info) == 0);
    ec = mbedtls_pk_ec(p384);
    CHECK(ec != NULL && mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP384R1, ec, rng_cb, NULL) == 0);
    CHECK(mbedtls_pk_write_pubkey_pem(&p384, pem, sizeof pem) == 0);
    CHECK(join2(path, sizeof path, root, "p384.pem") == 0);
    CHECK(write_file(path, pem, strlen((char *)pem)) == 0);
    tmp = (pf_upd_keyset *)1;
    rc = pf_upd_keyset_load(path, &tmp);
    if (rc != PF_UPD_NOKEY || tmp != NULL) fprintf(stderr, "FAIL p256-only-all-keys\n");
    CHECK(rc == PF_UPD_NOKEY && tmp == NULL);
    CHECK(join2(path, sizeof path, root, "rsa.pem") == 0);
    CHECK(write_file(path, k_test_rsa_pem, strlen(k_test_rsa_pem)) == 0);
    tmp = (pf_upd_keyset *)1;
    rc = pf_upd_keyset_load(path, &tmp);
    if (rc != PF_UPD_NOKEY || tmp != NULL) fprintf(stderr, "FAIL p256-only-all-keys\n");
    CHECK(rc == PF_UPD_NOKEY && tmp == NULL);
    CHECK(join2(path, sizeof path, root, "ed.pem") == 0);
    CHECK(write_file(path, k_test_ed25519_pem, strlen(k_test_ed25519_pem)) == 0);
    tmp = (pf_upd_keyset *)1;
    CHECK(pf_upd_keyset_load(path, &tmp) == PF_UPD_NOKEY && tmp == NULL);

    pair[0] = &skA;
    pair[1] = &skB;
    pair[2] = &skC;
    CHECK(join2(path, sizeof path, root, "three.pem") == 0);
    CHECK(write_pem_list(path, pair, 3) == 0);
    tmp = (pf_upd_keyset *)1;
    CHECK(pf_upd_keyset_load(path, &tmp) == PF_UPD_NOKEY && tmp == NULL);
    CHECK(join2(path, sizeof path, root, "empty.pem") == 0);
    CHECK(write_file(path, "", 0) == 0);
    tmp = (pf_upd_keyset *)1;
    CHECK(pf_upd_keyset_load(path, &tmp) == PF_UPD_NOKEY && tmp == NULL);
    CHECK(join2(path, sizeof path, root, "miss.pem") == 0);
    tmp = (pf_upd_keyset *)1;
    CHECK(pf_upd_keyset_load(path, &tmp) == PF_UPD_NOFILE && tmp == NULL);
    {
        char mixed[1200];
        size_t L;
        CHECK(mbedtls_pk_write_pubkey_pem(&skA, pem, sizeof pem) == 0);
        L = strlen((char *)pem);
        CHECK(L + strlen(PF_UPD_KEY_PLACEHOLDER) + 2 < sizeof mixed);
        memcpy(mixed, pem, L);
        memcpy(mixed + L, PF_UPD_KEY_PLACEHOLDER "\n", strlen(PF_UPD_KEY_PLACEHOLDER) + 1);
        CHECK(join2(path, sizeof path, root, "mark.pem") == 0);
        CHECK(write_file(path, mixed, L + strlen(PF_UPD_KEY_PLACEHOLDER) + 1) == 0);
        CHECK(pf_upd_keyset_load(path, &tmp) == PF_UPD_OK);
        CHECK(pf_upd_keyset_placeholder(tmp) == 1 && pf_upd_keyset_usable(tmp) == 0);
        pf_upd_keyset_free(tmp);
        tmp = NULL;
    }

    CHECK(spki_b64(&skA, bA, sizeof bA) == 0);
    CHECK(spki_b64(&skB, bB, sizeof bB) == 0);
    CHECK(spki_b64(&skC, bC, sizeof bC) == 0);
    CHECK(spki_b64(&skD, bD, sizeof bD) == 0);
    kn = keyset_text(text, sizeof text, 5, bC, bD);
    CHECK(kn > 0);
    sig_n = 0;
    CHECK(sign_ks(&skB, text, kn, sig, &sig_n) == 0);
    rc = pf_upd_keyset_object_ok(image, text, kn, sig, sig_n, &adopted);
    if (rc != PF_UPD_OK) fprintf(stderr, "FAIL keyset-backup-only\n");
    CHECK(rc == PF_UPD_OK && adopted && pf_upd_keyset_number(adopted) == 5);
    sig_n = 0;
    CHECK(sign_ks(&skA, text, kn, sig, &sig_n) == 0);
    rc = pf_upd_keyset_object_ok(image, text, kn, sig, sig_n, NULL);
    if (rc != PF_UPD_BADSIG) fprintf(stderr, "FAIL keyset-backup-only\n");
    CHECK(rc == PF_UPD_BADSIG);
    CHECK(join2(path, sizeof path, root, "a.pem") == 0);
    CHECK(pf_upd_keyset_load(path, &one) == PF_UPD_OK);
    CHECK(pf_upd_keyset_count(one) == 1);
    sig_n = 0;
    CHECK(sign_ks(&skA, text, kn, sig, &sig_n) == 0);
    CHECK(pf_upd_keyset_object_ok(one, text, kn, sig, sig_n, NULL) == PF_UPD_KEYSET);

    kn = keyset_text(text2, sizeof text2, 5, bC, bD);
    sig_n = 0;
    CHECK(sign_ks(&skD, text2, kn, sig, &sig_n) == 0);
    rc = pf_upd_keyset_object_ok(adopted, text2, kn, sig, sig_n, NULL);
    if (rc != PF_UPD_KEYSET) fprintf(stderr, "FAIL keyset-monotonic\n");
    CHECK(rc == PF_UPD_KEYSET);
    kn = keyset_text(text2, sizeof text2, 4, bC, bD);
    sig_n = 0;
    CHECK(sign_ks(&skD, text2, kn, sig, &sig_n) == 0);
    CHECK(pf_upd_keyset_object_ok(adopted, text2, kn, sig, sig_n, NULL) == PF_UPD_KEYSET);

    CHECK(join2(path, sizeof path, root, "two.pem") == 0);
    kn = keyset_text(text, sizeof text, 5, bC, bD);
    sig_n = 0;
    CHECK(sign_ks(&skB, text, kn, sig, &sig_n) == 0);
    CHECK(pf_upd_keyset_store(path, floor, image, text, kn, sig, sig_n) == PF_UPD_OK);
    pf_upd_keyset_free(loaded);
    loaded = NULL;
    CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_OK);
    CHECK(loaded && pf_upd_keyset_number(loaded) == 5);
    kn = keyset_text(text2, sizeof text2, 6, bC, bD);
    sig_n = 0;
    CHECK(sign_ks(&skD, text2, kn, sig, &sig_n) == 0);
    CHECK(pf_upd_keyset_store(path, floor, loaded, text2, kn, sig, sig_n) == PF_UPD_OK);
    pf_upd_keyset_free(loaded);
    loaded = NULL;
    CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_OK);
    CHECK(loaded && pf_upd_keyset_number(loaded) == 6);
    {
        struct stat sst;
        char sp[512];
        CHECK(join2(sp, sizeof sp, floor, "keyset.signer") == 0);
        CHECK(stat(sp, &sst) == 0 && sst.st_size == 91);
    }
    kn = keyset_text(text, sizeof text, 3, bC, bD);
    sig_n = 0;
    CHECK(sign_ks(&skB, text, kn, sig, &sig_n) == 0);
    rc = pf_upd_keyset_store(path, floor, image, text, kn, sig, sig_n);
    if (rc != PF_UPD_KEYSET) fprintf(stderr, "FAIL keyset-persist-never-lowers\n");
    CHECK(rc == PF_UPD_KEYSET);
    pf_upd_keyset_free(loaded);
    loaded = NULL;
    CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_OK);
    if (!loaded || pf_upd_keyset_number(loaded) != 6)
        fprintf(stderr, "FAIL keyset-persist-never-lowers\n");
    CHECK(loaded && pf_upd_keyset_number(loaded) == 6);
    pf_upd_keyset_free(one);
    one = NULL;
    CHECK(join2(path, sizeof path, root, "a.pem") == 0);
    CHECK(pf_upd_keyset_load_effective(path, floor, &one) == PF_UPD_OK);
    CHECK(one && pf_upd_keyset_number(one) == 6);
    {
        char body[4096], kpath[512], sigp[512], spath[512];
        char goodk[4096], goodsig[128], goods[128];
        size_t bn = 0, sn = 0, gn = 0;
        CHECK(join2(kpath, sizeof kpath, floor, "keyset") == 0);
        CHECK(join2(sigp, sizeof sigp, floor, "keyset.sig") == 0);
        CHECK(join2(spath, sizeof spath, floor, "keyset.signer") == 0);
        CHECK(read_all(kpath, goodk, sizeof goodk, &bn) == 0 && bn > 8);
        CHECK(read_all(sigp, goodsig, sizeof goodsig, &sn) == 0 && sn > 0);
        CHECK(read_all(spath, goods, sizeof goods, &gn) == 0 && gn == 91);
        CHECK(join2(path, sizeof path, root, "two.pem") == 0);
        memcpy(body, goodk, bn);
        body[0] = 'q';
        CHECK(write_file(kpath, body, bn) == 0);
        pf_upd_keyset_free(loaded);
        loaded = NULL;
        rc = pf_upd_keyset_load_effective(path, floor, &loaded);
        if (rc != PF_UPD_NOKEY || loaded != NULL) fprintf(stderr, "FAIL keyset-corrupt-fails-closed\n");
        CHECK(rc == PF_UPD_NOKEY && loaded == NULL);
        CHECK(write_file(kpath, goodk, bn) == 0);
        CHECK(write_file(kpath, "", 0) == 0);
        rc = pf_upd_keyset_load_effective(path, floor, &loaded);
        CHECK(rc == PF_UPD_NOKEY && loaded == NULL);
        CHECK(write_file(kpath, goodk, bn) == 0);
        CHECK(unlink(kpath) == 0);
        rc = pf_upd_keyset_load_effective(path, floor, &loaded);
        if (rc != PF_UPD_NOKEY) fprintf(stderr, "FAIL keyset-corrupt-fails-closed\n");
        CHECK(rc == PF_UPD_NOKEY && loaded == NULL);
        CHECK(write_file(kpath, goodk, bn) == 0);
        CHECK(write_file(sigp, "xxxx", 4) == 0);
        CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_NOKEY && loaded == NULL);
        CHECK(write_file(sigp, goodsig, sn) == 0);
        CHECK(write_file(sigp, "", 0) == 0);
        CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_NOKEY && loaded == NULL);
        CHECK(write_file(sigp, goodsig, sn) == 0);
        CHECK(unlink(sigp) == 0);
        CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_NOKEY && loaded == NULL);
        CHECK(write_file(sigp, goodsig, sn) == 0);
        CHECK(write_file(spath, goods, 90) == 0);
        CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_NOKEY && loaded == NULL);
        CHECK(write_file(spath, goods, gn) == 0);
        CHECK(unlink(spath) == 0);
        CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_NOKEY && loaded == NULL);
        CHECK(write_file(spath, goods, gn) == 0);
        {
            char junk[91];
            memset(junk, 'x', sizeof junk);
            CHECK(write_file(spath, junk, sizeof junk) == 0);
        }
        CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_NOKEY && loaded == NULL);
        CHECK(write_file(spath, goods, gn) == 0);
        CHECK(unlink(kpath) == 0);
        CHECK(plant_fifo(kpath) == 0);
        arm_hang();
        rc = pf_upd_keyset_load_effective(path, floor, &loaded);
        disarm_hang();
        CHECK(rc == PF_UPD_NOKEY && loaded == NULL);
        unlink(kpath);
        CHECK(write_file(kpath, goodk, bn) == 0);
        CHECK(unlink(sigp) == 0);
        CHECK(symlink(kpath, sigp) == 0);
        arm_hang();
        CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_NOKEY && loaded == NULL);
        disarm_hang();
        unlink(sigp);
        CHECK(write_file(sigp, goodsig, sn) == 0);
        CHECK(unlink(spath) == 0);
        CHECK(mkdir(spath, 0755) == 0);
        arm_hang();
        CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_NOKEY && loaded == NULL);
        disarm_hang();
        rmdir(spath);
        CHECK(write_file(spath, goods, gn) == 0);
        CHECK(pf_upd_keyset_load_effective(path, floor, &loaded) == PF_UPD_OK);
        CHECK(loaded && pf_upd_keyset_number(loaded) == 6);
        kn = keyset_text(text, sizeof text, 7, bC, NULL);
        CHECK(kn > 0);
        CHECK(pf_upd_keyset_parse(text, kn, &tmp) == PF_UPD_PARSE && tmp == NULL);
        kn = keyset_text(text, sizeof text, 7, bC, bC);
        CHECK(kn > 0);
        rc = pf_upd_keyset_parse(text, kn, &tmp);
        if (rc != PF_UPD_PARSE) fprintf(stderr, "FAIL keyset-two-distinct\n");
        CHECK(rc == PF_UPD_PARSE && tmp == NULL);
        pair[0] = &skA;
        pair[1] = &skA;
        CHECK(join2(path, sizeof path, root, "same.pem") == 0);
        CHECK(write_pem_list(path, pair, 2) == 0);
        tmp = (pf_upd_keyset *)1;
        rc = pf_upd_keyset_load(path, &tmp);
        if (rc != PF_UPD_NOKEY || tmp != NULL) fprintf(stderr, "FAIL keyset-two-distinct\n");
        CHECK(rc == PF_UPD_NOKEY && tmp == NULL);
        CHECK(join2(path, sizeof path, root, "two.pem") == 0);
    }

    n = man_build(text, sizeof text, 0, 10100, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                  1700000000ull, 0, 0);
    dec = mkdec(100, 50, 0);
    CHECK(check_signed(&skA, pub, text, n, &dec, &out) == PF_UPD_OK && out.build == 10100);
    n = man_build(text, sizeof text, 0, 10101, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                  1700000000ull, 0, 0);
    rc = check_signed(&skA, pub, text, n, &dec, &out);
    if (rc != PF_UPD_JUMP) fprintf(stderr, "FAIL jump-cap\n");
    CHECK(rc == PF_UPD_JUMP && out.build == 10101);
    n = man_build(text, sizeof text, 0, 10200, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                  1700000000ull, 0, 0);
    dec = mkdec(10, 200, 0);
    CHECK(check_signed(&skA, pub, text, n, &dec, &out) == PF_UPD_OK);
    n = man_build(text, sizeof text, 0, 10201, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                  1700000000ull, 0, 0);
    CHECK(check_signed(&skA, pub, text, n, &dec, &out) == PF_UPD_JUMP);
    n = man_text(text, sizeof text, 0, 4294967295u, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    dec = mkdec(1, 0, 0);
    CHECK(check_signed(&skA, pub, text, n, &dec, &out) == PF_UPD_PARSE);

    pf_update_test_time_hook(issued_clock_boom);
    dec = mkdec(6, 0, 0);
    dec.issued_at = 100;
    n = man_build(text, sizeof text, 0, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 99, 0, 0);
    rc = check_signed(&skA, pub, text, n, &dec, &out);
    if (rc != PF_UPD_STALE) fprintf(stderr, "FAIL issued-at-monotonic\n");
    CHECK(rc == PF_UPD_STALE && out.issued_at == 99);
    n = man_build(text, sizeof text, 0, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 100, 0,
                  0);
    CHECK(check_signed(&skA, pub, text, n, &dec, &out) == PF_UPD_OK);
    n = man_build(text, sizeof text, 0, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 101, 0,
                  0);
    CHECK(check_signed(&skA, pub, text, n, &dec, &out) == PF_UPD_OK);
    dec = mkdec(6, 0, 0);
    dec.issued_at = 100;
    n = man_build(text, sizeof text, 0, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                  100ull + PF_UPD_ISSUED_JUMP_MAX, 0, 0);
    rc = check_signed(&skA, pub, text, n, &dec, &out);
    if (rc != PF_UPD_OK) fprintf(stderr, "FAIL issued-jump-cap\n");
    CHECK(rc == PF_UPD_OK);
    n = man_build(text, sizeof text, 0, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                  100ull + PF_UPD_ISSUED_JUMP_MAX + 1ull, 0, 0);
    rc = check_signed(&skA, pub, text, n, &dec, &out);
    if (rc != PF_UPD_ISSUED) fprintf(stderr, "FAIL issued-jump-cap\n");
    CHECK(rc == PF_UPD_ISSUED && out.issued_at == 100ull + PF_UPD_ISSUED_JUMP_MAX + 1ull);
    dec.issued_at = 0;
    n = man_build(text, sizeof text, 0, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                  PF_UPD_ISSUED_CEILING, 0, 0);
    rc = check_signed(&skA, pub, text, n, &dec, &out);
    if (rc != PF_UPD_OK) fprintf(stderr, "FAIL issued-jump-cap\n");
    CHECK(rc == PF_UPD_OK);
    n = man_build(text, sizeof text, 0, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                  PF_UPD_ISSUED_CEILING + 1ull, 0, 0);
    rc = check_signed(&skA, pub, text, n, &dec, &out);
    if (rc != PF_UPD_ISSUED) fprintf(stderr, "FAIL issued-jump-cap\n");
    CHECK(rc == PF_UPD_ISSUED);
    n = man_build(text, sizeof text, 0, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                  1700000000000ull, 0, 0);
    rc = check_signed(&skA, pub, text, n, &dec, &out);
    if (rc != PF_UPD_ISSUED) fprintf(stderr, "FAIL issued-jump-cap\n");
    CHECK(rc == PF_UPD_ISSUED);
    CHECK(strcmp(pf_upd_err_str(PF_UPD_ISSUED), "ISSUED") == 0);
    pf_update_test_time_hook(NULL);
    n = man_build(text, sizeof text, 0, 7, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                  1700000000ull, 1, 4);
    dec = mkdec(6, 0, 0);
    CHECK(check_signed(&skA, pub, text, n, &dec, &out) == PF_UPD_OK);
    CHECK(out.have_keyset == 1 && out.keyset == 4 && out.issued_at == 1700000000ull);
    CHECK(strcmp(pf_upd_err_str(PF_UPD_JUMP), "JUMP") == 0);
    CHECK(strcmp(pf_upd_err_str(PF_UPD_STALE), "STALE") == 0);
    CHECK(strcmp(pf_upd_err_str(PF_UPD_KEYSET), "KEYSET") == 0);
    {
        const char *bare =
            "pf1007-update=1\nboard=pf1007\nversion=1.2.3\nbuild=7\nmin_from=1\ntag=v1.2.3\n"
            "file zImage aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa 12 "
            "pf1007-b7-zImage\n"
            "file sun8i-a33-pf1007-emmc.dtb aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa 34 "
            "pf1007-b7-sun8i-a33-pf1007-emmc.dtb\n"
            "file uInitrd aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa 56 "
            "pf1007-b7-uInitrd\n";
        pf_upd_manifest parsed;
        CHECK(pf_upd_manifest_parse(bare, strlen(bare), &parsed) != 0);
    }

done:
    pf_upd_key_free(pub);
    pf_upd_keyset_free(image);
    pf_upd_keyset_free(one);
    pf_upd_keyset_free(adopted);
    pf_upd_keyset_free(loaded);
    pf_upd_keyset_free(tmp);
    if (have) {
        mbedtls_pk_free(&skA);
        mbedtls_pk_free(&skB);
        mbedtls_pk_free(&skC);
        mbedtls_pk_free(&skD);
        mbedtls_pk_free(&skE);
        mbedtls_pk_free(&p384);
    }
}

static void fail_hang(int sig) {
    (void)sig;
    fprintf(stderr, "FAIL hang on non-regular open\n");
    _exit(2);
}

static void arm_hang(void) {
    signal(SIGALRM, fail_hang);
    alarm(2);
}

static void disarm_hang(void) {
    alarm(0);
    signal(SIGALRM, SIG_DFL);
}

static int plant_fifo(const char *path) {
    unlink(path);
    return mkfifo(path, 0644);
}

static int plant_dir(const char *path) {
    unlink(path);
    return mkdir(path, 0755);
}

static void test_ui_no_floor_write(void) {
    char root[256], upd[512], floorf[512], path[512], file[32];
    pf_upd_state_paths paths;
    pf_upd_state in;
    size_t fn = 0;
    if (pf_tmp_template(root, sizeof root, "pf1007-updf-XXXXXX") != 0 || !mkdtemp(root)) {
        CHECK(0);
        return;
    }
    CHECK(join2(upd, sizeof upd, root, "update") == 0);
    CHECK(join2(floorf, sizeof floorf, root, "floor-as-file") == 0);
    CHECK(mkdir(upd, 0755) == 0);
    CHECK(write_file(floorf, "not-a-dir\n", 10) == 0);
    memset(&paths, 0, sizeof paths);
    paths.update_dir = upd;
    paths.floor_dir = floorf;
    paths.build_file = NULL;
    memset(&in, 0, sizeof in);
    in.have_rollback_build = 1;
    in.rollback_build = 7;
    in.rollback_notice = 0;
    in.floor = 4;
    in.bad_build = 9;
    {
        int rc = pf_upd_state_save(&paths, &in);
        if (rc != 0) fprintf(stderr, "FAIL ui-no-floor-write\n");
        CHECK(rc == 0);
    }
    CHECK(join2(path, sizeof path, upd, "rollback_ack") == 0);
    CHECK(read_all(path, file, sizeof file, &fn) == 0 && fn == 2 && strcmp(file, "7\n") == 0);
}

static void test_nonreg_open(void) {
    char root[256], upd[512], floor[512], path[512], staged[512];
    pf_upd_state_paths paths;
    pf_upd_state got;
    const char *upd_names[] = {
        "last_check", "backoff", "apply.attempts", "rejected", "rollback_ack", NULL
    };
    const char *floor_names[] = {
        "update.floor", "bad_build", "update.issued_at", "rollback_notice",
        "keyset", "keyset.sig", "keyset.signer", NULL
    };
    int i;
    if (pf_tmp_template(root, sizeof root, "pf1007-updn-XXXXXX") != 0 || !mkdtemp(root)) {
        CHECK(0);
        return;
    }
    CHECK(join2(upd, sizeof upd, root, "update") == 0);
    CHECK(join2(floor, sizeof floor, root, "floor") == 0);
    CHECK(join2(staged, sizeof staged, upd, "staged") == 0);
    CHECK(mkdir(upd, 0755) == 0);
    CHECK(mkdir(floor, 0755) == 0);
    CHECK(mkdir(staged, 0755) == 0);
    memset(&paths, 0, sizeof paths);
    paths.update_dir = upd;
    paths.floor_dir = floor;
    paths.build_file = NULL;
    for (i = 0; upd_names[i]; i++) {
        int ack = strcmp(upd_names[i], "rollback_ack") == 0;
        int lrc;
        CHECK(join2(path, sizeof path, upd, upd_names[i]) == 0);
        CHECK(plant_fifo(path) == 0);
        arm_hang();
        lrc = pf_upd_state_load(&paths, &got);
        disarm_hang();
        CHECK(ack ? lrc == 0 : lrc != 0);
        unlink(path);
        CHECK(plant_dir(path) == 0);
        arm_hang();
        lrc = pf_upd_state_load(&paths, &got);
        disarm_hang();
        CHECK(ack ? lrc == 0 : lrc != 0);
        rmdir(path);
        CHECK(symlink("/tmp", path) == 0);
        arm_hang();
        lrc = pf_upd_state_load(&paths, &got);
        disarm_hang();
        CHECK(ack ? lrc == 0 : lrc != 0);
        unlink(path);
    }
    for (i = 0; floor_names[i]; i++) {
        CHECK(join2(path, sizeof path, floor, floor_names[i]) == 0);
        CHECK(plant_fifo(path) == 0);
        arm_hang();
        if (strcmp(floor_names[i], "rollback_notice") == 0) {
            CHECK(pf_upd_state_load(&paths, &got) == 0 && got.rollback_notice == 0);
        } else if (strncmp(floor_names[i], "keyset", 6) == 0) {
            CHECK(pf_upd_state_load(&paths, &got) == 0);
        } else {
            CHECK(pf_upd_state_load(&paths, &got) != 0);
        }
        disarm_hang();
        unlink(path);
    }
    CHECK(join2(path, sizeof path, staged, "update-manifest.txt") == 0);
    CHECK(plant_fifo(path) == 0);
    arm_hang();
    CHECK(pf_upd_state_load(&paths, &got) != 0);
    disarm_hang();
    unlink(path);
    {
        char dpath[512];
        int missing = 0, fd;
        CHECK(join2(dpath, sizeof dpath, root, "as-dir") == 0);
        CHECK(mkdir(dpath, 0755) == 0);
        fd = pf_upd_open_reg(dpath, &missing);
        if (fd >= 0) {
            fprintf(stderr, "FAIL nonreg-isreg\n");
            close(fd);
        }
        CHECK(fd < 0 && missing == 0);
    }
    {
        struct stat st;
        int missing = 0, fd;
        if (lstat("/dev/null", &st) == 0 && S_ISCHR(st.st_mode)) {
            fd = pf_upd_open_reg("/dev/null", &missing);
            if (fd >= 0) {
                fprintf(stderr, "FAIL nonreg-isreg\n");
                close(fd);
            }
            CHECK(fd < 0 && missing == 0);
        }
    }
}

static int sha256_hex91(const unsigned char der[PF_UPD_SPKI_P256_LEN], char out[65]) {
    unsigned char h[32];
    size_t i;
    if (mbedtls_sha256(der, PF_UPD_SPKI_P256_LEN, h, 0) != 0) return -1;
    for (i = 0; i < 32; i++) {
        static const char *hex = "0123456789abcdef";
        out[2 * i] = hex[h[i] >> 4];
        out[2 * i + 1] = hex[h[i] & 0xf];
    }
    out[64] = 0;
    return 0;
}

/* The shipped image file is an ordered two-key set: primary, then backup. */
static void test_shipped_update_keys(void) {
    pf_upd_keyset *ks = NULL;
    unsigned char der[PF_UPD_SPKI_P256_LEN];
    char hex[65];

    CHECK(pf_upd_keyset_load("image/update/update-pub.pem", &ks) == PF_UPD_OK);
    CHECK(ks != NULL);
    CHECK(pf_upd_keyset_count(ks) == 2);
    CHECK(pf_upd_keyset_usable(ks) == 1);
    CHECK(pf_upd_keyset_placeholder(ks) == 0);
    CHECK(pf_upd_keyset_primary(ks) != NULL);
    CHECK(pf_upd_keyset_backup(ks) != NULL);
    CHECK(pf_upd_keyset_primary(ks) != pf_upd_keyset_backup(ks));
    CHECK(pf_upd_key_spki_der(pf_upd_keyset_primary(ks), der) == 0);
    CHECK(sha256_hex91(der, hex) == 0);
    CHECK(strcmp(hex, "b4b6ee5019b26143eb9fdda6af86a1267338a696d67903faa8ead8cc4fa5395e") == 0);
    CHECK(pf_upd_key_spki_der(pf_upd_keyset_backup(ks), der) == 0);
    CHECK(sha256_hex91(der, hex) == 0);
    CHECK(strcmp(hex, "79524d9d4be2f636f9c82448a5005144b4c3fe4bd9e6cd96cad01eee19a66aa0") == 0);
    pf_upd_keyset_free(ks);
}

void test_update(int *n, int *fail) {
    g_n = n;
    g_fail = fail;
    test_shipped_update_keys();
    test_manifests();
    test_sched();
    test_state();
    test_write_symlinks();
    test_ui_no_floor_write();
    test_nonreg_open();
    test_sig_and_ceiling();
    test_hardening();
}
