#ifndef PF_NET_CLOCK_H
#define PF_NET_CLOCK_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* Baked build instant. TLS stays closed until CLOCK_REALTIME is at least this. */
#ifndef PF_SOURCE_DATE_EPOCH
#error "PF_SOURCE_DATE_EPOCH is not set"
#endif

time_t pf_clock_now(void);
int pf_clock_set(time_t t);
/* 1 when the wall clock is at or after the build instant. */
int pf_clock_ready(void);
/* 1 after this process has accepted an NTP answer. RTC alone is not this. */
int pf_clock_trusted(void);
void pf_clock_note_ntp(void);
int64_t pf_mono_ms(void);
int pf_random(void *buf, size_t n);

/* Test hooks. NULL now restores clock_gettime. NULL set restores the helper
   (pf1007-timeset). This file does not call clock_settime. The frame does not
   call this. */
void pf_clock_test_hooks(time_t (*now_fn)(void), int (*set_fn)(time_t t));
#ifdef PF_TEST
void pf_clock_test_set_trusted(int on);
#endif

#endif
