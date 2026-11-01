/* Host run of the frame backend. backend_fake.c is not linked.
   Nothing opens /dev. */
#include "app.h"
#include "backend.h"
#include "trace.h"

#include "lvgl.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_fail;
static int64_t g_ms = 5000000;
static lv_display_t *g_disp;
static uint8_t *g_px;

static int64_t fake_now(void) { return g_ms; }
static uint32_t fake_tick(void) { return (uint32_t)g_ms; }

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        g_fail++; \
    } \
} while (0)

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
    (void)area;
    (void)px;
    lv_display_flush_ready(disp);
}

static int open_disp(void) {
    int stride;
    size_t sz;
    lv_init();
    pf_trace_init();
    lv_tick_set_cb(fake_tick);
    g_disp = lv_display_create(800, 1280);
    if (!g_disp) return -1;
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_rotation(g_disp, LV_DISPLAY_ROTATION_270);
    stride = (int)lv_draw_buf_width_to_stride(800, LV_COLOR_FORMAT_XRGB8888);
    sz = (size_t)stride * 1280u;
    if (posix_memalign((void **)&g_px, 64, sz) != 0) return -1;
    memset(g_px, 0, sz);
    lv_display_set_buffers(g_disp, g_px, NULL, (uint32_t)sz, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(g_disp, flush_cb);
    return 0;
}

static int rm_cb(const char *path, const struct stat *st, int type, struct FTW *ft) {
    (void)st;
    (void)ft;
    if (type == FTW_DP || type == FTW_D) rmdir(path);
    else unlink(path);
    return 0;
}

static int finish(const char *root, int rc) {
    if (root && root[0]) nftw(root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return rc;
}

static int path_under(char *dst, size_t n, const char *root, const char *rel) {
    int wr = snprintf(dst, n, "%s/%s", root, rel);
    if (wr < 0 || (size_t)wr >= n) {
        fprintf(stderr, "frame host: path does not fit\n");
        return -1;
    }
    return 0;
}

int main(void) {
    char root[512];
    char cfg[768], photos[768], defs[768], ctrl[768], resolv[768];
    const char *base;
    const char *title;
    int wr;
    base = getenv("TMPDIR");
    if (!base || !base[0]) base = "/tmp";
    wr = snprintf(root, sizeof root, "%s/pf1007-fh-XXXXXX", base);
    if (wr < 0 || (size_t)wr >= sizeof root) {
        fprintf(stderr, "frame host: temp path does not fit\n");
        return 1;
    }
    if (!mkdtemp(root)) {
        perror("mkdtemp");
        return 1;
    }
    if (path_under(cfg, sizeof cfg, root, "cfg") != 0 ||
        path_under(photos, sizeof photos, root, "photos") != 0 ||
        path_under(defs, sizeof defs, root, "defs") != 0 ||
        path_under(ctrl, sizeof ctrl, root, "ctrl") != 0 ||
        path_under(resolv, sizeof resolv, root, "resolv.conf") != 0)
        return finish(root, 1);
    if (mkdir(cfg, 0755) != 0 || mkdir(photos, 0755) != 0 || mkdir(defs, 0755) != 0)
        return finish(root, 1);
    {
        int fd = open(resolv, O_CREAT | O_WRONLY, 0644);
        if (fd >= 0) close(fd);
    }
    /* Paths are read when the wpa object is created. The ctrl socket is absent. */
    setenv("PF_WPA_CTRL", ctrl, 1);
    setenv("PF_RUN_DIR", root, 1);
    setenv("PF_RESOLV_CONF", resolv, 1);
    setenv("PF_DEFAULTS_DIR", defs, 1);
    unsetenv("PF_TRACE");
    if (open_disp() != 0) return finish(root, 1);
    pf_app_test_set_clock(fake_now);
    pf_app_init(cfg, photos);

    CHECK(be_wifi_drives_link() == 1);
    /* Link is down, so the live fetcher finishes immediately and does not
       write the share secret or keep the password. A link that is already
       up skips this block: the host may have a carrier, and that is not a
       failure of the gate. */
    if (be_wifi_link_up()) {
        printf("frame host: link is up; skipping link-down check\n");
    } else {
        be_link_result_t got = BE_LINK_NONE;
        char secret[768];
        struct stat st;
        int ready;
        CHECK(be_source_check_link("https://share1.quickconnect.to/mo/sharing/AbCdEf", "secret") ==
              BE_OK);
        ready = be_source_check_poll(g_ms, &got);
        if (!ready) be_source_check_cancel();
        CHECK(ready == 1);
        CHECK(got == BE_LINK_NO_WIFI);
        CHECK(be_source_add("https://share1.quickconnect.to/mo/sharing/AbCdEf", "secret") == BE_ERR);
        CHECK(be_source_test_pw_clear() == 1);
        if (path_under(secret, sizeof secret, cfg, "secrets/synology.conf") != 0)
            return finish(root, 1);
        CHECK(stat(secret, &st) != 0);
    }

    pf_app_test_open_wifi();
    pf_app_idle();
    pf_app_render();
    CHECK(strcmp(pf_app_test_screen(), "02e-wifi-none") == 0);
    title = pf_app_test_text("msg.title");
    CHECK(title && strcmp(title, "Wi-Fi isn't working") == 0);

    pf_app_test_close();
    pf_app_shutdown();
    if (g_fail) {
        fprintf(stderr, "frame host %d failures\n", g_fail);
        return finish(root, 1);
    }
    printf("frame host ok\n");
    return finish(root, 0);
}
