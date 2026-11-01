#define _GNU_SOURCE
#include "fake_wpa.h"

#include <fcntl.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "tmp_sweep.h"

/* Serve between send and recv. A blocking recv before serve never returns. */
/* Bind a pathname before sendto. An unbound unix datagram has no address
   the fake can reply to, so recv comes back EAGAIN. */
static int talk(fake_wpa_t *w, const char *path, const char *cmd, char *buf, size_t cap) {
    int fd;
    struct sockaddr_un addr, local;
    char local_path[108];
    ssize_t n;
    int nw;
    fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    memset(&local, 0, sizeof local);
    local.sun_family = AF_UNIX;
    nw = snprintf(local_path, sizeof local_path, "%s.cli", path);
    if (nw < 1 || nw >= (int)sizeof local.sun_path) {
        close(fd);
        return -1;
    }
    memcpy(local.sun_path, local_path, (size_t)nw + 1);
    unlink(local_path);
    if (bind(fd, (struct sockaddr *)&local, sizeof local) != 0) {
        close(fd);
        return -1;
    }
    if (fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
        close(fd);
        unlink(local_path);
        return -1;
    }
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
    if (sendto(fd, cmd, strlen(cmd), 0, (struct sockaddr *)&addr, sizeof addr) < 0) {
        close(fd);
        unlink(local_path);
        return -1;
    }
    fake_wpa_serve(w);
    n = recv(fd, buf, cap - 1, 0);
    close(fd);
    unlink(local_path);
    if (n < 0) return -1;
    buf[n] = 0;
    return 0;
}

static int bump_re(const char *path) {
    static time_t base;
    struct timespec ts[2];
    if (!path) return -1;
    if (base == 0) base = time(NULL) + 100;
    base += 10;
    ts[0].tv_sec = base;
    ts[0].tv_nsec = 0;
    ts[1] = ts[0];
    return utimensat(AT_FDCWD, path, ts, 0);
}

/* Priority digit for the network block that contains ssid=<hex>. -1 if absent. */
static int prio_of(const char *text, const char *ssid_hex) {
    const char *p;
    const char *q;
    const char *next;
    char needle[80];
    if (!text || !ssid_hex) return -1;
    snprintf(needle, sizeof needle, "ssid=%s", ssid_hex);
    p = strstr(text, needle);
    if (!p) return -1;
    next = strstr(p + 1, "\nnetwork={");
    q = strstr(p, "priority=");
    if (!q || (next && q > next)) return -1;
    if (strncmp(q, "priority=2", 10) == 0) return 2;
    if (strncmp(q, "priority=1", 10) == 0) return 1;
    return -1;
}

/* uid-substituted wpa-gen. The real script refuses unless PASSWD and DIR_UID match. */
static int run_wpa_gen(const char *in, char *out, size_t cap) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-gen-XXXXXX") != 0) dir[0] = 0;
    char passwd[256];
    char script[256];
    char genout[256];
    char cmd[1600];
    FILE *f;
    int st;
    size_t n;
    unsigned me;
    if (!in || !out || cap < 2) return -1;
    out[0] = 0;
    if (!mkdtemp(dir)) return -1;
    me = (unsigned)getuid();
    snprintf(passwd, sizeof passwd, "%s/passwd", dir);
    snprintf(script, sizeof script, "%s/wg.sh", dir);
    snprintf(genout, sizeof genout, "%s/wpa.conf", dir);
    f = fopen(passwd, "w");
    if (!f) return -1;
    fprintf(f, "pf1007:x:%u:%u::/:/bin/false\n", me, me);
    if (fclose(f) != 0) return -1;
    if (chmod(in, 0600) != 0) return -1;
    snprintf(cmd, sizeof cmd,
             "sed 's#^PASSWD=/etc/passwd; WANT_USER=pf1007; DIR_UID=0;#"
             "PASSWD=%s; WANT_USER=pf1007; DIR_UID=%u;#' "
             "tools/frame/wpa-gen.sh > '%s' && chmod 700 '%s' && "
             "timeout 5 sh '%s' '%s' '%s'",
             passwd, me, script, script, script, in, genout);
    st = system(cmd);
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) return -1;
    f = fopen(genout, "r");
    if (!f) return -1;
    n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = 0;
    return 0;
}

static void test_fake_priority_fallback(int *n, int *fail) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-fakewpa-fb-XXXXXX") != 0) dir[0] = 0;
    char ctrl[160], conf[160], re[160];
    const char *psk =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const char *lab = "7066313030372d6c6162";
    const char *guest = "6578616d706c652d6775657374";
    fake_wpa_t *w;
    FILE *f;
    int i;
#define CHECK(cond) do { \
    (*n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*fail)++; \
    } \
} while (0)
    CHECK(mkdtemp(dir) != NULL);
    snprintf(ctrl, sizeof ctrl, "%s/wlan0", dir);
    snprintf(conf, sizeof conf, "%s/wifi.conf", dir);
    snprintf(re, sizeof re, "%s/wpa-reapply", dir);
    w = fake_wpa_open(ctrl, conf, re);
    CHECK(w != NULL);
    if (!w) return;
    fake_wpa_set_dbm(w, "pf1007-lab", -70);
    fake_wpa_set_dbm(w, "example-guest", -30);
    f = fopen(conf, "w");
    CHECK(f != NULL);
    if (f) {
        fprintf(f,
                "v=1\n"
                "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\nchosen=1\n"
                "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\n",
                lab, psk, guest, psk);
        fclose(f);
    }
    f = fopen(re, "w");
    if (f) fclose(f);
    CHECK(bump_re(re) == 0);
    fake_wpa_serve(w);
    CHECK(strcmp(fake_wpa_current_ssid(w), "pf1007-lab") == 0);
    CHECK(fake_wpa_net_count(w) == 2);
    for (i = 0; i < fake_wpa_net_count(w); i++)
        CHECK(fake_wpa_net_disabled(w, i) == 0);
    fake_wpa_set_visible(w, "pf1007-lab", 0);
    fake_wpa_serve(w);
    CHECK(strcmp(fake_wpa_current_ssid(w), "example-guest") == 0);
    for (i = 0; i < fake_wpa_net_count(w); i++)
        CHECK(fake_wpa_net_disabled(w, i) == 0);
    fake_wpa_close(w);
#undef CHECK
}

static void test_fake_priority_none_disabled(int *n, int *fail) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-fakewpa-nd-XXXXXX") != 0) dir[0] = 0;
    char ctrl[160], conf[160], re[160];
    const char *psk =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    fake_wpa_t *w;
    FILE *f;
    int i;
#define CHECK(cond) do { \
    (*n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*fail)++; \
    } \
} while (0)
    CHECK(mkdtemp(dir) != NULL);
    snprintf(ctrl, sizeof ctrl, "%s/wlan0", dir);
    snprintf(conf, sizeof conf, "%s/wifi.conf", dir);
    snprintf(re, sizeof re, "%s/wpa-reapply", dir);
    w = fake_wpa_open(ctrl, conf, re);
    CHECK(w != NULL);
    if (!w) return;
    f = fopen(conf, "w");
    CHECK(f != NULL);
    if (f) {
        fprintf(f,
                "v=1\n"
                "network\nssid_hex=7066313030372d6c6162\nkey_mgmt=WPA-PSK\npsk=%s\nchosen=1\n"
                "network\nssid_hex=6578616d706c652d6775657374\nkey_mgmt=NONE\n",
                psk);
        fclose(f);
    }
    f = fopen(re, "w");
    if (f) fclose(f);
    CHECK(bump_re(re) == 0);
    fake_wpa_serve(w);
    CHECK(strcmp(fake_wpa_current_ssid(w), "pf1007-lab") == 0);
    CHECK(fake_wpa_net_count(w) == 2);
    for (i = 0; i < 2; i++) CHECK(fake_wpa_net_disabled(w, i) == 0);
    /* A direct select still disables the others. Reconfigure enables them all. */
    {
        char buf[64];
        CHECK(talk(w, ctrl, "SELECT_NETWORK 0", buf, sizeof buf) == 0);
        CHECK(fake_wpa_net_disabled(w, 1) == 1);
        CHECK(talk(w, ctrl, "RECONFIGURE", buf, sizeof buf) == 0);
        CHECK(fake_wpa_net_disabled(w, 0) == 0);
        CHECK(fake_wpa_net_disabled(w, 1) == 0);
        CHECK(strcmp(fake_wpa_current_ssid(w), "pf1007-lab") == 0);
    }
    fake_wpa_close(w);
#undef CHECK
}

static void test_fake_priority_reboot(int *n, int *fail) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-fakewpa-rb-XXXXXX") != 0) dir[0] = 0;
    char ctrl[160], conf[160], re[160];
    char gen[4096];
    const char *psk =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const char *lab = "7066313030372d6c6162";
    const char *guest = "6578616d706c652d6775657374";
    fake_wpa_t *w;
    FILE *f;
    int i;
#define CHECK(cond) do { \
    (*n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*fail)++; \
    } \
} while (0)
    CHECK(mkdtemp(dir) != NULL);
    snprintf(ctrl, sizeof ctrl, "%s/wlan0", dir);
    snprintf(conf, sizeof conf, "%s/wifi.conf", dir);
    snprintf(re, sizeof re, "%s/wpa-reapply", dir);
    f = fopen(conf, "w");
    CHECK(f != NULL);
    if (f) {
        fprintf(f,
                "v=1\n"
                "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\nchosen=1\n"
                "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\n",
                lab, psk, guest, psk);
        fclose(f);
    }
    CHECK(run_wpa_gen(conf, gen, sizeof gen) == 0);
    CHECK(prio_of(gen, lab) == 2);
    CHECK(prio_of(gen, guest) == 1);
    CHECK(strstr(gen, psk) != NULL);
    w = fake_wpa_open(ctrl, conf, re);
    CHECK(w != NULL);
    if (!w) return;
    fake_wpa_ignore_marker(w, 1);
    fake_wpa_set_dbm(w, "pf1007-lab", -70);
    fake_wpa_set_dbm(w, "example-guest", -30);
    fake_wpa_reboot(w);
    CHECK(strcmp(fake_wpa_current_ssid(w), "pf1007-lab") == 0);
    CHECK(fake_wpa_loaded(w) == 2);
    for (i = 0; i < fake_wpa_net_count(w); i++)
        CHECK(fake_wpa_net_disabled(w, i) == 0);
    fake_wpa_close(w);
#undef CHECK
}

void test_fake_wpa(int *n, int *fail) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-fakewpa-XXXXXX") != 0) dir[0] = 0;
    char ctrl[160], conf[160], re[160];
    char buf[256];
    fake_wpa_t *w;
    const char *hex =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    FILE *f;
#define CHECK(cond) do { \
    (*n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*fail)++; \
    } \
} while (0)
    CHECK(mkdtemp(dir) != NULL);
    snprintf(ctrl, sizeof ctrl, "%s/wlan0", dir);
    snprintf(conf, sizeof conf, "%s/wifi.conf", dir);
    snprintf(re, sizeof re, "%s/wpa-reapply", dir);
    w = fake_wpa_open(ctrl, conf, re);
    CHECK(w != NULL);
    if (!w) return;
    CHECK(talk(w, ctrl, "SET_NETWORK 0 psk \"example-pass-123\"", buf, sizeof buf) == 0);
    CHECK(strncmp(buf, "FAIL", 4) == 0);
    CHECK(strstr(fake_wpa_log(w), FAKE_WPA_PSK_LOG) != NULL);
    CHECK(talk(w, ctrl, "SET_NETWORK 0 psk 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
               buf, sizeof buf) == 0);
    CHECK(strncmp(buf, "OK", 2) == 0);
    CHECK(talk(w, ctrl, "ADD_NETWORK", buf, sizeof buf) == 0);
    CHECK(strncmp(buf, "0", 1) == 0);
    CHECK(talk(w, ctrl, "SET_NETWORK 0 ssid 536d69746820486f6d65", buf, sizeof buf) == 0);
    CHECK(talk(w, ctrl, "SET_NETWORK 0 psk 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
               buf, sizeof buf) == 0);
    CHECK(talk(w, ctrl, "SELECT_NETWORK 0", buf, sizeof buf) == 0);
    CHECK(strncmp(buf, "OK", 2) == 0);
    CHECK(talk(w, ctrl, "STATUS", buf, sizeof buf) == 0);
    CHECK(strstr(buf, "wpa_state=COMPLETED") != NULL);
    CHECK(strstr(buf, "ssid=Smith Home") != NULL);
    CHECK(talk(w, ctrl, "STATUS", buf, sizeof buf) == 0);
    CHECK(strstr(buf, "ssid=Smith Home") != NULL);
    f = fopen(conf, "w");
    CHECK(f != NULL);
    if (f) {
        fputs("v=1\n"
              "network\n"
              "ssid_hex=536d69746820486f6d65\n"
              "key_mgmt=WPA-PSK\n"
              "psk=not-hex\n"
              "\n"
              "network\n"
              "ssid_hex=4e4554474541522d3432\n"
              "key_mgmt=WPA-PSK\n"
              "psk=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n",
              f);
        fclose(f);
    }
    f = fopen(re, "w");
    CHECK(f != NULL);
    if (f) fclose(f);
    fake_wpa_serve(w);
    CHECK(strstr(fake_wpa_log(w), "wpa-gen skip block 1 psk") != NULL);
    CHECK(fake_wpa_loaded(w) == 1);
    CHECK(strcmp(fake_wpa_loaded_ssid(w, 0), "NETGEAR-42") == 0);
    CHECK(talk(w, ctrl, "STATUS", buf, sizeof buf) == 0);
    CHECK(strstr(buf, "wpa_state=COMPLETED") != NULL);
    CHECK(strstr(buf, "ssid=NETGEAR-42") != NULL);
    /* A reboot with no wifi.conf is not associated. A saved block returns. */
    unlink(conf);
    fake_wpa_reboot(w);
    CHECK(fake_wpa_loaded(w) == 0);
    CHECK(talk(w, ctrl, "STATUS", buf, sizeof buf) == 0);
    CHECK(strstr(buf, "wpa_state=DISCONNECTED") != NULL);
    f = fopen(conf, "w");
    CHECK(f != NULL);
    if (f) {
        fputs("v=1\n"
              "network\n"
              "ssid_hex=536d69746820486f6d65\n"
              "key_mgmt=WPA-PSK\n"
              "psk=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n",
              f);
        fclose(f);
    }
    fake_wpa_reboot(w);
    CHECK(fake_wpa_loaded(w) == 1);
    CHECK(strcmp(fake_wpa_loaded_ssid(w, 0), "Smith Home") == 0);
    CHECK(talk(w, ctrl, "STATUS", buf, sizeof buf) == 0);
    CHECK(strstr(buf, "wpa_state=COMPLETED") != NULL);
    (void)hex;
    fake_wpa_close(w);

    /* Equal priority follows signal. SELECT_NETWORK still disables the others.
       A marker does not. Reconfigure enables every network. */
    {
        char dir2[384];
        if (pf_tmp_template(dir2, sizeof dir2, "pf1007-fakewpa2-XXXXXX") != 0) dir2[0] = 0;
        char ctrl2[160], conf2[160], re2[160];
        const char *psk =
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        const char *lab = "7066313030372d6c6162";
        const char *guest = "6578616d706c652d6775657374";
        struct timespec ts[2];
        int i;
        CHECK(mkdtemp(dir2) != NULL);
        snprintf(ctrl2, sizeof ctrl2, "%s/wlan0", dir2);
        snprintf(conf2, sizeof conf2, "%s/wifi.conf", dir2);
        snprintf(re2, sizeof re2, "%s/wpa-reapply", dir2);
        w = fake_wpa_open(ctrl2, conf2, re2);
        CHECK(w != NULL);
        if (w) {
            fake_wpa_set_dbm(w, "pf1007-lab", -70);
            fake_wpa_set_dbm(w, "example-guest", -30);
            f = fopen(conf2, "w");
            CHECK(f != NULL);
            if (f) {
                fprintf(f,
                        "v=1\n"
                        "network\n"
                        "ssid_hex=%s\n"
                        "key_mgmt=WPA-PSK\n"
                        "psk=%s\n"
                        "network\n"
                        "ssid_hex=%s\n"
                        "key_mgmt=WPA-PSK\n"
                        "psk=%s\n",
                        lab, psk, guest, psk);
                fclose(f);
            }
            f = fopen(re2, "w");
            CHECK(f != NULL);
            if (f) fclose(f);
            fake_wpa_serve(w);
            CHECK(fake_wpa_net_count(w) == 2);
            CHECK(strcmp(fake_wpa_net_ssid(w, 0), "pf1007-lab") == 0);
            CHECK(strcmp(fake_wpa_net_ssid(w, 1), "example-guest") == 0);
            CHECK(fake_wpa_net_disabled(w, 0) == 0);
            CHECK(fake_wpa_net_disabled(w, 1) == 0);
            CHECK(strcmp(fake_wpa_current_ssid(w), "example-guest") == 0);
            CHECK(talk(w, ctrl2, "STATUS", buf, sizeof buf) == 0);
            CHECK(strstr(buf, "ssid=example-guest") != NULL);
            CHECK(talk(w, ctrl2, "SELECT_NETWORK 0abc", buf, sizeof buf) == 0);
            CHECK(strncmp(buf, "FAIL", 4) == 0);
            CHECK(strcmp(fake_wpa_current_ssid(w), "example-guest") == 0);
            CHECK(talk(w, ctrl2, "SELECT_NETWORK 0", buf, sizeof buf) == 0);
            CHECK(strncmp(buf, "OK", 2) == 0);
            CHECK(strcmp(fake_wpa_current_ssid(w), "pf1007-lab") == 0);
            CHECK(fake_wpa_net_disabled(w, 0) == 0);
            CHECK(fake_wpa_net_disabled(w, 1) == 1);
            /* Hidden is not a reason to pick a disabled network. */
            fake_wpa_set_visible(w, "pf1007-lab", 0);
            fake_wpa_serve(w);
            CHECK(strcmp(fake_wpa_current_ssid(w), "") == 0);
            CHECK(fake_wpa_net_disabled(w, 1) == 1);
            fake_wpa_set_visible(w, "pf1007-lab", 1);
            CHECK(talk(w, ctrl2, "RECONFIGURE", buf, sizeof buf) == 0);
            CHECK(strncmp(buf, "OK", 2) == 0);
            CHECK(fake_wpa_net_disabled(w, 0) == 0);
            CHECK(fake_wpa_net_disabled(w, 1) == 0);
            CHECK(strcmp(fake_wpa_current_ssid(w), "example-guest") == 0);
            f = fopen(re2, "w");
            CHECK(f != NULL);
            if (f) {
                fprintf(f, "ssid_hex=%s\n", lab);
                fclose(f);
            }
            ts[0].tv_sec = time(NULL) + 10;
            ts[0].tv_nsec = 0;
            ts[1] = ts[0];
            CHECK(utimensat(AT_FDCWD, re2, ts, 0) == 0);
            fake_wpa_serve(w);
            CHECK(strcmp(fake_wpa_current_ssid(w), "example-guest") == 0);
            CHECK(fake_wpa_net_disabled(w, 0) == 0);
            CHECK(fake_wpa_net_disabled(w, 1) == 0);
            f = fopen(conf2, "w");
            CHECK(f != NULL);
            if (f) {
                fprintf(f,
                        "v=1\n"
                        "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\nchosen=1\n"
                        "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\nchosen=1\n",
                        lab, psk, guest, psk);
                fclose(f);
            }
            ts[0].tv_sec += 10;
            ts[1] = ts[0];
            CHECK(utimensat(AT_FDCWD, re2, ts, 0) == 0);
            fake_wpa_serve(w);
            CHECK(strstr(fake_wpa_log(w), "wpa-gen refuse duplicate-chosen") != NULL);
            CHECK(strcmp(fake_wpa_current_ssid(w), "example-guest") == 0);
            CHECK(fake_wpa_loaded(w) == 2);
            for (i = 0; i < 2; i++) CHECK(fake_wpa_net_disabled(w, i) == 0);
            fake_wpa_close(w);
        }
    }
    test_fake_priority_fallback(n, fail);
    test_fake_priority_none_disabled(n, fail);
    test_fake_priority_reboot(n, fail);
#undef CHECK
}
