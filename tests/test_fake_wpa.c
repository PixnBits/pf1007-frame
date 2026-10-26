#define _GNU_SOURCE
#include "fake_wpa.h"

#include <fcntl.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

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

void test_fake_wpa(int *n, int *fail) {
    char dir[] = "/tmp/pf1007-fakewpa-XXXXXX";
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

    /* Equal priority follows signal. A marker or SELECT_NETWORK joins that id
       and disables the others until reconfigure. */
    {
        char dir2[] = "/tmp/pf1007-fakewpa2-XXXXXX";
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
            CHECK(strcmp(fake_wpa_current_ssid(w), "pf1007-lab") == 0);
            CHECK(fake_wpa_net_disabled(w, 1) == 1);
            f = fopen(re2, "w");
            CHECK(f != NULL);
            if (f) fclose(f);
            ts[0].tv_sec += 10;
            ts[1] = ts[0];
            CHECK(utimensat(AT_FDCWD, re2, ts, 0) == 0);
            fake_wpa_serve(w);
            CHECK(fake_wpa_net_disabled(w, 0) == 0);
            CHECK(fake_wpa_net_disabled(w, 1) == 0);
            CHECK(strcmp(fake_wpa_current_ssid(w), "example-guest") == 0);
            for (i = 0; i < 2; i++) CHECK(fake_wpa_loaded(w) == 2);
            fake_wpa_close(w);
        }
    }
#undef CHECK
}
