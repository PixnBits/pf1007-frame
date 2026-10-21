#define _GNU_SOURCE
#include "dev_hook.h"

#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int g_x, g_y, g_taps;
static char g_text[64];
static char g_how[16];
static const char *screen_fn(void) { return "01-welcome"; }
static void on_tap(int x, int y) { g_x = x; g_y = y; g_taps++; }
static void on_text(const char *s) { snprintf(g_text, sizeof g_text, "%s", s ? s : ""); }
static void on_key(const char *how) { snprintf(g_how, sizeof g_how, "%s", how ? how : ""); }

static int roundtrip(const char *path, const char *cmd, char *buf, size_t cap) {
    int fd;
    struct sockaddr_un addr;
    ssize_t n;
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(fd);
        return -1;
    }
    if (write(fd, cmd, strlen(cmd)) < 0) {
        close(fd);
        return -1;
    }
    pf_dev_hook_pump();
    {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        if (poll(&pfd, 1, 1000) <= 0) {
            close(fd);
            return -1;
        }
    }
    n = read(fd, buf, cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = 0;
    return 0;
}

void test_dev_hook(int *n, int *fail) {
    char dir[] = "/tmp/pf1007-hook-XXXXXX";
    char path[160];
    char buf[256];
#define CHECK(cond) do { \
    (*n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*fail)++; \
    } \
} while (0)
    CHECK(mkdtemp(dir) != NULL);
    snprintf(path, sizeof path, "%s/dev-hook.sock", dir);
    pf_dev_hook_set_screen(screen_fn);
    pf_dev_hook_set_tap(on_tap);
    pf_dev_hook_set_text(on_text);
    pf_dev_hook_set_key(on_key);
    CHECK(pf_dev_hook_start(dir) == 0);
    CHECK(roundtrip(path, "query\n", buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "{\"screen\":\"01-welcome\",\"key\":\"up\"}\n") == 0);
    CHECK(roundtrip(path, "tap 12 34\n", buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "ok\n") == 0);
    CHECK(g_taps == 1 && g_x == 12 && g_y == 34);
    CHECK(roundtrip(path, "text hi\n", buf, sizeof buf) == 0);
    CHECK(strcmp(g_text, "hi") == 0);
    CHECK(roundtrip(path, "key POWER short\n", buf, sizeof buf) == 0);
    CHECK(strcmp(g_how, "short") == 0);
    CHECK(roundtrip(path, "query\n", buf, sizeof buf) == 0);
    CHECK(strstr(buf, "\"key\":\"short\"") != NULL);
    pf_dev_hook_stop();
#undef CHECK
}
