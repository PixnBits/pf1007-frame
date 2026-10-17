#include "pngwrite.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t crc_table[256];
static int crc_ready;

static void crc_init(void) {
    int i, k;
    if (crc_ready) return;
    for (i = 0; i < 256; i++) {
        uint32_t c = (uint32_t)i;
        for (k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_table[i] = c;
    }
    crc_ready = 1;
}

static uint32_t crc32(const uint8_t *d, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    size_t i;
    crc_init();
    for (i = 0; i < n; i++) c = crc_table[(c ^ d[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static uint32_t adler32(const uint8_t *d, size_t n) {
    uint32_t a = 1, b = 0;
    size_t i;
    for (i = 0; i < n; i++) {
        a += d[i];
        if (a >= 65521) a -= 65521;
        b += a;
        if (b >= 65521) b -= 65521;
    }
    return (b << 16) | a;
}

static void be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static int write_chunk(FILE *f, const char type[4], const uint8_t *data, size_t n) {
    uint8_t lenb[4];
    uint8_t crcb[4];
    uint32_t c;
    uint8_t *tmp;
    be32(lenb, (uint32_t)n);
    if (fwrite(lenb, 1, 4, f) != 4) return -1;
    if (fwrite(type, 1, 4, f) != 4) return -1;
    if (n && fwrite(data, 1, n, f) != n) return -1;
    tmp = malloc(4 + n);
    if (!tmp) return -1;
    memcpy(tmp, type, 4);
    if (n) memcpy(tmp + 4, data, n);
    c = crc32(tmp, 4 + n);
    free(tmp);
    be32(crcb, c);
    if (fwrite(crcb, 1, 4, f) != 4) return -1;
    return 0;
}

static uint8_t *zlib_store(const uint8_t *raw, size_t n, size_t *out_n) {
    size_t blocks = (n / 65535) + 1;
    size_t cap = 2 + n + blocks * 5 + 4;
    uint8_t *z = malloc(cap);
    size_t o = 0;
    size_t off = 0;
    uint32_t ad;
    if (!z) return NULL;
    z[o++] = 0x78;
    z[o++] = 0x01;
    while (off < n || n == 0) {
        size_t chunk = n - off;
        int last;
        uint16_t len;
        uint16_t nlen;
        if (chunk > 65535) chunk = 65535;
        last = (off + chunk >= n);
        z[o++] = (uint8_t)(last ? 0x01 : 0x00);
        len = (uint16_t)chunk;
        nlen = (uint16_t)~len;
        z[o++] = (uint8_t)(len & 255);
        z[o++] = (uint8_t)((len >> 8) & 255);
        z[o++] = (uint8_t)(nlen & 255);
        z[o++] = (uint8_t)((nlen >> 8) & 255);
        if (chunk) {
            memcpy(z + o, raw + off, chunk);
            o += chunk;
        }
        off += chunk;
        if (last) break;
    }
    ad = adler32(raw, n);
    be32(z + o, ad);
    o += 4;
    *out_n = o;
    return z;
}

int pf_png_write(const char *path, const uint8_t *rgb, int w, int h) {
    size_t stride = (size_t)w * 3 + 1;
    size_t raw_n = stride * (size_t)h;
    uint8_t *raw;
    uint8_t *z;
    size_t zn = 0;
    uint8_t ihdr[13];
    FILE *f;
    int y;
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (!path || !rgb || w < 1 || h < 1) return -1;
    raw = malloc(raw_n);
    if (!raw) return -1;
    for (y = 0; y < h; y++) {
        raw[(size_t)y * stride] = 0;
        memcpy(raw + (size_t)y * stride + 1, rgb + (size_t)y * (size_t)w * 3, (size_t)w * 3);
    }
    z = zlib_store(raw, raw_n, &zn);
    free(raw);
    if (!z) return -1;
    f = fopen(path, "wb");
    if (!f) { free(z); return -1; }
    memset(ihdr, 0, sizeof ihdr);
    be32(ihdr, (uint32_t)w);
    be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8;
    ihdr[9] = 2;
    if (fwrite(sig, 1, 8, f) != 8 ||
        write_chunk(f, "IHDR", ihdr, 13) != 0 ||
        write_chunk(f, "IDAT", z, zn) != 0 ||
        write_chunk(f, "IEND", NULL, 0) != 0) {
        fclose(f);
        free(z);
        return -1;
    }
    free(z);
    if (fclose(f) != 0) return -1;
    return 0;
}

int pf_png_write_xrgb(const char *path, const uint8_t *px, int w, int h, int stride) {
    uint8_t *rgb;
    int x, y;
    int rc;
    if (!px || w < 1 || h < 1) return -1;
    rgb = malloc((size_t)w * (size_t)h * 3);
    if (!rgb) return -1;
    for (y = 0; y < h; y++) {
        const uint8_t *row = px + (size_t)y * (size_t)stride;
        for (x = 0; x < w; x++) {
            uint32_t p;
            memcpy(&p, row + (size_t)x * 4, 4);
            rgb[((size_t)y * (size_t)w + (size_t)x) * 3 + 0] = (uint8_t)((p >> 16) & 255);
            rgb[((size_t)y * (size_t)w + (size_t)x) * 3 + 1] = (uint8_t)((p >> 8) & 255);
            rgb[((size_t)y * (size_t)w + (size_t)x) * 3 + 2] = (uint8_t)(p & 255);
        }
    }
    rc = pf_png_write(path, rgb, w, h);
    free(rgb);
    return rc;
}
