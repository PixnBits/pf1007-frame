#!/bin/sh
# Host harness for the pure release gate. Compiles the header with the
# system compiler. Does not build a kernel and does not open a device.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
HDR=$ROOT/image/kernel/pf1007_rw_release.h
CC=${CC:-cc}

fail() {
    printf '%s\n' "test_rw_release_gate: $*" >&2
    exit 1
}

if [ ! -f "$HDR" ]; then
    fail "missing $HDR"
fi

D=$(mktemp -d "${TMPDIR:-/tmp}/rw-gate.XXXXXX")
cleanup() {
    rm -rf "$D"
}
# EXIT alone is not enough: a TERM does not run the EXIT trap.
trap cleanup EXIT INT TERM HUP

cat > "$D/rw_gate.c" << 'EOF'
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef EPERM
#define EPERM 1
#endif
#ifndef EINVAL
#define EINVAL 22
#endif
#ifndef EALREADY
#define EALREADY 114
#endif

#include "pf1007_rw_release.h"

static int fails;

static void expect_eq(const char *name, int got, int want)
{
    if (got != want) {
        fprintf(stderr, "%s: got %d want %d\n", name, got, want);
        fails++;
    }
}

static const char good_cmd[] =
    "loglevel=4 pf_firstboot=auto pf_uboot_bootdev=0 pf_uboot_script=mmc:0";

static int check(const char *cmd, int force, int main_area, int already,
        int cap, const char *buf, unsigned long len)
{
    return pf1007_rw_release_check(cmd, force, main_area, already, cap,
            buf, len);
}

static int flag;
static int effects;

static int cmpxchg_local(int *p, int oldv, int newv)
{
    int cur = *p;

    if (cur == oldv)
        *p = newv;
    return cur;
}

/* Same order as the sysfs store: the gate, then one winner. */
static int store_release(const char *cmd, int force, int main_area, int cap,
        const char *buf, unsigned long len)
{
    int rc;

    rc = pf1007_rw_release_check(cmd, force, main_area, flag, cap, buf, len);
    if (rc)
        return rc;
    if (cmpxchg_local(&flag, 0, 1) != 0)
        return -EALREADY;
    effects++;
    return 0;
}

int main(void)
{
    const char rel[] = {'r', 'e', 'l', 'e', 'a', 's', 'e', '\n', '\n'};
    char cmd[512];

    expect_eq("allowed",
            check(good_cmd, 1, 1, 0, 1, rel, 7), 0);
    expect_eq("allowed newline",
            check(good_cmd, 1, 1, 0, 1, rel, 8), 0);

    snprintf(cmd, sizeof cmd, "loglevel=4 pf_uboot_bootdev=0 pf_uboot_script=mmc:0");
    expect_eq("missing firstboot",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);
    snprintf(cmd, sizeof cmd,
            "pf_firstboot=auto pf_firstboot=auto pf_uboot_bootdev=0 pf_uboot_script=mmc:0");
    expect_eq("duplicate firstboot",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);
    snprintf(cmd, sizeof cmd,
            "pf_firstboot=yes pf_uboot_bootdev=0 pf_uboot_script=mmc:0");
    expect_eq("wrong firstboot",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);

    snprintf(cmd, sizeof cmd, "pf_firstboot=auto pf_uboot_script=mmc:0");
    expect_eq("missing bootdev",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);
    snprintf(cmd, sizeof cmd,
            "pf_firstboot=auto pf_uboot_bootdev=1 pf_uboot_script=mmc:0");
    expect_eq("bootdev 1",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);
    snprintf(cmd, sizeof cmd,
            "pf_firstboot=auto pf_uboot_bootdev= pf_uboot_script=mmc:0");
    expect_eq("empty bootdev",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);
    snprintf(cmd, sizeof cmd,
            "pf_firstboot=auto pf_uboot_bootdev=0 pf_uboot_bootdev=0 pf_uboot_script=mmc:0");
    expect_eq("duplicate bootdev",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);
    snprintf(cmd, sizeof cmd,
            "pf_firstboot=auto xpf_uboot_bootdev=0 pf_uboot_script=mmc:0");
    expect_eq("bootdev substring",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);
    snprintf(cmd, sizeof cmd,
            "pf_firstboot=auto pf_uboot_bootdev=00 pf_uboot_script=mmc:0");
    expect_eq("bootdev 00",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);

    snprintf(cmd, sizeof cmd, "pf_firstboot=auto pf_uboot_bootdev=0");
    expect_eq("missing script",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);
    snprintf(cmd, sizeof cmd,
            "pf_firstboot=auto pf_uboot_bootdev=0 pf_uboot_script=mmc:2");
    expect_eq("script mmc:2",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);
    snprintf(cmd, sizeof cmd,
            "pf_firstboot=auto pf_uboot_bootdev=0 pf_uboot_script=mmc:0 pf_uboot_script=mmc:0");
    expect_eq("duplicate script",
            check(cmd, 1, 1, 0, 1, rel, 7), -EPERM);

    expect_eq("not force-ro",
            check(good_cmd, 0, 1, 0, 1, rel, 7), -EPERM);
    expect_eq("boot area",
            check(good_cmd, 1, 0, 0, 1, rel, 7), -EPERM);
    expect_eq("not capable",
            check(good_cmd, 1, 1, 0, 0, rel, 7), -EPERM);
    expect_eq("short buffer",
            check(good_cmd, 1, 1, 0, 1, rel, 6), -EINVAL);
    expect_eq("two newlines",
            check(good_cmd, 1, 1, 0, 1, rel, 9), -EINVAL);
    expect_eq("rw buffer",
            check(good_cmd, 1, 1, 0, 1, "rw", 2), -EINVAL);
    expect_eq("empty buffer",
            check(good_cmd, 1, 1, 0, 1, "", 0), -EINVAL);
    expect_eq("null buffer",
            check(good_cmd, 1, 1, 0, 1, NULL, 0), -EINVAL);
    expect_eq("already released",
            check(good_cmd, 1, 1, 1, 1, rel, 7), -EALREADY);

    flag = 0;
    effects = 0;
    expect_eq("failed store buf",
            store_release(good_cmd, 1, 1, 1, "releas", 6), -EINVAL);
    expect_eq("failed store flag", flag, 0);
    expect_eq("failed store effects", effects, 0);
    expect_eq("failed store capable",
            store_release(good_cmd, 1, 1, 0, rel, 7), -EPERM);
    expect_eq("failed store flag still", flag, 0);
    expect_eq("failed store effects still", effects, 0);

    expect_eq("first release",
            store_release(good_cmd, 1, 1, 1, rel, 7), 0);
    expect_eq("first flag", flag, 1);
    expect_eq("first effects", effects, 1);
    expect_eq("second release",
            store_release(good_cmd, 1, 1, 1, rel, 8), -EALREADY);
    expect_eq("second flag", flag, 1);
    expect_eq("second effects", effects, 1);

    /* The gate saw a clear flag. Another store won before cmpxchg. */
    flag = 1;
    effects = 1;
    expect_eq("race check",
            check(good_cmd, 1, 1, 0, 1, rel, 7), 0);
    expect_eq("race cmpxchg",
            cmpxchg_local(&flag, 0, 1) != 0 ? -EALREADY : 0, -EALREADY);
    expect_eq("race flag", flag, 1);
    expect_eq("race effects", effects, 1);

    expect_eq("tokens after dashdash",
            check("-- pf_firstboot=auto pf_uboot_bootdev=0 pf_uboot_script=mmc:0",
                    1, 1, 0, 1, rel, 7), -EPERM);
    expect_eq("junk after dashdash",
            check("pf_firstboot=auto pf_uboot_bootdev=0 pf_uboot_script=mmc:0 -- pf_firstboot=no",
                    1, 1, 0, 1, rel, 7), 0);
    expect_eq("tab separated",
            check("pf_firstboot=auto\tpf_uboot_bootdev=0\tpf_uboot_script=mmc:0",
                    1, 1, 0, 1, rel, 7), 0);
    expect_eq("newline separated",
            check("pf_firstboot=auto\npf_uboot_bootdev=0\npf_uboot_script=mmc:0",
                    1, 1, 0, 1, rel, 7), 0);
    expect_eq("dashdash prefix",
            check("pf_firstboot=auto pf_uboot_bootdev=0 pf_uboot_script=mmc:0 --x pf_firstboot=no",
                    1, 1, 0, 1, rel, 7), -EPERM);

    if (fails) {
        fprintf(stderr, "test_rw_release_gate: %d failure(s)\n", fails);
        return 1;
    }
    return 0;
}
EOF

"$CC" -std=c11 -Wall -Wextra -Werror -I"$ROOT/image/kernel" \
    -o "$D/rw_gate" "$D/rw_gate.c" || fail "compile"
"$D/rw_gate" || fail "harness"

printf '%s\n' "test_rw_release_gate ok"
