#define _POSIX_C_SOURCE 200809L
#include "decoder.h"

#include <stdint.h>
#include <stdio.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>

struct pf_jpeg_err {
    struct jpeg_error_mgr pub;
    jmp_buf jb;
    int warned;
    int fail_on_warn;
};

static void jpeg_err_exit(j_common_ptr cinfo) {
    struct pf_jpeg_err *e = (struct pf_jpeg_err *)cinfo->err;
    longjmp(e->jb, 1);
}

static void jpeg_err_silent(j_common_ptr cinfo) { (void)cinfo; }

static void jpeg_err_emit(j_common_ptr cinfo, int level) {
    struct pf_jpeg_err *e = (struct pf_jpeg_err *)cinfo->err;
    /* libjpeg warnings are level < 0. Replacing emit_message skips its
       num_warnings bump, so the flag is the only record. */
    if (level < 0) e->warned = 1;
}

static void jpeg_err_prepare(j_common_ptr cinfo, struct pf_jpeg_err *err, int fail_on_warn) {
    cinfo->err = jpeg_std_error(&err->pub);
    err->pub.error_exit = jpeg_err_exit;
    err->pub.output_message = jpeg_err_silent;
    err->pub.emit_message = jpeg_err_emit;
    err->warned = 0;
    err->fail_on_warn = fail_on_warn;
}

static int jpeg_warn_failed(const struct pf_jpeg_err *err) {
    return err->fail_on_warn && err->warned;
}

static int read_all(const char *path, uint8_t **out, size_t *n_out) {
    FILE *f;
    long sz;
    uint8_t *buf;
    size_t n;
    if (!path || !out) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    sz = ftell(f);
    if (sz < 0 || sz > 64L * 1024L * 1024L) { fclose(f); return -1; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }
    buf = (uint8_t *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return -1; }
    n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz) { free(buf); return -1; }
    *out = buf;
    if (n_out) *n_out = n;
    return 0;
}

static int clamp_scale(int scale_m) {
    if (scale_m < 1) return 1;
    if (scale_m > 8) return 8;
    return scale_m;
}

/* 64 megapixels. Equal is allowed. A product above this is refused. */
enum { PF_JPEG_MAX_PIXELS = 64000000, PF_JPEG_MAX_SCANS = 32 };

struct pf_jpeg_prog {
    struct jpeg_progress_mgr pub;
    int limit;
};

static void jpeg_on_progress(j_common_ptr cinfo) {
    struct pf_jpeg_prog *prog = (struct pf_jpeg_prog *)cinfo->progress;
    if (!cinfo->is_decompressor || !prog) return;
    if (((j_decompress_ptr)cinfo)->input_scan_number > prog->limit)
        cinfo->err->error_exit(cinfo);
}

/* A successive-approximation script is about ten scans, and spectral
   selection tops out near one DC scan plus one scan per AC coefficient.
   32 is three times that headroom. The monitor runs at the start of each
   multi-scan pass, which is libjpeg-turbo's documented hook. */
static void jpeg_arm_limits(j_decompress_ptr cinfo, struct pf_jpeg_prog *prog) {
    prog->pub.progress_monitor = jpeg_on_progress;
    prog->pub.pass_counter = 0;
    prog->pub.pass_limit = 0;
    prog->pub.completed_passes = 0;
    prog->pub.total_passes = 0;
    prog->limit = PF_JPEG_MAX_SCANS;
    cinfo->progress = &prog->pub;
    /* 64 MiB pool. A progressive coefficient array that does not fit
       fails in jpeg_start_decompress. Baseline images under the pixel
       cap still decode. */
    if (cinfo->mem) cinfo->mem->max_memory_to_use = 64L * 1024L * 1024L;
}

static int jpeg_dims_ok(const struct jpeg_decompress_struct *cinfo) {
    uint64_t w = cinfo->image_width;
    uint64_t h = cinfo->image_height;
    if (w == 0 || h == 0) return 0;
    if (w > (uint64_t)PF_JPEG_MAX_PIXELS || h > (uint64_t)PF_JPEG_MAX_PIXELS) return 0;
    if (w * h > (uint64_t)PF_JPEG_MAX_PIXELS) return 0;
    return 1;
}

static int jpeg_size_mem(const uint8_t *buf, size_t n, int *w, int *h) {
    struct jpeg_decompress_struct cinfo;
    struct pf_jpeg_err err;
    struct pf_jpeg_prog prog;
    if (!buf || n == 0) return -1;
    jpeg_err_prepare((j_common_ptr)&cinfo, &err, 1);
    if (setjmp(err.jb)) {
        jpeg_destroy_decompress(&cinfo);
        return -1;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_arm_limits(&cinfo, &prog);
    jpeg_mem_src(&cinfo, buf, (unsigned long)n);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK || jpeg_warn_failed(&err)) {
        jpeg_destroy_decompress(&cinfo);
        return -1;
    }
    if (!jpeg_dims_ok(&cinfo) || cinfo.input_scan_number > PF_JPEG_MAX_SCANS) {
        jpeg_destroy_decompress(&cinfo);
        return -1;
    }
    if (w) *w = (int)cinfo.image_width;
    if (h) *h = (int)cinfo.image_height;
    jpeg_destroy_decompress(&cinfo);
    return 0;
}

static int jpeg_decode_rgb_mem(const uint8_t *buf, size_t n, int scale_m,
                               uint8_t **rgb, int *w, int *h) {
    struct jpeg_decompress_struct cinfo;
    struct pf_jpeg_err err;
    struct pf_jpeg_prog prog;
    uint8_t *volatile pixels = NULL;
    int ow = 0;
    int oh = 0;
    scale_m = clamp_scale(scale_m);
    if (!rgb || !buf || n == 0) return -1;
    *rgb = NULL;
    jpeg_err_prepare((j_common_ptr)&cinfo, &err, 1);
    if (setjmp(err.jb)) {
        jpeg_destroy_decompress(&cinfo);
        free((void *)pixels);
        return -1;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_arm_limits(&cinfo, &prog);
    jpeg_mem_src(&cinfo, buf, (unsigned long)n);
    jpeg_read_header(&cinfo, TRUE);
    if (!jpeg_dims_ok(&cinfo)) {
        jpeg_destroy_decompress(&cinfo);
        return -1;
    }
    cinfo.scale_num = (unsigned)scale_m;
    cinfo.scale_denom = 8;
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);
    if (cinfo.input_scan_number > PF_JPEG_MAX_SCANS) {
        jpeg_destroy_decompress(&cinfo);
        return -1;
    }
    ow = (int)cinfo.output_width;
    oh = (int)cinfo.output_height;
    if (ow < 1 || oh < 1 || ow > 20000 || oh > 20000) {
        jpeg_destroy_decompress(&cinfo);
        return -1;
    }
    pixels = (uint8_t *)malloc((size_t)ow * (size_t)oh * 3);
    if (!pixels) {
        jpeg_destroy_decompress(&cinfo);
        return -1;
    }
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = pixels + (size_t)cinfo.output_scanline * (size_t)ow * 3;
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);
    if (jpeg_warn_failed(&err)) {
        jpeg_destroy_decompress(&cinfo);
        free((void *)pixels);
        return -1;
    }
    jpeg_destroy_decompress(&cinfo);
    *rgb = (uint8_t *)pixels;
    if (w) *w = ow;
    if (h) *h = oh;
    return 0;
}

int pf_jpeg_size(const char *path, int *w, int *h) {
    uint8_t *buf = NULL;
    size_t n = 0;
    int rc;
    if (read_all(path, &buf, &n) != 0) return -1;
    rc = jpeg_size_mem(buf, n, w, h);
    free(buf);
    return rc;
}

int pf_jpeg_decode_rgb(const char *path, int scale_m, uint8_t **rgb, int *w, int *h) {
    uint8_t *buf = NULL;
    size_t n = 0;
    int rc;
    if (!rgb) return -1;
    *rgb = NULL;
    if (read_all(path, &buf, &n) != 0) return -1;
    rc = jpeg_decode_rgb_mem(buf, n, scale_m, rgb, w, h);
    free(buf);
    return rc;
}

int pf_jpeg_encode_rgb(const char *path, const uint8_t *rgb, int w, int h, int quality) {
    return pf_jpeg_encode_rgb_app1(path, rgb, w, h, quality, NULL, 0);
}

int pf_jpeg_encode_rgb_app1(const char *path, const uint8_t *rgb, int w, int h, int quality,
                            const uint8_t *app1, size_t app1_n) {
    struct jpeg_compress_struct cinfo;
    struct pf_jpeg_err err;
    FILE *f;
    if (!path || !rgb || w < 1 || h < 1) return -1;
    if (app1_n > 0 && !app1) return -1;
    if (app1_n > 65533) return -1;
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    f = fopen(path, "wb");
    if (!f) return -1;
    jpeg_err_prepare((j_common_ptr)&cinfo, &err, 0);
    if (setjmp(err.jb)) {
        jpeg_destroy_compress(&cinfo);
        fclose(f);
        remove(path);
        return -1;
    }
    jpeg_create_compress(&cinfo);
    jpeg_stdio_dest(&cinfo, f);
    cinfo.image_width = (JDIMENSION)w;
    cinfo.image_height = (JDIMENSION)h;
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality, TRUE);
    jpeg_start_compress(&cinfo, TRUE);
    if (app1 && app1_n)
        jpeg_write_marker(&cinfo, JPEG_APP0 + 1, app1, (unsigned int)app1_n);
    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW row = (JSAMPROW)(rgb + (size_t)cinfo.next_scanline * (size_t)w * 3);
        jpeg_write_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    if (fclose(f) != 0) return -1;
    return 0;
}

int pf_jpeg_copy_exif(const uint8_t *buf, size_t n, uint8_t **out, size_t *out_n) {
    struct jpeg_decompress_struct cinfo;
    struct pf_jpeg_err err;
    jpeg_saved_marker_ptr mk;
    uint8_t *volatile copy = NULL;
    volatile size_t copy_n = 0;
    if (out) *out = NULL;
    if (out_n) *out_n = 0;
    if (!buf || n == 0 || !out) return -1;
    jpeg_err_prepare((j_common_ptr)&cinfo, &err, 1);
    if (setjmp(err.jb)) {
        jpeg_destroy_decompress(&cinfo);
        free((void *)copy);
        return -1;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, buf, (unsigned long)n);
    jpeg_save_markers(&cinfo, JPEG_APP0 + 1, 0xFFFF);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK || jpeg_warn_failed(&err)) {
        jpeg_destroy_decompress(&cinfo);
        return -1;
    }
    for (mk = cinfo.marker_list; mk; mk = mk->next) {
        if (mk->marker != JPEG_APP0 + 1) continue;
        if (mk->data_length < 6 || !mk->data) continue;
        if (memcmp(mk->data, "Exif\0\0", 6) != 0) continue;
        if (mk->data_length != mk->original_length || mk->data_length > 65533) {
            jpeg_destroy_decompress(&cinfo);
            return -1;
        }
        copy = (uint8_t *)malloc(mk->data_length);
        if (!copy) {
            jpeg_destroy_decompress(&cinfo);
            return -1;
        }
        memcpy((void *)copy, mk->data, mk->data_length);
        copy_n = mk->data_length;
        break;
    }
    jpeg_destroy_decompress(&cinfo);
    if (!copy) return 1;
    *out = (uint8_t *)copy;
    if (out_n) *out_n = copy_n;
    return 0;
}

static void contain_fit(int src_w, int src_h, int box_w, int box_h, int *fw, int *fh) {
    if (src_w <= box_w && src_h <= box_h) {
        *fw = src_w;
        *fh = src_h;
        return;
    }
    if ((long)src_w * box_h <= (long)src_h * box_w) {
        *fh = box_h;
        *fw = (int)(((long)src_w * box_h) / src_h);
    } else {
        *fw = box_w;
        *fh = (int)(((long)src_h * box_w) / src_w);
    }
    if (*fw < 1) *fw = 1;
    if (*fh < 1) *fh = 1;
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

static void rgb_to_xrgb(const uint8_t *rgb, int w, int h, uint8_t *dst, int stride) {
    int y, x;
    for (y = 0; y < h; y++) {
        uint8_t *row = dst + (size_t)y * (size_t)stride;
        const uint8_t *s = rgb + (size_t)y * (size_t)w * 3;
        for (x = 0; x < w; x++) {
            row[x * 4 + 0] = s[x * 3 + 2];
            row[x * 4 + 1] = s[x * 3 + 1];
            row[x * 4 + 2] = s[x * 3 + 0];
            row[x * 4 + 3] = 0xff;
        }
    }
}

int pf_jpeg_decode_xrgb_mem(const uint8_t *bytes, size_t len, int max_w, int max_h,
                            uint8_t **out, int *w, int *h, int *stride) {
    int sw = 0, sh = 0, m, dw, dh, fw, fh;
    uint8_t *rgb = NULL;
    uint8_t *fit = NULL;
    uint8_t *xrgb;
    int stride_b;
    if (!bytes || len == 0 || !out || max_w < 1 || max_h < 1) return -1;
    *out = NULL;
    if (jpeg_size_mem(bytes, len, &sw, &sh) != 0 || sw < 1 || sh < 1) return -1;
    m = 1;
    for (m = 8; m >= 1; m--) {
        dw = (sw * m + 7) / 8;
        dh = (sh * m + 7) / 8;
        if (dw <= max_w && dh <= max_h) break;
    }
    if (m < 1) m = 1;
    if (jpeg_decode_rgb_mem(bytes, len, m, &rgb, &dw, &dh) != 0) return -1;
    fw = dw;
    fh = dh;
    if (dw > max_w || dh > max_h) {
        contain_fit(dw, dh, max_w, max_h, &fw, &fh);
        fit = (uint8_t *)malloc((size_t)fw * (size_t)fh * 3);
        if (!fit) { free(rgb); return -1; }
        box_rgb(rgb, dw, dh, fit, fw, fh);
        free(rgb);
        rgb = fit;
    }
    stride_b = fw * 4;
    xrgb = (uint8_t *)malloc((size_t)stride_b * (size_t)fh);
    if (!xrgb) { free(rgb); return -1; }
    rgb_to_xrgb(rgb, fw, fh, xrgb, stride_b);
    free(rgb);
    *out = xrgb;
    if (w) *w = fw;
    if (h) *h = fh;
    if (stride) *stride = stride_b;
    return 0;
}

int pf_jpeg_decode_xrgb(const char *path, int max_w, int max_h,
                        uint8_t **out, int *w, int *h, int *stride) {
    uint8_t *buf = NULL;
    size_t n = 0;
    int rc;
    if (!path || !out || max_w < 1 || max_h < 1) return -1;
    *out = NULL;
    if (read_all(path, &buf, &n) != 0) return -1;
    rc = pf_jpeg_decode_xrgb_mem(buf, n, max_w, max_h, out, w, h, stride);
    free(buf);
    return rc;
}

typedef struct {
    char path[512];
} jpeg_impl_t;

static int jpeg_open(pf_decoder_t *d, const char *path) {
    jpeg_impl_t *im;
    FILE *f;
    if (!d || !path) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    fclose(f);
    im = (jpeg_impl_t *)calloc(1, sizeof *im);
    if (!im) return -1;
    snprintf(im->path, sizeof im->path, "%s", path);
    d->impl = im;
    return 0;
}

static int jpeg_decode(pf_decoder_t *d, uint8_t *xrgb, int stride,
                       int max_w, int max_h, int *out_w, int *out_h) {
    jpeg_impl_t *im;
    uint8_t *tmp = NULL;
    int w = 0, h = 0, st = 0, y;
    if (!d || !d->impl || !xrgb) return -1;
    im = (jpeg_impl_t *)d->impl;
    if (pf_jpeg_decode_xrgb(im->path, max_w, max_h, &tmp, &w, &h, &st) != 0) return -1;
    if (stride < w * 4) { free(tmp); return -1; }
    for (y = 0; y < h; y++)
        memcpy(xrgb + (size_t)y * (size_t)stride, tmp + (size_t)y * (size_t)st, (size_t)w * 4);
    free(tmp);
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return 0;
}

static void jpeg_close(pf_decoder_t *d) {
    if (!d) return;
    free(d->impl);
    d->impl = NULL;
}

const pf_decoder_ops_t pf_decoder_jpeg_ops = {
    "jpeg",
    jpeg_open,
    jpeg_decode,
    jpeg_close
};

int pf_decoder_open(pf_decoder_t *d, const pf_decoder_ops_t *ops, const char *path) {
    if (!d || !ops || !ops->open) return -1;
    d->ops = ops;
    d->impl = NULL;
    return ops->open(d, path);
}

int pf_decoder_decode(pf_decoder_t *d, uint8_t *xrgb, int stride,
                      int max_w, int max_h, int *out_w, int *out_h) {
    if (!d || !d->ops || !d->ops->decode) return -1;
    return d->ops->decode(d, xrgb, stride, max_w, max_h, out_w, out_h);
}

void pf_decoder_close(pf_decoder_t *d) {
    if (!d || !d->ops || !d->ops->close) return;
    d->ops->close(d);
    d->impl = NULL;
}
