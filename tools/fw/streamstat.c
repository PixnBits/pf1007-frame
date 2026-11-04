/* Stream stdin to stdout while hashing and counting non-zero bytes.
 * First-party SHA-256 (FIPS 180-4). No third-party crypto.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

typedef struct {
    uint64_t bitlen;
    uint32_t state[8];
    unsigned char buf[64];
    size_t n;
} Sha256;

static uint32_t rotr32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

static void sha256_init(Sha256 *s)
{
    s->bitlen = 0;
    s->n = 0;
    s->state[0] = 0x6a09e667u;
    s->state[1] = 0xbb67ae85u;
    s->state[2] = 0x3c6ef372u;
    s->state[3] = 0xa54ff53au;
    s->state[4] = 0x510e527fu;
    s->state[5] = 0x9b05688cu;
    s->state[6] = 0x1f83d9abu;
    s->state[7] = 0x5be0cd19u;
}

static void sha256_block(Sha256 *s, const unsigned char *p)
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
    a = s->state[0];
    b = s->state[1];
    c = s->state[2];
    d = s->state[3];
    e = s->state[4];
    f = s->state[5];
    g = s->state[6];
    h = s->state[7];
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
    s->state[0] += a;
    s->state[1] += b;
    s->state[2] += c;
    s->state[3] += d;
    s->state[4] += e;
    s->state[5] += f;
    s->state[6] += g;
    s->state[7] += h;
}

static void sha256_update(Sha256 *s, const unsigned char *p, size_t n)
{
    while (n > 0) {
        size_t room = 64 - s->n;
        size_t take = n < room ? n : room;
        memcpy(s->buf + s->n, p, take);
        s->n += take;
        p += take;
        n -= take;
        if (s->n == 64) {
            sha256_block(s, s->buf);
            s->bitlen += 512;
            s->n = 0;
        }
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
        sha256_block(s, s->buf);
        s->n = 0;
    }
    while (s->n < 56) {
        s->buf[s->n++] = 0;
    }
    for (i = 0; i < 8; i++) {
        s->buf[56 + i] = (unsigned char)(s->bitlen >> (56 - 8 * i));
    }
    sha256_block(s, s->buf);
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

static void usage(void)
{
    fprintf(stderr, "usage: streamstat [-s STATFILE] [-o OUTFILE]\n");
}

int main(int argc, char **argv)
{
    const char *stat_path = NULL;
    const char *out_path = NULL;
    FILE *out = stdout;
    FILE *stf;
    Sha256 sha;
    unsigned char dig[32];
    unsigned char buf[1 << 16];
    uint64_t bytes = 0;
    uint64_t nonzero = 0;
    char hex[65];
    int i;
    int close_out = 0;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            stat_path = argv[++i];
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else {
            usage();
            return 2;
        }
    }
    if (out_path != NULL) {
        out = fopen(out_path, "wb");
        if (out == NULL) {
            fprintf(stderr, "open out: %s\n", strerror(errno));
            return 1;
        }
        close_out = 1;
    }
    sha256_init(&sha);
    for (;;) {
        size_t n = fread(buf, 1, sizeof(buf), stdin);
        size_t w;
        size_t k;
        uint64_t next;
        if (n == 0) {
            if (ferror(stdin)) {
                fprintf(stderr, "read error\n");
                if (close_out) {
                    fclose(out);
                }
                return 1;
            }
            break;
        }
        if (add_u64(bytes, (uint64_t)n, &next) != 0) {
            fprintf(stderr, "length overflow\n");
            if (close_out) {
                fclose(out);
            }
            return 1;
        }
        bytes = next;
        for (k = 0; k < n; k++) {
            if (buf[k] != 0) {
                if (add_u64(nonzero, 1, &nonzero) != 0) {
                    fprintf(stderr, "count overflow\n");
                    if (close_out) {
                        fclose(out);
                    }
                    return 1;
                }
            }
        }
        sha256_update(&sha, buf, n);
        w = fwrite(buf, 1, n, out);
        if (w != n) {
            fprintf(stderr, "write error\n");
            if (close_out) {
                fclose(out);
            }
            return 1;
        }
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
    for (i = 0; i < 32; i++) {
        static const char *hexd = "0123456789abcdef";
        hex[i * 2] = hexd[dig[i] >> 4];
        hex[i * 2 + 1] = hexd[dig[i] & 0xf];
    }
    hex[64] = 0;
    if (stat_path == NULL) {
        stf = stderr;
    } else {
        stf = fopen(stat_path, "w");
        if (stf == NULL) {
            fprintf(stderr, "open stat: %s\n", strerror(errno));
            return 1;
        }
    }
    fprintf(stf, "bytes=%llu\nnonzero=%llu\nsha256=%s\n",
        (unsigned long long)bytes, (unsigned long long)nonzero, hex);
    if (stat_path != NULL) {
        fclose(stf);
    }
    return 0;
}
