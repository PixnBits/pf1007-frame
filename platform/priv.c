#define _POSIX_C_SOURCE 200809L
#include "priv.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static char g_dir[512];
static int g_dir_set;
static int g_timeout_ms = 5000;
static unsigned g_id;
static int g_busy;
static pf_priv_hook_fn g_hook;
static void *g_hook_ud;

static const char *run_dir(void) {
    const char *env;
    if (g_dir_set && g_dir[0]) return g_dir;
    env = getenv("PF_RUN_DIR");
    if (env && env[0]) return env;
    return "/run/pf1007";
}

void pf_priv_set_dir(const char *dir) {
    if (!dir || !dir[0]) {
        g_dir_set = 0;
        g_dir[0] = 0;
        return;
    }
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    g_dir_set = 1;
}

const char *pf_priv_dir(void) { return run_dir(); }

void pf_priv_set_timeout_ms(int ms) {
    if (ms < 0) g_timeout_ms = 5000;
    else g_timeout_ms = ms;
}

const char *pf_priv_verb_name(pf_priv_verb_t verb) {
    if (verb == PF_PRIV_POWEROFF) return "poweroff";
    if (verb == PF_PRIV_ROLLBACK) return "rollback";
    return "reboot";
}

void pf_priv_test_hook(pf_priv_hook_fn fn, void *ud) {
    g_hook = fn;
    g_hook_ud = ud;
}

unsigned pf_priv_last_id(void) { return g_id; }

static int64_t mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

static void sleep_ms(int ms) {
    struct timespec ts;
    if (ms < 1) return;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

/* The directory must already exist. A missing /run/pf1007 is a failure. */
static int dir_ready(const char *dir) {
    struct stat st;
    if (!dir || !dir[0]) return 0;
    if (stat(dir, &st) != 0) return 0;
    return S_ISDIR(st.st_mode) ? 1 : 0;
}

static int write_atomic(const char *dir, const char *name, const char *body, size_t len) {
    char full[768];
    char tmp[800];
    int fd = -1;
    int dfd = -1;
    size_t off = 0;
    int rc = -1;
    int n;

    n = snprintf(full, sizeof full, "%s/%s", dir, name);
    if (n < 0 || (size_t)n >= sizeof full) return -1;
    n = snprintf(tmp, sizeof tmp, "%s/.%s.tmp.%ld", dir, name, (long)getpid());
    if (n < 0 || (size_t)n >= sizeof tmp) return -1;
    fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
    if (fd < 0) {
        n = snprintf(tmp, sizeof tmp, "%s/.%s.tmp.%ld.%u", dir, name, (long)getpid(), g_id);
        if (n < 0 || (size_t)n >= sizeof tmp) return -1;
        fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
        if (fd < 0) return -1;
    }
    while (off < len) {
        ssize_t w = write(fd, body + off, len - off);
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
    if (rename(tmp, full) != 0) goto out;
    tmp[0] = 0;
    dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd < 0) goto out;
    if (fsync(dfd) != 0) goto out;
    rc = 0;
out:
    if (fd >= 0) close(fd);
    if (dfd >= 0) close(dfd);
    if (tmp[0] && rc != 0) unlink(tmp);
    return rc;
}

static int ack_matches(const char *dir, unsigned id, int *failed) {
    char path[768];
    char buf[256];
    char *line;
    char *save = NULL;
    int fd;
    int got_id = 0;
    int saw_id = 0;
    int result_ok = 0;
    int result_bad = 0;
    size_t off = 0;
    int n;

    if (failed) *failed = 0;
    n = snprintf(path, sizeof path, "%s/priv-ack", dir);
    if (n < 0 || (size_t)n >= sizeof path) return 0;
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    while (off + 1 < sizeof buf) {
        ssize_t r = read(fd, buf + off, sizeof buf - 1 - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return 0;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    close(fd);
    buf[off] = 0;
    line = strtok_r(buf, "\n", &save);
    while (line) {
        if (strncmp(line, "id=", 3) == 0) {
            unsigned v = 0;
            const char *p = line + 3;
            saw_id = 1;
            while (*p >= '0' && *p <= '9') {
                v = v * 10u + (unsigned)(*p - '0');
                p++;
            }
            got_id = (v == id && *p == 0) ? 1 : 0;
        } else if (strncmp(line, "result=", 7) == 0) {
            if (strcmp(line + 7, "ok") == 0) result_ok = 1;
            else result_bad = 1;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    if (!saw_id || !got_id) return 0;
    if (result_ok && !result_bad) return 1;
    if (result_bad && failed) *failed = 1;
    return 0;
}

int pf_priv_request(pf_priv_verb_t verb, const char *slot) {
    const char *dir;
    const char *name;
    char body[192];
    int n;
    int64_t start;
    int64_t deadline;
    int failed = 0;

    if (g_busy) return -1;
    if (verb != PF_PRIV_REBOOT && verb != PF_PRIV_POWEROFF && verb != PF_PRIV_ROLLBACK)
        return -1;
    name = pf_priv_verb_name(verb);
    if (verb == PF_PRIV_ROLLBACK) {
        if (!slot || (strcmp(slot, "a") != 0 && strcmp(slot, "b") != 0)) return -1;
    } else {
        slot = NULL;
    }
    dir = run_dir();
    if (!dir_ready(dir)) {
        fprintf(stderr, "pf1007: priv request not written\n");
        return -1;
    }
    g_busy = 1;
    if (g_id == 0) g_id = 1;
    else g_id++;
    if (slot)
        n = snprintf(body, sizeof body, "id=%u\nverb=%s\nslot=%s\n", g_id, name, slot);
    else
        n = snprintf(body, sizeof body, "id=%u\nverb=%s\n", g_id, name);
    if (n < 0 || (size_t)n >= sizeof body || write_atomic(dir, "priv-request", body, (size_t)n) != 0) {
        fprintf(stderr, "pf1007: priv request not written\n");
        g_busy = 0;
        return -1;
    }
    if (g_hook) g_hook(g_id, name, slot ? slot : "", g_hook_ud);
    start = mono_ms();
    deadline = start + g_timeout_ms;
    for (;;) {
        if (ack_matches(dir, g_id, &failed)) {
            g_busy = 0;
            return 0;
        }
        if (failed) {
            fprintf(stderr, "pf1007: priv ack rejected\n");
            g_busy = 0;
            return -1;
        }
        if (mono_ms() >= deadline) break;
        sleep_ms(20);
    }
    fprintf(stderr, "pf1007: priv ack timeout\n");
    g_busy = 0;
    return -1;
}
