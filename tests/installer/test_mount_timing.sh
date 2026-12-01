#!/bin/sh
# p4 mount and MMC resolve logs show the wait. The mount command is unchanged.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/trace.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/identify.sh"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

grep -F -q 'report-prep start' "$ROOT/image/installer/lib/identify.sh" \
    || fail "report-prep breadcrumb missing"

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
export PF_INSTALLER_TEST=1
export PF_SYSFS=$work/sys
export PF_PROC=$work/proc
export PF_TRACE_SPOOL=$work/spool.log
export PF_LOG=$work/firstboot.log
unset PF_P4 PF_MIRROR PF_UI PF_FAULT
mkdir -p "$work/sys" "$work/proc" "$work/mp" "$work/bin"
: > "$work/proc/mounts"
: > "$PF_TRACE_SPOOL"

cat > "$work/bin/mount" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$work/mount.log"
if ! grep -F -q 'result=cmd=start' "$PF_TRACE_SPOOL"; then
    printf 'early\n' >> "$work/mount.log"
    exit 1
fi
sleep 0.4
exit 0
EOF
chmod 755 "$work/bin/mount"

spec=$work/node
: > "$spec"
PATH="$work/bin:$PATH" pf_mount_logged p4-mount "$spec" "$work/mp" -t vfat -o rw \
    || fail "present mount failed"
grep -F -q 'node=present poll=0' "$PF_TRACE_SPOOL" || fail "present poll"
grep -F -q 'result=cmd=start' "$PF_TRACE_SPOOL" || fail "cmd=start"
grep -F -q 'result=cmd=return rc=0 elapsed=' "$PF_TRACE_SPOOL" || fail "cmd=return"
grep -F -q 'result=ok' "$PF_TRACE_SPOOL" || fail "mount ok"
_el=$(sed -n 's/.*result=cmd=return rc=0 elapsed=//p' "$PF_TRACE_SPOOL" | head -1)
awk -v e="$_el" 'BEGIN { exit !(e+0 >= 0.2) }' || fail "elapsed $_el is not the mount wait"
grep -E -q -- '(^|[[:space:]])-t[[:space:]]+vfat([[:space:]]|$)' "$work/mount.log" || fail "mount args dropped vfat"
if grep -q early "$work/mount.log"; then
    fail "mount started before cmd=start"
fi
# Order: poll, start, return, ok.
awk '
    /node=present poll=0/ && !a { a = NR }
    /result=cmd=start/ && !b { b = NR }
    /result=cmd=return/ && !c { c = NR }
    /result=ok/ && !d { d = NR }
    END { if (!(a && b && c && d && a < b && b < c && c < d)) exit 1 }
' "$PF_TRACE_SPOOL" || fail "mount log order"

: > "$PF_TRACE_SPOOL"
: > "$work/mount.log"
PATH="$work/bin:$PATH" pf_mount_logged p4-mount "$work/missing-node" "$work/mp2" -t vfat -o rw \
    || fail "missing-node mount was not attempted"
grep -F -q 'node=missing poll=0' "$PF_TRACE_SPOOL" || fail "missing poll"
grep -F -q 'result=cmd=start' "$PF_TRACE_SPOOL" || fail "missing cmd=start"
[ -s "$work/mount.log" ] || fail "missing node skipped mount"

# Resolve: try 0 misses, pf_sleep creates the node, try 1 hits. No real sleep 1.
: > "$PF_TRACE_SPOOL"
sys=$PF_SYSFS
pf_sleep() {
    mkdir -p "$sys/devices/platform/soc/1c0f000.mmc/host" "$sys/block/mmcblk0"
    printf 'SD\n' > "$sys/devices/platform/soc/1c0f000.mmc/host/type"
    ln -sfn "$sys/devices/platform/soc/1c0f000.mmc/host" "$sys/block/mmcblk0/device"
    return 0
}
export PF_MMC_WAIT_S=2
_t0=$(awk '{ print $1 }' /proc/uptime)
got=$(pf_resolve_mmc_wait 1c0f000.mmc SD) || fail "resolve did not find the node"
_t1=$(awk '{ print $1 }' /proc/uptime)
[ "$got" = mmcblk0 ] || fail "resolve got $got"
grep -F -q 'try=0 found=none elapsed=' "$PF_TRACE_SPOOL" || fail "try 0 elapsed"
grep -F -q 'try=1 found=mmcblk0 elapsed=' "$PF_TRACE_SPOOL" || fail "try 1 elapsed"
awk -v a="$_t0" -v b="$_t1" 'BEGIN { exit !((b+0) - (a+0) < 0.8) }' \
    || fail "resolve slept for real"

echo "test_mount_timing ok"
