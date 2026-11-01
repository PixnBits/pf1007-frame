#define _POSIX_C_SOURCE 200809L
#include "supervise.h"

#include "ready.h"
#include "worker.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct pf_supervise {
    int64_t last_mono;
    int64_t last_file_mono;
    int64_t ready_boot;
    int beat;
    int healthy;
    int tripped;
    int stop;
    int started;
    int joined;
    int sync_ok;
    pthread_t th;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    char fault[80];
};

static int g_fault;
static int g_block;
static void (*g_abort)(int code);
static int64_t (*g_mono)(void);

static int64_t real_mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void pf_fault_set(int fault) { g_fault = fault; }
int pf_fault_get(void) { return g_fault; }

int pf_startup_status(int config_ok, int display_ok, int touch_ok, int internal_ok) {
    int fault = g_fault;
    if (!config_ok || fault == PF_FAULT_CONFIG) return PF_EXIT_CONFIG;
    if (!display_ok || fault == PF_FAULT_DISPLAY) return PF_EXIT_DISPLAY;
    if (!touch_ok || fault == PF_FAULT_TOUCH) return PF_EXIT_TOUCH;
    if (!internal_ok || fault == PF_FAULT_INTERNAL) return PF_EXIT_FATAL;
    return PF_EXIT_OK;
}

const char *pf_exit_line(int code) {
    if (code == PF_EXIT_CONFIG) return "pf1007: config unreadable";
    if (code == PF_EXIT_DISPLAY) return "pf1007: /dev/fb0 unavailable";
    if (code == PF_EXIT_TOUCH) return "pf1007: touch open failed";
    if (code == PF_EXIT_RUNNING) return "pf1007: another pf1007-ui is running";
    return "pf1007: fatal internal error";
}

static int path_of(char *out, size_t n, const char *name) {
    int w = snprintf(out, n, "%s/%s", pf_ready_dir(), name);
    if (w < 0 || (size_t)w >= n) return -1;
    return 0;
}

static void unlink_name(const char *name) {
    char path[640];
    if (path_of(path, sizeof path, name) != 0) return;
    if (unlink(path) != 0 && errno != ENOENT)
        fprintf(stderr, "pf1007: %s unlink failed\n", name);
}

void pf_supervise_clear_files(void) {
    unlink_name("pf1007-ui.heartbeat");
    unlink_name("pf1007-ui.healthy");
}

/* Temp, fsync, rename, fsync the directory. Does not create the directory. */
static int write_atomic(const char *name, const char *body, int n) {
    char path[640];
    char tmp[700];
    char parent[640];
    int fd = -1;
    int dfd = -1;
    size_t off = 0;
    int rc = -1;
    const char *dir;

    if (n < 0) return -1;
    if (path_of(path, sizeof path, name) != 0) return -1;
    dir = pf_ready_dir();
    snprintf(parent, sizeof parent, "%s", dir);
    snprintf(tmp, sizeof tmp, "%s/.%s.tmp.%ld", parent, name, (long)getpid());
    fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
    if (fd < 0) {
        snprintf(tmp, sizeof tmp, "%s/.%s.tmp.%ld.%d", parent, name, (long)getpid(), n);
        fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
        if (fd < 0) return -1;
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
    rc = 0;
out:
    if (fd >= 0) close(fd);
    if (dfd >= 0) close(dfd);
    if (tmp[0] && rc != 0) unlink(tmp);
    return rc;
}

static int healthy_due(const pf_supervise_t *s, int64_t mono_ms, int64_t boot_ms) {
    if (!s || s->healthy || s->tripped) return 0;
    if (s->ready_boot < 0 || s->beat < 1 || s->last_mono < 0) return 0;
    if (boot_ms < s->ready_boot) return 0;
    if (boot_ms - s->ready_boot < (int64_t)PF_HEALTHY_MS) return 0;
    if (mono_ms < s->last_mono) return 0;
    if (mono_ms - s->last_mono > (int64_t)PF_WATCH_STALE_MS) return 0;
    return 1;
}

pf_supervise_t *pf_supervise_new(void) {
    pf_supervise_t *s = (pf_supervise_t *)calloc(1, sizeof *s);
    pthread_condattr_t attr;
    if (!s) return NULL;
    s->last_mono = -1;
    s->last_file_mono = -1;
    s->ready_boot = -1;
    if (pthread_mutex_init(&s->mu, NULL) != 0) {
        free(s);
        return NULL;
    }
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (pthread_cond_init(&s->cv, &attr) != 0) {
        pthread_condattr_destroy(&attr);
        pthread_mutex_destroy(&s->mu);
        free(s);
        return NULL;
    }
    pthread_condattr_destroy(&attr);
    s->sync_ok = 1;
    snprintf(s->fault, sizeof s->fault, "%s", pf_exit_line(PF_EXIT_FATAL));
    return s;
}

void pf_supervise_free(pf_supervise_t *s) {
    if (!s) return;
    pf_supervise_shutdown(s);
    if (s->sync_ok) {
        pthread_mutex_destroy(&s->mu);
        pthread_cond_destroy(&s->cv);
    }
    free(s);
}

int pf_supervise_pump(pf_supervise_t *s, int64_t mono_ms, int64_t boot_ms, int ready_up) {
    int do_file = 0;
    int beat_n = 0;
    int want_healthy = 0;
    char body[128];
    int n;
    if (!s) return 0;
    pthread_mutex_lock(&s->mu);
    if (g_block) {
        pthread_mutex_unlock(&s->mu);
        return 0;
    }
    if (s->last_mono >= 0 && mono_ms > s->last_mono &&
        mono_ms - s->last_mono > (int64_t)PF_WATCH_STALE_MS)
        s->tripped = 1;
    s->last_mono = mono_ms;
    if (ready_up && s->ready_boot < 0) s->ready_boot = boot_ms;
    if (s->beat == 0 || s->last_file_mono < 0 ||
        mono_ms - s->last_file_mono >= (int64_t)PF_HEARTBEAT_MS) {
        s->beat++;
        s->last_file_mono = mono_ms;
        beat_n = s->beat;
        do_file = 1;
    }
    want_healthy = healthy_due(s, mono_ms, boot_ms);
    pthread_mutex_unlock(&s->mu);
    if (do_file) {
        n = snprintf(body, sizeof body, "beat=%d\nmono_ms=%lld\nboot_ms=%lld\n",
                     beat_n, (long long)mono_ms, (long long)boot_ms);
        if (n > 0 && n < (int)sizeof body) write_atomic("pf1007-ui.heartbeat", body, n);
    }
    if (!want_healthy) return 0;
    n = snprintf(body, sizeof body, "boot_ms=%lld\nbeat=%d\n", (long long)boot_ms, beat_n > 0 ? beat_n : s->beat);
    if (n < 0 || write_atomic("pf1007-ui.healthy", body, n) != 0) return 0;
    pthread_mutex_lock(&s->mu);
    s->healthy = 1;
    pthread_mutex_unlock(&s->mu);
    return 1;
}

int pf_supervise_check(pf_supervise_t *s, int64_t mono_ms) {
    int code = 0;
    if (!s) return 0;
    pthread_mutex_lock(&s->mu);
    if (s->stop) {
        pthread_mutex_unlock(&s->mu);
        return 0;
    }
    if (s->last_mono >= 0 && mono_ms > s->last_mono &&
        mono_ms - s->last_mono > (int64_t)PF_WATCH_STALE_MS) {
        s->tripped = 1;
        snprintf(s->fault, sizeof s->fault, "pf1007: main loop heartbeat stale");
        code = PF_EXIT_FATAL;
    } else if (pf_worker_wedged()) {
        s->tripped = 1;
        snprintf(s->fault, sizeof s->fault, "pf1007: worker lock timed out");
        code = PF_EXIT_FATAL;
    } else if (pf_worker_live_stale(mono_ms, PF_WATCH_STALE_MS)) {
        s->tripped = 1;
        snprintf(s->fault, sizeof s->fault, "pf1007: worker heartbeat stale");
        code = PF_EXIT_FATAL;
    }
    pthread_mutex_unlock(&s->mu);
    return code;
}

const char *pf_supervise_fault_line(const pf_supervise_t *s) {
    if (!s || !s->fault[0]) return pf_exit_line(PF_EXIT_FATAL);
    return s->fault;
}

int pf_supervise_beat_count(const pf_supervise_t *s) { return s ? s->beat : 0; }
int pf_supervise_healthy(const pf_supervise_t *s) { return s ? s->healthy : 0; }
int pf_supervise_tripped(const pf_supervise_t *s) { return s ? s->tripped : 0; }

void pf_supervise_request_stop(pf_supervise_t *s) {
    if (!s) return;
    pthread_mutex_lock(&s->mu);
    s->stop = 1;
    pthread_cond_signal(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

int pf_supervise_stopping(const pf_supervise_t *s) { return s && s->stop; }

static void add_ms(struct timespec *ts, int ms) {
    ts->tv_sec += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec++;
        ts->tv_nsec -= 1000000000L;
    }
}

static void *watch_main(void *arg) {
    pf_supervise_t *s = (pf_supervise_t *)arg;
    for (;;) {
        struct timespec ts;
        int stop;
        int code;
        int64_t (*fn)(void);
        int64_t now;
        pthread_mutex_lock(&s->mu);
        if (!s->stop) {
            clock_gettime(CLOCK_MONOTONIC, &ts);
            add_ms(&ts, PF_WATCH_TICK_MS);
            pthread_cond_timedwait(&s->cv, &s->mu, &ts);
        }
        stop = s->stop;
        pthread_mutex_unlock(&s->mu);
        if (stop) break;
        __sync_synchronize();
        fn = g_mono;
        now = fn ? fn() : real_mono();
        code = pf_supervise_check(s, now);
        if (!code || pf_supervise_stopping(s)) continue;
        fprintf(stderr, "%s\n", pf_supervise_fault_line(s));
        fflush(stderr);
        if (g_abort) {
            g_abort(code);
            break;
        }
        _exit(code);
    }
    s->joined = 1;
    return NULL;
}

int pf_supervise_start(pf_supervise_t *s) {
    if (!s || s->started) return -1;
    s->joined = 0;
    s->stop = 0;
    if (pthread_create(&s->th, NULL, watch_main, s) != 0) return -1;
    s->started = 1;
    return 0;
}

int pf_supervise_shutdown(pf_supervise_t *s) {
    if (!s) return 0;
    pf_supervise_request_stop(s);
    if (s->started) {
        pthread_join(s->th, NULL);
        s->started = 0;
    }
    unlink_name("pf1007-ui.heartbeat");
    return 0;
}

int pf_supervise_watch_joined(const pf_supervise_t *s) { return s && s->joined; }

void pf_supervise_test_block(int on) { g_block = on ? 1 : 0; }
int pf_supervise_test_blocked(void) { return g_block; }

void pf_supervise_test_on_abort(void (*fn)(int code)) { g_abort = fn; }

void pf_supervise_test_set_mono(int64_t (*fn)(void)) {
    g_mono = fn;
    __sync_synchronize();
}

void pf_supervise_test_reset(void) {
    g_fault = PF_FAULT_NONE;
    g_block = 0;
    g_abort = NULL;
    g_mono = NULL;
}
