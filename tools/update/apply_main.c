#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
/* pf1007-apply: offline writer for the inactive slot. No network.
   Root only. The production binary (no PF_APPLY_TEST) rejects
   --p1, --staged, --floor, --pubkey, and --build as usage before the
   root check and before any file is opened. A host test build defines
   PF_APPLY_TEST and then accepts those separate tokens (not --p1=dir):
     --p1 dir      default /run/pf-p1
     --staged dir  default /data/update/staged
     --floor dir   default /data/var/lib/pf1007
     --pubkey path default /usr/share/pf1007/update-pub.pem
     --build n     canonical decimal 0..4294967295; omitted reads
                   PF_BUILD_NUM from /etc/pf1007-build
   A non-root uid returns 2 when no rejected flag was present.
   The slot is pf_slot= in /proc/cmdline. Anything else is usage.
   Exit codes match pf_upd_apply:
     0 OK
     1 USAGE
     2 NOTROOT
     3 VERIFY
     4 ENV
     5 ACTIVE
     6 SPACE
     7 IO
     8 ATTEMPTS
     9 READBACK
    10 BUSY
    11 KILLED
    12 NOSLOT
   No pf_slot token is 12 and does not call the apply library. */
#include "apply.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <fcntl.h>

static int decimal_u32(const char *s, uint32_t *out) {
    unsigned long long v = 0;
    size_t i, n;
    if (!s || !s[0]) return -1;
    n = strlen(s);
    if (n > 1 && s[0] == '0') return -1;
    if (n > 10) return -1;
    for (i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10u + (unsigned)(s[i] - '0');
    }
    if (v > 4294967295ull) return -1;
    *out = (uint32_t)v;
    return 0;
}

static char read_slot(const char *path) {
    char buf[512];
    char slot = 0;
    int fd, n = 0, i;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    for (;;) {
        ssize_t r = read(fd, buf + n, sizeof buf - 1 - (size_t)n);
        if (r < 0) {
            close(fd);
            return 0;
        }
        if (r == 0) break;
        n += (int)r;
        if ((size_t)n >= sizeof buf - 1) break;
    }
    close(fd);
    buf[n] = 0;
    for (i = 0; i + 9 <= n; i++) {
        if ((i == 0 || buf[i - 1] == ' ' || buf[i - 1] == '\n' || buf[i - 1] == '\t') &&
            memcmp(buf + i, "pf_slot=", 8) == 0) {
            char c = buf[i + 8];
            char end = (i + 9 < n) ? buf[i + 9] : 0;
            if ((c == 'a' || c == 'b') && (end == 0 || end == ' ' || end == '\n' || end == '\t'))
                slot = c;
            break;
        }
    }
    return slot;
}

static int take_arg(int argc, char **argv, int *i, const char **dst) {
    if (*i + 1 >= argc) return -1;
    if (!argv[*i + 1][0] || argv[*i + 1][0] == '-') return -1;
    *dst = argv[++(*i)];
    return 0;
}

int main(int argc, char **argv) {
    const char *p1 = "/run/pf-p1";
    const char *staged = "/data/update/staged";
    const char *floor = "/data/var/lib/pf1007";
    const char *pub = "/usr/share/pf1007/update-pub.pem";
    const char *build_arg = NULL;
    pf_upd_apply_cfg cfg;
    uint32_t build = 0;
    char slot;
    int i;

#ifndef PF_APPLY_TEST
    /* mutation-anchor: apply-prod-no-overrides */
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--pubkey") == 0 || strcmp(argv[i], "--floor") == 0 ||
            strcmp(argv[i], "--p1") == 0 || strcmp(argv[i], "--staged") == 0 ||
            strcmp(argv[i], "--build") == 0)
            return PF_UPA_USAGE;
    }
    /* mutation-anchor: apply-prod-no-overrides-end */
#endif
    if (geteuid() != 0) return PF_UPA_NOTROOT;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--p1") == 0) {
            if (take_arg(argc, argv, &i, &p1) != 0) return PF_UPA_USAGE;
        } else if (strcmp(argv[i], "--staged") == 0) {
            if (take_arg(argc, argv, &i, &staged) != 0) return PF_UPA_USAGE;
        } else if (strcmp(argv[i], "--floor") == 0) {
            if (take_arg(argc, argv, &i, &floor) != 0) return PF_UPA_USAGE;
        } else if (strcmp(argv[i], "--pubkey") == 0) {
            if (take_arg(argc, argv, &i, &pub) != 0) return PF_UPA_USAGE;
        } else if (strcmp(argv[i], "--build") == 0) {
            if (i + 1 >= argc || !argv[i + 1][0] || argv[i + 1][0] == '-') return PF_UPA_USAGE;
            build_arg = argv[++i];
        } else {
            return PF_UPA_USAGE;
        }
    }
    if (build_arg && decimal_u32(build_arg, &build) != 0) return PF_UPA_USAGE;
    slot = read_slot("/proc/cmdline");
    if (slot != 'a' && slot != 'b') return PF_UPA_NOSLOT;

    memset(&cfg, 0, sizeof cfg);
    cfg.p1_dir = p1;
    cfg.staged_dir = staged;
    cfg.floor_dir = floor;
    cfg.pubkey_path = pub;
    cfg.build_file = "/etc/pf1007-build";
    cfg.running_build = build;
    cfg.running_build_set = build_arg ? 1 : 0;
    cfg.slot = slot;
    cfg.cmdline_path = "/proc/cmdline";
    pf_upd_env_real(&cfg.env);
    return pf_upd_apply(&cfg);
}
