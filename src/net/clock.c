#define _GNU_SOURCE
#include "clock.h"

#include "timepol.h"

#include <errno.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/random.h>

static time_t (*g_now)(void);
static int (*g_set)(time_t);
static atomic_int g_trusted;

void pf_clock_test_hooks(time_t (*now_fn)(void), int (*set_fn)(time_t t)) {
    g_now = now_fn;
    g_set = set_fn;
}

time_t pf_clock_now(void) {
    struct timespec ts;
    if (g_now) return g_now();
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return ts.tv_sec;
}

int pf_clock_set(time_t t) {
    if (g_set) return g_set(t);
    return pf_time_exec(t);
}

int pf_clock_ready(void) {
    time_t now = pf_clock_now();
    if (now < (time_t)PF_SOURCE_DATE_EPOCH) return 0;
    return 1;
}

int pf_clock_trusted(void) {
    return atomic_load_explicit(&g_trusted, memory_order_acquire) ? 1 : 0;
}

void pf_clock_note_ntp(void) {
    atomic_store_explicit(&g_trusted, 1, memory_order_release);
}

#ifdef PF_TEST
void pf_clock_test_set_trusted(int on) {
    atomic_store_explicit(&g_trusted, on ? 1 : 0, memory_order_release);
}
#endif

int64_t pf_mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int pf_random(void *buf, size_t n) {
    unsigned char *p = (unsigned char *)buf;
    size_t off = 0;
    if (!buf && n) return -1;
    while (off < n) {
        ssize_t r = getrandom(p + off, n - off, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        off += (size_t)r;
    }
    return 0;
}
