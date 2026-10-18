#define _GNU_SOURCE
#include "worker.h"

#include "panel.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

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
    char path[PF_PHOTO_ORIS][PF_PHOTO_SLOTS][512];
    int active[PF_PHOTO_SLOTS];
    unsigned gen[PF_PHOTO_ORIS][PF_PHOTO_SLOTS];
    unsigned published[PF_PHOTO_ORIS][PF_PHOTO_SLOTS];
    unsigned taken[PF_PHOTO_ORIS][PF_PHOTO_SLOTS];
    int ok[PF_PHOTO_ORIS][PF_PHOTO_SLOTS];
    int panel_ok[PF_PHOTO_ORIS][PF_PHOTO_SLOTS];
    int fw[PF_PHOTO_ORIS][PF_PHOTO_SLOTS];
    int fh[PF_PHOTO_ORIS][PF_PHOTO_SLOTS];
    int ms[PF_PHOTO_ORIS][PF_PHOTO_SLOTS];
    char err[PF_PHOTO_ORIS][PF_PHOTO_SLOTS][32];
    uint8_t *buf[PF_PHOTO_ORIS][PF_PHOTO_SLOTS];
    uint8_t *panel[PF_PHOTO_ORIS][PF_PHOTO_SLOTS];
    char last_path[512];
    int wake;
    int scratch_held;
};

_Static_assert(PF_PHOTO_CACHE_BUDGET == 49152000, "photo cache budget");
_Static_assert(PF_PHOTO_FRAME_BYTES == 800 * 1280 * 4, "panel plane matches the logical plane");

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

static int find_job(pf_worker_t *w, int *ori_out, int *slot_out, unsigned *gen_out) {
    int ori, slot;
    for (ori = 0; ori < PF_PHOTO_ORIS; ori++) {
        for (slot = 0; slot < PF_PHOTO_SLOTS; slot++) {
            if (w->path[ori][slot][0] && w->gen[ori][slot] != w->published[ori][slot]) {
                *ori_out = ori;
                *slot_out = slot;
                *gen_out = w->gen[ori][slot];
                return 1;
            }
        }
    }
    return 0;
}

static void fill_out(const pf_worker_t *w, int ori, int slot, pf_worker_frame_t *out) {
    memset(out, 0, sizeof *out);
    out->ready = 1;
    out->ok = w->ok[ori][slot];
    out->w = w->fw[ori][slot];
    out->h = w->fh[ori][slot];
    out->stride = w->fw[ori][slot] * 4;
    out->ms = w->ms[ori][slot];
    out->px = w->ok[ori][slot] ? w->buf[ori][slot] : NULL;
    if (w->panel_ok[ori][slot]) {
        out->panel = w->panel[ori][slot];
        out->panel_w = 800;
        out->panel_h = 1280;
        out->panel_stride = 800 * 4;
    }
    snprintf(out->error, sizeof out->error, "%s", w->err[ori][slot]);
}

static void *worker_main(void *arg) {
    pf_worker_t *w = (pf_worker_t *)arg;
    lower_priority(w);
    for (;;) {
        int slot = -1;
        int ori = 0;
        unsigned gen = 0;
        int portrait = 0;
        char path[512];
        int max_w, max_h;
        pf_decoder_t dec;
        int ow = 0, oh = 0, ms, ok, panel_ok;
        int64_t t0;
        uint8_t *scratch;
        memset(&dec, 0, sizeof dec);
        pthread_mutex_lock(&w->mu);
        while (!w->stop && slot < 0) {
            if (find_job(w, &ori, &slot, &gen)) {
                portrait = ori;
                snprintf(path, sizeof path, "%s", w->path[ori][slot]);
                break;
            }
            pthread_cond_wait(&w->cv, &w->mu);
        }
        pthread_mutex_unlock(&w->mu);
        if (w->stop && slot < 0) break;
        if (slot < 0) continue;
        max_w = portrait ? 800 : 1280;
        max_h = portrait ? 1280 : 800;
        if ((long)max_w * max_h * 4 > w->bytes) {
            max_w = w->max_w;
            max_h = w->max_h;
        }
        scratch = (uint8_t *)malloc((size_t)w->bytes);
        if (!scratch) {
            pthread_mutex_lock(&w->mu);
            if (!w->stop && w->gen[ori][slot] == gen) {
                w->ok[ori][slot] = 0;
                w->panel_ok[ori][slot] = 0;
                w->fw[ori][slot] = 0;
                w->fh[ori][slot] = 0;
                snprintf(w->err[ori][slot], sizeof w->err[ori][slot], "jpeg");
                w->ms[ori][slot] = 0;
                w->published[ori][slot] = gen;
                snprintf(w->last_path, sizeof w->last_path, "%s", path);
                wake_write(w);
            }
            pthread_mutex_unlock(&w->mu);
            continue;
        }
        pthread_mutex_lock(&w->mu);
        w->scratch_held = 1;
        pthread_mutex_unlock(&w->mu);
        t0 = mono_ms();
        ok = 0;
        panel_ok = 0;
        ow = oh = 0;
        if (pf_decoder_open(&dec, w->ops, path) == 0) {
            int stride = max_w * 4;
            if (stride < 4) stride = 4;
            if (pf_decoder_decode(&dec, scratch, stride, max_w, max_h, &ow, &oh) == 0 &&
                ow > 0 && oh > 0 && ow * oh * 4 <= w->bytes)
                ok = 1;
            pf_decoder_close(&dec);
        }
        if (ok) {
            int y;
            int row = ow * 4;
            uint8_t *dst;
            pthread_mutex_lock(&w->mu);
            dst = (!w->stop && w->gen[ori][slot] == gen) ? w->buf[ori][slot] : NULL;
            pthread_mutex_unlock(&w->mu);
            if (dst) {
                for (y = 0; y < oh; y++)
                    memcpy(dst + (size_t)y * (size_t)row,
                           scratch + (size_t)y * (size_t)(max_w * 4), (size_t)row);
                if (pf_panel_place(dst, ow, oh, row, portrait, w->panel[ori][slot], 800 * 4))
                    panel_ok = 1;
            } else {
                ok = 0;
            }
        }
        ms = (int)(mono_ms() - t0);
        pthread_mutex_lock(&w->mu);
        if (!w->stop && w->gen[ori][slot] == gen) {
            if (ok) {
                w->fw[ori][slot] = ow;
                w->fh[ori][slot] = oh;
                w->ok[ori][slot] = 1;
                w->panel_ok[ori][slot] = panel_ok;
                w->err[ori][slot][0] = 0;
            } else {
                w->ok[ori][slot] = 0;
                w->panel_ok[ori][slot] = 0;
                w->fw[ori][slot] = 0;
                w->fh[ori][slot] = 0;
                snprintf(w->err[ori][slot], sizeof w->err[ori][slot], "jpeg");
            }
            w->ms[ori][slot] = ms;
            w->published[ori][slot] = gen;
            snprintf(w->last_path, sizeof w->last_path, "%s", path);
        }
        free(scratch);
        w->scratch_held = 0;
        if (!w->stop && w->gen[ori][slot] == gen) wake_write(w);
        pthread_mutex_unlock(&w->mu);
    }
    return NULL;
}

pf_worker_t *pf_worker_create(const pf_decoder_ops_t *ops, int max_w, int max_h) {
    pf_worker_t *w;
    int ori, slot;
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
    for (ori = 0; ori < PF_PHOTO_ORIS; ori++) {
        for (slot = 0; slot < PF_PHOTO_SLOTS; slot++) {
            w->buf[ori][slot] = (uint8_t *)malloc((size_t)w->bytes);
            w->panel[ori][slot] = (uint8_t *)malloc(PF_PHOTO_FRAME_BYTES);
            if (!w->buf[ori][slot] || !w->panel[ori][slot]) {
                pf_worker_destroy(w);
                return NULL;
            }
            w->allocated += (size_t)w->bytes + (size_t)PF_PHOTO_FRAME_BYTES;
        }
    }
    if (w->allocated > PF_PHOTO_CACHE_BUDGET) {
        pf_worker_destroy(w);
        return NULL;
    }
    if (pthread_mutex_init(&w->mu, NULL) != 0) {
        pf_worker_destroy(w);
        return NULL;
    }
    if (pthread_cond_init(&w->cv, NULL) != 0) {
        pthread_mutex_destroy(&w->mu);
        pf_worker_destroy(w);
        return NULL;
    }
    w->sync_ok = 1;
    w->wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (pthread_create(&w->th, NULL, worker_main, w) != 0) {
        pf_worker_destroy(w);
        return NULL;
    }
    w->started = 1;
    return w;
}

void pf_worker_destroy(pf_worker_t *w) {
    int ori, slot;
    if (!w) return;
    if (w->started) {
        pthread_mutex_lock(&w->mu);
        w->stop = 1;
        pthread_cond_signal(&w->cv);
        pthread_mutex_unlock(&w->mu);
        pthread_join(w->th, NULL);
        w->started = 0;
    }
    for (ori = 0; ori < PF_PHOTO_ORIS; ori++) {
        for (slot = 0; slot < PF_PHOTO_SLOTS; slot++) {
            free(w->buf[ori][slot]);
            free(w->panel[ori][slot]);
        }
    }
    if (w->sync_ok) {
        pthread_mutex_destroy(&w->mu);
        pthread_cond_destroy(&w->cv);
    }
    if (w->wake >= 0) close(w->wake);
    free(w);
}

int pf_worker_request(pf_worker_t *w, int slot, const char *path, int portrait) {
    int ori, queued = 0;
    if (!w || slot < 0 || slot > 2) return 0;
    ori = portrait ? 1 : 0;
    pthread_mutex_lock(&w->mu);
    w->active[slot] = ori;
    if (!path || !path[0]) {
        w->path[ori][slot][0] = 0;
        w->ok[ori][slot] = 0;
        w->panel_ok[ori][slot] = 0;
        w->published[ori][slot] = w->gen[ori][slot];
    } else if (w->ok[ori][slot] && w->published[ori][slot] == w->gen[ori][slot] &&
               strcmp(w->path[ori][slot], path) == 0) {
        /* Already decoded for this orientation. Do not rotate again. */
    } else {
        snprintf(w->path[ori][slot], sizeof w->path[ori][slot], "%s", path);
        w->gen[ori][slot]++;
        if (w->gen[ori][slot] == w->published[ori][slot]) w->gen[ori][slot]++;
        pthread_cond_signal(&w->cv);
        queued = 1;
    }
    pthread_mutex_unlock(&w->mu);
    return queued;
}

int pf_worker_take(pf_worker_t *w, int slot, pf_worker_frame_t *out) {
    int ori;
    if (!w || !out || slot < 0 || slot > 2) return 0;
    memset(out, 0, sizeof *out);
    pthread_mutex_lock(&w->mu);
    ori = w->active[slot];
    if (w->published[ori][slot] == 0 || w->published[ori][slot] == w->taken[ori][slot]) {
        pthread_mutex_unlock(&w->mu);
        return 0;
    }
    w->taken[ori][slot] = w->published[ori][slot];
    fill_out(w, ori, slot, out);
    pthread_mutex_unlock(&w->mu);
    return 1;
}

int pf_worker_cached(pf_worker_t *w, int slot, int portrait, const char *path,
                     pf_worker_frame_t *out) {
    int ori;
    if (!w || !out || !path || !path[0] || slot < 0 || slot > 2) return 0;
    ori = portrait ? 1 : 0;
    pthread_mutex_lock(&w->mu);
    if (!w->ok[ori][slot] || w->published[ori][slot] != w->gen[ori][slot] ||
        strcmp(w->path[ori][slot], path) != 0) {
        pthread_mutex_unlock(&w->mu);
        return 0;
    }
    w->active[slot] = ori;
    w->taken[ori][slot] = w->published[ori][slot];
    fill_out(w, ori, slot, out);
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
    pthread_mutex_lock(&w->mu);
    held = w->scratch_held;
    pthread_mutex_unlock(&w->mu);
    return held;
}

size_t pf_worker_allocated(const pf_worker_t *w) {
    return w ? w->allocated : 0;
}

int pf_worker_nice(const pf_worker_t *w) {
    int n;
    if (!w) return -1;
    pthread_mutex_lock((pthread_mutex_t *)&w->mu);
    n = w->nice;
    pthread_mutex_unlock((pthread_mutex_t *)&w->mu);
    return n;
}
