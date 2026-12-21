#!/bin/sh
# RAM spool, later replay onto p4, sanitizer, and a nonblocking mirror.
# No block devices. The host installer binary must not open /dev/kmsg.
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

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
export PF_INSTALLER_TEST=1
export PF_TRACE_SPOOL=$work/spool.log
unset PF_P4 PF_LOG PF_MIRROR

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

grep -q 'timeout 20 mount' "$ROOT/image/installer/lib/identify.sh" \
    || fail "p4 mount is not bounded"
grep -q -- '-t vfat' "$ROOT/image/installer/lib/identify.sh" \
    || fail "p4 mount is not vfat"

pf_trace before-card ok
grep -E -q '^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z up=.* step=before-card result=ok$' \
    "$PF_TRACE_SPOOL" || fail "stamp missing"
pf_trace leak 'mac 00:11:22:33:44:55 cid=abc123'
if grep -E '00:11:22:33:44:55|abc123' "$PF_TRACE_SPOOL"; then
    fail "spool kept a secret"
fi
grep -q 'cid=\[id\]' "$PF_TRACE_SPOOL" || fail "cid was not masked"

# Success is refused until p4 has the line. The attempt stays in RAM.
if pf_trace_claim_success; then
    fail "claimed success with no p4"
fi
if [ -e "$work/p4/pf-boot.log" ]; then
    fail "p4 log appeared before the directory existed"
fi
grep -q 'step=before-card result=ok' "$PF_TRACE_SPOOL" || fail "ram spool dropped the early line"

mkdir -p "$work/p4" "$work/p2/log"
export PF_P4=$work/p4
export PF_LOG=$work/p2/log/firstboot.log
pf_trace_persist || fail "replay persist failed"
grep -q 'step=before-card result=ok' "$PF_P4/pf-boot.log" || fail "p4 missed the early line"
grep -q 'step=before-card result=ok' "$PF_LOG" || fail "p2 log missed the early line"
pf_trace_claim_success || fail "claim after replay failed"
grep -q 'step=firstboot-complete result=ok' "$PF_P4/pf-boot.log" \
    || fail "p4 missing success line"

ui=$ROOT/out/bin/pf1007-installer
make -C "$ROOT" -s out/bin/pf1007-installer
: > "$work/mirror.txt"
printf 'hello-trace\n' | env PF_NBWRITE_ANY=1 "$ui" --nbwrite "$work/mirror.txt"
grep -q 'hello-trace' "$work/mirror.txt" || fail "nbwrite did not land"
if ! timeout 2 env PF_NBWRITE_ANY=1 "$ui" --nbwrite "$work/missing-nb" </dev/null; then
    fail "missing nbwrite path blocked or failed"
fi
if [ -e "$work/missing-nb" ]; then
    fail "nbwrite created a missing path"
fi

mkfifo "$work/fifo"
if ! timeout 2 env PF_NBWRITE_ANY=1 "$ui" --nbwrite "$work/fifo" </dev/null; then
    fail "fifo nbwrite blocked or failed"
fi
strace -o "$work/klog" -e trace=openat,open \
    env PF_NBWRITE_ANY=1 "$ui" --nbwrite /dev/kmsg </dev/null
if grep -F '/dev/kmsg' "$work/klog"; then
    fail "test binary opened /dev/kmsg"
fi

export PF_MIRROR=$work/mirror2.txt
: > "$PF_MIRROR"
export PF_UI=$ui
export PF_NBWRITE_ANY=1
pf_trace mirror-check ok
grep -q 'step=mirror-check result=ok' "$PF_MIRROR" || fail "mirror missed the line"

# A mirror target whose close stalls must not slow pf_trace.
# The hook sleeps far longer than the bound; pf_trace must return anyway.
cat > "$work/stall-hook" << 'EOF'
#!/bin/sh
# Simulate a gadget tty close that waits out GS_CLOSE_TIMEOUT.
sleep 8
if [ -n "${1:-}" ]; then
    cat >> "$1"
fi
EOF
chmod 0755 "$work/stall-hook"
: > "$work/stall-mirror.txt"
export PF_TRACE_MIRROR_HOOK=$work/stall-hook
export PF_MIRROR=$work/stall-mirror.txt
_t0=$(cut -d' ' -f1 /proc/uptime)
pf_trace stall-check ok
_t1=$(cut -d' ' -f1 /proc/uptime)
unset PF_TRACE_MIRROR_HOOK
grep -q 'step=stall-check result=ok' "$PF_TRACE_SPOOL" || fail "stall spool missed the line"
_elapsed=$(awk -v a="$_t0" -v b="$_t1" 'BEGIN { d = (b+0)-(a+0); if (d<0) d=0; printf "%.2f\n", d }')
awk -v e="$_elapsed" 'BEGIN { exit !(e+0 < 2) }' \
    || fail "stalling mirror blocked pf_trace (${_elapsed}s)"

echo "test_trace ok"
