#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "timepol.h"

#include "clock.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/capability.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

_Static_assert(CAP_SYS_TIME == 25, "CAP_SYS_TIME is bit 25");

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

int pf_time_floor_dir_ok(uid_t euid, uid_t dir_uid, unsigned mode) {
    /* Sticky (01000): only the file owner or the directory owner can unlink
       or rename a name. Without it, a group or other writer can swap the
       temp name for a symlink between create and rename. */
    if (euid == 0 && dir_uid != 0) return 0;
    if ((mode & (S_IWGRP | S_IWOTH)) != 0 && (mode & S_ISVTX) == 0) return 0;
    return 1;
}

/* 1 if base is a symlink, 0 if it is absent or a regular file, -1 otherwise. */
static int floor_target_kind(int dfd, const char *base) {
    struct stat st;
    if (fstatat(dfd, base, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT) return 0;
        return -1;
    }
    if (S_ISLNK(st.st_mode)) return 1;
    if (!S_ISREG(st.st_mode)) return -1;
    return 0;
}

int pf_time_floor_write(time_t t) {
    const char *path = floor_path();
    const char *base;
    char dir[512], tmpname[256], body[64];
    time_t cur = 0;
    struct stat st, stfd, after;
    mode_t old_umask;
    int fd = -1, dfd = -1, n, kind, created = 0;
    size_t off;
    if (pf_time_floor_read(&cur) != 0) return -1;
    if (t < cur) return 1;
    n = snprintf(body, sizeof body, "%lld\n", (long long)t);
    if (n < 0 || (size_t)n >= sizeof body) return -1;
    parent_dir(path, dir, sizeof dir);
    if (!dir[0]) return -1;
    base = strrchr(path, '/');
    base = (base && base[1]) ? base + 1 : path;
    if (snprintf(tmpname, sizeof tmpname, "%s.tmp", base) >= (int)sizeof tmpname) return -1;
    /* Follow a final symlink. /var/lib/pf1007 may be one. The checks below
       apply to the directory that open returns. */
    dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd < 0) return -1;
    if (fstat(dfd, &st) != 0 || !S_ISDIR(st.st_mode) ||
        !pf_time_floor_dir_ok(geteuid(), st.st_uid, st.st_mode)) {
        close(dfd);
        return -1;
    }
    kind = floor_target_kind(dfd, base);
    if (kind != 0) {
        close(dfd);
        return -1;
    }
    old_umask = umask(022);
    fd = openat(dfd, tmpname, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    umask(old_umask);
    if (fd < 0) {
        close(dfd);
        return -1;
    }
    created = 1;
    if (fchmod(fd, 0644) != 0) goto fail;
    off = 0;
    while (off < (size_t)n) {
        ssize_t w = write(fd, body + off, (size_t)n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            goto fail;
        }
        if (w == 0) goto fail;
        off += (size_t)w;
    }
    if (fsync(fd) != 0 || fstat(fd, &stfd) != 0) goto fail;
    if (close(fd) != 0) {
        fd = -1;
        goto fail;
    }
    fd = -1;
    /* Refuse a symlink that appeared at the target. rename would replace it. */
    kind = floor_target_kind(dfd, base);
    if (kind != 0) goto fail;
    if (renameat(dfd, tmpname, dfd, base) != 0) goto fail;
    created = 0;
    if (fstatat(dfd, base, &after, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(after.st_mode) ||
        after.st_ino != stfd.st_ino || after.st_dev != stfd.st_dev) {
        close(dfd);
        return -1;
    }
    /* Directory fsync failure leaves the renamed file in place. */
    if (fsync(dfd) != 0) {
        close(dfd);
        return 0;
    }
    close(dfd);
    return 0;
fail:
    if (fd >= 0) close(fd);
    if (created) unlinkat(dfd, tmpname, 0);
    close(dfd);
    return -1;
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

void pf_time_cap_keep_sys_time(pf_time_capset *out) {
    unsigned bit;
    if (!out) return;
    memset(out, 0, sizeof *out);
    bit = 1u << (CAP_SYS_TIME & 31);
    out->effective[CAP_SYS_TIME >> 5] = bit;
    out->permitted[CAP_SYS_TIME >> 5] = bit;
}

int pf_time_cap_bset_drops(int last_cap, int *out, int out_n) {
    int c, n = 0;
    if (!out || last_cap < 0 || last_cap > 255 || out_n < 0) return -1;
    for (c = 0; c <= last_cap; c++) {
        if (c == CAP_SYS_TIME) continue;
        if (n >= out_n) return -1;
        out[n++] = c;
    }
    return n;
}

static int drop_bounding(const struct pf_time_harden_ops *ops, int privileged) {
    int last = -1;
    int drops[256];
    int n, i, rc;
    if (ops->last_cap(&last) != 0 || last < 0 || last > 255) {
        for (i = 0; i < 256; i++) {
            if (i == CAP_SYS_TIME) continue;
            rc = ops->prctl(PR_CAPBSET_DROP, (unsigned long)i, 0, 0, 0);
            if (rc == 0) continue;
            if (errno == EINVAL) break;
            if (privileged) return -1;
        }
        return 0;
    }
    n = pf_time_cap_bset_drops(last, drops, 256);
    if (n < 0) return -1;
    for (i = 0; i < n; i++) {
        rc = ops->prctl(PR_CAPBSET_DROP, (unsigned long)drops[i], 0, 0, 0);
        if (rc != 0 && privileged) return -1;
    }
    return 0;
}

int pf_time_harden_with(const struct pf_time_harden_ops *ops) {
    pf_time_capset keep, cleared;
    int privileged, fd;
    if (!ops || !ops->euid || !ops->capset || !ops->prctl || !ops->close_range ||
        !ops->close_fallback || !ops->fd_is_open || !ops->open_devnull || !ops->last_cap)
        return -1;
    privileged = ops->euid() == 0;
    /* Ambient must be empty before capset clears inheritable. The kernel
       rejects a capset whose inheritable set does not cover ambient. */
    if (ops->prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0) != 0 && privileged)
        return -1;
    /* Bounding-set drops need CAP_SETPCAP, which capset is about to remove. */
    if (drop_bounding(ops, privileged) != 0) return -1;
    pf_time_cap_keep_sys_time(&keep);
    if (ops->capset(&keep) != 0) {
        if (privileged) return -1;
        /* Cannot raise CAP_SYS_TIME. Clear anything still held. */
        memset(&cleared, 0, sizeof cleared);
        (void)ops->capset(&cleared);
    }
    if (ops->prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return -1;
    if (ops->close_range(3, ~0U, 0) != 0) (void)ops->close_fallback();
    for (fd = 0; fd <= 2; fd++) {
        if (ops->fd_is_open(fd)) continue;
        if (ops->open_devnull(fd) != 0) return -1;
    }
    return 0;
}

static int real_capset(const pf_time_capset *caps) {
    struct __user_cap_header_struct hdr;
    struct __user_cap_data_struct data[2];
    memset(&hdr, 0, sizeof hdr);
    memset(data, 0, sizeof data);
    hdr.version = _LINUX_CAPABILITY_VERSION_3;
    hdr.pid = 0;
    data[0].effective = caps->effective[0];
    data[0].permitted = caps->permitted[0];
    data[0].inheritable = caps->inheritable[0];
    data[1].effective = caps->effective[1];
    data[1].permitted = caps->permitted[1];
    data[1].inheritable = caps->inheritable[1];
    if (syscall(SYS_capset, &hdr, data) != 0) return -1;
    return 0;
}

static int real_last_cap(int *out) {
    FILE *f;
    int v = -1;
    if (!out) return -1;
    f = fopen("/proc/sys/kernel/cap_last_cap", "r");
    if (!f) return -1;
    if (fscanf(f, "%d", &v) != 1 || v < 0 || v > 255) {
        fclose(f);
        return -1;
    }
    fclose(f);
    *out = v;
    return 0;
}

static int real_prctl(int op, unsigned long a2, unsigned long a3, unsigned long a4, unsigned long a5) {
    if (prctl(op, a2, a3, a4, a5) != 0) return -1;
    return 0;
}

static int real_close_range(unsigned int first, unsigned int last, int flags) {
    if (close_range(first, last, flags) != 0) return -1;
    return 0;
}

static int real_close_fallback(void) {
    DIR *d;
    struct dirent *de;
    int dfd;
    long max, fd;
    d = opendir("/proc/self/fd");
    if (!d) {
        max = sysconf(_SC_OPEN_MAX);
        if (max < 4 || max > 1000000L) max = 1024;
        for (fd = 3; fd < max; fd++) close((int)fd);
        return 0;
    }
    dfd = dirfd(d);
    while ((de = readdir(d)) != NULL) {
        char *end = NULL;
        long n = strtol(de->d_name, &end, 10);
        if (end == de->d_name || (end && *end)) continue;
        if (n <= 2 || n == dfd || n > 1000000L) continue;
        close((int)n);
    }
    closedir(d);
    return 0;
}

static int real_fd_is_open(int fd) {
    return fcntl(fd, F_GETFD) >= 0;
}

static int real_open_devnull(int fd) {
    int n = open("/dev/null", O_RDWR | O_NOCTTY);
    if (n < 0) return -1;
    if (n == fd) return 0;
    if (dup2(n, fd) < 0) {
        close(n);
        return -1;
    }
    close(n);
    return 0;
}

int pf_time_harden(void) {
    struct pf_time_harden_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.euid = geteuid;
    ops.capset = real_capset;
    ops.prctl = real_prctl;
    ops.close_range = real_close_range;
    ops.close_fallback = real_close_fallback;
    ops.fd_is_open = real_fd_is_open;
    ops.open_devnull = real_open_devnull;
    ops.last_cap = real_last_cap;
    return pf_time_harden_with(&ops);
}
