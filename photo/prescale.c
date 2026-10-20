#define _POSIX_C_SOURCE 200809L
#include "prescale.h"

#include "decoder.h"
#include "exif.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

int pf_contain_fit(int src_w, int src_h, int box_w, int box_h, int *fit_w, int *fit_h) {
    int fw, fh;
    if (src_w < 1 || src_h < 1 || box_w < 1 || box_h < 1) return -1;
    if (src_w <= box_w && src_h <= box_h) {
        fw = src_w;
        fh = src_h;
    } else if ((long)src_w * box_h <= (long)src_h * box_w) {
        fh = box_h;
        fw = (int)(((long)src_w * box_h) / src_h);
    } else {
        fw = box_w;
        fh = (int)(((long)src_h * box_w) / src_w);
    }
    if (fw < 1) fw = 1;
    if (fh < 1) fh = 1;
    if (fit_w) *fit_w = fw;
    if (fit_h) *fit_h = fh;
    return 0;
}

int pf_letterbox_place(int box_w, int box_h, int src_w, int src_h,
                       int *x, int *y, int *fit_w, int *fit_h) {
    int fw = 0, fh = 0;
    if (pf_contain_fit(src_w, src_h, box_w, box_h, &fw, &fh) != 0) return -1;
    if (x) *x = (box_w - fw) / 2;
    if (y) *y = (box_h - fh) / 2;
    if (fit_w) *fit_w = fw;
    if (fit_h) *fit_h = fh;
    return 0;
}

static int dct_dim(int n, int m) { return (n * m + 7) / 8; }

int pf_prescale_dct_m(int raw_w, int raw_h, int orient, int box_w, int box_h,
                      int *fit_w, int *fit_h) {
    int ow, oh, fw, fh, m;
    if (raw_w < 1 || raw_h < 1) return 8;
    if (orient >= 5 && orient <= 8) {
        ow = raw_h;
        oh = raw_w;
    } else {
        ow = raw_w;
        oh = raw_h;
    }
    if (pf_contain_fit(ow, oh, box_w, box_h, &fw, &fh) != 0) return 8;
    if (fit_w) *fit_w = fw;
    if (fit_h) *fit_h = fh;
    for (m = 1; m <= 8; m++) {
        int dw = dct_dim(raw_w, m);
        int dh = dct_dim(raw_h, m);
        int aw = dw;
        int ah = dh;
        if (orient >= 5 && orient <= 8) {
            aw = dh;
            ah = dw;
        }
        if (aw >= fw && ah >= fh) return m;
    }
    return 8;
}

static void orient_rgb(const uint8_t *src, int w, int h, int orient,
                       uint8_t **dst, int *ow, int *oh) {
    int dw = w, dh = h, x, y;
    uint8_t *out;
    if (orient >= 5 && orient <= 8) {
        dw = h;
        dh = w;
    }
    out = (uint8_t *)malloc((size_t)dw * (size_t)dh * 3);
    if (!out) {
        *dst = NULL;
        return;
    }
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            int dx = x, dy = y;
            switch (orient) {
            case 2: dx = w - 1 - x; dy = y; break;
            case 3: dx = w - 1 - x; dy = h - 1 - y; break;
            case 4: dx = x; dy = h - 1 - y; break;
            case 5: dx = y; dy = x; break;
            case 6: dx = h - 1 - y; dy = x; break;
            case 7: dx = h - 1 - y; dy = w - 1 - x; break;
            case 8: dx = y; dy = w - 1 - x; break;
            default: dx = x; dy = y; break;
            }
            memcpy(out + ((size_t)dy * (size_t)dw + (size_t)dx) * 3,
                   src + ((size_t)y * (size_t)w + (size_t)x) * 3, 3);
        }
    }
    *dst = out;
    *ow = dw;
    *oh = dh;
}

static void box_rgb(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh) {
    int y, x;
    if (sw == dw && sh == dh) {
        memcpy(dst, src, (size_t)sw * (size_t)sh * 3);
        return;
    }
    for (y = 0; y < dh; y++) {
        int y0 = (int)(((long)y * sh) / dh);
        int y1 = (int)(((long)(y + 1) * sh) / dh);
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > sh) y1 = sh;
        for (x = 0; x < dw; x++) {
            int x0 = (int)(((long)x * sw) / dw);
            int x1 = (int)(((long)(x + 1) * sw) / dw);
            long r = 0, g = 0, b = 0, n = 0;
            int yy, xx;
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > sw) x1 = sw;
            for (yy = y0; yy < y1; yy++) {
                const uint8_t *row = src + ((size_t)yy * (size_t)sw + (size_t)x0) * 3;
                for (xx = x0; xx < x1; xx++) {
                    r += row[0];
                    g += row[1];
                    b += row[2];
                    n++;
                    row += 3;
                }
            }
            if (n < 1) n = 1;
            dst[((size_t)y * (size_t)dw + (size_t)x) * 3 + 0] = (uint8_t)((r + n / 2) / n);
            dst[((size_t)y * (size_t)dw + (size_t)x) * 3 + 1] = (uint8_t)((g + n / 2) / n);
            dst[((size_t)y * (size_t)dw + (size_t)x) * 3 + 2] = (uint8_t)((b + n / 2) / n);
        }
    }
}

static void json_escape(const char *in, char *out, size_t n) {
    size_t i = 0;
    if (!in) in = "";
    for (; *in && i + 2 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '"' || c == '\\' || c < 32) continue;
        out[i++] = (char)c;
    }
    out[i] = 0;
}

static int write_error_json(const char *path, const char *file) {
    FILE *f;
    char esc[256];
    json_escape(file, esc, sizeof esc);
    f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "{\"file\":\"%s\",\"error\":\"jpeg\"}\n", esc);
    if (fclose(f) != 0) return -1;
    return 0;
}

static int rename_over(const char *tmp, const char *dst) {
    if (rename(tmp, dst) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static int write_error_atomic(const char *path, const char *file) {
    char tmp[560];
    int n = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (n < 0 || (size_t)n >= sizeof tmp) return -1;
    if (write_error_json(tmp, file) != 0) {
        unlink(tmp);
        return -1;
    }
    return rename_over(tmp, path);
}

static int write_json(const char *path, const char *file, const char *dt, int orient,
                      const char *album, int lw, int lh, int lm, int pw, int ph, int pm) {
    FILE *f;
    char ef[256], ed[64], ea[128];
    json_escape(file, ef, sizeof ef);
    json_escape(dt, ed, sizeof ed);
    json_escape(album, ea, sizeof ea);
    f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f,
            "{\"file\":\"%s\",\"datetime_original\":\"%s\",\"orientation\":%d,"
            "\"album\":\"%s\","
            "\"landscape\":{\"w\":%d,\"h\":%d,\"dct_num\":%d,\"dct_den\":8},"
            "\"portrait\":{\"w\":%d,\"h\":%d,\"dct_num\":%d,\"dct_den\":8}}\n",
            ef, ed, orient, ea, lw, lh, lm, pw, ph, pm);
    if (fclose(f) != 0) return -1;
    return 0;
}

static int g_jpeg_quality = 90;
static int g_keep_exif;

int pf_prescale_jpeg_quality(void) { return g_jpeg_quality; }

void pf_prescale_set_quality(int quality) {
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    g_jpeg_quality = quality;
}

void pf_prescale_set_keep_exif(int on) { g_keep_exif = on ? 1 : 0; }

static int one_rendition(const char *src, int orient, int box_w, int box_h,
                         const char *out_path, int *fw, int *fh, int *used_m,
                         const uint8_t *app1, size_t app1_n) {
    int m, raw_w = 0, raw_h = 0, dw = 0, dh = 0, ow = 0, oh = 0, aw, ah;
    uint8_t *rgb = NULL;
    uint8_t *turned = NULL;
    uint8_t *fit = NULL;
    int attempt;
    if (pf_jpeg_size(src, &raw_w, &raw_h) != 0) return -1;
    m = pf_prescale_dct_m(raw_w, raw_h, orient, box_w, box_h, fw, fh);
    for (attempt = 0; attempt < 8; attempt++) {
        free(rgb);
        free(turned);
        free(fit);
        rgb = turned = fit = NULL;
        if (pf_jpeg_decode_rgb(src, m, &rgb, &dw, &dh) != 0) return -1;
        orient_rgb(rgb, dw, dh, orient, &turned, &ow, &oh);
        if (!turned) { free(rgb); return -1; }
        aw = ow;
        ah = oh;
        if (aw < *fw || ah < *fh) {
            if (m < 8) { m++; continue; }
        }
        fit = (uint8_t *)malloc((size_t)(*fw) * (size_t)(*fh) * 3);
        if (!fit) { free(rgb); free(turned); return -1; }
        box_rgb(turned, ow, oh, fit, *fw, *fh);
        {
            uint8_t *marked = NULL;
            size_t marked_n = 0;
            if (app1 && app1_n) {
                int er;
                marked = (uint8_t *)malloc(app1_n);
                if (!marked) {
                    free(rgb);
                    free(turned);
                    free(fit);
                    return -1;
                }
                er = pf_exif_rendition_app1(app1, app1_n, *fw, *fh, marked, app1_n, &marked_n);
                if (er < 0) {
                    free(marked);
                    free(rgb);
                    free(turned);
                    free(fit);
                    return -1;
                }
                if (er > 0) {
                    free(marked);
                    marked = NULL;
                    marked_n = 0;
                }
            }
            if (pf_jpeg_encode_rgb_app1(out_path, fit, *fw, *fh, pf_prescale_jpeg_quality(),
                                        marked, marked_n) != 0) {
                free(marked);
                free(rgb);
                free(turned);
                free(fit);
                return -1;
            }
            free(marked);
        }
        free(rgb);
        free(turned);
        free(fit);
        if (used_m) *used_m = m;
        return 0;
    }
    free(rgb);
    free(turned);
    free(fit);
    return -1;
}

static void unlink_pair(const char *land, const char *port, const char *ltmp, const char *ptmp,
                        const char *jtmp) {
    unlink(ltmp);
    unlink(ptmp);
    if (jtmp) unlink(jtmp);
    unlink(land);
    unlink(port);
}

int pf_prescale_file(const char *src, const char *out_dir, const char *stem, const char *album) {
    char land[540], port[540], js[540], base[256];
    char ltmp[560], ptmp[560], jtmp[560];
    uint8_t *file = NULL;
    uint8_t *app1 = NULL;
    size_t app1_n = 0;
    size_t n = 0;
    int orient = 1;
    char dt[64];
    int lw = 0, lh = 0, pw = 0, ph = 0, lm = 8, pm = 8;
    FILE *f;
    const char *slash;
    if (!src || !out_dir || !stem) return -1;
    snprintf(land, sizeof land, "%s/%s.land.jpg", out_dir, stem);
    snprintf(port, sizeof port, "%s/%s.port.jpg", out_dir, stem);
    snprintf(js, sizeof js, "%s/%s.json", out_dir, stem);
    snprintf(ltmp, sizeof ltmp, "%s.tmp", land);
    snprintf(ptmp, sizeof ptmp, "%s.tmp", port);
    snprintf(jtmp, sizeof jtmp, "%s.tmp", js);
    mkdir(out_dir, 0755);
    slash = strrchr(src, '/');
    snprintf(base, sizeof base, "%s", slash ? slash + 1 : src);
    dt[0] = 0;
    f = fopen(src, "rb");
    if (!f) {
        write_error_atomic(js, base);
        return -1;
    }
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        if (sz > 0 && sz < 64L * 1024L * 1024L) {
            file = (uint8_t *)malloc((size_t)sz);
            if (file && fseek(f, 0, SEEK_SET) == 0) n = fread(file, 1, (size_t)sz, f);
        }
    }
    fclose(f);
    if (!file || n < 4 || file[0] != 0xFF || file[1] != 0xD8) {
        free(file);
        write_error_atomic(js, base);
        return -1;
    }
    pf_exif_read(file, n, &orient, dt, sizeof dt);
    if (g_keep_exif) {
        int rc = pf_jpeg_copy_exif(file, n, &app1, &app1_n);
        if (rc < 0) {
            free(file);
            write_error_atomic(js, base);
            return -1;
        }
    }
    free(file);
    if (orient < 1 || orient > 8) orient = 1;
    if (one_rendition(src, orient, 1280, 800, ltmp, &lw, &lh, &lm, app1, app1_n) != 0 ||
        rename_over(ltmp, land) != 0 ||
        one_rendition(src, orient, 800, 1280, ptmp, &pw, &ph, &pm, app1, app1_n) != 0 ||
        rename_over(ptmp, port) != 0) {
        free(app1);
        unlink_pair(land, port, ltmp, ptmp, NULL);
        write_error_atomic(js, base);
        return -1;
    }
    free(app1);
    if (write_json(jtmp, base, dt, orient, album ? album : "", lw, lh, lm, pw, ph, pm) != 0 ||
        rename_over(jtmp, js) != 0) {
        unlink_pair(land, port, ltmp, ptmp, jtmp);
        write_error_atomic(js, base);
        return -1;
    }
    return 0;
}

int pf_prescale_mark_failed(const char *out_dir, const char *stem, const char *file) {
    char js[540];
    struct stat st;
    const char *base;
    if (!out_dir || !out_dir[0] || !stem || !stem[0]) return -1;
    snprintf(js, sizeof js, "%s/%s.json", out_dir, stem);
    if (stat(js, &st) == 0 && S_ISREG(st.st_mode)) return 0;
    base = (file && file[0]) ? file : stem;
    mkdir(out_dir, 0755);
    return write_error_atomic(js, base);
}

static int g_heic_n;

int pf_prescale_unsupported(void) { return g_heic_n; }

static int is_heic_name(const char *name) {
    size_t n;
    if (!name) return 0;
    n = strlen(name);
    if (n >= 5 && strcasecmp(name + n - 5, ".heic") == 0) return 1;
    if (n >= 5 && strcasecmp(name + n - 5, ".heif") == 0) return 1;
    return 0;
}

static int is_jpeg_name(const char *name) {
    size_t n;
    if (!name) return 0;
    n = strlen(name);
    if (n >= 9 && strcasecmp(name + n - 9, ".land.jpg") == 0) return 0;
    if (n >= 9 && strcasecmp(name + n - 9, ".port.jpg") == 0) return 0;
    if (n >= 4 && strcasecmp(name + n - 4, ".jpg") == 0) return 1;
    if (n >= 5 && strcasecmp(name + n - 5, ".jpeg") == 0) return 1;
    return 0;
}

static void stem_of(const char *name, char *out, size_t n) {
    size_t len, i;
    snprintf(out, n, "%s", name ? name : "photo");
    len = strlen(out);
    if (len >= 5 && strcasecmp(out + len - 5, ".jpeg") == 0) out[len - 5] = 0;
    else if (len >= 4 && strcasecmp(out + len - 4, ".jpg") == 0) out[len - 4] = 0;
    for (i = 0; out[i]; i++) {
        unsigned char c = (unsigned char)out[i];
        if (c == '/' || c == ' ' || !isprint(c)) out[i] = '_';
    }
}

static int scan_folder(const char *dir, const char *album, const char *out_dir,
                       int (*pause)(void *), void *ud, int *wrote, int *failed) {
    DIR *d;
    struct dirent *de;
    d = opendir(dir);
    if (!d) return -1;
    while ((de = readdir(d)) != NULL) {
        char path[512];
        char stem[256];
        if (de->d_name[0] == '.') continue;
        if (is_heic_name(de->d_name)) {
            g_heic_n++;
            continue;
        }
        if (!is_jpeg_name(de->d_name)) continue;
        if (pause && pause(ud)) break;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        stem_of(de->d_name, stem, sizeof stem);
        if (pf_prescale_file(path, out_dir, stem, album) == 0) {
            if (wrote) (*wrote)++;
        } else if (failed) (*failed)++;
    }
    closedir(d);
    return 0;
}

int pf_prescale_dir(const char *src_dir, const char *out_dir,
                    int (*pause)(void *ud), void *ud, int *wrote, int *failed) {
    DIR *d;
    struct dirent *de;
    char album[128];
    const char *slash;
    if (wrote) *wrote = 0;
    if (failed) *failed = 0;
    g_heic_n = 0;
    if (!src_dir || !out_dir) return -1;
    d = opendir(src_dir);
    if (!d) return -1;
    mkdir(out_dir, 0755);
    slash = strrchr(src_dir, '/');
    snprintf(album, sizeof album, "%s", slash ? slash + 1 : src_dir);
    closedir(d);
    if (scan_folder(src_dir, album, out_dir, pause, ud, wrote, failed) != 0) return -1;
    d = opendir(src_dir);
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        char sub[512];
        struct stat st;
        if (de->d_name[0] == '.') continue;
        snprintf(sub, sizeof sub, "%s/%s", src_dir, de->d_name);
        if (stat(sub, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        scan_folder(sub, de->d_name, out_dir, pause, ud, wrote, failed);
    }
    closedir(d);
    return 0;
}
