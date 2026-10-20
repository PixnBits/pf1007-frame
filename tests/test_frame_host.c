/* Host run of the frame backend. backend_fake.c is not linked.
   The supplicant is a datagram socket in this directory. Nothing opens /dev. */
#define _GNU_SOURCE
#include "app.h"
#include "backend.h"
#include "prescale.h"
#include "trace.h"

#include "lvgl.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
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

typedef struct {
    int fd;
    struct sockaddr_un peer;
    socklen_t peer_len;
    int have_peer;
    int saw_none;
    int saw_psk;
    int saw_wpa;
} mock_t;

static int mock_bind(mock_t *m, const char *path) {
    struct sockaddr_un addr;
    memset(m, 0, sizeof *m);
    m->fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (m->fd < 0) return -1;
    unlink(path);
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
    if (bind(m->fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(m->fd);
        m->fd = -1;
        return -1;
    }
    return 0;
}

static void mock_reply(mock_t *m, const char *text) {
    if (!m->have_peer || m->fd < 0) return;
    sendto(m->fd, text, strlen(text), 0, (struct sockaddr *)&m->peer, m->peer_len);
}

static void mock_serve(mock_t *m) {
    char buf[1024];
    ssize_t n;
    if (!m || m->fd < 0) return;
    m->peer_len = sizeof m->peer;
    n = recvfrom(m->fd, buf, sizeof buf - 1, 0, (struct sockaddr *)&m->peer, &m->peer_len);
    if (n < 0) return;
    buf[n] = 0;
    m->have_peer = 1;
    if (strncmp(buf, "ATTACH", 6) == 0 || strncmp(buf, "SET_NETWORK", 11) == 0 ||
        strncmp(buf, "ENABLE_NETWORK", 14) == 0 || strncmp(buf, "REMOVE_NETWORK", 14) == 0) {
        if (strstr(buf, " key_mgmt NONE")) m->saw_none = 1;
        if (strstr(buf, " key_mgmt WPA-PSK")) m->saw_wpa = 1;
        if (strstr(buf, " psk ")) m->saw_psk = 1;
        mock_reply(m, "OK\n");
        return;
    }
    if (strncmp(buf, "ADD_NETWORK", 11) == 0) {
        mock_reply(m, "0\n");
        return;
    }
    if (strncmp(buf, "SELECT_NETWORK", 14) == 0) {
        mock_reply(m, "OK\n");
        mock_reply(m, "<3>CTRL-EVENT-CONNECTED - Connection to 11:11:11:11:11:11 completed\n");
        return;
    }
    if (strncmp(buf, "STATUS", 6) == 0) {
        mock_reply(m, "wpa_state=DISCONNECTED\n");
        return;
    }
    if (strncmp(buf, "SCAN", 4) == 0) {
        mock_reply(m, "OK\n");
        return;
    }
    mock_reply(m, "FAIL\n");
}

static void mock_close(mock_t *m, const char *path) {
    if (!m) return;
    if (m->fd >= 0) close(m->fd);
    m->fd = -1;
    if (path) unlink(path);
}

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

static int pump_show(void) {
    int i;
    for (i = 0; i < 80; i++) {
        int fd;
        struct pollfd p;
        pf_app_idle();
        lv_timer_handler();
        if (pf_app_test_quiet() && strcmp(pf_app_test_live(), "20-slideshow") == 0) return 0;
        fd = pf_app_wake_fd();
        if (fd >= 0) {
            pf_app_wake_drain();
            p.fd = fd;
            p.events = POLLIN;
            p.revents = 0;
            poll(&p, 1, 100);
        }
    }
    fprintf(stderr, "slideshow stayed %s\n", pf_app_test_live());
    return -1;
}

static void drive_connect(mock_t *m) {
    int i;
    for (i = 0; i < 40; i++) {
        mock_serve(m);
        be_wifi_pump(g_ms);
    }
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

int main(void) {
    char root[] = "/tmp/pf1007-fh-XXXXXX";
    char cfg[160], photos[160], defs[160], ctrl[180], resolv[180];
    mock_t mock;
    const char *title;
    int64_t t0;
    memset(&mock, 0, sizeof mock);
    mock.fd = -1;
    if (!mkdtemp(root)) {
        perror("mkdtemp");
        return 1;
    }
    snprintf(cfg, sizeof cfg, "%s/cfg", root);
    snprintf(photos, sizeof photos, "%s/photos", root);
    snprintf(defs, sizeof defs, "%s/defs", root);
    snprintf(ctrl, sizeof ctrl, "%s/ctrl", root);
    snprintf(resolv, sizeof resolv, "%s/resolv.conf", root);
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
       write the share secret or keep the password. */
    CHECK(be_wifi_link_up() == 0);
    {
        be_link_result_t got = BE_LINK_NONE;
        char secret[200];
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
        snprintf(secret, sizeof secret, "%s/secrets/synology.conf", cfg);
        CHECK(stat(secret, &st) != 0);
    }

    pf_app_test_open_wifi();
    pf_app_idle();
    pf_app_render();
    CHECK(strcmp(pf_app_test_screen(), "02e-wifi-none") == 0);
    title = pf_app_test_text("msg.title");
    CHECK(title && strcmp(title, "Wi-Fi isn't working") == 0);

    CHECK(mock_bind(&mock, ctrl) == 0);
    CHECK(be_wifi_connect("open-net", "") == BE_OK);
    drive_connect(&mock);
    CHECK(mock.saw_none == 1);
    CHECK(mock.saw_psk == 0);
    CHECK(mock.saw_wpa == 0);
    mock_close(&mock, ctrl);

    if (pf_prescale_file("out/test-photos/small.jpg", photos, "one", "Album") != 0) {
        fprintf(stderr, "prescale failed\n");
        return finish(root, 1);
    }
    t0 = g_ms;
    pf_app_test_launch(cfg, photos, 1, 3600, 0);
    if (pump_show() != 0) return finish(root, 1);
    CHECK(strcmp(pf_app_test_live(), "20-slideshow") == 0);
    g_ms = t0 + 120000;
    pf_app_idle();
    CHECK(strcmp(pf_app_test_live(), "20w-no-wifi") == 0);
    g_ms = t0 + 130000;
    pf_app_idle();
    CHECK(strcmp(pf_app_test_live(), "20w-no-wifi") != 0);

    pf_app_test_close();
    pf_app_shutdown();
    if (g_fail) {
        fprintf(stderr, "frame host %d failures\n", g_fail);
        return finish(root, 1);
    }
    printf("frame host ok\n");
    return finish(root, 0);
}
