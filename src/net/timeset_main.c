#define _GNU_SOURCE
#include "timepol.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Reads a decimal unix time, applies the floor and the slack, then
   clock_settime. Nothing else. The image may grant CAP_SYS_TIME to this
   binary alone. */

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
    time_t proposed, now, floor;
    struct timespec ts;
    const char *floor_path;
    if (argc < 2 || argc > 3) return 2;
    if (parse_proposed(argv[1], &proposed) != 0) return 2;
    floor_path = (argc == 3) ? argv[2] : NULL;
    if (floor_path && floor_path[0]) pf_time_test_floor_path(floor_path);
    if (pf_time_floor_read(&floor) != 0) return 2;
    memset(&ts, 0, sizeof ts);
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 2;
    now = ts.tv_sec;
    if (pf_time_policy(now, proposed, floor, (time_t)PF_SOURCE_DATE_EPOCH) != PF_TIME_OK)
        return 1;
    memset(&ts, 0, sizeof ts);
    ts.tv_sec = proposed;
    if (clock_settime(CLOCK_REALTIME, &ts) != 0) return 3;
    if (pf_time_floor_write(proposed) != 0) return 4;
    return 0;
}
