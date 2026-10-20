#define _POSIX_C_SOURCE 200809L
#include "wpa_ctrl.h"
#include "network.h"
#include "config.h"
#include "slide.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static int *g_n;
static int *g_fail;

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static const char *k_secret = "UniquePSKValue99";
static const char *k_ssid = "unit-test-ssid";

enum { M_OK = 0, M_WRONG = 1, M_MISSING = 2, M_SILENT = 3, M_PASSIVE = 4 };

typedef struct {
    int fd;
    struct sockaddr_un peer;
    socklen_t peer_len;
    int have_peer;
    int mode;
    int passive_fails_left;
    int selected;
    int saw_psk;
    int saw_save;
    int saw_hex;
    int saw_none;
    int saw_wpa;
    char expect_hex[80];
    char path[160];
} mock_t;

static void hex_of(char *dst, const char *s) {
    static const char *h = "0123456789abcdef";
    while (*s) {
        unsigned char c = (unsigned char)*s++;
        *dst++ = h[c >> 4];
        *dst++ = h[c & 15];
    }
    *dst = 0;
}

static int mock_bind(mock_t *m, const char *path) {
    struct sockaddr_un addr;
    memset(m, 0, sizeof *m);
    snprintf(m->path, sizeof m->path, "%s", path);
    hex_of(m->expect_hex, k_ssid);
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

static void mock_drain(mock_t *m) {
    char buf[512];
    if (!m || m->fd < 0) return;
    while (recvfrom(m->fd, buf, sizeof buf, 0, NULL, NULL) > 0) {
    }
}

static void mock_close(mock_t *m) {
    if (!m) return;
    if (m->fd >= 0) close(m->fd);
    m->fd = -1;
    if (m->path[0]) unlink(m->path);
    m->have_peer = 0;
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
    if (strncmp(buf, "SAVE_CONFIG", 11) == 0) {
        m->saw_save = 1;
        mock_reply(m, "FAIL\n");
        return;
    }
    if (m->mode == M_SILENT) return;
    if (strncmp(buf, "ATTACH", 6) == 0) {
        mock_reply(m, "OK\n");
        return;
    }
    if (strncmp(buf, "SCAN_RESULTS", 12) == 0) {
        mock_reply(m,
                   "bssid / frequency / signal level / flags / ssid\n"
                   "11:11:11:11:11:11\t2412\t-80\t[WPA2-PSK-CCMP][ESS]\tunit-test-ssid\n"
                   "11:11:11:11:11:12\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\tunit-test-ssid\n"
                   "22:22:22:22:22:22\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\ta\\\"b\\\\c\n"
                   "33:33:33:33:33:33\t2437\t-60\t[ESS]\t\n"
                   "44:44:44:44:44:44\t5180\t-55\t[WPA2-PSK-CCMP][ESS]\tcaf\xc3\xa9\n"
                   "55:55:55:55:55:55\t5180\t-70\t[WPA2-SAE-CCMP][ESS]\tsae-only\n"
                   "66:66:66:66:66:66\t5180\t-65\t[WPA2-PSK-CCMP][WPA2-SAE-CCMP][ESS]\ttransition\n"
                   "77:77:77:77:77:77\t2412\t-80\t[WPA2-EAP-CCMP][ESS]\tenterprise\n");
        return;
    }
    if (strncmp(buf, "SCAN", 4) == 0) {
        if (strstr(buf, "passive") && m->passive_fails_left > 0) {
            m->passive_fails_left--;
            mock_reply(m, "FAIL\n");
            return;
        }
        mock_reply(m, "OK\n");
        mock_reply(m, "<3>CTRL-EVENT-SCAN-RESULTS\n");
        return;
    }
    if (strncmp(buf, "ADD_NETWORK", 11) == 0) {
        mock_reply(m, "0\n");
        return;
    }
    if (strncmp(buf, "SET_NETWORK", 11) == 0) {
        if (strstr(buf, " psk ")) m->saw_psk = 1;
        if (strstr(buf, " key_mgmt NONE")) m->saw_none = 1;
        if (strstr(buf, " key_mgmt WPA-PSK")) m->saw_wpa = 1;
        if (strstr(buf, " ssid ") && strstr(buf, m->expect_hex)) m->saw_hex = 1;
        mock_reply(m, "OK\n");
        return;
    }
    if (strncmp(buf, "SELECT_NETWORK", 14) == 0) {
        m->selected = 1;
        mock_reply(m, "OK\n");
        if (m->mode == M_WRONG)
            mock_reply(m, "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" auth_failures=1 duration=10 reason=WRONG_KEY\n");
        else if (m->mode == M_MISSING)
            mock_reply(m, "<3>CTRL-EVENT-NETWORK-NOT-FOUND\n");
        else
            mock_reply(m, "<3>CTRL-EVENT-CONNECTED - Connection to 11:11:11:11:11:11 completed\n");
        return;
    }
    if (strncmp(buf, "STATUS", 6) == 0) {
        if (m->selected && m->mode == M_OK)
            mock_reply(m, "wpa_state=COMPLETED\nssid=unit-test-ssid\nid=0\n");
        else
            mock_reply(m, "wpa_state=DISCONNECTED\n");
        return;
    }
    if (strncmp(buf, "REMOVE_NETWORK", 14) == 0 || strncmp(buf, "ENABLE_NETWORK", 14) == 0) {
        mock_reply(m, "OK\n");
        return;
    }
    mock_reply(m, "FAIL\n");
}

static void drive(pf_wpa_t *w, mock_t *m, int64_t now, int rounds) {
    int i;
    for (i = 0; i < rounds; i++) {
        mock_serve(m);
        pf_wpa_pump(w, now);
    }
}

static int creds_exist(const char *cfg) {
    char path[512];
    snprintf(path, sizeof path, "%s/secrets/wifi.conf", cfg);
    return access(path, F_OK) == 0;
}

static int read_creds(const char *cfg, char *buf, size_t cap) {
    char path[512];
    int fd;
    ssize_t n;
    snprintf(path, sizeof path, "%s/secrets/wifi.conf", cfg);
    fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    n = read(fd, buf, cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = 0;
    return 0;
}

static void write_resolv(const char *path, const char *body) {
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
    if (fd < 0) return;
    if (body) {
        ssize_t w = write(fd, body, strlen(body));
        (void)w;
    }
    close(fd);
}

static void test_parser(void) {
    pf_wpa_bss_t b;
    char line[256];
    CHECK(pf_wpa_parse_bss_line("bssid / frequency / signal level / flags / ssid", &b) != 0);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\tSmith Home", &b) == 0);
    CHECK(strcmp((char *)b.ssid, "Smith Home") == 0);
    CHECK(b.dbm == -40 && b.freq == 2412 && b.sec == BE_SEC_WPA2 && !b.disabled && !b.hidden);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\ta\\\"b\\\\c", &b) == 0);
    CHECK(b.ssid_len == 5 && memcmp(b.ssid, "a\"b\\c", 5) == 0);
    snprintf(line, sizeof line, "11:11:11:11:11:11\t2412\t-55\t[ESS]\tcaf\xc3\xa9");
    CHECK(pf_wpa_parse_bss_line(line, &b) == 0);
    CHECK(b.ssid_len == 5 && memcmp(b.ssid, "caf\xc3\xa9", 5) == 0 && b.sec == BE_SEC_OPEN);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2412\t-55\t[ESS]\tcaf\\xC3\\xA9", &b) == 0);
    CHECK(b.ssid_len == 5 && memcmp(b.ssid, "caf\xc3\xa9", 5) == 0);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2437\t-60\t[ESS]\t", &b) == 0);
    CHECK(b.hidden && b.ssid_len == 0);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t5180\t-70\t[WPA2-SAE-CCMP][ESS]\tsae-only", &b) == 0);
    CHECK(b.sec == BE_SEC_WPA3 && b.disabled && strcmp(b.reason, "Not supported yet") == 0);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t5180\t-65\t[WPA2-PSK-CCMP][WPA2-SAE-CCMP][ESS]\tboth", &b) == 0);
    CHECK(b.sec == BE_SEC_WPA2_WPA3 && !b.disabled);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2412\t-80\t[WPA2-EAP-CCMP][ESS]\tcorp", &b) == 0);
    CHECK(b.disabled && strcmp(b.reason, "Not supported") == 0);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2412\t-40\t[ESS]\ta\\x00b", &b) == 0);
    CHECK(b.ssid_len == 3 && b.ssid[0] == 'a' && b.ssid[1] == 0 && b.ssid[2] == 'b');
    {
        int byte;
        for (byte = 0; byte < 256; byte += 17) {
            snprintf(line, sizeof line,
                     "11:11:11:11:11:11\t2412\t-40\t[ESS]\t\\x%02x", byte);
            CHECK(pf_wpa_parse_bss_line(line, &b) == 0);
            CHECK(b.ssid_len == 1);
            CHECK(b.ssid[0] == (unsigned char)byte);
        }
    }
}

static int no_listener(void) {
    DIR *d;
    struct dirent *de;
    d = opendir("/proc/self/fd");
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        int fd, acc = 0;
        socklen_t len = sizeof acc;
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        fd = atoi(de->d_name);
        if (getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &acc, &len) != 0) continue;
        if (acc) {
            closedir(d);
            return 0;
        }
    }
    closedir(d);
    return 1;
}

static void test_scan_and_connect(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180], sec[180];
    char body[2048];
    char expect[80];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 100000;
    int done = 0, n = 0, i;
    int saw_utf = 0, saw_esc = 0, saw_hidden = 0, saw_sae = 0, saw_both = 0, saw_ent = 0;
    int best = 0;
    be_wifi_ap_t aps[16];
    be_status_t st = BE_ERR;
    struct stat stf;
    int ifd, wd_sec, wd_run;
    int rename_at = -1, touch_at = -1;
    int ups;
    int saved, logfd;
    char logp[180];
    char log[4096];
    ssize_t ln;
    int leaked = 0;
    int has_secret = 0;
    struct timespec oldts[2];
    int acc = 0;
    socklen_t alen = sizeof acc;

    snprintf(cfg, sizeof cfg, "%s/cfg", root);
    snprintf(run, sizeof run, "%s/run", root);
    snprintf(ctrl, sizeof ctrl, "%s/ctrl.sock", root);
    snprintf(resolv, sizeof resolv, "%s/resolv.conf", root);
    snprintf(sec, sizeof sec, "%s/cfg/secrets", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    mkdir(sec, 0700);
    pf_config_set_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    CHECK(w != NULL);
    pf_wpa_set_paths(w, ctrl, run, resolv);

    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    drive(w, &mock, now, 8);
    CHECK(pf_wpa_scan_poll(w, now, &done, aps, 16, &n) == BE_OK);
    CHECK(done == 1);
    for (i = 0; i < n; i++) {
        if (strcmp(aps[i].ssid, k_ssid) == 0) {
            best = aps[i].dbm;
        }
        if (strcmp(aps[i].ssid, "a\"b\\c") == 0) saw_esc = 1;
        if (memcmp(aps[i].ssid, "caf\xc3\xa9", 5) == 0) saw_utf = 1;
        if (aps[i].hidden) saw_hidden = 1;
        if (strcmp(aps[i].ssid, "sae-only") == 0) {
            saw_sae = aps[i].disabled && aps[i].sec == BE_SEC_WPA3;
        }
        if (strcmp(aps[i].ssid, "transition") == 0)
            saw_both = !aps[i].disabled && aps[i].sec == BE_SEC_WPA2_WPA3;
        if (strcmp(aps[i].ssid, "enterprise") == 0)
            saw_ent = aps[i].disabled && strcmp(aps[i].reason, "Not supported") == 0;
        CHECK(strcmp(aps[i].ssid, "") != 0);
    }
    CHECK(best == -40);
    CHECK(saw_esc && saw_utf && saw_sae && saw_both && saw_ent);
    CHECK(!saw_hidden);

    ups = pf_network_up_count();
    ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    wd_sec = inotify_add_watch(ifd, sec, IN_MOVED_TO);
    wd_run = inotify_add_watch(ifd, run, IN_CREATE | IN_ATTRIB);
    CHECK(ifd >= 0 && wd_sec >= 0 && wd_run >= 0);

    snprintf(logp, sizeof logp, "%s/log", root);
    logfd = open(logp, O_CREAT | O_TRUNC | O_RDWR, 0600);
    saved = dup(2);
    dup2(logfd, 2);
    CHECK(pf_wpa_connect(w, k_ssid, k_secret, now) == BE_OK);
    CHECK(pf_wpa_connect_busy(w) == 1);
    for (i = 0; i < 20; i++) {
        mock_serve(&mock);
        pf_wpa_pump(w, now);
        if (pf_wpa_connect_phase(w) == 1) break;
    }
    CHECK(pf_wpa_connect_phase(w) == 1);
    CHECK(!creds_exist(cfg));
    CHECK(pf_network_up_count() == ups);
    write_resolv(resolv, "search example.test\n");
    for (i = 0; i < 12; i++) {
        mock_serve(&mock);
        pf_wpa_pump(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    dup2(saved, 2);
    close(saved);
    CHECK(pf_wpa_link_up(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    CHECK(pf_network_up_count() == ups + 1);
    CHECK(creds_exist(cfg));
    CHECK(read_creds(cfg, body, sizeof body) == 0);
    hex_of(expect, k_ssid);
    CHECK(strstr(body, "v=1\n") == body);
    CHECK(strstr(body, expect) != NULL);
    CHECK(strstr(body, "key_mgmt=WPA-PSK") != NULL);
    has_secret = strstr(body, k_secret) != NULL;
    CHECK(has_secret == 1);
    snprintf(sec, sizeof sec, "%s/secrets/wifi.conf", cfg);
    CHECK(stat(sec, &stf) == 0);
    CHECK((stf.st_mode & 0777) == 0600);
    CHECK(stf.st_uid == geteuid());
    snprintf(sec, sizeof sec, "%s/secrets", cfg);
    CHECK(stat(sec, &stf) == 0);
    CHECK((stf.st_mode & 0777) == 0700);
    CHECK(mock.saw_psk == 1 && mock.saw_hex == 1 && mock.saw_wpa == 1 && mock.saw_save == 0);
    ln = read(logfd, log, sizeof log - 1);
    if (ln < 0) ln = 0;
    log[ln] = 0;
    close(logfd);
    leaked = strstr(log, k_secret) != NULL;
    CHECK(leaked == 0);

    {
        char evbuf[2048];
        ssize_t en = read(ifd, evbuf, sizeof evbuf);
        int seq = 0;
        size_t off = 0;
        CHECK(en > 0);
        while (en > 0 && off < (size_t)en) {
            struct inotify_event *ev = (struct inotify_event *)(evbuf + off);
            if (ev->wd == wd_sec && (ev->mask & IN_MOVED_TO) && ev->len &&
                strcmp(ev->name, "wifi.conf") == 0 && rename_at < 0)
                rename_at = seq;
            if (ev->wd == wd_run && (ev->mask & (IN_CREATE | IN_ATTRIB)) && ev->len &&
                strcmp(ev->name, "wpa-reapply") == 0 && touch_at < 0)
                touch_at = seq;
            seq++;
            off += sizeof(*ev) + ev->len;
        }
    }
    CHECK(rename_at >= 0 && touch_at > rename_at);
    close(ifd);

    CHECK(getsockopt(pf_wpa_fd(w), SOL_SOCKET, SO_ACCEPTCONN, &acc, &alen) == 0);
    CHECK(acc == 0);
    CHECK(strncmp(pf_wpa_client_path(w), run, strlen(run)) == 0);
    CHECK(strstr(pf_wpa_client_path(w), "/wpa/") != NULL);
    CHECK(no_listener());

    mock_reply(&mock, "<3>CTRL-EVENT-DISCONNECTED bssid=11:11:11:11:11:11 reason=3 locally_generated=1\n");
    pf_wpa_pump(w, now);
    CHECK(pf_wpa_link_up(w) == 0);
    {
        pf_slide_t *slide = pf_slide_new(1);
        pf_slide_set_link(slide, 1, 1, now);
        pf_slide_set_link(slide, 0, 1, now);
        CHECK(pf_slide_view(slide, now + 119999) != PF_VIEW_WIFI);
        CHECK(pf_slide_view(slide, now + 120000) == PF_VIEW_WIFI);
        CHECK(strcmp(pf_slide_screen(slide, now + 120000), "20w-no-wifi") == 0);
        CHECK(pf_slide_view(slide, now + 130000) != PF_VIEW_WIFI);
        pf_slide_free(slide);
    }

    snprintf(run, sizeof run, "%s/run/wpa-reapply", root);
    oldts[0].tv_sec = 1000;
    oldts[0].tv_nsec = 0;
    oldts[1] = oldts[0];
    CHECK(utimensat(AT_FDCWD, run, oldts, 0) == 0);
    CHECK(pf_wpa_forget(w, k_ssid) == BE_OK);
    CHECK(read_creds(cfg, body, sizeof body) == 0);
    CHECK(strstr(body, expect) == NULL);
    CHECK(strncmp(body, "v=1\n", 4) == 0);
    CHECK(stat(run, &stf) == 0);
    CHECK(stf.st_mtime > oldts[0].tv_sec);
    snprintf(sec, sizeof sec, "%s/secrets/wifi.conf", cfg);
    CHECK(stat(sec, &stf) == 0);
    CHECK((stf.st_mode & 0777) == 0600);

    pf_wpa_free(w);
    mock_close(&mock);
}

static void test_wrong_and_missing(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 300000;
    int i;
    be_status_t st = BE_OK;
    int ups;
    snprintf(cfg, sizeof cfg, "%s/bad", root);
    snprintf(run, sizeof run, "%s/bad-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/bad.sock", root);
    snprintf(resolv, sizeof resolv, "%s/bad.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    pf_config_set_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    mock.mode = M_WRONG;
    w = pf_wpa_new();
    pf_wpa_set_paths(w, ctrl, run, resolv);
    ups = pf_network_up_count();
    CHECK(pf_wpa_connect(w, k_ssid, k_secret, now) == BE_OK);
    for (i = 0; i < 20; i++) {
        mock_serve(&mock);
        pf_wpa_pump(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);
    CHECK(!creds_exist(cfg));
    CHECK(pf_network_up_count() == ups);
    pf_wpa_free(w);
    mock_close(&mock);

    CHECK(mock_bind(&mock, ctrl) == 0);
    mock.mode = M_MISSING;
    w = pf_wpa_new();
    pf_wpa_set_paths(w, ctrl, run, resolv);
    CHECK(pf_wpa_connect(w, k_ssid, k_secret, now) == BE_OK);
    for (i = 0; i < 20; i++) {
        mock_serve(&mock);
        pf_wpa_pump(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_NOT_FOUND);
    CHECK(!creds_exist(cfg));
    pf_wpa_free(w);
    mock_close(&mock);
}

static void test_resolv_timeout(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 500000;
    int i;
    be_status_t st = BE_OK;
    int ups;
    snprintf(cfg, sizeof cfg, "%s/to", root);
    snprintf(run, sizeof run, "%s/to-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/to.sock", root);
    snprintf(resolv, sizeof resolv, "%s/to.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    write_resolv(resolv, "search example.test\n");
    pf_config_set_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    pf_wpa_set_paths(w, ctrl, run, resolv);
    ups = pf_network_up_count();
    CHECK(pf_wpa_connect(w, k_ssid, k_secret, now) == BE_OK);
    for (i = 0; i < 20; i++) {
        mock_serve(&mock);
        pf_wpa_pump(w, now);
        if (pf_wpa_connect_phase(w) == 1) break;
    }
    CHECK(pf_wpa_connect_phase(w) == 1);
    now += 20000;
    for (i = 0; i < 6; i++) {
        mock_serve(&mock);
        pf_wpa_pump(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_UNREACHABLE);
    CHECK(!creds_exist(cfg));
    CHECK(pf_network_up_count() == ups);
    pf_wpa_free(w);
    mock_close(&mock);
}

static void test_absent_and_timeout(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 700000;
    struct timespec a, b;
    int64_t us;
    int done = 0, n = 0;
    be_wifi_ap_t aps[8];
    snprintf(cfg, sizeof cfg, "%s/gone", root);
    snprintf(run, sizeof run, "%s/gone-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/gone.sock", root);
    snprintf(resolv, sizeof resolv, "%s/gone.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    pf_config_set_dir(cfg);
    w = pf_wpa_new();
    pf_wpa_set_paths(w, ctrl, run, resolv);
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_ERR);
    CHECK(pf_wpa_radio_down(w) == 1);
    now += 2000;
    pf_wpa_pump(w, now);
    CHECK(pf_wpa_radio_down(w) == 1);
    CHECK(mock_bind(&mock, ctrl) == 0);
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    drive(w, &mock, now, 8);
    CHECK(pf_wpa_scan_poll(w, now, &done, aps, 8, &n) == BE_OK && done == 1 && n > 0);

    mock_close(&mock);
    CHECK(pf_wpa_scan_start(w, BE_SCAN_ACTIVE, now) == BE_OK);
    pf_wpa_pump(w, now);
    CHECK(pf_wpa_radio_down(w) == 1);
    now += 2000;
    CHECK(mock_bind(&mock, ctrl) == 0);
    pf_wpa_pump(w, now);
    drive(w, &mock, now, 4);
    CHECK(pf_wpa_radio_down(w) == 0);
    done = 0;
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    drive(w, &mock, now, 8);
    CHECK(pf_wpa_scan_poll(w, now, &done, aps, 8, &n) == BE_OK && done == 1);

    mock.mode = M_SILENT;
    CHECK(pf_wpa_scan_start(w, BE_SCAN_ACTIVE, now) == BE_OK);
    clock_gettime(CLOCK_MONOTONIC, &a);
    pf_wpa_pump(w, now);
    clock_gettime(CLOCK_MONOTONIC, &b);
    us = (b.tv_sec - a.tv_sec) * 1000000 + (b.tv_nsec - a.tv_nsec) / 1000;
    CHECK(us < 50000);
    now += 2000;
    pf_wpa_pump(w, now);
    CHECK(pf_wpa_scan_poll(w, now, &done, aps, 8, &n) == BE_ERR);
    mock_drain(&mock);

    mock.mode = M_PASSIVE;
    mock.passive_fails_left = 1;
    now += 1000;
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    drive(w, &mock, now, 10);
    done = 0;
    CHECK(pf_wpa_scan_poll(w, now, &done, aps, 8, &n) == BE_OK && done == 1 && n > 0);

    pf_wpa_free(w);
    mock_close(&mock);
    CHECK(no_listener());
}

void test_wpa(int *n, int *fail) {
    char root[] = "/tmp/pf1007-wpa-XXXXXX";
    g_n = n;
    g_fail = fail;
    if (!mkdtemp(root)) {
        perror("mkdtemp");
        (*g_fail)++;
        return;
    }
    test_parser();
    test_scan_and_connect(root);
    test_wrong_and_missing(root);
    test_resolv_timeout(root);
    test_absent_and_timeout(root);
}
