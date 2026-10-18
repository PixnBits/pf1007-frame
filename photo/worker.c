#define _GNU_SOURCE
#include "worker.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/eventfd.h>

struct pf_worker {
    const pf_decoder_ops_t *ops;
    int max_w, max_h;
    int bytes;
    pthread_t th;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int sync_ok;
    int started;
    int stop;
    char path[3][512];
    int want_port[3];
    unsigned gen[3];
    unsigned published[3];
    unsigned taken[3];
    int ok[3];
    int fw[3], fh[3], ms[3];
    char err[3][32];
    uint8_t *buf[3];
    char last_path[512];
    int wake;
    int scratch_held;
};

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

static void *worker_main(void *arg) {
    pf_worker_t *w = (pf_worker_t *)arg;
    for (;;) {
        int slot = -1;
        unsigned gen = 0;
        int portrait = 0;
        char path[512];
        int max_w, max_h;
        pf_decoder_t dec;
        int ow = 0, oh = 0, ms, ok;
        int64_t t0;
        uint8_t *scratch;
        memset(&dec, 0, sizeof dec);
        pthread_mutex_lock(&w->mu);
        while (!w->stop && slot < 0) {
            int i;
            for (i = 0; i < 3; i++) {
                if (w->path[i][0] && w->gen[i] != w->published[i]) {
                    slot = i;
                    gen = w->gen[i];
                    portrait = w->want_port[i];
                    snprintf(path, sizeof path, "%s", w->path[i]);
                    break;
                }
            }
            if (slot < 0) pthread_cond_wait(&w->cv, &w->mu);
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
            if (!w->stop && w->gen[slot] == gen) {
                w->ok[slot] = 0;
                w->fw[slot] = 0;
                w->fh[slot] = 0;
                snprintf(w->err[slot], sizeof w->err[slot], "jpeg");
                w->ms[slot] = 0;
                w->published[slot] = gen;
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
        ow = oh = 0;
        if (pf_decoder_open(&dec, w->ops, path) == 0) {
            int stride = max_w * 4;
            if (stride < 4) stride = 4;
            if (pf_decoder_decode(&dec, scratch, stride, max_w, max_h, &ow, &oh) == 0 &&
                ow > 0 && oh > 0 && ow * oh * 4 <= w->bytes)
                ok = 1;
            pf_decoder_close(&dec);
        }
        ms = (int)(mono_ms() - t0);
        pthread_mutex_lock(&w->mu);
        if (!w->stop && w->gen[slot] == gen) {
            if (ok) {
                int y;
                int stride = ow * 4;
                for (y = 0; y < oh; y++)
                    memcpy(w->buf[slot] + (size_t)y * (size_t)stride,
                           scratch + (size_t)y * (size_t)(max_w * 4), (size_t)stride);
                w->fw[slot] = ow;
                w->fh[slot] = oh;
                w->ok[slot] = 1;
                w->err[slot][0] = 0;
            } else {
                w->ok[slot] = 0;
                w->fw[slot] = 0;
                w->fh[slot] = 0;
                snprintf(w->err[slot], sizeof w->err[slot], "jpeg");
            }
            w->ms[slot] = ms;
            w->published[slot] = gen;
            snprintf(w->last_path, sizeof w->last_path, "%s", path);
        }
        free(scratch);
        w->scratch_held = 0;
        if (!w->stop && w->gen[slot] == gen) wake_write(w);
        pthread_mutex_unlock(&w->mu);
    }
    return NULL;
}

pf_worker_t *pf_worker_create(const pf_decoder_ops_t *ops, int max_w, int max_h) {
    pf_worker_t *w;
    int i;
    if (!ops || max_w < 1 || max_h < 1) return NULL;
    w = (pf_worker_t *)calloc(1, sizeof *w);
    if (!w) return NULL;
    w->wake = -1;
    w->ops = ops;
    w->max_w = max_w;
    w->max_h = max_h;
    w->bytes = max_w * max_h * 4;
    if (w->bytes < PF_PHOTO_FRAME_BYTES && max_w >= 1280 && max_h >= 800)
        w->bytes = PF_PHOTO_FRAME_BYTES;
    for (i = 0; i < 3; i++) {
        w->buf[i] = (uint8_t *)malloc((size_t)w->bytes);
        if (!w->buf[i]) {
            pf_worker_destroy(w);
            return NULL;
        }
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
    int i;
    if (!w) return;
    if (w->started) {
        pthread_mutex_lock(&w->mu);
        w->stop = 1;
        pthread_cond_signal(&w->cv);
        pthread_mutex_unlock(&w->mu);
        pthread_join(w->th, NULL);
        w->started = 0;
    }
    for (i = 0; i < 3; i++) free(w->buf[i]);
    if (w->sync_ok) {
        pthread_mutex_destroy(&w->mu);
        pthread_cond_destroy(&w->cv);
    }
    if (w->wake >= 0) close(w->wake);
    free(w);
}

void pf_worker_request(pf_worker_t *w, int slot, const char *path, int portrait) {
    if (!w || slot < 0 || slot > 2) return;
    pthread_mutex_lock(&w->mu);
    w->want_port[slot] = portrait ? 1 : 0;
    if (!path || !path[0]) {
        w->path[slot][0] = 0;
        w->published[slot] = w->gen[slot];
    } else {
        snprintf(w->path[slot], sizeof w->path[slot], "%s", path);
        w->gen[slot]++;
        if (w->gen[slot] == w->published[slot]) w->gen[slot]++;
    }
    pthread_cond_signal(&w->cv);
    pthread_mutex_unlock(&w->mu);
}

int pf_worker_take(pf_worker_t *w, int slot, pf_worker_frame_t *out) {
    if (!w || !out || slot < 0 || slot > 2) return 0;
    memset(out, 0, sizeof *out);
    pthread_mutex_lock(&w->mu);
    if (w->published[slot] == 0 || w->published[slot] == w->taken[slot]) {
        pthread_mutex_unlock(&w->mu);
        return 0;
    }
    w->taken[slot] = w->published[slot];
    out->ready = 1;
    out->ok = w->ok[slot];
    out->w = w->fw[slot];
    out->h = w->fh[slot];
    out->stride = w->fw[slot] * 4;
    out->ms = w->ms[slot];
    out->px = w->ok[slot] ? w->buf[slot] : NULL;
    snprintf(out->error, sizeof out->error, "%s", w->err[slot]);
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
