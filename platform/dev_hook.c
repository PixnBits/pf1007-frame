#ifndef PF_DEV_HOOK
#error "platform/dev_hook.c is dev-build only (-DPF_DEV_HOOK). It is not part of make frame."
#endif

#define _GNU_SOURCE
#include "dev_hook.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

/* used: a first-byte compare folds away at -O2 and the static is dropped,
   so strings(1) would miss the dev-build marker. */
static const char g_mark[] __attribute__((used)) = "pf1007-dev-hook";

static int g_listen = -1;
static int g_client = -1;
static char g_buf[1024];
static int g_len;
static char g_path[108];
static char g_key[8] = "up";
static void (*g_tap)(int x, int y);
static void (*g_text)(const char *utf8);
static void (*g_keyfn)(const char *how);
static const char *(*g_screen)(void);

static void reply_line(int fd, const char *s) {
    char line[512];
    int n;
    if (fd < 0 || !s) return;
    n = snprintf(line, sizeof line, "%s\n", s);
    if (n > 0) {
        ssize_t w = write(fd, line, (size_t)n);
        (void)w;
    }
}

int pf_dev_hook_exec(const char *line, char *reply, size_t cap) {
    const char *p;
    if (!reply || cap < 4) return -1;
    reply[0] = 0;
    if (!line) {
        snprintf(reply, cap, "err");
        return -1;
    }
    while (*line == ' ' || *line == '\t') line++;
    if (strncmp(line, "tap ", 4) == 0) {
        int x = 0, y = 0;
        if (sscanf(line + 4, "%d %d", &x, &y) != 2) {
            snprintf(reply, cap, "err");
            return -1;
        }
        if (g_tap) g_tap(x, y);
        snprintf(reply, cap, "ok");
        return 0;
    }
    if (strncmp(line, "text ", 5) == 0 || strcmp(line, "text") == 0) {
        p = line[4] == ' ' ? line + 5 : "";
        if (g_text) g_text(p);
        snprintf(reply, cap, "ok");
        return 0;
    }
    if (strncmp(line, "key ", 4) == 0) {
        p = line + 4;
        if (strncmp(p, "POWER ", 6) != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
        p += 6;
        if (strcmp(p, "short") != 0 && strcmp(p, "long") != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
        snprintf(g_key, sizeof g_key, "%s", p);
        if (g_keyfn) g_keyfn(p);
        snprintf(reply, cap, "ok");
        return 0;
    }
    if (strcmp(line, "query") == 0) {
        const char *screen = g_screen ? g_screen() : "unknown";
        if (!screen || !screen[0]) screen = "unknown";
        snprintf(reply, cap, "{\"screen\":\"%s\",\"key\":\"%s\"}", screen, g_key);
        return 0;
    }
    snprintf(reply, cap, "err");
    return -1;
}

static void take_lines(void) {
    int i = 0;
    while (i < g_len) {
        if (g_buf[i] != '\n') {
            i++;
            continue;
        }
        g_buf[i] = 0;
        {
            char reply[512];
            pf_dev_hook_exec(g_buf, reply, sizeof reply);
            reply_line(g_client, reply);
        }
        {
            int rest = g_len - (i + 1);
            memmove(g_buf, g_buf + i + 1, (size_t)rest);
            g_len = rest;
            i = 0;
        }
    }
}

int pf_dev_hook_start(const char *dir) {
    struct sockaddr_un addr;
    int fd;
    /* Take the address so the marker stays in the linked binary. */
    __asm__ __volatile__("" : : "r"(g_mark));
    if (!dir || !dir[0]) return -1;
    if (strlen(dir) + strlen("/dev-hook.sock") >= sizeof addr.sun_path) return -1;
    snprintf(g_path, sizeof g_path, "%s/dev-hook.sock", dir);
    unlink(g_path);
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", g_path);
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(fd);
        return -1;
    }
    chmod(g_path, 0600);
    if (listen(fd, 1) != 0) {
        close(fd);
        unlink(g_path);
        return -1;
    }
    g_listen = fd;
    snprintf(g_key, sizeof g_key, "up");
    return 0;
}

void pf_dev_hook_pump(void) {
    int spins;
    if (g_listen < 0) return;
    /* One call must finish a client that already hung up and answer the
       next one-shot connection. nc -U closes between commands. */
    for (spins = 0; spins < 8; spins++) {
        ssize_t n;
        if (g_client < 0) {
            int c = accept(g_listen, NULL, NULL);
            int fl;
            if (c < 0) return;
            fl = fcntl(c, F_GETFL, 0);
            if (fl >= 0) fcntl(c, F_SETFL, fl | O_NONBLOCK);
            g_client = c;
            g_len = 0;
        }
        if (g_len >= (int)sizeof g_buf - 1) {
            close(g_client);
            g_client = -1;
            g_len = 0;
            continue;
        }
        n = read(g_client, g_buf + g_len, sizeof g_buf - 1 - (size_t)g_len);
        if (n < 0 && errno == EINTR) continue;
        if (n == 0 || (n < 0 && errno != EAGAIN)) {
            close(g_client);
            g_client = -1;
            g_len = 0;
            continue;
        }
        if (n > 0) g_len += (int)n;
        take_lines();
        if (n < 0) return;
    }
}

void pf_dev_hook_stop(void) {
    if (g_client >= 0) close(g_client);
    if (g_listen >= 0) close(g_listen);
    g_client = -1;
    g_listen = -1;
    g_len = 0;
    if (g_path[0]) unlink(g_path);
    g_path[0] = 0;
}

void pf_dev_hook_set_tap(void (*fn)(int x, int y)) { g_tap = fn; }
void pf_dev_hook_set_text(void (*fn)(const char *utf8)) { g_text = fn; }
void pf_dev_hook_set_key(void (*fn)(const char *how)) { g_keyfn = fn; }
void pf_dev_hook_set_screen(const char *(*fn)(void)) { g_screen = fn; }
