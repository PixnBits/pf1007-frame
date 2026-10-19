#define _GNU_SOURCE
#include "timepol.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Step: one decimal unix time, then the saved floor, the 300-second
   backward slack, and the upper bound (build instant plus 20 years).
   Validation finishes before clock_settime. A step does not write the
   floor file. Floor: "floor <unix time>". That verb does not call
   clock_settime. The value is a certificate notBefore. It raises the
   floor file only, never above the current clock, and never above the
   upper bound. A value below the stored floor returns unchanged and
   does not write. The floor file is /var/lib/pf1007/clock.floor.
   PF_TIMESET_TEST may pass that path as one extra argument. The frame
   helper does not accept it. Host tests also accept dry-step and
   deny-step; the frame image does not. */

static int parse_proposed(const char *s, time_t *out) {
    const char *p;
    char *end = NULL;
    long long v;
    size_t n;
    if (!s || !s[0] || !out) return -1;
    n = strlen(s);
    if (n < 1 || n > 18) return -1;
    for (p = s; *p; p++) {
        if (*p < '0' || *p > '9') return -1;
    }
    errno = 0;
    v = strtoll(s, &end, 10);
    if (!end || end == s || *end || errno) return -1;
    if (v < 0) return -1;
    *out = (time_t)v;
    if ((long long)*out != v) return -1;
    return 0;
}

int main(int argc, char **argv) {
    time_t proposed, now, floor, build, upper;
    struct timespec ts;
    int argi = 1;
    int mode = 0; /* 0 step, 1 floor, 2 dry-step, 3 deny-step */
    if (argc < 2) return PF_TIMESET_USAGE;
    if (strcmp(argv[1], "floor") == 0) {
        mode = 1;
        argi = 2;
    }
#if !defined(PF_TARGET_FRAME)
    else if (strcmp(argv[1], "dry-step") == 0) {
        mode = 2;
        argi = 2;
    } else if (strcmp(argv[1], "deny-step") == 0) {
        mode = 3;
        argi = 2;
    }
#endif
    if (argi >= argc) return PF_TIMESET_USAGE;
    if (parse_proposed(argv[argi], &proposed) != 0) return PF_TIMESET_USAGE;
#if defined(PF_TIMESET_TEST)
    if (argc > argi + 2) return PF_TIMESET_USAGE;
    {
        const char *floor_path = (argc == argi + 2) ? argv[argi + 1] : NULL;
        if (floor_path && floor_path[0]) pf_time_test_floor_path(floor_path);
    }
#else
    if (argc != argi + 1) return PF_TIMESET_USAGE;
#endif
    build = (time_t)PF_SOURCE_DATE_EPOCH;
    upper = build + (time_t)PF_TIME_HORIZON;
    if (pf_time_floor_read(&floor) != 0) return PF_TIMESET_USAGE;
    memset(&ts, 0, sizeof ts);
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return PF_TIMESET_USAGE;
    now = ts.tv_sec;
    if (mode == 1) {
        int wr;
        if (proposed < build || proposed > upper || proposed > now) return PF_TIMESET_REFUSED;
        wr = pf_time_floor_write(proposed);
        if (wr == 1) return PF_TIMESET_FLOOR_UNCHANGED;
        if (wr != 0) return PF_TIMESET_FLOOR_FAILED;
        return PF_TIMESET_FLOOR_WRITTEN;
    }
    if (pf_time_policy(now, proposed, floor, build) != PF_TIME_OK) return PF_TIMESET_REFUSED;
#if !defined(PF_TARGET_FRAME)
    if (mode == 2) return PF_TIMESET_STEPPED;
    if (mode == 3) return PF_TIMESET_CLOCK_DENIED;
#endif
    memset(&ts, 0, sizeof ts);
    ts.tv_sec = proposed;
    if (clock_settime(CLOCK_REALTIME, &ts) != 0) return PF_TIMESET_CLOCK_DENIED;
    return PF_TIMESET_STEPPED;
}
