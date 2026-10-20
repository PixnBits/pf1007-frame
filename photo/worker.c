#define _GNU_SOURCE
#include "worker.h"

#include "panel.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sched.h>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <sys/syscall.h>

struct pf_worker {
    const pf_decoder_ops_t *ops;
    int max_w, max_h;
    int bytes;
    size_t allocated;
    pthread_t th;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int sync_ok;
    int started;
    int stop;
    int nice;
    char path[PF_PHOTO_SLOTS][512];
    int ori[PF_PHOTO_SLOTS];
    int stored_ori[PF_PHOTO_SLOTS];
    unsigned gen[PF_PHOTO_SLOTS];
    unsigned published[PF_PHOTO_SLOTS];
    unsigned taken[PF_PHOTO_SLOTS];
    int ok[PF_PHOTO_SLOTS];
    int panel_ok[PF_PHOTO_SLOTS];
    int fw[PF_PHOTO_SLOTS];
    int fh[PF_PHOTO_SLOTS];
    int ms[PF_PHOTO_SLOTS];
    char err[PF_PHOTO_SLOTS][32];
    uint8_t *buf[PF_PHOTO_SLOTS];
    uint8_t *panel[PF_PHOTO_SLOTS];
    char last_path[512];
    int wake;
    int scratch_held;
    int ui_cpu;
    int pin_done;
};

static pthread_mutex_t g_stall_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_stall_cv = PTHREAD_COND_INITIALIZER;
static int g_stall;
static int g_ncpu_override;
static int g_ui_cpu_override = -1;
static int g_recorded_ui_cpu = -1;
static int (*g_aff_fn)(int pid, size_t cpusetsize, const void *mask);
static int g_aff_calls;
static int g_aff_logged;
static cpu_set_t g_aff_mask;
static int g_aff_nset;
static int g_live_on;
static int64_t g_live_ms;
static int g_wedged;
static int g_cond_mono;

_Static_assert(PF_PHOTO_CACHE_BUDGET == 24576000, "photo cache budget");
_Static_assert(PF_PHOTO_CACHE_BUDGET <= PF_PHOTO_PIXEL_MAX, "photo pixels over 32 MB");
_Static_assert(PF_PHOTO_CACHE_BUDGET + PF_PHOTO_FRAME_BYTES <= PF_PHOTO_PIXEL_MAX,
               "landscape place temporary over 32 MB");
_Static_assert(PF_PHOTO_FRAME_BYTES == 800 * 1280 * 4, "panel plane matches the logical plane");
_Static_assert(PF_PHOTO_ORIS == 1, "cache keeps the current orientation only");

static void wake_write(pf_worker_t *w) {
    uint64_t one = 1;
    if (!w || w->wake < 0) return;
    if (write(w->wake, &one, sizeof one) < 0) {
        /* Already pending (EAGAIN) still wakes the poller. */
    }
}

static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void lower_priority(pf_worker_t *w) {
    pid_t tid = (pid_t)syscall(SYS_gettid);
    /* who is this thread, not the process. nice 10 yields to the present. */
    if (setpriority(PRIO_PROCESS, (id_t)tid, 10) == 0) w->nice = 10;
    else w->nice = -1;
}

static void aff_log(const char *msg) {
    if (g_aff_logged) return;
    g_aff_logged = 1;
    fprintf(stderr, "%s\n", msg);
}

/* Exclude the UI CPU recorded at create. The UI thread itself is not pinned. */
static void pin_off_ui(pf_worker_t *w) {
    int ncpu = g_ncpu_override > 0 ? g_ncpu_override : (int)sysconf(_SC_NPROCESSORS_ONLN);
    cpu_set_t set;
    int i, nset = 0;
    if (ncpu <= 1) return;
    if (w->ui_cpu < 0 || w->ui_cpu >= ncpu) {
        aff_log("pf1007: decode affinity skipped");
        return;
    }
    CPU_ZERO(&set);
    for (i = 0; i < ncpu; i++) {
        if (i == w->ui_cpu) continue;
        CPU_SET(i, &set);
        nset++;
    }
    g_aff_mask = set;
    g_aff_nset = nset;
    g_aff_calls++;
    if (g_aff_fn) {
        if (g_aff_fn(0, sizeof set, &set) != 0) aff_log("pf1007: decode affinity failed");
    } else if (sched_setaffinity(0, sizeof set, &set) != 0) {
        aff_log("pf1007: decode affinity failed");
    }
}

static void live_touch(void) {
    struct timespec ts;
    int64_t ms;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ms = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    __atomic_store_n(&g_live_ms, ms, __ATOMIC_RELAXED);
}

static void cond_abs(struct timespec *ts, int ms) {
    clockid_t clk = g_cond_mono ? CLOCK_MONOTONIC : CLOCK_REALTIME;
    clock_gettime(clk, ts);
    ts->tv_sec += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec++;
        ts->tv_nsec -= 1000000000L;
    }
}

/* UI-thread lock. 1 s bound. A timeout marks the worker wedged. */
static int lock_ui(pthread_mutex_t *mu) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        pthread_mutex_lock(mu);
        return 0;
    }
    ts.tv_sec += 1;
    if (pthread_mutex_timedlock(mu, &ts) == 0) return 0;
    __atomic_store_n(&g_wedged, 1, __ATOMIC_RELAXED);
    return -1;
}

static void wait_stall(void) {
    pthread_mutex_lock(&g_stall_mu);
    while (g_stall) pthread_cond_wait(&g_stall_cv, &g_stall_mu);
    pthread_mutex_unlock(&g_stall_mu);
}

static int find_job(pf_worker_t *w, int *slot_out, unsigned *gen_out) {
    int slot;
    for (slot = 0; slot < PF_PHOTO_SLOTS; slot++) {
        if (w->path[slot][0] && w->gen[slot] != w->published[slot]) {
            *slot_out = slot;
            *gen_out = w->gen[slot];
            return 1;
        }
    }
    return 0;
}

static void fill_out(const pf_worker_t *w, int slot, pf_worker_frame_t *out) {
    memset(out, 0, sizeof *out);
    out->ready = 1;
    out->ok = w->ok[slot];
    out->w = w->fw[slot];
    out->h = w->fh[slot];
    out->stride = w->fw[slot] * 4;
    out->ms = w->ms[slot];
    out->px = w->ok[slot] ? w->buf[slot] : NULL;
    if (w->panel_ok[slot]) {
        out->panel = w->panel[slot];
        out->panel_w = 800;
        out->panel_h = 1280;
        out->panel_stride = 800 * 4;
    }
    snprintf(out->error, sizeof out->error, "%s", w->err[slot]);
}

static void *worker_main(void *arg) {
    pf_worker_t *w = (pf_worker_t *)arg;
    lower_priority(w);
    pin_off_ui(w);
    pthread_mutex_lock(&w->mu);
    w->pin_done = 1;
    pthread_mutex_unlock(&w->mu);
    live_touch();
    for (;;) {
        int slot = -1;
        unsigned gen = 0;
        int portrait = 0;
        char path[512];
        int max_w, max_h;
        pf_decoder_t dec;
        int ow = 0, oh = 0, ms, ok, panel_ok;
        int64_t t0;
        int stride;
        uint8_t *dst;
        memset(&dec, 0, sizeof dec);
        pthread_mutex_lock(&w->mu);
        while (!w->stop && slot < 0) {
            struct timespec ts;
            if (find_job(w, &slot, &gen)) {
                portrait = w->ori[slot];
                snprintf(path, sizeof path, "%s", w->path[slot]);
                break;
            }
            /* Wake on a job, on stop, or every 2 s so an idle thread stays live. */
            cond_abs(&ts, 2000);
            pthread_cond_timedwait(&w->cv, &w->mu, &ts);
            live_touch();
        }
        pthread_mutex_unlock(&w->mu);
        if (w->stop && slot < 0) break;
        if (slot < 0) continue;
        /* Before any pixel write, so a test can hold the miss across taps. */
        live_touch();
        wait_stall();
        live_touch();
        pthread_mutex_lock(&w->mu);
        if (w->stop || w->gen[slot] != gen) {
            pthread_mutex_unlock(&w->mu);
            continue;
        }
        dst = w->buf[slot];
        portrait = w->ori[slot];
        w->scratch_held = 1;
        pthread_mutex_unlock(&w->mu);
        max_w = portrait ? 800 : 1280;
        max_h = portrait ? 1280 : 800;
        if ((long)max_w * max_h * 4 > w->bytes) {
            max_w = w->max_w;
            max_h = w->max_h;
        }
        stride = max_w * 4;
        if (stride < 4) stride = 4;
        t0 = mono_ms();
        ok = 0;
        panel_ok = 0;
        ow = oh = 0;
        if (dst && pf_decoder_open(&dec, w->ops, path) == 0) {
            if (pf_decoder_decode(&dec, dst, stride, max_w, max_h, &ow, &oh) == 0 &&
                ow > 0 && oh > 0 && ow * oh * 4 <= w->bytes)
                ok = 1;
            pf_decoder_close(&dec);
        }
        if (ok && ow * 4 < stride) {
            int y;
            int row = ow * 4;
            /* Rows were written at max_w. Pack them. dest stays below source. */
            for (y = 1; y < oh; y++)
                memmove(dst + (size_t)y * (size_t)row,
                        dst + (size_t)y * (size_t)stride, (size_t)row);
        }
        if (ok) {
            pthread_mutex_lock(&w->mu);
            if (w->stop || w->gen[slot] != gen) ok = 0;
            pthread_mutex_unlock(&w->mu);
        }
        if (ok && pf_panel_place(dst, ow, oh, ow * 4, portrait, w->panel[slot], 800 * 4))
            panel_ok = 1;
        ms = (int)(mono_ms() - t0);
        live_touch();
        pthread_mutex_lock(&w->mu);
        if (!w->stop && w->gen[slot] == gen) {
            if (ok) {
                w->fw[slot] = ow;
                w->fh[slot] = oh;
                w->ok[slot] = 1;
                w->panel_ok[slot] = panel_ok;
                w->stored_ori[slot] = portrait;
                w->err[slot][0] = 0;
            } else {
                w->ok[slot] = 0;
                w->panel_ok[slot] = 0;
                w->stored_ori[slot] = -1;
                w->fw[slot] = 0;
                w->fh[slot] = 0;
                snprintf(w->err[slot], sizeof w->err[slot], "jpeg");
            }
            w->ms[slot] = ms;
            w->published[slot] = gen;
            snprintf(w->last_path, sizeof w->last_path, "%s", path);
            wake_write(w);
        }
        w->scratch_held = 0;
        pthread_mutex_unlock(&w->mu);
    }
    return NULL;
}

pf_worker_t *pf_worker_create(const pf_decoder_ops_t *ops, int max_w, int max_h) {
    pf_worker_t *w;
    int slot;
    if (!ops || max_w < 1 || max_h < 1) return NULL;
    w = (pf_worker_t *)calloc(1, sizeof *w);
    if (!w) return NULL;
    w->wake = -1;
    w->nice = -1;
    w->ops = ops;
    w->max_w = max_w;
    w->max_h = max_h;
    w->bytes = max_w * max_h * 4;
    if (w->bytes < PF_PHOTO_FRAME_BYTES) w->bytes = PF_PHOTO_FRAME_BYTES;
    for (slot = 0; slot < PF_PHOTO_SLOTS; slot++) {
        w->stored_ori[slot] = -1;
        w->buf[slot] = (uint8_t *)malloc((size_t)w->bytes);
        w->panel[slot] = (uint8_t *)malloc(PF_PHOTO_FRAME_BYTES);
        if (!w->buf[slot] || !w->panel[slot]) {
            pf_worker_destroy(w);
            return NULL;
        }
        w->allocated += (size_t)w->bytes + (size_t)PF_PHOTO_FRAME_BYTES;
    }
    if (w->allocated > (size_t)PF_PHOTO_CACHE_BUDGET ||
        w->allocated > (size_t)PF_PHOTO_PIXEL_MAX) {
        pf_worker_destroy(w);
        return NULL;
    }
    if (pthread_mutex_init(&w->mu, NULL) != 0) {
        pf_worker_destroy(w);
        return NULL;
    }
    {
        pthread_condattr_t attr;
        pthread_condattr_init(&attr);
        if (pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) == 0) g_cond_mono = 1;
        if (pthread_cond_init(&w->cv, &attr) != 0) {
            pthread_condattr_destroy(&attr);
            pthread_mutex_destroy(&w->mu);
            pf_worker_destroy(w);
            return NULL;
        }
        pthread_condattr_destroy(&attr);
    }
    w->sync_ok = 1;
    w->ui_cpu = g_ui_cpu_override >= 0 ? g_ui_cpu_override : sched_getcpu();
    g_recorded_ui_cpu = w->ui_cpu;
    w->wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    live_touch();
    __atomic_store_n(&g_live_on, 1, __ATOMIC_RELAXED);
    if (pthread_create(&w->th, NULL, worker_main, w) != 0) {
        __atomic_store_n(&g_live_on, 0, __ATOMIC_RELAXED);
        pf_worker_destroy(w);
        return NULL;
    }
    w->started = 1;
    return w;
}

void pf_worker_destroy(pf_worker_t *w) {
    int slot;
    if (!w) return;
    /* Drop liveness before join so a stopping thread is not a hung worker. */
    __atomic_store_n(&g_live_on, 0, __ATOMIC_RELAXED);
    /* A stalled decode must not block join. */
    pf_worker_test_stall(0);
    if (w->started) {
        pthread_mutex_lock(&w->mu);
        w->stop = 1;
        pthread_cond_signal(&w->cv);
        pthread_mutex_unlock(&w->mu);
        pthread_join(w->th, NULL);
        w->started = 0;
    }
    for (slot = 0; slot < PF_PHOTO_SLOTS; slot++) {
        free(w->buf[slot]);
        free(w->panel[slot]);
    }
    if (w->sync_ok) {
        pthread_mutex_destroy(&w->mu);
        pthread_cond_destroy(&w->cv);
    }
    if (w->wake >= 0) close(w->wake);
    free(w);
}

int pf_worker_request(pf_worker_t *w, int slot, const char *path, int portrait) {
    int queued = 0;
    if (!w || slot < 0 || slot > 2) return 0;
    portrait = portrait ? 1 : 0;
    if (lock_ui(&w->mu) != 0) return 0;
    if (!path || !path[0]) {
        w->path[slot][0] = 0;
        w->ok[slot] = 0;
        w->panel_ok[slot] = 0;
        w->stored_ori[slot] = -1;
        w->published[slot] = w->gen[slot];
    } else if (w->ok[slot] && w->published[slot] == w->gen[slot] &&
               w->stored_ori[slot] == portrait &&
               strcmp(w->path[slot], path) == 0) {
        /* Already decoded for this orientation. Do not rotate again. */
        w->ori[slot] = portrait;
    } else {
        snprintf(w->path[slot], sizeof w->path[slot], "%s", path);
        w->ori[slot] = portrait;
        w->gen[slot]++;
        if (w->gen[slot] == w->published[slot]) w->gen[slot]++;
        pthread_cond_signal(&w->cv);
        queued = 1;
    }
    pthread_mutex_unlock(&w->mu);
    return queued;
}

int pf_worker_take(pf_worker_t *w, int slot, pf_worker_frame_t *out) {
    if (!w || !out || slot < 0 || slot > 2) return 0;
    memset(out, 0, sizeof *out);
    if (lock_ui(&w->mu) != 0) return 0;
    /* A newer request supersedes an unread frame. Do not hand that frame out. */
    if (w->published[slot] == 0 || w->published[slot] != w->gen[slot] ||
        w->published[slot] == w->taken[slot]) {
        pthread_mutex_unlock(&w->mu);
        return 0;
    }
    w->taken[slot] = w->published[slot];
    fill_out(w, slot, out);
    pthread_mutex_unlock(&w->mu);
    return 1;
}

int pf_worker_cached(pf_worker_t *w, int slot, int portrait, const char *path,
                     pf_worker_frame_t *out) {
    if (!w || !out || !path || !path[0] || slot < 0 || slot > 2) return 0;
    portrait = portrait ? 1 : 0;
    if (lock_ui(&w->mu) != 0) return 0;
    if (!w->ok[slot] || w->published[slot] != w->gen[slot] ||
        w->stored_ori[slot] != portrait || strcmp(w->path[slot], path) != 0) {
        pthread_mutex_unlock(&w->mu);
        return 0;
    }
    w->ori[slot] = portrait;
    w->taken[slot] = w->published[slot];
    fill_out(w, slot, out);
    pthread_mutex_unlock(&w->mu);
    return 1;
}

const char *pf_worker_last_path(const pf_worker_t *w) {
    if (!w) return "";
    return w->last_path;
}

int pf_worker_notify_fd(const pf_worker_t *w) {
    return w ? w->wake : -1;
}

void pf_worker_drain(pf_worker_t *w) {
    uint64_t v;
    if (!w || w->wake < 0) return;
    while (read(w->wake, &v, sizeof v) > 0) {
    }
}

int pf_worker_scratch_held(pf_worker_t *w) {
    int held;
    if (!w) return 0;
    if (lock_ui(&w->mu) != 0) return 0;
    held = w->scratch_held;
    pthread_mutex_unlock(&w->mu);
    return held;
}

size_t pf_worker_allocated(const pf_worker_t *w) {
    return w ? w->allocated : 0;
}

int pf_worker_ui_cpu(void) { return g_recorded_ui_cpu; }

int pf_worker_nice(const pf_worker_t *w) {
    int n;
    if (!w) return -1;
    if (lock_ui((pthread_mutex_t *)&w->mu) != 0) return -1;
    n = w->nice;
    pthread_mutex_unlock((pthread_mutex_t *)&w->mu);
    return n;
}

void pf_worker_test_set_affinity(int ncpu, int ui_cpu,
                                 int (*fn)(int pid, size_t cpusetsize, const void *mask)) {
    g_ncpu_override = ncpu;
    g_ui_cpu_override = ui_cpu;
    g_aff_fn = fn;
    g_aff_calls = 0;
    g_aff_nset = 0;
    CPU_ZERO(&g_aff_mask);
}

int pf_worker_test_affinity_calls(void) { return g_aff_calls; }

int pf_worker_test_affinity_has(int cpu) {
    if (cpu < 0 || cpu >= CPU_SETSIZE) return 0;
    return CPU_ISSET(cpu, &g_aff_mask) ? 1 : 0;
}

int pf_worker_test_affinity_nset(void) { return g_aff_nset; }

int pf_worker_test_pin_done(const pf_worker_t *w) {
    int done;
    if (!w) return 0;
    if (lock_ui((pthread_mutex_t *)&w->mu) != 0) return 0;
    done = w->pin_done;
    pthread_mutex_unlock((pthread_mutex_t *)&w->mu);
    return done;
}

int pf_worker_live_stale(int64_t now_ms, int64_t limit_ms) {
    int64_t ms;
    if (!__atomic_load_n(&g_live_on, __ATOMIC_RELAXED)) return 0;
    ms = __atomic_load_n(&g_live_ms, __ATOMIC_RELAXED);
    if (ms <= 0 || limit_ms < 0 || now_ms <= ms) return 0;
    return (now_ms - ms) > limit_ms;
}

int pf_worker_wedged(void) { return __atomic_load_n(&g_wedged, __ATOMIC_RELAXED) ? 1 : 0; }

void pf_worker_test_set_live(int64_t ms, int on) {
    __atomic_store_n(&g_live_ms, ms, __ATOMIC_RELAXED);
    __atomic_store_n(&g_live_on, on ? 1 : 0, __ATOMIC_RELAXED);
}

void pf_worker_test_wedge(int on) {
    __atomic_store_n(&g_wedged, on ? 1 : 0, __ATOMIC_RELAXED);
}

void pf_worker_test_stall(int on) {
    pthread_mutex_lock(&g_stall_mu);
    g_stall = on ? 1 : 0;
    if (!g_stall) pthread_cond_broadcast(&g_stall_cv);
    pthread_mutex_unlock(&g_stall_mu);
}
