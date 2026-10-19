#define _POSIX_C_SOURCE 200809L
#include "ready.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef PF_BUILD_SHA
#define PF_BUILD_SHA "unknown"
#endif

static char g_dir[512];
static int g_dir_set;
static int g_dev_only;
static int g_servicing;
static int g_wrote;
static int g_logged;

const char *pf_ready_build_sha(void) { return PF_BUILD_SHA; }

void pf_ready_set_dir(const char *dir) {
    if (!dir || !dir[0]) return;
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    g_dir_set = 1;
}

void pf_ready_set_dev_only(int on) { g_dev_only = on ? 1 : 0; }

void pf_ready_set_servicing(int on) { g_servicing = on ? 1 : 0; }

int pf_ready_is_up(void) { return g_wrote; }

static const char *run_dir(void) {
    const char *env;
    if (g_dir_set) return g_dir;
    env = getenv("PF_RUN_DIR");
    if (env && env[0]) return env;
    return "/run/pf1007";
}

const char *pf_ready_dir(void) { return run_dir(); }

static int ready_path(char *out, size_t n) {
    int w = snprintf(out, n, "%s/pf1007-ui.ready", run_dir());
    if (w < 0 || (size_t)w >= n) return -1;
    return 0;
}

void pf_ready_on_exit(void) {
    char path[640];
    g_wrote = 0;
    g_logged = 0;
    if (ready_path(path, sizeof path) != 0) return;
    if (unlink(path) != 0 && errno != ENOENT) {
        fprintf(stderr, "pf1007: ready unlink failed\n");
    }
}

static void log_once(void) {
    if (g_logged) return;
    g_logged = 1;
    fprintf(stderr, "pf1007: ready file not written\n");
}

int pf_ready_on_present(int past_handoff) {
    char path[640];
    char tmp[700];
    char body[256];
    char parent[640];
    struct timespec ts;
    int64_t ms;
    int n;
    int fd = -1;
    int dfd = -1;
    size_t off = 0;
    int rc = -1;

#ifdef PF_SCREENSHOTS
    (void)past_handoff;
    return 0;
#else
    if (g_dev_only || !past_handoff || !g_servicing) return 0;
    if (g_wrote) return 0;
    if (ready_path(path, sizeof path) != 0) {
        log_once();
        return -1;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        log_once();
        return -1;
    }
    ms = (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
    n = snprintf(body, sizeof body, "pid=%ld\nmono_ms=%lld\nbuild=%s\n",
                 (long)getpid(), (long long)ms, PF_BUILD_SHA);
    if (n < 0 || (size_t)n >= sizeof body) {
        log_once();
        return -1;
    }

    snprintf(parent, sizeof parent, "%s", run_dir());
    snprintf(tmp, sizeof tmp, "%s/.pf1007-ui.ready.tmp.%ld", parent, (long)getpid());
    fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
    if (fd < 0) {
        snprintf(tmp, sizeof tmp, "%s/.pf1007-ui.ready.tmp.%ld.%d", parent,
                 (long)getpid(), n);
        fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
        if (fd < 0) {
            log_once();
            return -1;
        }
    }
    while (off < (size_t)n) {
        ssize_t w = write(fd, body + off, (size_t)n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            goto out;
        }
        off += (size_t)w;
    }
    if (fsync(fd) != 0) goto out;
    if (close(fd) != 0) {
        fd = -1;
        goto out;
    }
    fd = -1;
    if (rename(tmp, path) != 0) goto out;
    tmp[0] = 0;
    dfd = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd < 0) goto out;
    if (fsync(dfd) != 0) goto out;
    g_wrote = 1;
    rc = 1;

out:
    if (fd >= 0) close(fd);
    if (dfd >= 0) close(dfd);
    if (tmp[0] && rc != 1) unlink(tmp);
    if (rc != 1) log_once();
    return rc;
#endif
}
