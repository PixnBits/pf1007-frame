#include "exif.h"

#include <stdio.h>
#include <string.h>

static int u16(const uint8_t *p, int be) {
    if (be) return (p[0] << 8) | p[1];
    return p[0] | (p[1] << 8);
}

static uint32_t u32(const uint8_t *p, int be) {
    if (be) return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int in_range(size_t n, uint32_t off, uint32_t len) {
    if (off > n) return 0;
    if (len > n - off) return 0;
    return 1;
}

static int read_short_value(const uint8_t *entry, int be) {
    /* Type SHORT, count 1: value is stored in the 4-byte field. */
    return u16(entry + 8, be);
}

static int find_tag(const uint8_t *tiff, size_t n, uint32_t ifd_off, int be, int tag,
                    const uint8_t **entry_out) {
    uint32_t count;
    uint32_t i;
    if (!in_range(n, ifd_off, 2)) return -1;
    count = (uint32_t)u16(tiff + ifd_off, be);
    if (count > 256) return -1;
    if (!in_range(n, ifd_off + 2, count * 12)) return -1;
    for (i = 0; i < count; i++) {
        const uint8_t *e = tiff + ifd_off + 2 + i * 12;
        if (u16(e, be) == tag) {
            if (entry_out) *entry_out = e;
            return 0;
        }
    }
    return -1;
}

int pf_exif_read(const uint8_t *jpeg, size_t n, int *orientation, char *datetime, size_t dt_n) {
    size_t i;
    int orient = 1;
    if (orientation) *orientation = 1;
    if (datetime && dt_n) datetime[0] = 0;
    if (!jpeg || n < 4) return -1;
    if (jpeg[0] != 0xFF || jpeg[1] != 0xD8) return -1;
    i = 2;
    while (i + 4 < n) {
        size_t len;
        const uint8_t *payload;
        if (jpeg[i] != 0xFF) return -1;
        while (i < n && jpeg[i] == 0xFF) i++;
        if (i >= n) return -1;
        if (jpeg[i] == 0xD9 || jpeg[i] == 0xDA) break;
        if (i + 2 >= n) return -1;
        len = ((size_t)jpeg[i + 1] << 8) | jpeg[i + 2];
        if (len < 2 || i + 1 + len > n) return -1;
        payload = jpeg + i + 3;
        if (jpeg[i] == 0xE1 && len >= 8 && memcmp(payload, "Exif\0\0", 6) == 0) {
            const uint8_t *tiff = payload + 6;
            size_t tn = len - 2 - 6;
            int be;
            uint32_t ifd0;
            const uint8_t *ent = NULL;
            if (tn < 8) return -1;
            if (tiff[0] == 'M' && tiff[1] == 'M') be = 1;
            else if (tiff[0] == 'I' && tiff[1] == 'I') be = 0;
            else return -1;
            if (u16(tiff + 2, be) != 42) return -1;
            ifd0 = u32(tiff + 4, be);
            if (find_tag(tiff, tn, ifd0, be, 0x0112, &ent) == 0 && u16(ent + 2, be) == 3)
                orient = read_short_value(ent, be);
            if (orient < 1 || orient > 8) orient = 1;
            if (orientation) *orientation = orient;
            if (find_tag(tiff, tn, ifd0, be, 0x8769, &ent) == 0) {
                uint32_t exif_off = u32(ent + 8, be);
                if (find_tag(tiff, tn, exif_off, be, 0x9003, &ent) == 0 && u16(ent + 2, be) == 2) {
                    uint32_t count = u32(ent + 4, be);
                    uint32_t off = u32(ent + 8, be);
                    if (count >= 19 && count < 64 && in_range(tn, off, count) && datetime && dt_n) {
                        size_t copy = count;
                        if (copy >= dt_n) copy = dt_n - 1;
                        memcpy(datetime, tiff + off, copy);
                        datetime[copy] = 0;
                        /* Drop the trailing NUL that EXIF counts. */
                        {
                            size_t L = strlen(datetime);
                            (void)L;
                        }
                    }
                }
            }
            return 0;
        }
        i = i + 1 + len;
    }
    return -1;
}

int pf_exif_month_year(const char *datetime, char *out, size_t n) {
    static const char *mon[] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    int year = 0, month = 0, day = 0;
    int k;
    if (!datetime || !out || n < 8) return -1;
    /* YYYY:MM:DD ... */
    if (strlen(datetime) < 10) return -1;
    for (k = 0; k < 4; k++) {
        if (datetime[k] < '0' || datetime[k] > '9') return -1;
        year = year * 10 + (datetime[k] - '0');
    }
    if (datetime[4] != ':') return -1;
    month = (datetime[5] - '0') * 10 + (datetime[6] - '0');
    if (datetime[7] != ':') return -1;
    day = (datetime[8] - '0') * 10 + (datetime[9] - '0');
    (void)day;
    if (month < 1 || month > 12 || year < 1) return -1;
    if (snprintf(out, n, "%s %d", mon[month - 1], year) < 0) return -1;
    return 0;
}

static void put16(uint8_t *p, int be, unsigned v) {
    if (be) {
        p[0] = (uint8_t)(v >> 8);
        p[1] = (uint8_t)v;
    } else {
        p[0] = (uint8_t)v;
        p[1] = (uint8_t)(v >> 8);
    }
}

static void put32(uint8_t *p, int be, uint32_t v) {
    if (be) {
        p[0] = (uint8_t)(v >> 24);
        p[1] = (uint8_t)(v >> 16);
        p[2] = (uint8_t)(v >> 8);
        p[3] = (uint8_t)v;
    } else {
        p[0] = (uint8_t)v;
        p[1] = (uint8_t)(v >> 8);
        p[2] = (uint8_t)(v >> 16);
        p[3] = (uint8_t)(v >> 24);
    }
}

int pf_exif_app1(int orientation, const char *datetime, uint8_t *out, size_t cap, size_t *out_n) {
    /* Little-endian TIFF. IFD0 at offset 8: Orientation + ExifIFD pointer.
       Exif IFD follows, then the ASCII date. */
    char dt[20];
    uint8_t body[128];
    size_t dt_len;
    uint32_t exif_ifd;
    uint32_t str_off;
    size_t tiff_n;
    size_t seg;
    int i;
    if (!out || !datetime) return -1;
    if (orientation < 1 || orientation > 8) orientation = 1;
    memset(dt, 0, sizeof dt);
    snprintf(dt, sizeof dt, "%.19s", datetime);
    dt_len = 20; /* EXIF DateTime is 20 bytes including NUL */
    memset(body, 0, sizeof body);
    /* TIFF header */
    body[0] = 'I';
    body[1] = 'I';
    put16(body + 2, 0, 42);
    put32(body + 4, 0, 8);
    /* IFD0: 2 entries */
    put16(body + 8, 0, 2);
    /* Orientation */
    put16(body + 10, 0, 0x0112);
    put16(body + 12, 0, 3);
    put32(body + 14, 0, 1);
    put16(body + 18, 0, (unsigned)orientation);
    /* ExifIFD pointer. IFD0 is 2 + 2*12 + 4 = 30 bytes, so Exif IFD at 8+30=38. */
    exif_ifd = 38;
    put16(body + 22, 0, 0x8769);
    put16(body + 24, 0, 4);
    put32(body + 26, 0, 1);
    put32(body + 30, 0, exif_ifd);
    put32(body + 34, 0, 0); /* next IFD */
    /* Exif IFD: 1 entry */
    put16(body + exif_ifd, 0, 1);
    put16(body + exif_ifd + 2, 0, 0x9003);
    put16(body + exif_ifd + 4, 0, 2);
    put32(body + exif_ifd + 6, 0, 20);
    str_off = exif_ifd + 2 + 12 + 4; /* 56 */
    put32(body + exif_ifd + 10, 0, str_off);
    put32(body + exif_ifd + 14, 0, 0);
    if (str_off + dt_len > sizeof body) return -1;
    memcpy(body + str_off, dt, dt_len);
    tiff_n = str_off + dt_len;
    /* APP1: FF E1, length, "Exif\0\0", TIFF */
    seg = 2 + 2 + 6 + tiff_n;
    if (seg > cap) return -1;
    out[0] = 0xFF;
    out[1] = 0xE1;
    out[2] = (uint8_t)(((6 + tiff_n + 2) >> 8) & 255);
    out[3] = (uint8_t)((6 + tiff_n + 2) & 255);
    memcpy(out + 4, "Exif\0\0", 6);
    memcpy(out + 10, body, tiff_n);
    if (out_n) *out_n = 10 + tiff_n;
    (void)i;
    return 0;
}
