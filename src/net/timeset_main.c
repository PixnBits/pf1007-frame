#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "timepol.h"

#include <dirent.h>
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
   deny-step; the frame image does not.
   --selftest prints the capability state after startup hardening and
   exits. It does not call clock_settime and does not write the floor.
   The helper stays euid 0 when it is setuid root. The floor file has
   to be created owned by root, so dropping to the real uid for every
   call except clock_settime does not fit. docs/HOOKS.md. */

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

static int selftest(void) {
    FILE *f;
    DIR *d;
    struct dirent *de;
    char line[256];
    unsigned long long cap_inh = 0, cap_prm = 0, cap_eff = 0, cap_bnd = 0, cap_amb = 0;
    int nnp = -1, extra = 0, dfd;
    int saw_inh = 0, saw_prm = 0, saw_eff = 0, saw_bnd = 0, saw_amb = 0, saw_nnp = 0;
    f = fopen("/proc/self/status", "r");
    if (!f) return PF_TIMESET_USAGE;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "CapInh: %llx", &cap_inh) == 1) saw_inh = 1;
        else if (sscanf(line, "CapPrm: %llx", &cap_prm) == 1) saw_prm = 1;
        else if (sscanf(line, "CapEff: %llx", &cap_eff) == 1) saw_eff = 1;
        else if (sscanf(line, "CapBnd: %llx", &cap_bnd) == 1) saw_bnd = 1;
        else if (sscanf(line, "CapAmb: %llx", &cap_amb) == 1) saw_amb = 1;
        else if (sscanf(line, "NoNewPrivs: %d", &nnp) == 1) saw_nnp = 1;
    }
    fclose(f);
    if (!saw_inh || !saw_prm || !saw_eff || !saw_bnd || !saw_amb || !saw_nnp)
        return PF_TIMESET_USAGE;
    d = opendir("/proc/self/fd");
    if (!d) return PF_TIMESET_USAGE;
    dfd = dirfd(d);
    while ((de = readdir(d)) != NULL) {
        char *end = NULL;
        long n = strtol(de->d_name, &end, 10);
        if (end == de->d_name || (end && *end)) continue;
        if (n > 2 && n != dfd) extra++;
    }
    closedir(d);
    printf("CapInh: %016llx\n", cap_inh);
    printf("CapPrm: %016llx\n", cap_prm);
    printf("CapEff: %016llx\n", cap_eff);
    printf("CapBnd: %016llx\n", cap_bnd);
    printf("CapAmb: %016llx\n", cap_amb);
    printf("NoNewPrivs: %d\n", nnp);
    printf("ExtraFds: %d\n", extra);
    return 0;
}

int main(int argc, char **argv) {
    time_t proposed, now, floor, build, upper;
    struct timespec ts;
    int argi = 1;
    int mode = 0; /* 0 step, 1 floor, 2 dry-step, 3 deny-step */
    /* Cap drop while euid is 0, no_new_privs, or reopening fd 0-2 failed.
       Exit 2 is the existing status for a request the helper cannot start.
       Exit 5 is a written floor, so it is not an internal-error status. */
    if (pf_time_harden() != 0) return PF_TIMESET_USAGE;
    if (argc >= 2 && strcmp(argv[1], "--selftest") == 0) {
        if (argc != 2) return PF_TIMESET_USAGE;
        return selftest();
    }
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
