#!/bin/sh
# Dev-console PID1 traps SIGTERM, syncs, and runs reboot -f.
# Release init does not. This test never executes the production trap line:
# BusyBox standalone applets ignore PATH, so a bare reboot would be the real
# applet. The executed copy uses absolute mock paths only. No reboot binary
# from /sbin or /bin is invoked, and the host PID 1 is never signaled.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

cleanup() {
    if pf_own_group_ok "${sid:-}"; then
        pf_own_group_signal KILL "$sid" || true
        wait "$sid" 2>/dev/null || true
    elif pf_own_pid_ok "${sid:-}"; then
        pf_own_pid_signal KILL "$sid" || true
        wait "$sid" 2>/dev/null || true
    fi
    sid=
    for _d in "${rel_dir:-}" "${dev_dir:-}" "${work:-}"; do
        if [ -n "$_d" ]; then
            rm -rf "$_d"
        fi
    done
}
trap cleanup EXIT
# gen_one runs under $(...). Arm after the EXIT trap above so that trap
# still runs first, and the returned directory stays on this list.
pf_tmp_arm

count_word() {
    grep -o -F "$1" "$2" | wc -l | tr -d ' '
}

gen_one() {
    _flag=$1
    _dir=$(mktemp -d)
    pf_tmp_register "$_dir"
    stub_list_sources "$ROOT" "$_dir/out/image"
    if [ "$_flag" = 1 ]; then
        env PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 PF_NO_FIRMWARE=1 \
            PF_GEN_OUT="$_dir/out/image" \
            "$ROOT/image/initramfs/gen.sh" >/dev/null
    else
        env PF_DEV_CONSOLE=0 PF_NO_FIRMWARE=1 \
            PF_GEN_OUT="$_dir/out/image" \
            "$ROOT/image/initramfs/gen.sh" >/dev/null
    fi
    # The frame list temp is still removed with this subshell. The
    # returned directory has to outlive it.
    pf_tmp_handoff "$_dir"
    printf '%s\n' "$_dir"
}

command -v unshare >/dev/null || fail "unshare is required"
command -v setsid >/dev/null || fail "setsid is required"

rel_dir=$(gen_one 0)
dev_dir=$(gen_one 1)
rel=$rel_dir/out/image/initramfs/init
dev=$dev_dir/out/image/initramfs/init

for _word in ttyGS0 getty setsid /bin/sh; do
    _n=$(count_word "$_word" "$rel")
    [ "$_n" = 0 ] || fail "release $_word count $_n"
    _n=$(count_word "$_word" "$dev")
    [ "$_n" = 1 ] || fail "dev $_word count $_n"
done
if grep -F -q "trap 'sync; reboot -f' TERM" "$rel"; then
    fail "release init gained a reboot trap"
fi
if grep -F -q 'pf-firstboot.sh &' "$rel"; then
    fail "release first-boot is backgrounded"
fi
grep -F -x -q '  /usr/lib/pf1007/pf-firstboot.sh' "$rel" || fail "release lost foreground first-boot"
_n=$(grep -c -F 'while true; do sleep 60; done' "$rel" || true)
[ "$_n" = 3 ] || fail "release sleep 60 count $_n"
_n=$(grep -c -F 'while true; do sleep 60; done' "$dev" || true)
[ "$_n" = 1 ] || fail "dev sleep 60 count $_n"
grep -F -x -q '  while true; do sleep 1; done' "$dev" || fail "dev hold a"
grep -F -x -q 'while true; do sleep 1; done' "$dev" || fail "dev hold b"
_n=$(grep -c -F -x "trap 'sync; reboot -f' TERM" "$dev" || true)
[ "$_n" = 1 ] || fail "dev trap count $_n"
awk '
    $0 == "trap '\''sync; reboot -f'\'' TERM" { t = NR }
    t && $0 == "(" && !s { s = NR }
    END { if (!(t && s && t < s)) exit 1 }
' "$dev" || fail "trap is not before the getty subshell"
grep -F -x -q '  /usr/lib/pf1007/pf-firstboot.sh &' "$dev" || fail "dev first-boot is not backgrounded"
grep -F -q 'mutation-anchor: dev-reboot-wait' "$dev" || fail "dev wait markers missing"

# Harness below. The generated trap text is not executed.
work=$(mktemp -d)
pf_tmp_register "$work"
awk '
    $0 == "  # mutation-anchor: dev-reboot-wait" { p = 1; next }
    $0 == "  # mutation-anchor: dev-reboot-wait-end" { p = 0; next }
    p { print }
' "$dev" > "$work/loop.body"
grep -F -q 'sleep 1' "$work/loop.body" || fail "wait loop lost sleep 1"
grep -F -q 'State:' "$work/loop.body" || fail "wait loop lost State"
grep -F -q 'wait ' "$work/loop.body" || fail "wait loop lost wait"

refuse_bare() {
    _stripped=$(sed -E 's#/[^[:space:];'\''"]*##g' "$1")
    if printf '%s\n' "$_stripped" | grep -E '(^|[^A-Za-z0-9_])(sync|reboot)([^A-Za-z0-9_]|$)' >/dev/null; then
        echo "bare sync or reboot in $1" >&2
        printf '%s\n' "$_stripped" >&2
        fail "refusing to execute a bare reboot or sync"
    fi
}

run_ns() {
    _mode=$1
    _ns=$work/$_mode
    rm -rf "$_ns"
    mkdir -p "$_ns/bin"
    : > "$_ns/events"
    cat > "$_ns/bin/sync" << EOF
#!/bin/sh
printf 'sync\n' >> "$_ns/events"
EOF
    cat > "$_ns/bin/reboot" << EOF
#!/bin/sh
case "\$0" in
    $_ns/bin/reboot) ;;
    *) printf 'bad-reboot %s\n' "\$0" >> "$_ns/events"; exit 9 ;;
esac
printf 'reboot' >> "$_ns/events"
for _a in "\$@"; do printf ' %s' "\$_a" >> "$_ns/events"; done
printf '\n' >> "$_ns/events"
exit 0
EOF
    chmod 755 "$_ns/bin/sync" "$_ns/bin/reboot"
    if [ "$_mode" = slow ]; then
        cat > "$_ns/child.sh" << EOF
#!/bin/sh
sleep 30
echo child-done >> "$_ns/events"
EOF
    else
        cat > "$_ns/child.sh" << EOF
#!/bin/sh
exit 3
EOF
    fi
    chmod 755 "$_ns/child.sh"
    {
        echo '#!/bin/busybox sh'
        echo "trap '$_ns/bin/sync; $_ns/bin/reboot -f' TERM"
        echo "$_ns/child.sh &"
        echo '_fb=$!'
        echo '_rc=1'
        echo "echo armed >> '$_ns/events'"
        cat "$work/loop.body"
        echo "echo reaped \"\$_rc\" >> '$_ns/events'"
    } > "$_ns/pid1.sh"
    chmod 755 "$_ns/pid1.sh"
    if grep -F -q "trap 'sync; reboot -f' TERM" "$_ns/pid1.sh"; then
        fail "executed script contains the production trap"
    fi
    refuse_bare "$_ns/pid1.sh"
    cat > "$_ns/ns.sh" << EOF
#!/bin/sh
set -eu
mount -t proc proc /proc
exec /bin/busybox sh "$_ns/pid1.sh"
EOF
    chmod 755 "$_ns/ns.sh"
    sid=
    setsid timeout 12 unshare --user --pid --fork --mount --map-root-user \
        /bin/sh "$_ns/ns.sh" >/dev/null 2>"$_ns/ns.err" &
    sid=$!
    if [ -z "$sid" ] || [ "$sid" = 1 ] || [ "$sid" = "$$" ]; then
        fail "bad namespace pid $sid"
    fi
    _i=0
    while [ "$_i" -lt 50 ]; do
        if grep -q '^armed$' "$_ns/events" 2>/dev/null; then
            break
        fi
        sleep 0.05
        _i=$((_i + 1))
    done
    if ! grep -q '^armed$' "$_ns/events"; then
        cat "$_ns/ns.err" >&2 || true
        cat "$_ns/events" >&2 || true
        fail "$_mode pid1 did not arm"
    fi
    if [ "$_mode" = slow ]; then
        # readlink /proc/self records the helper, and exec can leave that pid
        # dead. Select the live busybox whose cmdline is pid1.sh and whose
        # innermost NSpid is 1. Never signal host PID 1.
        hp=$(ps -eo pid=,sid=,args= | awk -v sid="$sid" -v self="$$" '
            $1 == self { next }
            $2 != sid { next }
            index($0, "busybox") == 0 { next }
            index($0, "pid1.sh") == 0 { next }
            { print $1; exit }
        ')
        case "$hp" in
            ''|*[!0-9]*|1) fail "$_mode host pid '$hp'" ;;
        esac
        if [ ! -r "/proc/$hp/cmdline" ] || [ ! -r "/proc/$hp/status" ]; then
            fail "$_mode pid $hp disappeared before the signal"
        fi
        _nsp=$(awk '/^NSpid:/ { print $NF }' "/proc/$hp/status")
        [ "$_nsp" = 1 ] || fail "$_mode pid $hp NSpid $_nsp is not namespace pid 1"
        _cmd=$(tr '\0' ' ' < "/proc/$hp/cmdline")
        case "$_cmd" in
            *busybox*pid1.sh*) ;;
            *) fail "$_mode refusing to signal $hp ($_cmd)" ;;
        esac
        kill -TERM "$hp" || fail "$_mode signal failed"
        _i=0
        while [ "$_i" -lt 40 ]; do
            if grep -q '^reboot -f$' "$_ns/events"; then
                break
            fi
            sleep 0.1
            _i=$((_i + 1))
        done
        if ! grep -q '^sync$' "$_ns/events"; then
            cat "$_ns/events" >&2 || true
            fail "slow trap did not sync"
        fi
        if ! grep -q '^reboot -f$' "$_ns/events"; then
            cat "$_ns/events" >&2 || true
            fail "slow trap did not reboot -f"
        fi
        if grep -q '^child-done$' "$_ns/events"; then
            fail "slow trap waited for the child to finish"
        fi
        _sync_n=$(grep -n '^sync$' "$_ns/events" | head -1 | cut -d: -f1)
        _re_n=$(grep -n '^reboot -f$' "$_ns/events" | head -1 | cut -d: -f1)
        [ "$_sync_n" -lt "$_re_n" ] || fail "reboot ran before sync"
    else
        _i=0
        while [ "$_i" -lt 40 ]; do
            if grep -q '^reaped 3$' "$_ns/events"; then
                break
            fi
            sleep 0.1
            _i=$((_i + 1))
        done
        grep -q '^reaped 3$' "$_ns/events" || fail "fast child was not reaped"
        if grep -E '^(sync|reboot)' "$_ns/events"; then
            fail "fast reap invoked sync or reboot"
        fi
    fi
    if pf_own_group_ok "${sid:-}"; then
        pf_own_group_signal KILL "$sid" || true
        wait "$sid" 2>/dev/null || true
    elif pf_own_pid_ok "${sid:-}"; then
        pf_own_pid_signal KILL "$sid" || true
        wait "$sid" 2>/dev/null || true
    fi
    sid=
}

run_ns slow
run_ns fast

echo "test_dev_reboot ok"
