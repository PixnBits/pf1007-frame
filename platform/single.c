#define _GNU_SOURCE
#include "single.h"

#include "supervise.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int g_fd = -1;

#ifdef PF_TEST
static int g_wait_ms = 3000;
static char g_lock_path[640];

void pf_single_test_set_wait_ms(int ms) {
    if (ms < 0) ms = 0;
    g_wait_ms = ms;
}

void pf_single_test_set_lock_path(const char *path) {
    int w;
    g_lock_path[0] = 0;
    if (!path || !path[0]) return;
    w = snprintf(g_lock_path, sizeof g_lock_path, "%s", path);
    if (w < 0 || (size_t)w >= sizeof g_lock_path) g_lock_path[0] = 0;
}

void pf_single_test_release(void) {
    if (g_fd >= 0) close(g_fd);
    g_fd = -1;
}

void pf_single_test_reset(void) {
    g_wait_ms = 3000;
    g_lock_path[0] = 0;
    pf_single_test_release();
}
#endif

static int wait_ms(void) {
#ifdef PF_TEST
    return g_wait_ms;
#else
    return 3000;
#endif
}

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
    while (nanosleep(&ts, &ts) != 0) {
        if (errno != EINTR) return;
    }
}

static int lock_busy(int err) {
    return err == EWOULDBLOCK || err == EAGAIN;
}

static int refuse(int fd, int busy) {
    if (fd >= 0) close(fd);
    if (busy)
        fprintf(stderr, "%s\n", pf_exit_line(PF_EXIT_RUNNING));
    else
        fprintf(stderr, "pf1007: ui lock refused\n");
    fflush(stderr);
    return PF_EXIT_RUNNING;
}

static int lock_path(char *out, size_t n) {
    const char *src = "/run/pf1007/ui.lock";
    int w;
#ifdef PF_TEST
    if (g_lock_path[0]) src = g_lock_path;
#endif
    w = snprintf(out, n, "%s", src);
    if (w < 0 || (size_t)w >= n) return -1;
    return 0;
}

/* Diagnostic only. A short write still leaves the lock held. */
static void write_pid(int fd) {
    char body[64];
    int n;
    size_t off = 0;
    n = snprintf(body, sizeof body, "pid=%ld\n", (long)getpid());
    if (n < 1 || (size_t)n >= sizeof body) return;
    if (ftruncate(fd, 0) != 0) return;
    if (lseek(fd, 0, SEEK_SET) < 0) return;
    while (off < (size_t)n) {
        ssize_t w = write(fd, body + off, (size_t)n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (w == 0) return;
        off += (size_t)w;
    }
}

int pf_single_acquire(void) {
    char path[640];
    struct stat st;
    int fd;
    int slice = 50;
    int64_t start;
    int64_t limit;
    int budget;

    if (lock_path(path, sizeof path) != 0) return refuse(-1, 0);
    fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return refuse(-1, 0);
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid())
        return refuse(fd, 0);

    budget = wait_ms();
    start = mono_ms();
    limit = start + (int64_t)budget;
    for (;;) {
        int64_t now;
        int left;
        if (flock(fd, LOCK_EX | LOCK_NB) == 0) break;
        if (errno == EINTR) continue;
        if (!lock_busy(errno)) return refuse(fd, 0);
        now = mono_ms();
        if (now >= limit) return refuse(fd, 1);
        left = (int)(limit - now);
        if (left > slice) left = slice;
        sleep_ms(left);
    }

    /* Pin 0600 against a wide umask. The lock stays held if this fails. */
    (void)fchmod(fd, 0600);
    write_pid(fd);
    if (g_fd >= 0 && g_fd != fd) close(g_fd);
    g_fd = fd;
    return 0;
}
