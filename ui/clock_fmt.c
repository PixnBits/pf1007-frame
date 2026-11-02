#include "clock_fmt.h"

#include <stdio.h>

const char *pf_clock_fmt(int hour, int min, int format_24, char *buf, size_t n) {
    const char *ap;
    if (!buf || n == 0) return "";
    buf[0] = 0;
    if (hour < 0) hour = 0;
    if (min < 0) min = 0;
    hour %= 24;
    min %= 60;
    if (format_24) {
        snprintf(buf, n, "%02d:%02d", hour, min);
        return buf;
    }
    ap = hour >= 12 ? "PM" : "AM";
    hour %= 12;
    if (hour == 0) hour = 12;
    snprintf(buf, n, "%d:%02d %s", hour, min, ap);
    return buf;
}

const char *pf_clock_fmt_mins(int mins, int format_24, char *buf, size_t n) {
    if (mins < 0) mins = 0;
    mins %= 24 * 60;
    return pf_clock_fmt(mins / 60, mins % 60, format_24, buf, n);
}
