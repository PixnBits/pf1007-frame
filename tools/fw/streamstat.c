#define _POSIX_C_SOURCE 200809L
/* Stream stdin to stdout while hashing and counting non-zero bytes.
 * SHA-256 (FIPS 180-4). The portable C block function is the reference.
 * PF_SHA256_ARMV7 also links sha256_block_data_order[_neon] from
 * third_party/sha256-armv4 (Linux sha256-armv4.pl, GPL-2.0).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef PF_SHA256_ARMV7
#include <sys/auxv.h>
#ifndef HWCAP_NEON
#define HWCAP_NEON (1u << 12)
#endif
void sha256_block_data_order(uint32_t state[8], const unsigned char *data, size_t nblocks);
void sha256_block_data_order_neon(uint32_t state[8], const unsigned char *data, size_t nblocks);
#endif

static const uint32_t SHA_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

enum {
    IMPL_C = 0,
    IMPL_ARM = 1,
    IMPL_NEON = 2
};

typedef void (*sha256_block_fn)(uint32_t state[8], const unsigned char *data, size_t nblocks);

typedef struct {
    uint64_t bitlen;
    uint32_t state[8];
    unsigned char buf[64];
    size_t n;
    sha256_block_fn block;
} Sha256;

#ifdef PF_SHA256_ARMV7
static int g_drill;
static int g_fallback_quiet;
#endif

static uint32_t rotr32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

static void sha256_compress(uint32_t state[8], const unsigned char *p)
{
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    unsigned i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16)
            | ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = state[0];
    b = state[1];
    c = state[2];
    d = state[3];
    e = state[4];
    f = state[5];
    g = state[6];
    h = state[7];
    for (i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + SHA_K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

static void sha256_block_c(uint32_t state[8], const unsigned char *data, size_t nblocks)
{
    size_t i;
    for (i = 0; i < nblocks; i++) {
        sha256_compress(state, data + i * 64u);
    }
}

#ifdef PF_SHA256_ARMV7
static void sha256_block_bad(uint32_t state[8], const unsigned char *data, size_t nblocks)
{
    (void)data;
    (void)nblocks;
    memset(state, 0, sizeof(uint32_t) * 8u);
}
#endif

static void sha256_init(Sha256 *s, sha256_block_fn block)
{
    s->bitlen = 0;
    s->n = 0;
    s->block = block;
    s->state[0] = 0x6a09e667u;
    s->state[1] = 0xbb67ae85u;
    s->state[2] = 0x3c6ef372u;
    s->state[3] = 0xa54ff53au;
    s->state[4] = 0x510e527fu;
    s->state[5] = 0x9b05688cu;
    s->state[6] = 0x1f83d9abu;
    s->state[7] = 0x5be0cd19u;
}

static void sha256_update(Sha256 *s, const unsigned char *p, size_t n)
{
    if (s->n > 0) {
        size_t room = 64u - s->n;
        size_t take = n < room ? n : room;
        memcpy(s->buf + s->n, p, take);
        s->n += take;
        p += take;
        n -= take;
        if (s->n == 64u) {
            s->block(s->state, s->buf, 1);
            s->bitlen += 512;
            s->n = 0;
        }
    }
    if (n >= 64u) {
        size_t nblocks = n / 64u;
        s->block(s->state, p, nblocks);
        s->bitlen += (uint64_t)nblocks * 512u;
        p += nblocks * 64u;
        n -= nblocks * 64u;
    }
    if (n > 0) {
        memcpy(s->buf, p, n);
        s->n = n;
    }
}

static void sha256_final(Sha256 *s, unsigned char out[32])
{
    unsigned i;
    s->bitlen += (uint64_t)s->n * 8u;
    s->buf[s->n++] = 0x80;
    if (s->n > 56) {
        while (s->n < 64) {
            s->buf[s->n++] = 0;
        }
        s->block(s->state, s->buf, 1);
        s->n = 0;
    }
    while (s->n < 56) {
        s->buf[s->n++] = 0;
    }
    for (i = 0; i < 8; i++) {
        s->buf[56 + i] = (unsigned char)(s->bitlen >> (56 - 8 * i));
    }
    s->block(s->state, s->buf, 1);
    for (i = 0; i < 8; i++) {
        out[i * 4] = (unsigned char)(s->state[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(s->state[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(s->state[i] >> 8);
        out[i * 4 + 3] = (unsigned char)s->state[i];
    }
}

static int add_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a > UINT64_MAX - b) {
        return -1;
    }
    *out = a + b;
    return 0;
}

static int consume(Sha256 *s, const unsigned char *p, size_t n,
                   uint64_t *bytes, uint64_t *nonzero)
{
    size_t k;
    uint64_t next;
    if (add_u64(*bytes, (uint64_t)n, &next) != 0) {
        return -1;
    }
    *bytes = next;
    for (k = 0; k < n; k++) {
        if (p[k] != 0) {
            if (add_u64(*nonzero, 1, nonzero) != 0) {
                return -2;
            }
        }
    }
    sha256_update(s, p, n);
    return 0;
}

static int hash_mem(sha256_block_fn fn, const unsigned char *p, size_t n,
                    unsigned char dig[32], uint64_t *nonzero)
{
    Sha256 s;
    uint64_t bytes = 0;
    uint64_t nz = 0;
    sha256_init(&s, fn);
    if (n > 0 && consume(&s, p, n, &bytes, &nz) != 0) {
        return -1;
    }
    sha256_final(&s, dig);
    if (nonzero != NULL) {
        *nonzero = nz;
    }
    return 0;
}

static void digest_hex(const unsigned char dig[32], char hex[65])
{
    static const char *hexd = "0123456789abcdef";
    int i;
    for (i = 0; i < 32; i++) {
        hex[i * 2] = hexd[dig[i] >> 4];
        hex[i * 2 + 1] = hexd[dig[i] & 0xf];
    }
    hex[64] = 0;
}

static int hex_eq(const unsigned char dig[32], const char *want)
{
    char hex[65];
    digest_hex(dig, hex);
    return strcmp(hex, want) == 0;
}

static const char HEX_EMPTY[] =
    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
static const char HEX_ABC[] =
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
static const char HEX_TWO[] =
    "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
static const char HEX_MILLION[] =
    "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0";
static const char TWO_BLOCK[] =
    "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";

/* 64 MiB KAT stream. Seed 0xC0FFEE01, xorshift32, zero when index % 9973 < 2500.
 * Host check: the same loop piped to sha256sum. Digest and non-zero count below.
 * Chunk fingerprint mixes (take + (offset & 63)) so a 64-byte schedule cannot pass.
 */
static const uint64_t KAT_TOTAL = 64ull * 1024ull * 1024ull;
static const uint64_t KAT_NONZERO = 50089733ull;
static const uint64_t KAT_CHUNK_FP = 1796076323489055008ull;

static const char *kat_large_hex(void)
{
    const char *hex;
    /* mutation-anchor: kat-expected-digest */
    hex = "1046642938b3953ffdebcc09046cfe21c76b49c418254b64593a1b47c9bd2852";
    /* mutation-anchor: kat-expected-digest-end */
    return hex;
}

static size_t kat_chunk0(void)
{
    size_t chunk;
    /* mutation-anchor: kat-chunk-schedule */
    chunk = 1;
    /* mutation-anchor: kat-chunk-schedule-end */
    return chunk;
}

static const char *impl_name(int impl)
{
    if (impl == IMPL_NEON) {
        return "neon";
    }
    if (impl == IMPL_ARM) {
        return "arm";
    }
    return "c";
}

static void pattern_4096(unsigned char pat[4096])
{
    size_t i;
    for (i = 0; i < 4096; i++) {
        pat[i] = (unsigned char)(i * 131u + 7u);
    }
}

static int cheap_selfcheck(sha256_block_fn fn)
{
    unsigned char dig[32], dig_c[32];
    unsigned char pat[4096];
    uint64_t nz = 0;
    if (sizeof TWO_BLOCK - 1u != 56u) {
        return -1;
    }
    if (hash_mem(fn, NULL, 0, dig, &nz) != 0 || nz != 0 || !hex_eq(dig, HEX_EMPTY)) {
        return -1;
    }
    if (hash_mem(fn, (const unsigned char *)"abc", 3, dig, &nz) != 0
        || nz != 3 || !hex_eq(dig, HEX_ABC)) {
        return -1;
    }
    if (hash_mem(fn, (const unsigned char *)TWO_BLOCK, 56, dig, &nz) != 0
        || nz != 56 || !hex_eq(dig, HEX_TWO)) {
        return -1;
    }
    pattern_4096(pat);
    if (hash_mem(fn, pat, sizeof pat, dig, &nz) != 0
        || hash_mem(sha256_block_c, pat, sizeof pat, dig_c, NULL) != 0
        || memcmp(dig, dig_c, 32) != 0) {
        return -1;
    }
    return 0;
}

static int pf_sha256_select(int *impl, sha256_block_fn *fn)
{
#ifdef PF_SHA256_ARMV7
    /* Address kept so deleting the fallback still compiles. The drill checks it. */
    (void)cheap_selfcheck;
    if (g_drill) {
        *impl = IMPL_ARM;
        *fn = sha256_block_bad;
    } else {
        unsigned long hw = getauxval(AT_HWCAP);
        /* mutation-anchor: impl-select */
        if ((hw & HWCAP_NEON) != 0) {
            *impl = IMPL_NEON;
        } else {
            *impl = IMPL_ARM;
        }
        /* mutation-anchor: impl-select-end */
        /* mutation-anchor: impl-dispatch */
        if (*impl == IMPL_NEON) {
            *fn = sha256_block_data_order_neon;
        } else {
            *fn = sha256_block_data_order;
        }
        /* mutation-anchor: impl-dispatch-end */
    }
    /* mutation-anchor: selfcheck-fallback */
    if (cheap_selfcheck(*fn) != 0) {
        if (!g_fallback_quiet) {
            fprintf(stderr,
                "streamstat: self-check failed for impl=%s; falling back to c\n",
                impl_name(*impl));
        }
        *fn = sha256_block_c;
        *impl = IMPL_C;
        if (cheap_selfcheck(*fn) != 0) {
            fprintf(stderr, "streamstat: self-check failed for impl=c\n");
            return -1;
        }
    }
    /* mutation-anchor: selfcheck-fallback-end */
    return 0;
#else
    *impl = IMPL_C;
    *fn = sha256_block_c;
    if (cheap_selfcheck(*fn) != 0) {
        fprintf(stderr, "streamstat: self-check failed for impl=c\n");
        return -1;
    }
    return 0;
#endif
}

static int kat_fail(const char *name, const char *vector)
{
    printf("impl=%s FAIL %s\n", name, vector);
    return -1;
}

static int expect_hex(const char *name, sha256_block_fn fn, const void *p, size_t n,
                      const char *hex, const char *vector, uint64_t want_nz)
{
    unsigned char dig[32];
    uint64_t nz = 0;
    if (hash_mem(fn, (const unsigned char *)p, n, dig, &nz) != 0
        || nz != want_nz || !hex_eq(dig, hex)) {
        return kat_fail(name, vector);
    }
    return 0;
}

static int kat_pattern(const char *name, sha256_block_fn fn)
{
    unsigned char pat[4096];
    unsigned char dig[32], dig_c[32];
    uint64_t nz = 0, nz_c = 0, nz_ref = 0;
    size_t i;
    pattern_4096(pat);
    for (i = 0; i < sizeof pat; i++) {
        if (pat[i] != 0) {
            nz_ref++;
        }
    }
    if (hash_mem(fn, pat, sizeof pat, dig, &nz) != 0
        || hash_mem(sha256_block_c, pat, sizeof pat, dig_c, &nz_c) != 0
        || memcmp(dig, dig_c, 32) != 0 || nz != nz_ref || nz_c != nz_ref) {
        return kat_fail(name, "pattern-4096");
    }
    return 0;
}

static int kat_million(const char *name, sha256_block_fn fn)
{
    unsigned char buf[4096];
    unsigned char dig[32];
    Sha256 s;
    uint64_t left = 1000000ull;
    uint64_t bytes = 0;
    uint64_t nz = 0;
    memset(buf, 'a', sizeof buf);
    sha256_init(&s, fn);
    while (left > 0) {
        size_t take = left < sizeof buf ? (size_t)left : sizeof buf;
        if (consume(&s, buf, take, &bytes, &nz) != 0) {
            return kat_fail(name, "million-a");
        }
        left -= take;
    }
    sha256_final(&s, dig);
    if (!hex_eq(dig, HEX_MILLION) || nz != 1000000ull || bytes != 1000000ull) {
        return kat_fail(name, "million-a");
    }
    return 0;
}

static int kat_len_sweep(const char *name, sha256_block_fn fn)
{
    int did = 0;
    (void)fn; /* kept when the sweep body is deleted */
    /* mutation-anchor: kat-len-sweep */
    {
        int len;
        for (len = 0; len <= 130; len++) {
            unsigned char msg[130];
            unsigned char dig_a[32], dig_c[32];
            uint64_t nz_a = 0, nz_c = 0, nz_ref = 0;
            int i;
            for (i = 0; i < len; i++) {
                msg[i] = (unsigned char)(i * 3 + 1);
                if (msg[i] != 0) {
                    nz_ref++;
                }
            }
            if (hash_mem(fn, msg, (size_t)len, dig_a, &nz_a) != 0
                || hash_mem(sha256_block_c, msg, (size_t)len, dig_c, &nz_c) != 0
                || memcmp(dig_a, dig_c, 32) != 0
                || nz_a != nz_ref || nz_c != nz_ref) {
                printf("impl=%s FAIL len=%d\n", name, len);
                return -1;
            }
        }
        did = 1;
    }
    /* mutation-anchor: kat-len-sweep-end */
    if (!did) {
        return kat_fail(name, "len-sweep-missing");
    }
    return 0;
}

static uint64_t kat_fingerprint(void)
{
    uint64_t fp = 0;
    uint64_t offset = 0;
    size_t chunk = kat_chunk0();
    while (offset < KAT_TOTAL) {
        size_t take = chunk;
        if ((uint64_t)take > KAT_TOTAL - offset) {
            take = (size_t)(KAT_TOTAL - offset);
        }
        fp = fp * 1315423911ull + (uint64_t)take + (offset & 63ull);
        offset += take;
        chunk++;
        if (chunk > 300007u) {
            chunk = 1;
        }
    }
    return fp;
}

static int kat_stream(sha256_block_fn fn, unsigned char dig[32],
                      uint64_t *nonzero, uint64_t *filled_nz)
{
    unsigned char *buf;
    Sha256 s;
    uint32_t x = 0xC0FFEE01u;
    uint64_t idx = 0;
    uint64_t bytes = 0;
    uint64_t nz = 0;
    uint64_t filled = 0;
    size_t chunk = kat_chunk0();
    buf = malloc(300007);
    if (buf == NULL) {
        return -1;
    }
    sha256_init(&s, fn);
    while (idx < KAT_TOTAL) {
        size_t take = chunk;
        size_t i;
        if ((uint64_t)take > KAT_TOTAL - idx) {
            take = (size_t)(KAT_TOTAL - idx);
        }
        for (i = 0; i < take; i++) {
            unsigned char b;
            if ((idx % 9973ull) < 2500ull) {
                b = 0;
            } else {
                x ^= x << 13;
                x ^= x >> 17;
                x ^= x << 5;
                b = (unsigned char)x;
            }
            if (b != 0) {
                filled++;
            }
            buf[i] = b;
            idx++;
        }
        if (consume(&s, buf, take, &bytes, &nz) != 0) {
            free(buf);
            return -1;
        }
        chunk++;
        if (chunk > 300007u) {
            chunk = 1;
        }
    }
    free(buf);
    sha256_final(&s, dig);
    if (bytes != KAT_TOTAL) {
        return -1;
    }
    *nonzero = nz;
    if (filled_nz != NULL) {
        *filled_nz = filled;
    }
    return 0;
}

static int kat_large(const char *name, sha256_block_fn fn)
{
    int did = 0;
    /* mutation-anchor: kat-large */
    {
        unsigned char dig[32];
        unsigned char dig_c[32];
        uint64_t nz = 0;
        uint64_t filled = 0;
        uint64_t nz_c = 0;
        static unsigned char cached[32];
        static uint64_t cached_nz;
        static int cached_ready;
        if (kat_fingerprint() != KAT_CHUNK_FP) {
            return kat_fail(name, "chunk-schedule");
        }
        if (kat_stream(fn, dig, &nz, &filled) != 0) {
            return kat_fail(name, "large");
        }
        if (fn == sha256_block_c) {
            memcpy(cached, dig, 32);
            cached_nz = nz;
            cached_ready = 1;
            memcpy(dig_c, dig, 32);
            nz_c = nz;
        } else if (!cached_ready) {
            uint64_t filled_c = 0;
            if (kat_stream(sha256_block_c, cached, &cached_nz, &filled_c) != 0) {
                return kat_fail(name, "large");
            }
            cached_ready = 1;
            memcpy(dig_c, cached, 32);
            nz_c = cached_nz;
        } else {
            memcpy(dig_c, cached, 32);
            nz_c = cached_nz;
        }
        if (nz != KAT_NONZERO || nz != filled || nz_c != KAT_NONZERO) {
            return kat_fail(name, "large-nonzero");
        }
        if (memcmp(dig, dig_c, 32) != 0 || !hex_eq(dig, kat_large_hex())) {
            return kat_fail(name, "large");
        }
        did = 1;
    }
    /* mutation-anchor: kat-large-end */
    if (!did) {
        /* Addresses kept so deleting the body still compiles. did is the check. */
        (void)fn;
        (void)kat_fingerprint;
        (void)kat_stream;
        (void)kat_large_hex;
        (void)KAT_NONZERO;
        (void)KAT_CHUNK_FP;
        return kat_fail(name, "large-missing");
    }
    return 0;
}

static int kat_short(const char *name, sha256_block_fn fn)
{
    if (expect_hex(name, fn, NULL, 0, HEX_EMPTY, "empty", 0) != 0) {
        return -1;
    }
    if (expect_hex(name, fn, "abc", 3, HEX_ABC, "abc", 3) != 0) {
        return -1;
    }
    if (expect_hex(name, fn, TWO_BLOCK, sizeof TWO_BLOCK - 1u, HEX_TWO, "two-block", 56) != 0) {
        return -1;
    }
    if (kat_pattern(name, fn) != 0 || kat_million(name, fn) != 0 || kat_len_sweep(name, fn) != 0) {
        return -1;
    }
    return 0;
}

static int drill_fallback(void)
{
#ifdef PF_SHA256_ARMV7
    int impl = IMPL_C;
    sha256_block_fn fn = sha256_block_c;
    int rc;
    g_drill = 1;
    g_fallback_quiet = 1;
    rc = pf_sha256_select(&impl, &fn);
    g_drill = 0;
    g_fallback_quiet = 0;
    if (rc != 0 || impl != IMPL_C || fn != sha256_block_c) {
        return -1;
    }
#else
    return 0;
#endif
    return 0;
}

static void usage(void)
{
    fprintf(stderr, "usage: streamstat [-s STATFILE] [-o OUTFILE] [-p PROGFILE]\n");
    fprintf(stderr, "       streamstat --selftest [c|arm|neon]\n");
}

/* Rewrite PROGFILE as bytes=N. A failed write must not fail the copy.
 * The temp file is in the same directory and replaces PROGFILE by rename. */
static void write_progress(const char *path, uint64_t n)
{
    char tmp[512];
    char body[64];
    int fd;
    int len;
    size_t plen;

    if (path == NULL || path[0] == 0) {
        return;
    }
    plen = strlen(path);
    if (plen + 5 >= sizeof tmp) {
        return;
    }
    memcpy(tmp, path, plen);
    memcpy(tmp + plen, ".tmp", 5);
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        return;
    }
    len = snprintf(body, sizeof body, "bytes=%llu\n", (unsigned long long)n);
    if (len < 0 || len >= (int)sizeof body || write(fd, body, (size_t)len) != len) {
        close(fd);
        unlink(tmp);
        return;
    }
    if (close(fd) != 0) {
        unlink(tmp);
        return;
    }
    // # mutation-anchor: streamstat-progress-rename
    if (rename(tmp, path) != 0) {
        unlink(tmp);
    }
    // # mutation-anchor: streamstat-progress-rename-end
}

static int progress_due(struct timespec *last, int *have_last)
{
    struct timespec now;

    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0;
    }
    if (!*have_last) {
        *last = now;
        *have_last = 1;
        return 1;
    }
    if ((now.tv_sec - last->tv_sec) > 1
        || ((now.tv_sec - last->tv_sec) == 1 && now.tv_nsec >= last->tv_nsec)) {
        *last = now;
        return 1;
    }
    return 0;
}

static int want_name(const char *which, const char *name)
{
    if (which == NULL) {
#ifndef PF_SHA256_ARMV7
        if (strcmp(name, "c") != 0) {
            return 0;
        }
#endif
        return 1;
    }
    return strcmp(which, name) == 0;
}

static int run_selftest(const char *which)
{
    int rc = 0;
#ifdef PF_SHA256_ARMV7
    int fallback_bad = 0;
    int arm_dispatch_bad = 0;
    int neon_dispatch_bad = 0;
    int did_arm = 0;
    int did_neon = 0;
    int neon_skipped = 0;
#endif

    if (which != NULL && strcmp(which, "c") != 0 && strcmp(which, "arm") != 0
        && strcmp(which, "neon") != 0) {
        usage();
        return 2;
    }
    if (drill_fallback() != 0) {
#ifdef PF_SHA256_ARMV7
        fallback_bad = 1;
#endif
        rc = 1;
    }
#ifdef PF_SHA256_ARMV7
    {
        int impl = IMPL_C;
        sha256_block_fn fn = sha256_block_c;
        if (pf_sha256_select(&impl, &fn) != 0) {
            printf("impl=c FAIL self-check\n");
            return 1;
        }
        if (impl == IMPL_NEON && fn != sha256_block_data_order_neon) {
            neon_dispatch_bad = 1;
            rc = 1;
        }
        if (impl == IMPL_ARM && fn != sha256_block_data_order) {
            arm_dispatch_bad = 1;
            rc = 1;
        }
        if (impl == IMPL_C && fn != sha256_block_c) {
            printf("impl=c FAIL dispatch\n");
            rc = 1;
        }
    }
#endif
    if (want_name(which, "c")) {
        if (kat_short("c", sha256_block_c) != 0) {
            rc = 1;
        }
    }
#ifdef PF_SHA256_ARMV7
    if (want_name(which, "arm")) {
        did_arm = 1;
        if (fallback_bad) {
            printf("impl=arm FAIL selfcheck-fallback\n");
        } else if (arm_dispatch_bad) {
            printf("impl=arm FAIL dispatch\n");
        } else if (kat_short("arm", sha256_block_data_order) != 0) {
            rc = 1;
        }
    }
    if (want_name(which, "neon")) {
        did_neon = 1;
        if ((getauxval(AT_HWCAP) & HWCAP_NEON) == 0) {
            neon_skipped = 1;
        } else if (neon_dispatch_bad) {
            printf("impl=neon FAIL dispatch\n");
        } else if (kat_short("neon", sha256_block_data_order_neon) != 0) {
            rc = 1;
        }
    }
    if (which == NULL && (!did_arm || !did_neon)) {
        rc = 1;
    }
#else
    if (which != NULL && strcmp(which, "arm") == 0) {
        printf("impl=arm FAIL not in this build\n");
        rc = 1;
    }
    if (which != NULL && strcmp(which, "neon") == 0) {
        printf("impl=neon FAIL not in this build\n");
        rc = 1;
    }
#endif
    if (rc != 0) {
        return 1;
    }
    if (want_name(which, "c") && kat_large("c", sha256_block_c) != 0) {
        return 1;
    }
#ifdef PF_SHA256_ARMV7
    if (want_name(which, "arm") && !fallback_bad && !arm_dispatch_bad
        && kat_large("arm", sha256_block_data_order) != 0) {
        return 1;
    }
    if (want_name(which, "neon") && !neon_skipped && !neon_dispatch_bad
        && kat_large("neon", sha256_block_data_order_neon) != 0) {
        return 1;
    }
#endif
    if (want_name(which, "c")) {
        printf("impl=c ok\n");
    }
#ifdef PF_SHA256_ARMV7
    if (want_name(which, "arm")) {
        printf("impl=arm ok\n");
    }
    if (want_name(which, "neon")) {
        if (neon_skipped) {
            printf("impl=neon skipped (no HWCAP_NEON)\n");
        } else {
            printf("impl=neon ok\n");
        }
    }
#endif
    return 0;
}

int main(int argc, char **argv)
{
    const char *stat_path = NULL;
    const char *out_path = NULL;
    const char *prog_path = NULL;
    struct timespec prog_last;
    int prog_have = 0;

    memset(&prog_last, 0, sizeof prog_last);
    FILE *out = stdout;
    FILE *stf;
    Sha256 sha;
    sha256_block_fn block = sha256_block_c;
    int impl = IMPL_C;
    unsigned char dig[32];
    unsigned char buf[1 << 16];
    uint64_t bytes = 0;
    uint64_t nonzero = 0;
    char hex[65];
    int i;
    int close_out = 0;

    if (argc >= 2 && strcmp(argv[1], "--selftest") == 0) {
        if (argc > 3) {
            usage();
            return 2;
        }
        return run_selftest(argc == 3 ? argv[2] : NULL);
    }
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            stat_path = argv[++i];
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            prog_path = argv[++i];
            if (prog_path[0] == 0) {
                usage();
                return 2;
            }
        } else {
            usage();
            return 2;
        }
    }
    if (pf_sha256_select(&impl, &block) != 0) {
        return 1;
    }
    if (out_path != NULL) {
        out = fopen(out_path, "wb");
        if (out == NULL) {
            fprintf(stderr, "open out: %s\n", strerror(errno));
            return 1;
        }
        close_out = 1;
    }
    sha256_init(&sha, block);
    for (;;) {
        ssize_t nread;
        size_t n;
        size_t w;
        int crc;
        /* read(2) returns as soon as a pipe has any bytes. fread waits
         * until the whole buffer is full, so a slow pipe would not publish
         * progress until 64 KiB had arrived. */
        do {
            nread = read(STDIN_FILENO, buf, sizeof buf);
        } while (nread < 0 && errno == EINTR);
        if (nread < 0) {
            fprintf(stderr, "read error\n");
            if (close_out) {
                fclose(out);
            }
            return 1;
        }
        if (nread == 0) {
            break;
        }
        n = (size_t)nread;
        crc = consume(&sha, buf, n, &bytes, &nonzero);
        if (crc != 0) {
            fprintf(stderr, "%s\n", crc == -2 ? "count overflow" : "length overflow");
            if (close_out) {
                fclose(out);
            }
            return 1;
        }
        w = fwrite(buf, 1, n, out);
        if (w != n) {
            fprintf(stderr, "write error\n");
            if (close_out) {
                fclose(out);
            }
            return 1;
        }
        if (prog_path != NULL && progress_due(&prog_last, &prog_have)) {
            write_progress(prog_path, bytes);
        }
    }
    if (prog_path != NULL) {
        write_progress(prog_path, bytes);
    }
    if (fflush(out) != 0) {
        fprintf(stderr, "flush error\n");
        if (close_out) {
            fclose(out);
        }
        return 1;
    }
    if (close_out) {
        fclose(out);
    }
    sha256_final(&sha, dig);
    digest_hex(dig, hex);
    if (stat_path == NULL) {
        stf = stderr;
    } else {
        stf = fopen(stat_path, "w");
        if (stf == NULL) {
            fprintf(stderr, "open stat: %s\n", strerror(errno));
            return 1;
        }
    }
    fprintf(stf, "bytes=%llu\nnonzero=%llu\nsha256=%s\nimpl=%s\n",
        (unsigned long long)bytes, (unsigned long long)nonzero, hex, impl_name(impl));
    if (stat_path != NULL) {
        fclose(stf);
    }
    return 0;
}
