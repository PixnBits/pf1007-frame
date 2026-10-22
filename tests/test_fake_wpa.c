#define _GNU_SOURCE
#include "fake_wpa.h"

#include <fcntl.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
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
#undef CHECK
}
