#include "trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int pf_trace_on;

static int g_inited;
static void (*g_clock)(struct timespec *ts);
static void (*g_line)(const char *line);
static int g_clock_calls;
static int64_t g_touch_up_ns;
static int64_t g_dispatch_ns;
/* 0 idle, 1 action dispatched, 2 transition started. */
static int g_phase;

static int64_t ns_of(const struct timespec *ts) {
    return (int64_t)ts->tv_sec * 1000000000LL + (int64_t)ts->tv_nsec;
}

static void read_clock(struct timespec *ts) {
    if (g_clock) {
        g_clock_calls++;
        g_clock(ts);
        return;
    }
    clock_gettime(CLOCK_MONOTONIC, ts);
}

int64_t pf_trace_now_ns(void) {
    struct timespec ts;
    read_clock(&ts);
    return ns_of(&ts);
}

static void emit_at(const struct timespec *ts, const char *event, const char *kv) {
    char line[320];
    long long ms = (long long)ts->tv_sec * 1000LL + (long long)(ts->tv_nsec / 1000000L);
    int frac = (int)((ts->tv_nsec % 1000000L) / 1000L);
    if (frac < 0) frac = 0;
    if (kv && kv[0])
        snprintf(line, sizeof line, "pftrace %lld.%03d %s %s", ms, frac, event, kv);
    else
        snprintf(line, sizeof line, "pftrace %lld.%03d %s", ms, frac, event);
    if (g_line) g_line(line);
    else fprintf(stderr, "%s\n", line);
}

static void emit(const char *event, const char *kv) {
    struct timespec ts;
    read_clock(&ts);
    emit_at(&ts, event, kv);
}

void pf_trace_init(void) {
    const char *e;
    if (g_inited) return;
    g_inited = 1;
    e = getenv("PF_TRACE");
    pf_trace_on = (e && e[0] == '1' && e[1] == 0) ? 1 : 0;
}

void pf_trace_test_set(int on) {
    pf_trace_on = on ? 1 : 0;
    g_phase = 0;
    g_touch_up_ns = 0;
    g_dispatch_ns = 0;
}

void pf_trace_test_set_clock(void (*fn)(struct timespec *ts)) { g_clock = fn; }

void pf_trace_test_set_line(void (*fn)(const char *line)) { g_line = fn; }

int pf_trace_test_clock_calls(void) { return g_clock_calls; }

void pf_trace_test_reset_counts(void) { g_clock_calls = 0; }

void pf_trace_touch(int down, int slot, int raw_x, int raw_y, int x, int y) {
    char kv[128];
    struct timespec ts;
    read_clock(&ts);
    if (!down) g_touch_up_ns = ns_of(&ts);
    snprintf(kv, sizeof kv, "slot=%d raw_x=%d raw_y=%d x=%d y=%d", slot, raw_x, raw_y, x, y);
    emit_at(&ts, down ? "touch_down" : "touch_up", kv);
}

void pf_trace_gesture(const char *kind, const char *detail) {
    char kv[160];
    if (!kind) kind = "none";
    if (detail && detail[0]) {
        if (strcmp(kind, "tap") == 0)
            snprintf(kv, sizeof kv, "kind=tap zone=%s", detail);
        else if (strcmp(kind, "swipe") == 0)
            snprintf(kv, sizeof kv, "kind=swipe dir=%s", detail);
        else if (strcmp(kind, "bar") == 0)
            snprintf(kv, sizeof kv, "kind=bar button=%s", detail);
        else
            snprintf(kv, sizeof kv, "kind=%s detail=%s", kind, detail);
    } else {
        snprintf(kv, sizeof kv, "kind=%s", kind);
    }
    emit("gesture", kv);
}

void pf_trace_action(const char *name, int photo) {
    char kv[96];
    struct timespec ts;
    if (!name) name = "none";
    read_clock(&ts);
    g_dispatch_ns = ns_of(&ts);
    g_phase = 1;
    snprintf(kv, sizeof kv, "name=%s photo=%d", name, photo);
    emit_at(&ts, "action", kv);
}

void pf_trace_step(const char *what, int dir) {
    char kv[64];
    if (!what || !what[0]) what = "queued";
    snprintf(kv, sizeof kv, "what=%s dir=%s", what, dir < 0 ? "prev" : "next");
    emit("step", kv);
}

void pf_trace_buffer(int hit, int decode_ms, int photo) {
    char kv[96];
    if (hit)
        snprintf(kv, sizeof kv, "result=HIT photo=%d", photo);
    else
        snprintf(kv, sizeof kv, "result=MISS photo=%d decode_ms=%d.000", photo, decode_ms);
    emit("buffer", kv);
}

void pf_trace_transition_start(void) {
    if (g_phase != 1) return;
    g_phase = 2;
    emit("transition_start", NULL);
}

void pf_trace_flush(int64_t dur_ns, int x, int y, int w, int h, int rotated) {
    char kv[128];
    long long ms;
    int frac;
    if (dur_ns < 0) dur_ns = 0;
    ms = (long long)(dur_ns / 1000000LL);
    frac = (int)((dur_ns % 1000000LL) / 1000LL);
    snprintf(kv, sizeof kv, "dur_ms=%lld.%03d x=%d y=%d w=%d h=%d rotated=%d",
             ms, frac, x, y, w, h, rotated ? 1 : 0);
    emit("flush", kv);
}

static void fmt_delta(char *dst, size_t n, int64_t delta_ns) {
    long long ms;
    int frac;
    if (delta_ns < 0) delta_ns = 0;
    ms = (long long)(delta_ns / 1000000LL);
    frac = (int)((delta_ns % 1000000LL) / 1000LL);
    snprintf(dst, n, "%lld.%03d", ms, frac);
}

void pf_trace_transition_end(void) {
    char kv[128];
    char a[32], b[32];
    struct timespec ts;
    int64_t now;
    if (g_phase != 2) return;
    read_clock(&ts);
    now = ns_of(&ts);
    fmt_delta(a, sizeof a, g_dispatch_ns ? now - g_dispatch_ns : 0);
    fmt_delta(b, sizeof b, g_touch_up_ns ? now - g_touch_up_ns : 0);
    snprintf(kv, sizeof kv, "since_dispatch_ms=%s since_touch_up_ms=%s", a, b);
    g_phase = 0;
    emit_at(&ts, "transition_end", kv);
}
