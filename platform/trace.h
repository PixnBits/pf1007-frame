#ifndef PF_TRACE_H
#define PF_TRACE_H

#include <stdint.h>
#include <time.h>

/* PF_TRACE=1, read once by pf_trace_init. Off is one branch: no clock,
   no formatting, no allocation. Call sites use PF_TRACE. */
extern int pf_trace_on;

void pf_trace_init(void);

/* Test hooks. The frame binary does not call these. */
void pf_trace_test_set(int on);
void pf_trace_test_set_clock(void (*fn)(struct timespec *ts));
void pf_trace_test_set_line(void (*fn)(const char *line));
int pf_trace_test_clock_calls(void);
void pf_trace_test_reset_counts(void);

/* Only call through PF_TRACE, so the off path never enters. */
int64_t pf_trace_now_ns(void);
void pf_trace_touch(int down, int slot, int raw_x, int raw_y, int x, int y);
void pf_trace_gesture(const char *kind, const char *detail);
void pf_trace_action(const char *name, int photo);
void pf_trace_buffer(int hit, int decode_ms, int photo);
/* Held slideshow step. Does not start a latency phase. */
void pf_trace_step(const char *what, int dir);
void pf_trace_transition_start(void);
void pf_trace_flush(int64_t dur_ns, int x, int y, int w, int h, int rotated);
void pf_trace_transition_end(void);

#define PF_TRACE(stmt) do { if (__builtin_expect(pf_trace_on, 0)) { stmt; } } while (0)

#endif
