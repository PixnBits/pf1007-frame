/* First-party QR encoder: byte mode, ECC M, versions 1-10.
 * GF(256) Reed-Solomon with polynomial 0x11d. No third-party code.
 */
#include "qr.h"

#include <string.h>

static const int VER_SIZE[] = {
    0, 21, 25, 29, 33, 37, 41, 45, 49, 53, 57
};
/* Total codewords and ECC count for ECC-M, versions 1-10. */
static const int VER_TOTAL[] = {
    0, 26, 44, 70, 100, 134, 172, 196, 242, 292, 346
};
static const int VER_ECC[] = {
    0, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26
};
static const int VER_BLOCKS[] = {
    0, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5
};
static const int ALIGN_POS[][4] = {
    { 0 },
    { 0 },
    { 18, 0 },
    { 22, 0 },
    { 26, 0 },
    { 30, 0 },
    { 34, 0 },
    { 22, 38, 0 },
    { 24, 42, 0 },
    { 26, 46, 0 },
    { 28, 50, 0 },
};

static unsigned char gf_exp[512];
static unsigned char gf_log[256];
static int gf_ready;

static void gf_init(void)
{
    unsigned x = 1;
    int i;
    if (gf_ready) {
        return;
    }
    for (i = 0; i < 255; i++) {
        gf_exp[i] = (unsigned char)x;
        gf_log[x] = (unsigned char)i;
        x <<= 1;
        if (x & 0x100) {
            x ^= 0x11d;
        }
    }
    for (i = 255; i < 512; i++) {
        gf_exp[i] = gf_exp[i - 255];
    }
    gf_log[0] = 0;
    gf_ready = 1;
}

static unsigned char gf_mul(unsigned char a, unsigned char b)
{
    if (a == 0 || b == 0) {
        return 0;
    }
    return gf_exp[gf_log[a] + gf_log[b]];
}

static void rs_make_gen(int n, unsigned char *gen)
{
    int i, j;
    memset(gen, 0, (size_t)n + 1);
    gen[0] = 1;
    for (i = 0; i < n; i++) {
        for (j = i + 1; j > 0; j--) {
            gen[j] ^= gf_mul(gen[j - 1], gf_exp[i]);
        }
    }
}

static void rs_encode(const unsigned char *data, int n, int ecc,
    unsigned char *out)
{
    unsigned char gen[64];
    unsigned char buf[256];
    int i, j;
    rs_make_gen(ecc, gen);
    memset(buf, 0, sizeof(buf));
    memcpy(buf, data, (size_t)n);
    for (i = 0; i < n; i++) {
        unsigned char coef = buf[i];
        if (coef == 0) {
            continue;
        }
        for (j = 0; j < ecc; j++) {
            buf[i + 1 + j] ^= gf_mul(gen[j + 1], coef);
        }
    }
    memcpy(out, buf + n, (size_t)ecc);
}

static int at(const PfQr *q, int x, int y)
{
    return q->mod[y * PF_QR_MAX + x];
}

static void setm(PfQr *q, int x, int y, int v)
{
    if (x < 0 || y < 0 || x >= q->size || y >= q->size) {
        return;
    }
    q->mod[y * PF_QR_MAX + x] = (unsigned char)(v ? 1 : 0);
}

static void setf(PfQr *q, int x, int y, int v)
{
    if (x < 0 || y < 0 || x >= q->size || y >= q->size) {
        return;
    }
    q->mod[y * PF_QR_MAX + x] = (unsigned char)((v ? 1 : 0) | 2);
}

static void finder(PfQr *q, int x, int y)
{
    int i, j;
    for (j = -1; j <= 7; j++) {
        for (i = -1; i <= 7; i++) {
            int xx = x + i;
            int yy = y + j;
            int v = 0;
            if (i >= 0 && i <= 6 && j >= 0 && j <= 6) {
                if (i == 0 || i == 6 || j == 0 || j == 6) {
                    v = 1;
                } else if (i >= 2 && i <= 4 && j >= 2 && j <= 4) {
                    v = 1;
                }
            }
            if (xx >= 0 && yy >= 0 && xx < q->size && yy < q->size) {
                setf(q, xx, yy, v);
            }
        }
    }
}

static void alignment(PfQr *q, int x, int y)
{
    int i, j;
    for (j = -2; j <= 2; j++) {
        for (i = -2; i <= 2; i++) {
            int v = (i == -2 || i == 2 || j == -2 || j == 2 || (i == 0 && j == 0));
            if (at(q, x + i, y + j) & 2) {
                return;
            }
            (void)v;
        }
    }
    for (j = -2; j <= 2; j++) {
        for (i = -2; i <= 2; i++) {
            int v = (i == -2 || i == 2 || j == -2 || j == 2 || (i == 0 && j == 0));
            setf(q, x + i, y + j, v);
        }
    }
}

static void timing_and_format(PfQr *q)
{
    int i;
    for (i = 0; i < q->size; i++) {
        if (!(at(q, i, 6) & 2)) {
            setf(q, i, 6, (i & 1) == 0);
        }
        if (!(at(q, 6, i) & 2)) {
            setf(q, 6, i, (i & 1) == 0);
        }
    }
    setf(q, 8, q->size - 8, 1);
}

/* ECC-M format bits for mask 0: BCH(15,5). */
static const unsigned FORMAT_MASK0_M = 0x5412;

static void place_format(PfQr *q, unsigned bits)
{
    int i;
    for (i = 0; i < 15; i++) {
        int bit = (int)((bits >> (14 - i)) & 1);
        int x1, y1, x2, y2;
        if (i < 6) {
            x1 = i;
            y1 = 8;
        } else if (i < 8) {
            x1 = i + 1;
            y1 = 8;
        } else {
            x1 = 8;
            y1 = 14 - i;
        }
        if (i < 8) {
            x2 = 8;
            y2 = q->size - 1 - i;
        } else {
            x2 = q->size - 15 + i;
            y2 = 8;
        }
        setf(q, x1, y1, bit);
        setf(q, x2, y2, bit);
    }
}

static int mask0(int x, int y)
{
    return ((x + y) & 1) == 0;
}

static void place_data(PfQr *q, const unsigned char *data, int n)
{
    int bit = 0;
    int x = q->size - 1;
    int y = q->size - 1;
    int dir = -1;
    while (x > 0) {
        if (x == 6) {
            x--;
        }
        for (;;) {
            int col;
            for (col = 0; col < 2; col++) {
                int xx = x - col;
                int yy = y;
                if (xx < 0 || yy < 0 || yy >= q->size) {
                    continue;
                }
                if (at(q, xx, yy) & 2) {
                    continue;
                }
                {
                    int v = 0;
                    if (bit / 8 < n) {
                        v = (data[bit / 8] >> (7 - (bit % 8))) & 1;
                    }
                    bit++;
                    if (mask0(xx, yy)) {
                        v ^= 1;
                    }
                    setm(q, xx, yy, v);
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
}

static int capacity_bytes(int ver)
{
    int total = VER_TOTAL[ver];
    int ecc = VER_ECC[ver] * VER_BLOCKS[ver];
    int data = total - ecc;
    /* mode 4 bits + count 8 bits + terminator */
    int bits = data * 8 - 4 - 8 - 4;
    if (bits < 0) {
        return 0;
    }
    return bits / 8;
}

static int choose_version(size_t n)
{
    int v;
    for (v = 1; v <= 10; v++) {
        if (capacity_bytes(v) >= (int)n) {
            return v;
        }
    }
    return 0;
}

static void bitstream_write(unsigned char *buf, int *bit, int val, int nbits)
{
    int i;
    for (i = nbits - 1; i >= 0; i--) {
        int b = (*bit) / 8;
        int o = 7 - ((*bit) % 8);
        if ((val >> i) & 1) {
            buf[b] |= (unsigned char)(1u << o);
        }
        (*bit)++;
    }
}

int pf_qr_encode(PfQr *out, const unsigned char *msg, size_t n)
{
    int ver, data_cw, ecc_cw, blocks, i;
    unsigned char data[346];
    unsigned char ecc[64];
    unsigned char interleaved[346];
    int bit = 0;
    int pad = 0;

    if (out == NULL) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (msg == NULL && n != 0) {
        return -1;
    }
    if (n > 255) {
        return -1;
    }
    gf_init();
    ver = choose_version(n);
    if (ver == 0) {
        return -1;
    }
    out->version = ver;
    out->size = VER_SIZE[ver];
    data_cw = VER_TOTAL[ver] - VER_ECC[ver] * VER_BLOCKS[ver];
    ecc_cw = VER_ECC[ver];
    blocks = VER_BLOCKS[ver];
    memset(data, 0, sizeof(data));
    bitstream_write(data, &bit, 0x4, 4);
    bitstream_write(data, &bit, (int)n, 8);
    for (i = 0; i < (int)n; i++) {
        bitstream_write(data, &bit, msg[i], 8);
    }
    if (bit + 4 <= data_cw * 8) {
        bitstream_write(data, &bit, 0, 4);
    }
    while (bit % 8) {
        bitstream_write(data, &bit, 0, 1);
    }
    while (bit / 8 < data_cw) {
        bitstream_write(data, &bit, (pad++ & 1) ? 0x11 : 0xEC, 8);
    }
    finder(out, 0, 0);
    finder(out, out->size - 7, 0);
    finder(out, 0, out->size - 7);
    {
        int a[4];
        int na = 0;
        int p, r, c;
        for (p = 0; p < 4 && ALIGN_POS[ver][p]; p++) {
            a[na++] = ALIGN_POS[ver][p];
        }
        if (ver >= 2) {
            int pos[8];
            int np = 0;
            pos[np++] = 6;
            for (p = 0; p < na; p++) {
                pos[np++] = a[p];
            }
            for (r = 0; r < np; r++) {
                for (c = 0; c < np; c++) {
                    if ((pos[r] == 6 && pos[c] == 6)
                        || (pos[r] == 6 && pos[c] == out->size - 7)
                        || (pos[r] == out->size - 7 && pos[c] == 6)) {
                        continue;
                    }
                    alignment(out, pos[c], pos[r]);
                }
            }
        }
    }
    timing_and_format(out);
    place_format(out, FORMAT_MASK0_M);
    if (blocks == 1) {
        rs_encode(data, data_cw, ecc_cw, ecc);
        memcpy(interleaved, data, (size_t)data_cw);
        memcpy(interleaved + data_cw, ecc, (size_t)ecc_cw);
        place_data(out, interleaved, data_cw + ecc_cw);
    } else {
        int short_n = data_cw / blocks;
        int extra = data_cw % blocks;
        int b, k, di = 0;
        unsigned char blk_data[16][64];
        unsigned char blk_ecc[16][32];
        int blk_len[16];
        memset(blk_data, 0, sizeof(blk_data));
        memset(blk_ecc, 0, sizeof(blk_ecc));
        for (b = 0; b < blocks; b++) {
            blk_len[b] = short_n + (b >= blocks - extra ? 1 : 0);
            memcpy(blk_data[b], data + di, (size_t)blk_len[b]);
            di += blk_len[b];
            rs_encode(blk_data[b], blk_len[b], ecc_cw, blk_ecc[b]);
        }
        k = 0;
        for (i = 0; i < short_n + 1; i++) {
            for (b = 0; b < blocks; b++) {
                if (i < blk_len[b]) {
                    interleaved[k++] = blk_data[b][i];
                }
            }
        }
        for (i = 0; i < ecc_cw; i++) {
            for (b = 0; b < blocks; b++) {
                interleaved[k++] = blk_ecc[b][i];
            }
        }
        place_data(out, interleaved, k);
    }
    for (i = 0; i < out->size * PF_QR_MAX; i++) {
        out->mod[i] &= 1;
    }
    return 0;
}
