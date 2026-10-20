#define _GNU_SOURCE
#include "timepol.h"

#include "clock.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

_Static_assert(sizeof(time_t) >= 8, "time_t is 64-bit");

static time_t g_pending;
static int g_have_pending;

#if !defined(PF_TARGET_FRAME)
static const char *g_floor_path;
static const char *g_helper_path;
static int g_verify = 1;
#endif

void pf_time_test_floor_path(const char *path) {
#if defined(PF_TARGET_FRAME)
    (void)path;
#else
    g_floor_path = (path && path[0]) ? path : NULL;
#endif
}

void pf_time_test_helper_path(const char *path) {
#if defined(PF_TARGET_FRAME)
    (void)path;
#else
    g_helper_path = (path && path[0]) ? path : NULL;
#endif
}

void pf_time_test_verify(int enabled) {
#if defined(PF_TARGET_FRAME)
    (void)enabled;
#else
    g_verify = enabled ? 1 : 0;
#endif
}

void pf_time_pending_store(time_t t) {
    g_pending = t;
    g_have_pending = 1;
}

int pf_time_pending_get(time_t *out) {
    if (!g_have_pending) return -1;
    if (out) *out = g_pending;
    return 0;
}

void pf_time_restart(void) {
    g_have_pending = 0;
    g_pending = 0;
}

static const char *floor_path(void) {
#if !defined(PF_TARGET_FRAME)
    if (g_floor_path && g_floor_path[0]) return g_floor_path;
#endif
    return PF_TIME_FLOOR_PATH;
}

static const char *helper_path(void) {
#if !defined(PF_TARGET_FRAME)
    if (g_helper_path && g_helper_path[0]) return g_helper_path;
#endif
    return PF_TIMESET_PATH;
}

int pf_time_policy(time_t now, time_t proposed, time_t floor, time_t build) {
    time_t upper;
    if (floor < build) floor = build;
    upper = build + (time_t)PF_TIME_HORIZON;
    if (proposed < floor) return PF_TIME_BELOW_FLOOR;
    if (now >= (time_t)PF_TIME_SLACK && proposed < now - (time_t)PF_TIME_SLACK)
        return PF_TIME_BACKWARD;
    if (now < (time_t)PF_TIME_SLACK && proposed < now) return PF_TIME_BACKWARD;
    if (proposed > upper) return PF_TIME_ABOVE;
    return PF_TIME_OK;
}

static void parent_dir(const char *path, char *out, size_t n) {
    const char *slash = strrchr(path, '/');
    size_t len;
    if (!slash || slash == path) {
        snprintf(out, n, "/");
        return;
    }
    len = (size_t)(slash - path);
    if (len + 1 > n) {
        out[0] = 0;
        return;
    }
    memcpy(out, path, len);
    out[len] = 0;
}

int pf_time_floor_read(time_t *out) {
    const char *path = floor_path();
    char buf[64];
    char *end = NULL;
    long long v;
    int fd;
    ssize_t n;
    time_t build = (time_t)PF_SOURCE_DATE_EPOCH;
    if (out) *out = build;
    if (!out) return -1;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = 0;
    errno = 0;
    v = strtoll(buf, &end, 10);
    if (end == buf || errno || v < 0) return 0;
    if (v < (long long)build) v = (long long)build;
    *out = (time_t)v;
    return 0;
}

int pf_time_floor_write(time_t t) {
    const char *path = floor_path();
    char tmp[512], dir[512], body[64];
    time_t cur = 0;
    int fd, dfd, n;
    if (pf_time_floor_read(&cur) != 0) return -1;
    if (t < cur) return 1;
    n = snprintf(body, sizeof body, "%lld\n", (long long)t);
    if (n < 0 || (size_t)n >= sizeof body) return -1;
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return -1;
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    if (write(fd, body, (size_t)n) != n || fsync(fd) != 0) {
        close(fd);
        unlink(tmp);
        return -1;
    }
    if (close(fd) != 0) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    parent_dir(path, dir, sizeof dir);
    dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) {
        fsync(dfd);
        close(dfd);
    }
    return 0;
}

int pf_time_cluster(const time_t *samples, int n, time_t *median) {
    int i, best = 0;
    time_t best_m = 0;
    if (!samples || n < 2 || n > 3) return -1;
    for (i = 0; i < n; i++) {
        time_t tmp[3];
        int tn = 0, j, k;
        for (j = 0; j < n; j++) {
            long long d = (long long)samples[j] - (long long)samples[i];
            if (d < 0) d = -d;
            if (d <= (long long)PF_TIME_AGREE_SEC) tmp[tn++] = samples[j];
        }
        if (tn > best) {
            for (j = 0; j < tn; j++) {
                for (k = j + 1; k < tn; k++) {
                    if (tmp[k] < tmp[j]) {
                        time_t x = tmp[j];
                        tmp[j] = tmp[k];
                        tmp[k] = x;
                    }
                }
            }
            best = tn;
            best_m = tmp[tn / 2];
        }
    }
    if (best < 2) return -1;
    if (median) *median = best_m;
    return best;
}

int pf_ntp_unix(uint32_t ntp_sec, time_t floor, time_t *out) {
    const uint64_t span = 1ULL << 32;
    const uint64_t delta = 2208988800ULL;
    uint64_t era;
    if (floor < 0) return -1;
    for (era = 0; era < 8; era++) {
        uint64_t sum = (uint64_t)ntp_sec + era * span;
        uint64_t unix64;
        if (sum < delta) continue;
        unix64 = sum - delta;
        if (unix64 < (uint64_t)floor) continue;
        if (unix64 >= (uint64_t)floor + span) return -1;
        if (out) *out = (time_t)unix64;
        return 0;
    }
    return -1;
}

int pf_time_exec(time_t proposed) {
    char num[32];
    pid_t pid;
    int status;
    const char *helper = helper_path();
    if (snprintf(num, sizeof num, "%lld", (long long)proposed) >= (int)sizeof num) return -1;
    pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
#if defined(PF_TIMESET_TEST)
        execl(helper, "pf1007-timeset", num, floor_path(), (char *)NULL);
#else
        execl(helper, "pf1007-timeset", num, (char *)NULL);
#endif
        _exit(127);
    }
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != PF_TIMESET_STEPPED) return -1;
    return 0;
}

/* The helper links this file without clock.c. Host tests use the clock hook.
   The frame image reads CLOCK_REALTIME here; production has no hook. */
static time_t policy_now(void) {
#if defined(PF_TARGET_FRAME)
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return ts.tv_sec;
#else
    return pf_clock_now();
#endif
}

static int floor_raise(time_t verified) {
    char num[32];
    pid_t pid;
    int status, code;
    const char *helper = helper_path();
    if (snprintf(num, sizeof num, "%lld", (long long)verified) >= (int)sizeof num) return -1;
    pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
#if defined(PF_TIMESET_TEST)
        execl(helper, "pf1007-timeset", "floor", num, floor_path(), (char *)NULL);
#else
        execl(helper, "pf1007-timeset", "floor", num, (char *)NULL);
#endif
        _exit(127);
    }
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (!WIFEXITED(status)) return -1;
    code = WEXITSTATUS(status);
    if (code != PF_TIMESET_FLOOR_WRITTEN && code != PF_TIMESET_FLOOR_UNCHANGED) return -1;
    return 0;
}

void pf_time_on_tls(int ok, time_t not_before) {
    time_t build, upper, now;
    if (!ok) return;
#if !defined(PF_TARGET_FRAME)
    if (!g_verify) return;
#endif
    build = (time_t)PF_SOURCE_DATE_EPOCH;
    upper = build + (time_t)PF_TIME_HORIZON;
    now = policy_now();
    /* Not confirmed. Leave the pending step, and do not write the floor. */
    if (not_before < build || not_before > upper || not_before > now) return;
    /* Confirmed. Clear the pending step before the helper runs so the
       floor file is not written while that step is still pending.
       The value is not_before, never the clock. */
    g_have_pending = 0;
    g_pending = 0;
    (void)floor_raise(not_before);
}
