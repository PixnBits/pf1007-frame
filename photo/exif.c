#include "exif.h"

#include <stdio.h>
#include <stdlib.h>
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

/* First Exif APP1. *payload is the marker data ("Exif\0\0"...), not the length word.
   0 found, 1 none, -1 truncated or not a JPEG. */
static int find_exif_payload(const uint8_t *jpeg, size_t n,
                             const uint8_t **payload, size_t *payload_n) {
    size_t i;
    if (!jpeg || n < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) return -1;
    i = 2;
    while (i + 4 < n) {
        size_t len;
        const uint8_t *data;
        if (jpeg[i] != 0xFF) return -1;
        while (i < n && jpeg[i] == 0xFF) i++;
        if (i >= n) return -1;
        if (jpeg[i] == 0xD9 || jpeg[i] == 0xDA) break;
        if (i + 2 >= n) return -1;
        len = ((size_t)jpeg[i + 1] << 8) | jpeg[i + 2];
        if (len < 2 || i + 1 + len > n) return -1;
        data = jpeg + i + 3;
        if (jpeg[i] == 0xE1 && len >= 8 && memcmp(data, "Exif\0\0", 6) == 0) {
            if (payload) *payload = data;
            if (payload_n) *payload_n = len - 2;
            return 0;
        }
        i = i + 1 + len;
    }
    return 1;
}

static int tiff_open(const uint8_t *payload, size_t n, const uint8_t **tiff, size_t *tn,
                     int *be, uint32_t *ifd0) {
    const uint8_t *t;
    size_t nleft;
    int endian;
    if (!payload || n < 14 || memcmp(payload, "Exif\0\0", 6) != 0) return 1;
    t = payload + 6;
    nleft = n - 6;
    if (nleft < 8) return -1;
    if (t[0] == 'M' && t[1] == 'M') endian = 1;
    else if (t[0] == 'I' && t[1] == 'I') endian = 0;
    else return -1;
    if (u16(t + 2, endian) != 42) return -1;
    if (tiff) *tiff = t;
    if (tn) *tn = nleft;
    if (be) *be = endian;
    if (ifd0) *ifd0 = u32(t + 4, endian);
    return 0;
}

int pf_exif_read(const uint8_t *jpeg, size_t n, int *orientation, char *datetime, size_t dt_n) {
    const uint8_t *payload = NULL;
    const uint8_t *tiff;
    size_t pn = 0;
    size_t tn = 0;
    int be = 0;
    int orient = 1;
    int found;
    uint32_t ifd0 = 0;
    const uint8_t *ent = NULL;
    if (orientation) *orientation = 1;
    if (datetime && dt_n) datetime[0] = 0;
    found = find_exif_payload(jpeg, n, &payload, &pn);
    if (found != 0) return -1;
    if (tiff_open(payload, pn, &tiff, &tn, &be, &ifd0) != 0) return -1;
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
    if (datetime[4] != ':' && datetime[4] != '-') return -1;
    month = (datetime[5] - '0') * 10 + (datetime[6] - '0');
    if (datetime[7] != ':' && datetime[7] != '-') return -1;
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

static int type_bytes(int type, uint32_t count, uint32_t *nbytes) {
    int sz;
    switch (type) {
    case 1: case 2: case 6: case 7: sz = 1; break;
    case 3: case 8: sz = 2; break;
    case 4: case 9: sz = 4; break;
    case 5: case 10: sz = 8; break;
    default: return -1;
    }
    if (sz > 0 && count > 0xFFFFFFFFu / (uint32_t)sz) return -1;
    *nbytes = (uint32_t)sz * count;
    return 0;
}

static int bump_end(size_t *end, size_t n, uint32_t off, uint32_t len) {
    size_t e;
    if (!in_range(n, off, len)) return -1;
    e = (size_t)off + (size_t)len;
    if (e > *end) *end = e;
    return 0;
}

/* follow_next is 0 for IFD0 so the IFD1 thumbnail is not kept. Sub-IFDs
   follow their own next pointer and that pointer is left unchanged. */
static int walk_ifd(uint8_t *tiff, size_t n, int be, uint32_t ifd, int depth,
                    int follow_next, size_t *keep_end, int px, int py, int patch,
                    uint32_t *seen, int *nseen) {
    uint32_t count, i, next;
    int s;
    if (depth > 8) return -1;
    for (s = 0; s < *nseen; s++) {
        if (seen[s] == ifd) return 0;
    }
    if (*nseen >= 32) return -1;
    seen[(*nseen)++] = ifd;
    if (!in_range(n, ifd, 2)) return -1;
    count = (uint32_t)u16(tiff + ifd, be);
    if (count > 256) return -1;
    if (!in_range(n, ifd, 2u + count * 12u + 4u)) return -1;
    if (bump_end(keep_end, n, ifd, 2u + count * 12u + 4u) != 0) return -1;
    for (i = 0; i < count; i++) {
        uint8_t *e = tiff + ifd + 2u + i * 12u;
        int tag = u16(e, be);
        int type = u16(e + 2, be);
        uint32_t cnt = u32(e + 4, be);
        uint32_t nbytes = 0;
        uint32_t off;
        if (type_bytes(type, cnt, &nbytes) != 0) return -1;
        if (nbytes > 4) {
            off = u32(e + 8, be);
            if (bump_end(keep_end, n, off, nbytes) != 0) return -1;
        }
        if (patch && tag == 0x0112 && type == 3 && cnt == 1)
            put16(e + 8, be, 1);
        if (patch && (tag == 0xA002 || tag == 0xA003) && cnt == 1 &&
            (type == 3 || type == 4)) {
            unsigned v = (tag == 0xA002) ? (unsigned)px : (unsigned)py;
            if (type == 3 && v > 65535u) return -1;
            if (type == 3) put16(e + 8, be, v);
            else put32(e + 8, be, (uint32_t)v);
        }
        if ((tag == 0x8769 || tag == 0x8825 || tag == 0xA005) && type == 4 && cnt == 1) {
            off = u32(e + 8, be);
            if (walk_ifd(tiff, n, be, off, depth + 1, 1, keep_end, px, py, patch,
                         seen, nseen) != 0)
                return -1;
        }
    }
    next = u32(tiff + ifd + 2u + count * 12u, be);
    if (!follow_next) {
        if (patch) put32(tiff + ifd + 2u + count * 12u, be, 0);
        return 0;
    }
    if (next == 0) return 0;
    return walk_ifd(tiff, n, be, next, depth + 1, 1, keep_end, px, py, patch, seen, nseen);
}

int pf_exif_rendition_app1(const uint8_t *payload, size_t n, int px, int py,
                           uint8_t *out, size_t cap, size_t *out_n) {
    const uint8_t *tiff;
    uint8_t *copy;
    size_t tn = 0;
    size_t keep = 8;
    int be = 0;
    int opened;
    uint32_t ifd0 = 0;
    uint32_t seen[32];
    int nseen = 0;
    if (!payload || n < 6 || memcmp(payload, "Exif\0\0", 6) != 0) return 1;
    if (px < 1 || py < 1 || !out) return -1;
    opened = tiff_open(payload, n, &tiff, &tn, &be, &ifd0);
    if (opened == 1) return 1;
    if (opened != 0) return -1;
    copy = (uint8_t *)malloc(tn);
    if (!copy) return -1;
    memcpy(copy, tiff, tn);
    if (walk_ifd(copy, tn, be, ifd0, 0, 0, &keep, px, py, 1, seen, &nseen) != 0 ||
        keep < 8 || keep > tn || 6 + keep > cap) {
        free(copy);
        return -1;
    }
    memcpy(out, "Exif\0\0", 6);
    memcpy(out + 6, copy, keep);
    free(copy);
    if (out_n) *out_n = 6 + keep;
    return 0;
}

static int jpeg_tiff(const uint8_t *jpeg, size_t n, const uint8_t **tiff, size_t *tn,
                     int *be, uint32_t *ifd0) {
    const uint8_t *payload = NULL;
    size_t pn = 0;
    int found = find_exif_payload(jpeg, n, &payload, &pn);
    if (found != 0) return found;
    return tiff_open(payload, pn, tiff, tn, be, ifd0);
}

static int ifd_ok(const uint8_t *tiff, size_t n, uint32_t ifd, int be, uint32_t *count) {
    uint32_t c;
    if (!in_range(n, ifd, 2)) return -1;
    c = (uint32_t)u16(tiff + ifd, be);
    if (c > 256) return -1;
    if (!in_range(n, ifd, 2u + c * 12u + 4u)) return -1;
    if (count) *count = c;
    return 0;
}

static int gps_off(const uint8_t *tiff, size_t tn, int be, uint32_t ifd0, uint32_t *gps) {
    const uint8_t *ent = NULL;
    if (ifd_ok(tiff, tn, ifd0, be, NULL) != 0) return -1;
    if (find_tag(tiff, tn, ifd0, be, 0x8825, &ent) != 0) return 1;
    if (u16(ent + 2, be) != 4 || u32(ent + 4, be) != 1) return -1;
    *gps = u32(ent + 8, be);
    return 0;
}

int pf_exif_gps_blob(const uint8_t *jpeg, size_t n, uint8_t *out, size_t cap, size_t *out_n) {
    const uint8_t *tiff;
    size_t tn = 0;
    size_t used;
    int be = 0;
    int opened;
    int got;
    uint32_t ifd0 = 0;
    uint32_t gps = 0;
    uint32_t count = 0;
    uint32_t i;
    uint32_t dir_len;
    uint32_t spans_off[64];
    uint32_t spans_len[64];
    int ns = 0;
    int a, b;
    opened = jpeg_tiff(jpeg, n, &tiff, &tn, &be, &ifd0);
    if (opened == 1) return 1;
    if (opened != 0) return -1;
    got = gps_off(tiff, tn, be, ifd0, &gps);
    if (got != 0) return got;
    if (ifd_ok(tiff, tn, gps, be, &count) != 0) return -1;
    dir_len = 2u + count * 12u + 4u;
    if (!out || dir_len > cap) return -1;
    memcpy(out, tiff + gps, dir_len);
    used = dir_len;
    for (i = 0; i < count; i++) {
        const uint8_t *e = tiff + gps + 2u + i * 12u;
        int type = u16(e + 2, be);
        uint32_t cnt = u32(e + 4, be);
        uint32_t nbytes = 0;
        uint32_t off;
        if (type_bytes(type, cnt, &nbytes) != 0) return -1;
        if (nbytes <= 4) continue;
        off = u32(e + 8, be);
        if (!in_range(tn, off, nbytes)) return -1;
        if (ns >= 64) return -1;
        spans_off[ns] = off;
        spans_len[ns] = nbytes;
        ns++;
    }
    for (a = 1; a < ns; a++) {
        uint32_t ko = spans_off[a];
        uint32_t kl = spans_len[a];
        b = a;
        while (b > 0 && spans_off[b - 1] > ko) {
            spans_off[b] = spans_off[b - 1];
            spans_len[b] = spans_len[b - 1];
            b--;
        }
        spans_off[b] = ko;
        spans_len[b] = kl;
    }
    for (a = 0; a < ns; a++) {
        if (used + spans_len[a] > cap) return -1;
        memcpy(out + used, tiff + spans_off[a], spans_len[a]);
        used += spans_len[a];
    }
    if (out_n) *out_n = used;
    return 0;
}

int pf_exif_gps_has(const uint8_t *jpeg, size_t n, int tag) {
    const uint8_t *tiff;
    const uint8_t *ent = NULL;
    size_t tn = 0;
    int be = 0;
    int opened;
    int got;
    uint32_t ifd0 = 0;
    uint32_t gps = 0;
    opened = jpeg_tiff(jpeg, n, &tiff, &tn, &be, &ifd0);
    if (opened == 1) return 0;
    if (opened != 0) return -1;
    got = gps_off(tiff, tn, be, ifd0, &gps);
    if (got == 1) return 0;
    if (got != 0) return -1;
    if (ifd_ok(tiff, tn, gps, be, NULL) != 0) return -1;
    if (find_tag(tiff, tn, gps, be, tag, &ent) == 0) return 1;
    return 0;
}

static int read_dim(const uint8_t *e, int be, int *out) {
    int type = u16(e + 2, be);
    uint32_t cnt = u32(e + 4, be);
    if (cnt != 1 || (type != 3 && type != 4)) return -1;
    if (type == 3) *out = u16(e + 8, be);
    else *out = (int)u32(e + 8, be);
    return 0;
}

static int take_dims(const uint8_t *tiff, size_t tn, uint32_t ifd, int be,
                     int *px, int *py, int *sawx, int *sawy) {
    const uint8_t *ent = NULL;
    if (ifd_ok(tiff, tn, ifd, be, NULL) != 0) return -1;
    if (find_tag(tiff, tn, ifd, be, 0xA002, &ent) == 0) {
        if (read_dim(ent, be, px) != 0) return -1;
        *sawx = 1;
    }
    if (find_tag(tiff, tn, ifd, be, 0xA003, &ent) == 0) {
        if (read_dim(ent, be, py) != 0) return -1;
        *sawy = 1;
    }
    return 0;
}

int pf_exif_pixel_size(const uint8_t *jpeg, size_t n, int *px, int *py) {
    const uint8_t *tiff;
    const uint8_t *ent = NULL;
    size_t tn = 0;
    int be = 0;
    int opened;
    int sawx = 0;
    int sawy = 0;
    int x = 0;
    int y = 0;
    uint32_t ifd0 = 0;
    opened = jpeg_tiff(jpeg, n, &tiff, &tn, &be, &ifd0);
    if (opened == 1) return 1;
    if (opened != 0) return -1;
    if (take_dims(tiff, tn, ifd0, be, &x, &y, &sawx, &sawy) != 0) return -1;
    if (find_tag(tiff, tn, ifd0, be, 0x8769, &ent) == 0 &&
        u16(ent + 2, be) == 4 && u32(ent + 4, be) == 1) {
        if (take_dims(tiff, tn, u32(ent + 8, be), be, &x, &y, &sawx, &sawy) != 0)
            return -1;
    }
    if (!sawx || !sawy) return 1;
    if (px) *px = x;
    if (py) *py = y;
    return 0;
}

int pf_exif_app1_size(const uint8_t *jpeg, size_t n, size_t *payload_n) {
    const uint8_t *payload = NULL;
    size_t pn = 0;
    int found = find_exif_payload(jpeg, n, &payload, &pn);
    if (found != 0) return found;
    if (payload_n) *payload_n = pn;
    return 0;
}
