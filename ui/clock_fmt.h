#ifndef PF_CLOCK_FMT_H
#define PF_CLOCK_FMT_H

#include <stddef.h>

/* Time-of-day string. hour is 0-23, min is 0-59. format_24 is 0 for 12-hour
   and 1 for 24-hour. 12h is "7:14 PM", "12:00 AM" at midnight, "12:00 PM" at
   noon (no leading zero). 24h is "19:14", "07:00", "00:00", "12:00".
   Writes into buf and returns it. A bad buf returns "". */
const char *pf_clock_fmt(int hour, int min, int format_24, char *buf, size_t n);

/* Minutes from midnight. Wraps a 24-hour day. */
const char *pf_clock_fmt_mins(int mins, int format_24, char *buf, size_t n);

#endif
