#include "qr.h"
#include <stdio.h>
#include <string.h>

static const char *k_url =
    "https://github.com/PixnBits/pf1007-frame/issues/new?template=install-failure.yml";

static int g_fail;

static void fail(const char *msg)
{
    fprintf(stderr, "%s\n", msg);
    g_fail = 1;
}

static int finder_ok(const PfQr *q, int x, int y)
{
    return q->mod[y * PF_QR_MAX + x]
        && q->mod[(y + 6) * PF_QR_MAX + x]
        && q->mod[y * PF_QR_MAX + x + 6];
}

static int modbit(const PfQr *q, int x, int y)
{
    return q->mod[y * PF_QR_MAX + x] & 1;
}

/* ECC-M (00) + mask 0 (000), BCH generator 0x537, then XOR 0x5412. */
static unsigned format_bits(void)
{
    unsigned data = 0;
    unsigned rem = data << 10;
    int i;
    for (i = 0; i < 5; i++) {
        if ((rem >> (14 - i)) & 1u) {
            rem ^= 0x537u << (4 - i);
        }
    }
    return ((data << 10) | (rem & 0x3ffu)) ^ 0x5412u;
}

static void format_xy(int i, int size, int *x1, int *y1, int *x2, int *y2)
{
    if (i < 6) {
        *x1 = 8;
        *y1 = i;
    } else if (i == 6) {
        *x1 = 8;
        *y1 = 7;
    } else if (i == 7) {
        *x1 = 8;
        *y1 = 8;
    } else if (i == 8) {
        *x1 = 7;
        *y1 = 8;
    } else {
        *x1 = 14 - i;
        *y1 = 8;
    }
    if (i < 8) {
        *x2 = size - 1 - i;
        *y2 = 8;
    } else {
        *x2 = 8;
        *y2 = size - 15 + i;
    }
}

static unsigned read_format(const PfQr *q, int which)
{
    unsigned bits = 0;
    int i;
    for (i = 0; i < 15; i++) {
        int x1, y1, x2, y2, x, y;
        format_xy(i, q->size, &x1, &y1, &x2, &y2);
        x = which ? x2 : x1;
        y = which ? y2 : y1;
        if (modbit(q, x, y)) {
            bits |= 1u << i;
        }
    }
    return bits;
}

static int is_format(int x, int y, int size)
{
    int i;
    for (i = 0; i < 15; i++) {
        int x1, y1, x2, y2;
        format_xy(i, size, &x1, &y1, &x2, &y2);
        if ((x == x1 && y == y1) || (x == x2 && y == y2)) {
            return 1;
        }
    }
    return 0;
}

static int in_finder(int x, int y, int ox, int oy)
{
    int i = x - ox;
    int j = y - oy;
    return i >= -1 && i <= 7 && j >= -1 && j <= 7;
}

/* Version 5 function modules: finders, the (30,30) alignment, timing,
 * the dark module, and both format copies. */
static int is_func(int x, int y, int size)
{
    if (in_finder(x, y, 0, 0) || in_finder(x, y, size - 7, 0)
        || in_finder(x, y, 0, size - 7)) {
        return 1;
    }
    if (x >= 28 && x <= 32 && y >= 28 && y <= 32) {
        return 1;
    }
    if (x == 6 || y == 6) {
        return 1;
    }
    if (x == 8 && y == size - 8) {
        return 1;
    }
    if (is_format(x, y, size)) {
        return 1;
    }
    return 0;
}

static int pull_bytes(const PfQr *q, unsigned char *out, int nbytes)
{
    int bit = 0;
    int need = nbytes * 8;
    int x = q->size - 1;
    int y = q->size - 1;
    int dir = -1;
    memset(out, 0, (size_t)nbytes);
    while (x > 0 && bit < need) {
        if (x == 6) {
            x--;
        }
        for (;;) {
            int col;
            for (col = 0; col < 2; col++) {
                int xx = x - col;
                int yy = y;
                int v;
                if (xx < 0 || yy < 0 || yy >= q->size) {
                    continue;
                }
                if (is_func(xx, yy, q->size)) {
                    continue;
                }
                v = modbit(q, xx, yy);
                if (((xx + yy) & 1) == 0) {
                    v ^= 1;
                }
                if (v) {
                    out[bit / 8] |= (unsigned char)(1u << (7 - (bit % 8)));
                }
                bit++;
                if (bit >= need) {
                    return 0;
                }
            }
            y += dir;
            if (y < 0 || y >= q->size) {
                y -= dir;
                dir = -dir;
                x -= 2;
                break;
            }
        }
    }
    return -1;
}

static int read_bits(const unsigned char *b, int *bit, int n)
{
    int v = 0;
    int i;
    for (i = 0; i < n; i++) {
        int p = *bit;
        int bitv = (b[p / 8] >> (7 - (p % 8))) & 1;
        v = (v << 1) | bitv;
        (*bit)++;
    }
    return v;
}

static void check_payload(const PfQr *q)
{
    unsigned char raw[160];
    unsigned char msg[96];
    int i;
    int bit = 0;
    int mode;
    int len;
    unsigned char got[96];
    /* v5 ECC-M: 134 codewords, 2 blocks, 24 ecc each, 86 data codewords. */
    if (pull_bytes(q, raw, 134) != 0) {
        fail("short data stream");
        return;
    }
    for (i = 0; i < 43; i++) {
        msg[i] = raw[i * 2];
        msg[43 + i] = raw[i * 2 + 1];
    }
    mode = read_bits(msg, &bit, 4);
    if (mode != 0x4) {
        fail("byte mode missing");
        return;
    }
    len = read_bits(msg, &bit, 8);
    if (len != (int)strlen(k_url)) {
        fail("payload length mismatch");
        return;
    }
    for (i = 0; i < len; i++) {
        got[i] = (unsigned char)read_bits(msg, &bit, 8);
    }
    got[len] = 0;
    if (memcmp(got, k_url, (size_t)len) != 0) {
        fail("payload bytes mismatch");
    }
}

static void check_format(const PfQr *q)
{
    unsigned expect = format_bits();
    unsigned a = read_format(q, 0);
    unsigned b = read_format(q, 1);
    if (q->version != 5 || q->size != 37) {
        fail("install url is not version 5");
        return;
    }
    if (a != expect || b != expect || a != b) {
        fprintf(stderr, "format copies %04x %04x expect %04x\n", a, b, expect);
        g_fail = 1;
    }
    if (is_format(8, 6, q->size)) {
        fail("timing module listed as format");
    }
    if (modbit(q, 8, 6) != 1) {
        fail("timing (8,6) is not dark");
    }
}

int main(void)
{
    PfQr q;
    unsigned char junk[300];
    memset(junk, 0xA5, sizeof(junk));
    if (pf_qr_encode(&q, (const unsigned char *)k_url, strlen(k_url)) != 0) {
        fprintf(stderr, "encode url failed\n");
        return 1;
    }
    if (q.size < 21 || q.size > 57 || (q.size % 4) != 1) {
        fprintf(stderr, "bad size %d\n", q.size);
        return 1;
    }
    if (!finder_ok(&q, 0, 0) || !finder_ok(&q, q.size - 7, 0)
        || !finder_ok(&q, 0, q.size - 7)) {
        fprintf(stderr, "finder missing\n");
        return 1;
    }
    check_format(&q);
    check_payload(&q);
    if (pf_qr_encode(&q, junk, sizeof(junk)) == 0) {
        fprintf(stderr, "oversize accepted\n");
        return 1;
    }
    if (pf_qr_encode(&q, NULL, 4) == 0) {
        fprintf(stderr, "null accepted\n");
        return 1;
    }
    return g_fail ? 1 : 0;
}
