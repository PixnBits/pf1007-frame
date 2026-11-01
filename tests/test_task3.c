#define _POSIX_C_SOURCE 200809L
#include "config.h"
#include "decoder.h"
#include "prescale.h"
#include "show.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "tmp_sweep.h"

static int *g_n;
static int *g_fail;

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static int g_permits;
static int g_stop;

static void gate_reset(void) {
    pthread_mutex_lock(&g_mu);
    g_permits = 0;
    g_stop = 0;
    pthread_mutex_unlock(&g_mu);
}

static void gate_release(void) {
    pthread_mutex_lock(&g_mu);
    g_permits++;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
}

static void gate_stop(void) {
    pthread_mutex_lock(&g_mu);
    g_stop = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
}

static int gate_wait(void) {
    pthread_mutex_lock(&g_mu);
    while (g_permits <= 0 && !g_stop) pthread_cond_wait(&g_cv, &g_mu);
    if (g_stop) {
        pthread_mutex_unlock(&g_mu);
        return -1;
    }
    g_permits--;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

static int gate_open(pf_decoder_t *d, const char *path) {
    if (gate_wait() != 0) return -1;
    return pf_decoder_jpeg_ops.open(d, path);
}

static int gate_decode(pf_decoder_t *d, uint8_t *xrgb, int stride,
                       int max_w, int max_h, int *out_w, int *out_h) {
    return pf_decoder_jpeg_ops.decode(d, xrgb, stride, max_w, max_h, out_w, out_h);
}

static void gate_close(pf_decoder_t *d) {
    pf_decoder_jpeg_ops.close(d);
}

static const pf_decoder_ops_t gate_ops = {
    "gate",
    gate_open,
    gate_decode,
    gate_close
};

static int copy_file(const char *src, const char *dst) {
    FILE *in;
    FILE *out;
    char buf[8192];
    size_t n;
    in = fopen(src, "rb");
    if (!in) return -1;
    out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return -1;
    }
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            fclose(in);
            fclose(out);
            return -1;
        }
    }
    fclose(in);
    return fclose(out) == 0 ? 0 : -1;
}

static unsigned frame_sum(pf_show_t *sh) {
    const uint8_t *px;
    int w, h, st, y, x;
    unsigned s = 2166136261u;
    if (pf_show_frame(sh, &px, &w, &h, &st) != 0 || !px) return 0;
    for (y = 0; y < h; y++) {
        const uint8_t *row = px + (size_t)y * (size_t)st;
        for (x = 0; x < w * 4; x++) {
            s ^= row[x];
            s *= 16777619u;
        }
    }
    return s;
}

static void test_photo_dir(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-photodir-XXXXXX") != 0) dir[0] = 0;
    char out[512];
    pf_show_t *empty;
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    pf_config_set_dir(dir);
    CHECK(strcmp(pf_photo_dir_default(), "/data/photos") == 0);
    CHECK(pf_config_resolve_photo_dir(NULL, out, sizeof out) == 0);
    CHECK(strcmp(out, "/data/photos") == 0);
    CHECK(pf_config_write("photo_dir", "   \n", 4, 0) == 0);
    CHECK(pf_config_resolve_photo_dir(NULL, out, sizeof out) == 0);
    CHECK(strcmp(out, "/data/photos") == 0);
    {
        const char *line = "  /tmp/from-file  \n";
        CHECK(pf_config_write("photo_dir", line, strlen(line), 0) == 0);
    }
    CHECK(pf_config_resolve_photo_dir(NULL, out, sizeof out) == 0);
    CHECK(strcmp(out, "/tmp/from-file") == 0);
    CHECK(pf_config_resolve_photo_dir("/cli/photos", out, sizeof out) == 0);
    CHECK(strcmp(out, "/cli/photos") == 0);
    CHECK(pf_boot_choice(0, 0, 0) == 0);
    CHECK(pf_boot_choice(0, 4, 3) == 0);
    CHECK(pf_boot_choice(1, 0, 0) == 2);
    CHECK(pf_boot_choice(1, 0, 3) == 1);
    CHECK(pf_boot_choice(1, 2, 0) == 1);
    empty = pf_show_open("/no/such/pf1007-photos", NULL);
    CHECK(empty != NULL);
    CHECK(pf_show_count(empty) == 0);
    CHECK(strcmp(pf_show_screen(empty, 0), "20e-no-photos-yet") == 0);
    pf_show_close(empty);
}

static void test_slideshow(void) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-show-XXXXXX") != 0) root[0] = 0;
    char src[256], dst[256], a[512], b[512];
    int wrote = -1, failed = -1;
    pf_show_t *sh;
    pf_slide_t *slide;
    unsigned sum0, sum1;
    if (!mkdtemp(root)) {
        CHECK(0);
        return;
    }
    snprintf(src, sizeof src, "%s/src", root);
    snprintf(dst, sizeof dst, "%s/out", root);
    CHECK(mkdir(src, 0755) == 0);
    CHECK(mkdir(dst, 0755) == 0);
    snprintf(a, sizeof a, "%s/wide.jpg", src);
    snprintf(b, sizeof b, "%s/tall.jpg", src);
    CHECK(copy_file("out/test-photos/wide.jpg", a) == 0);
    CHECK(copy_file("out/test-photos/tall.jpg", b) == 0);
    CHECK(pf_prescale_dir(src, dst, NULL, NULL, &wrote, &failed) == 0);
    CHECK(wrote == 2 && failed == 0);
    gate_reset();
    sh = pf_show_open(dst, &gate_ops);
    CHECK(sh != NULL);
    if (!sh) return;
    slide = pf_show_slide(sh);
    CHECK(slide != NULL);
    CHECK(pf_show_count(sh) == 2);
    pf_slide_set_captions(slide, 0);

    pf_show_pump(sh, 1000);
    CHECK(!pf_show_loading(sh, 1299));
    CHECK(pf_show_loading(sh, 1300));
    CHECK(strcmp(pf_show_screen(sh, 1300), "20l-loading") == 0);
    CHECK(pf_show_frame(sh, NULL, NULL, NULL, NULL) != 0);
    gate_release();
    CHECK(pf_show_wait(sh, 2000) > 0);
    pf_show_drain(sh);
    CHECK(pf_show_loading(sh, 1300));
    CHECK(pf_show_index(sh) == 0);
    CHECK(pf_show_pump(sh, 1300));
    CHECK(!pf_show_loading(sh, 1300));
    CHECK(strcmp(pf_show_screen(sh, 1300), "20-slideshow") == 0);
    CHECK(pf_show_index(sh) == 0);
    sum0 = frame_sum(sh);
    CHECK(sum0 != 0);

    CHECK(pf_show_tap(sh, 2000, 1100, 10) == PF_TAP_NEXT);
    CHECK(pf_slide_pending(slide) >= 0);
    CHECK(pf_slide_cache_next(slide) < 0);
    CHECK(pf_show_index(sh) == 0);
    pf_show_pump(sh, 2299);
    CHECK(!pf_show_loading(sh, 2299));
    CHECK(strcmp(pf_show_screen(sh, 2299), "20-slideshow") == 0);
    pf_show_pump(sh, 2300);
    CHECK(pf_show_loading(sh, 2300));
    CHECK(strcmp(pf_show_screen(sh, 2300), "20l-loading") == 0);
    CHECK(pf_show_index(sh) == 0);
    CHECK(frame_sum(sh) == sum0);
    CHECK(pf_show_wait(sh, 40) == 0);
    gate_release();
    CHECK(pf_show_wait(sh, 2000) > 0);
    pf_show_drain(sh);
    CHECK(pf_show_loading(sh, 2300));
    CHECK(pf_show_index(sh) == 0);
    CHECK(pf_show_pump(sh, 2300));
    CHECK(!pf_show_loading(sh, 2300));
    CHECK(strcmp(pf_show_screen(sh, 2300), "20-slideshow") == 0);
    CHECK(pf_show_index(sh) == 1);
    sum1 = frame_sum(sh);
    CHECK(sum1 != 0 && sum1 != sum0);
    CHECK(pf_slide_cache_prev(slide) == 0);
    CHECK(pf_slide_pending(slide) < 0);

    /* Next on the last photo wraps to the first. The pump that landed on
       photo 1 prefetched that wrap, so the tap is one cached action. */
    CHECK(pf_show_tap(sh, 2800, 1100, 10) == PF_TAP_NEXT);
    if (pf_slide_pending(slide) >= 0) {
        gate_release();
        CHECK(pf_show_wait(sh, 2000) > 0);
        pf_show_drain(sh);
        CHECK(pf_show_pump(sh, 2800));
    }
    CHECK(pf_slide_pending(slide) < 0);
    CHECK(pf_show_index(sh) == 0);
    CHECK(frame_sum(sh) == sum0);
    pf_show_pump(sh, 3200);
    CHECK(pf_show_index(sh) == 0);
    CHECK(!pf_show_loading(sh, 3200));

    CHECK(pf_show_tap(sh, 4000, 10, 10) == PF_TAP_PREV);
    if (pf_slide_pending(slide) >= 0) {
        gate_release();
        CHECK(pf_show_wait(sh, 2000) > 0);
        pf_show_drain(sh);
        CHECK(pf_show_pump(sh, 4000));
    }
    CHECK(pf_slide_pending(slide) < 0);
    CHECK(!pf_show_loading(sh, 4000));
    CHECK(pf_show_index(sh) == 1);
    CHECK(frame_sum(sh) == sum1);
    pf_show_pump(sh, 4400);
    CHECK(strcmp(pf_show_screen(sh, 4400), "20-slideshow") == 0);

    CHECK(pf_show_tap(sh, 5000, 10, 10) == PF_TAP_PREV);
    if (pf_slide_pending(slide) >= 0) {
        gate_release();
        CHECK(pf_show_wait(sh, 2000) > 0);
        pf_show_drain(sh);
        CHECK(pf_show_pump(sh, 5000));
    }
    CHECK(pf_slide_pending(slide) < 0);
    CHECK(pf_show_index(sh) == 0);
    CHECK(frame_sum(sh) == sum0);

    gate_stop();
    pf_show_close(sh);
}

void test_task3(int *n, int *fail) {
    g_n = n;
    g_fail = fail;
    test_photo_dir();
    test_slideshow();
}
