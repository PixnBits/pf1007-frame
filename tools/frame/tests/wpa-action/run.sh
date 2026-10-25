#!/bin/sh
# Hermetic wpa_cli action-script tests. No network, no root, no real udhcpc.
# Placeholder names only. Nothing here is a real network.
# The action script is not configured by environment variables. Each case
# runs a temp copy whose fixed assignment lines have been substituted.
set -u
H=$(cd "$(dirname "$0")" && pwd)
PROP=$H/../../wpa-action.proposed.sh
CUR=$H/frame-current.sh
fail=0
pass=0
REAL_PID=
host_pf_sum=
host_log_sum=
HOST_LOG=/run/pf1007-wpa-action.log
if [ -f /run/pf1007-udhcpc.wlan0.pid ]; then
    host_pf_sum=$(sha256sum /run/pf1007-udhcpc.wlan0.pid | awk 'NR==1 { print $1 }')
fi
if [ -f "$HOST_LOG" ]; then
    host_log_sum=$(sha256sum "$HOST_LOG" | awk 'NR==1 { print $1 }')
fi
T=$(mktemp -d "${TMPDIR:-/tmp}/wpa-action.XXXXXX") || exit 1

cleanup() {
    if [ -n "$REAL_PID" ]; then
        /bin/kill -s TERM "$REAL_PID" 2>/dev/null || true
        /bin/kill -s KILL "$REAL_PID" 2>/dev/null || true
        wait "$REAL_PID" 2>/dev/null || true
    fi
    rm -rf "$T"
}
trap cleanup EXIT INT TERM

report() {
    if [ "$1" -eq 0 ]; then
        pass=$((pass + 1))
        echo "ok   $2"
    else
        fail=$((fail + 1))
        echo "FAIL $2"
        if [ -n "${3:-}" ]; then
            printf '%s\n' "$3"
        fi
    fi
}

detail() {
    printf '%s\n' "--- log ---"
    if [ -f "$LOG" ] && [ ! -L "$LOG" ]; then
        cat "$LOG" 2>/dev/null || true
    else
        printf '%s\n' "(log not a regular file)"
    fi
    printf '%s\n' "--- udhcpc ---"
    cat "$UDHCPC_ARGV" 2>/dev/null || true
    printf '%s\n' "--- kill ---"
    cat "$KILL_LOG" 2>/dev/null || true
    printf '%s\n' "--- deconfig ---"
    cat "$DECONFIG_LOG" 2>/dev/null || true
    printf '%s\n' "--- udhcpc env ---"
    for f in "$UDHCPC_ENV"/*.env; do
        [ -f "$f" ] || continue
        printf '%s\n' "# $f"
        cat "$f" 2>/dev/null || true
    done
    printf '%s\n' "--- deconfig env ---"
    for f in "$DECONFIG_ENV"/*.env; do
        [ -f "$f" ] || continue
        printf '%s\n' "# $f"
        cat "$f" 2>/dev/null || true
    done
    printf '%s\n' "--- stderr ---"
    cat "$T/err" 2>/dev/null || true
}

BIN=$T/bin
RUN=$T/run
FAKE_PROC=$T/proc
LOG=$T/wpa-action.log
UDHCPC_ARGV=$T/udhcpc.argv
KILL_LOG=$T/kill.log
DECONFIG_LOG=$T/deconfig.log
UMASK_LOG=$T/umask.log
DECOY_LOG=$T/decoy.log
SCRIPT=$T/udhcpc.script
COPY=$T/wpa-action.copy
UPTIME_FILE=$T/uptime
FAKE_BB=$T/fake-busybox
DECOY=$T/decoy
UDHCPC_ENV=$T/udhcpc-env
DECONFIG_ENV=$T/deconfig-env
SAFE_PATH="$BIN:/usr/bin:/bin"
MY_UID=$(id -u)
OTHER_UID=65534
if [ "$MY_UID" -eq 65534 ]; then
    OTHER_UID=65533
fi
mkdir -p "$BIN" "$RUN" "$FAKE_PROC" "$DECOY" "$UDHCPC_ENV" "$DECONFIG_ENV"
: > "$LOG"
: > "$UDHCPC_ARGV"
: > "$KILL_LOG"
: > "$DECONFIG_LOG"
: > "$UMASK_LOG"
: > "$DECOY_LOG"
printf '123.45 0.00\n' > "$UPTIME_FILE"
printf '#!/bin/sh\nexit 0\n' > "$FAKE_BB"
chmod 755 "$FAKE_BB"
printf '100\n' > "$FAKE_PROC/nextid"

export FAKE_PROC UDHCPC_ARGV KILL_LOG DECONFIG_LOG RUN UMASK_LOG FAKE_BB MY_UID DECOY_LOG

{
    printf '%s\n' '#!/bin/sh'
    printf 'ENVDIR=%s\n' "$UDHCPC_ENV"
    printf 'ARGV=%s\n' "$UDHCPC_ARGV"
    printf 'UMASKF=%s\n' "$UMASK_LOG"
    printf 'PROC=%s\n' "$FAKE_PROC"
    printf 'RUNDIR=%s\n' "$RUN"
    printf 'UIDV=%s\n' "$MY_UID"
    printf 'BB=%s\n' "$FAKE_BB"
    cat << 'EOF'
env | sort > "$ENVDIR/$$.env"
printf '%s\n' "$*" >> "$ARGV"
umask > "$UMASKF"
printf '%s\n' 'out-marker'
printf '%s\n' 'err-marker' >&2
pidfile=
prev=
for a in "$@"; do
    if [ "$prev" = "-p" ]; then
        pidfile=$a
    fi
    prev=$a
done
case $pidfile in
    "$RUNDIR"/*) ;;
    *) exit 0 ;;
esac
n=$(cat "$PROC/nextid")
printf '%s\n' "$((n + 1))" > "$PROC/nextid"
printf '%s\n' "$n" > "$pidfile"
mkdir -p "$PROC/$n"
printf '%s\n' udhcpc > "$PROC/$n/comm"
: > "$PROC/$n/cmdline"
printf '%s\000' udhcpc >> "$PROC/$n/cmdline"
for a in "$@"; do
    printf '%s\000' "$a" >> "$PROC/$n/cmdline"
done
printf 'Uid:\t%s\t%s\t%s\t%s\n' "$UIDV" "$UIDV" "$UIDV" "$UIDV" > "$PROC/$n/status"
ln -s "$BB" "$PROC/$n/exe"
exit 0
EOF
} > "$BIN/udhcpc"

{
    printf '%s\n' '#!/bin/sh'
    printf 'LOG=%s\n' "$DECOY_LOG"
    cat << 'EOF'
printf '%s\n' "$*" >> "$LOG"
exit 0
EOF
} > "$DECOY/udhcpc"

cat > "$BIN/kill" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$KILL_LOG"
sig=
pid=
expect=0
for a in "$@"; do
    if [ "$expect" -eq 1 ]; then
        sig=$a
        expect=0
        continue
    fi
    case $a in
        -s) expect=1 ;;
        -TERM|-SIGTERM) sig=TERM ;;
        -KILL|-SIGKILL) sig=KILL ;;
        *) ;;
    esac
    case $a in
        *[!0-9]*) ;;
        [0-9]*) pid=$a ;;
    esac
done
case $pid in
    ''|*[!0-9]*) pid= ;;
esac
if [ -n "${ALLOW_PID:-}" ] && [ "$pid" = "$ALLOW_PID" ]; then
    /bin/kill -s "$sig" "$pid" 2>/dev/null || true
    i=0
    while [ "$i" -lt 40 ]; do
        if [ ! -d "/proc/$pid" ]; then
            break
        fi
        if [ ! -s "/proc/$pid/cmdline" ]; then
            break
        fi
        sleep 0.05
        i=$((i + 1))
    done
    exit 0
fi
if [ "$sig" = "TERM" ] && [ -f "$FAKE_PROC/ignore-term" ]; then
    exit 0
fi
# Only a pid directory we created. Never a short path, never the host /proc.
case ${FAKE_PROC:-} in
    /*/*) ;;
    *) exit 0 ;;
esac
case $FAKE_PROC in
    /|/proc|/proc/*|/run|/run/*) exit 0 ;;
esac
if [ -n "$pid" ] && [ -d "$FAKE_PROC/$pid" ]; then
    rm -rf "$FAKE_PROC/$pid"
fi
exit 0
EOF

{
    printf '%s\n' '#!/bin/sh'
    printf 'ENVDIR=%s\n' "$DECONFIG_ENV"
    printf 'LOG=%s\n' "$DECONFIG_LOG"
    cat << 'EOF'
env | sort > "$ENVDIR/$$.env"
printf 'args=%s\n' "$*" >> "$LOG"
if [ -n "${interface+x}" ]; then
    printf 'interface=%s\n' "$interface" >> "$LOG"
else
    printf 'interface-unset\n' >> "$LOG"
fi
exit 0
EOF
} > "$SCRIPT"
chmod 755 "$BIN/udhcpc" "$BIN/kill" "$DECOY/udhcpc" "$SCRIPT"

# sed one anchored assignment. Fail if the new line is not present once.
apply_sub() {
    old=$1
    new=$2
    pat=$(printf '%s\n' "$old" | sed 's/[.]/\\./g')
    repl=$(printf '%s\n' "$new" | sed 's/[&|\\]/\\&/g')
    tmp=$COPY.next
    # shellcheck disable=SC2016
    if ! sed "s|^${pat}\$|${repl}|" "$COPY" > "$tmp"; then
        printf 'FAIL sed %s\n' "$old" >&2
        exit 1
    fi
    mv "$tmp" "$COPY"
    c=$(grep -c -x -F -- "$new" "$COPY" || true)
    if [ "${c:-0}" -ne 1 ]; then
        printf 'FAIL substitution count %s for %s\n' "${c:-0}" "$new" >&2
        exit 1
    fi
    if [ "$old" != "$new" ]; then
        c=$(grep -c -x -F -- "$old" "$COPY" || true)
        if [ "${c:-0}" -ne 0 ]; then
            printf 'FAIL old line remains: %s\n' "$old" >&2
            exit 1
        fi
    fi
}

# make_copy VAR=value ... overrides the fixed lines. Unset vars keep defaults.
make_copy() {
    path_v="$BIN:/sbin:/usr/sbin:/bin:/usr/bin"
    run_v=$RUN
    proc_v=$FAKE_PROC
    s_v=$SCRIPT
    l_v=$LOG
    bb_v=$FAKE_BB
    uid_v=$MY_UID
    polls_v=1
    up_v=$UPTIME_FILE
    logmax_v=65536
    for spec in "$@"; do
        key=${spec%%=*}
        val=${spec#*=}
        case $key in
            PATH) path_v=$val ;;
            RUN_DIR) run_v=$val ;;
            PROC) proc_v=$val ;;
            S) s_v=$val ;;
            L) l_v=$val ;;
            BB_EXE) bb_v=$val ;;
            ROOT_UID) uid_v=$val ;;
            STOP_POLLS) polls_v=$val ;;
            UPTIME) up_v=$val ;;
            LOG_MAX) logmax_v=$val ;;
            *)
                printf 'FAIL unknown override %s\n' "$key" >&2
                exit 1
                ;;
        esac
    done
    cp "$PROP" "$COPY"
    apply_sub 'PATH=/sbin:/usr/sbin:/bin:/usr/bin' "PATH=$path_v"
    apply_sub 'RUN_DIR=/run' "RUN_DIR=$run_v"
    apply_sub 'PROC=/proc' "PROC=$proc_v"
    apply_sub 'S=/usr/share/pf1007/udhcpc.script' "S=$s_v"
    apply_sub 'L=/run/pf1007-wpa-action.log' "L=$l_v"
    apply_sub 'BB_EXE=/bin/busybox' "BB_EXE=$bb_v"
    apply_sub 'ROOT_UID=0' "ROOT_UID=$uid_v"
    apply_sub 'STOP_POLLS=3' "STOP_POLLS=$polls_v"
    apply_sub 'UPTIME=/proc/uptime' "UPTIME=$up_v"
    apply_sub 'LOG_MAX=65536' "LOG_MAX=$logmax_v"
    if ! sh -n "$COPY"; then
        printf 'FAIL copy does not parse\n' >&2
        exit 1
    fi
}

# $1 env dir, $2 udhcpc or deconfig, $3 expected PATH. Prints a reason on failure.
check_child_env() {
    dir=$1
    kind=$2
    want_path=$3
    why=
    n=0
    one=
    for f in "$dir"/*.env; do
        [ -f "$f" ] || continue
        n=$((n + 1))
        one=$f
    done
    [ "$n" -eq 1 ] || why="$why files=$n"
    if [ "$n" -ne 1 ]; then
        printf '%s\n' "$why"
        return 1
    fi
    saw_path=0
    saw_lc=0
    saw_if=0
    while IFS= read -r line || [ -n "$line" ]; do
        [ -n "$line" ] || continue
        name=${line%%=*}
        val=${line#*=}
        case $name in
            PATH)
                [ "$val" = "$want_path" ] || why="$why path"
                saw_path=1
                ;;
            LC_ALL)
                [ "$val" = "C" ] || why="$why lc"
                saw_lc=1
                ;;
            PWD|SHLVL|_) ;;
            interface)
                if [ "$kind" = "deconfig" ]; then
                    [ "$val" = "wlan0" ] || why="$why iface=$val"
                    saw_if=1
                else
                    why="$why name=interface"
                fi
                ;;
            *)
                why="$why name=$name"
                ;;
        esac
    done < "$one"
    [ "$saw_path" -eq 1 ] || why="$why no-path"
    [ "$saw_lc" -eq 1 ] || why="$why no-lc"
    if [ "$kind" = "deconfig" ]; then
        [ "$saw_if" -eq 1 ] || why="$why no-iface"
    fi
    if [ -n "$why" ]; then
        printf '%s\n' "$why"
        return 1
    fi
    return 0
}

copy_path() {
    p=
    while IFS= read -r line; do
        case $line in
            PATH=*) p=${line#PATH=} ;;
        esac
    done < "$COPY"
    printf '%s\n' "$p"
}

# Put odd values in the copy's environment, then drop them.
invoke_dirty() {
    ev=$1
    old_ifs=$IFS
    export LD_PRELOAD=/nonexistent/x.so
    export LD_LIBRARY_PATH=/nonexistent
    export ENV=/nonexistent/env.sh
    export BASH_ENV=/nonexistent/b.sh
    export interface=evil0
    export ip=192.0.2.99
    export PF_IP_CMD=/nonexistent/ip
    export HOSTILE_MARKER=1
    export IFS=:
    PATH="$SAFE_PATH" sh "$COPY" wlan0 "$ev" >"$T/out" 2>"$T/err"
    rc=$?
    IFS=$old_ifs
    unset LD_PRELOAD
    unset LD_LIBRARY_PATH
    unset ENV
    unset BASH_ENV
    unset interface
    unset ip
    unset PF_IP_CMD
    unset HOSTILE_MARKER
    return "$rc"
}

# A copy whose ROOT_UID is not the uid that owns files this test creates.
foreign_root_copy() {
    if [ "$MY_UID" -eq 0 ]; then
        make_copy
    else
        make_copy ROOT_UID=0
    fi
}

chown_foreign() {
    if [ "$MY_UID" -eq 0 ]; then
        chown 65534 -- "$1" || {
            printf 'FAIL chown %s\n' "$1" >&2
            exit 1
        }
    fi
}

reset_case() {
    : > "$UDHCPC_ARGV"
    : > "$KILL_LOG"
    : > "$DECONFIG_LOG"
    : > "$UMASK_LOG"
    : > "$DECOY_LOG"
    : > "$T/out"
    : > "$T/err"
    rm -rf "$FAKE_PROC" "$UDHCPC_ENV" "$DECONFIG_ENV"
    mkdir -p "$FAKE_PROC" "$RUN" "$UDHCPC_ENV" "$DECONFIG_ENV"
    printf '100\n' > "$FAKE_PROC/nextid"
    rm -f "$RUN"/pf1007-udhcpc.*.pid
    if [ -L "$LOG" ] || [ ! -d "$LOG" ]; then
        rm -f "$LOG"
    else
        rm -rf "$LOG"
    fi
    : > "$LOG"
    make_copy
}

invoke() {
    ifn=$1
    ev=${2-}
    narg=$#
    cpath=$SAFE_PATH
    if [ "$narg" -ge 3 ]; then
        cpath=$3
    fi
    if [ "$narg" -ge 2 ]; then
        PATH="$cpath" sh "$COPY" "$ifn" "$ev" >"$T/out" 2>"$T/err"
    else
        PATH="$cpath" sh "$COPY" "$ifn" >"$T/out" 2>"$T/err"
    fi
}

invoke_bounded() {
    ifn=$1
    ev=$2
    PATH="$SAFE_PATH" sh "$COPY" "$ifn" "$ev" >"$T/out" 2>"$T/err" &
    child=$!
    i=0
    while [ "$i" -lt 30 ]; do
        if ! /bin/kill -0 "$child" 2>/dev/null; then
            wait "$child"
            return $?
        fi
        sleep 0.1
        i=$((i + 1))
    done
    /bin/kill -s TERM "$child" 2>/dev/null || true
    /bin/kill -s KILL "$child" 2>/dev/null || true
    wait "$child" 2>/dev/null || true
    return 99
}

pidf_for() {
    printf '%s\n' "$RUN/pf1007-udhcpc.$1.pid"
}

live_count() {
    n=0
    for d in "$FAKE_PROC"/*; do
        [ -d "$d" ] || continue
        base=$(basename "$d")
        case $base in
            *[!0-9]*) continue ;;
        esac
        if [ -f "$d/comm" ]; then
            n=$((n + 1))
        fi
    done
    printf '%s\n' "$n"
}

plant_proc() {
    ppid=$1
    pcomm=$2
    shift 2
    mkdir -p "$FAKE_PROC/$ppid"
    printf '%s\n' "$pcomm" > "$FAKE_PROC/$ppid/comm"
    : > "$FAKE_PROC/$ppid/cmdline"
    for a in "$@"; do
        printf '%s\000' "$a" >> "$FAKE_PROC/$ppid/cmdline"
    done
    printf 'Uid:\t%s\t%s\t%s\t%s\n' "$MY_UID" "$MY_UID" "$MY_UID" "$MY_UID" > "$FAKE_PROC/$ppid/status"
    ln -sfn "$FAKE_BB" "$FAKE_PROC/$ppid/exe"
}

sha1_of() {
    sha256sum "$1" | awk 'NR==1 { print $1 }'
}

# $1 name, $2 proc dir that must still exist (or "-")
expect_stale() {
    name=$1
    keep=$2
    : > "$KILL_LOG"
    : > "$UDHCPC_ARGV"
    : > "$DECONFIG_LOG"
    invoke wlan0 DISCONNECTED
    rc=$?
    why=
    [ "$rc" -eq 0 ] || why="$why rc=$rc"
    if [ -s "$KILL_LOG" ]; then
        why="$why killed"
    fi
    [ ! -e "$RUN/pf1007-udhcpc.wlan0.pid" ] || why="$why pidfile"
    [ ! -s "$UDHCPC_ARGV" ] || why="$why udhcpc"
    grep -F -x -q 'args=deconfig' "$DECONFIG_LOG" || why="$why deconfig"
    grep -F -x -q 'interface=wlan0' "$DECONFIG_LOG" || why="$why iface"
    if [ "$keep" != "-" ] && [ ! -d "$keep" ]; then
        why="$why proc-removed"
    fi
    if [ -n "$why" ]; then
        report 1 "$name" "$why
$(detail)"
    else
        report 0 "$name"
    fi
}

no_kill_case() {
    name=$1
    keep=$2
    : > "$KILL_LOG"
    : > "$UDHCPC_ARGV"
    : > "$DECONFIG_LOG"
    invoke wlan0 DISCONNECTED
    rc=$?
    why=
    [ "$rc" -eq 0 ] || why="$why rc=$rc"
    if [ -s "$KILL_LOG" ]; then
        why="$why killed"
    fi
    [ ! -e "$RUN/pf1007-udhcpc.wlan0.pid" ] || why="$why pidfile"
    if [ -n "$keep" ] && [ ! -d "$keep" ]; then
        why="$why proc-removed"
    fi
    if [ -n "$why" ]; then
        report 1 "$name" "$why
$(detail)"
    else
        report 0 "$name"
    fi
}

# Fixed text from the device script. The dollars are not this shell's variables.
# shellcheck disable=SC2016
if grep -F -q 'udhcpc -i "$1" -s $S -q -n -t 5' "$CUR" \
    && grep -F -q 'killall -q udhcpc' "$CUR"; then
    report 0 frame-current-oneshot-q-n
else
    report 1 frame-current-oneshot-q-n "fixture lost the one-shot command"
fi

sum=$(sha256sum "$CUR" | awk 'NR==1 { print $1 }')
if grep -F -q "$sum" "$PROP" && grep -F -q 'sdboot/stage2/wpa-action.sh' "$PROP"; then
    report 0 proposed-header-pin
else
    report 1 proposed-header-pin "header does not name the source file and sha256"
fi

if grep -q 'killall' "$PROP"; then
    report 1 proposed-no-killall
else
    report 0 proposed-no-killall
fi

# shellcheck disable=SC2016
if grep -F -q 'udhcpc -i "$1" -s "$S" -p "$PIDF" -t 5 -b' "$PROP"; then
    report 0 proposed-command-line
else
    report 1 proposed-command-line
fi

why=
if grep -F -q 'PF_' "$PROP"; then
    why="$why pf-underscore"
fi
if grep -F -q 'PF_WPA_ACTION_TEST' "$PROP"; then
    why="$why test-mode-name"
fi
while IFS= read -r line; do
    [ -n "$line" ] || continue
    c=$(grep -c -x -F -- "$line" "$PROP" || true)
    if [ "${c:-0}" -ne 1 ]; then
        why="$why [$line]=${c:-0}"
    fi
done << 'EOF'
PATH=/sbin:/usr/sbin:/bin:/usr/bin
export PATH
RUN_DIR=/run
PROC=/proc
S=/usr/share/pf1007/udhcpc.script
L=/run/pf1007-wpa-action.log
BB_EXE=/bin/busybox
ROOT_UID=0
STOP_POLLS=3
UPTIME=/proc/uptime
LOG_MAX=65536
EOF
if [ -n "$why" ]; then
    report 1 shipped-no-test-env "$why"
else
    report 0 shipped-no-test-env
fi

reset_case
why=
n=0
while IFS= read -r line || [ -n "$line" ]; do
    first=${line%"${line#?}"}
    if [ -z "$line" ] || [ "$first" = '#' ]; then
        continue
    fi
    n=$((n + 1))
    case $n in
        1) [ "$line" = 'LC_ALL=C' ] || why="$why first" ;;
        2) [ "$line" = 'export LC_ALL' ] || why="$why second" ;;
        3) [ "$line" = 'PATH=/sbin:/usr/sbin:/bin:/usr/bin' ] || why="$why third" ;;
        4) [ "$line" = 'export PATH' ] || why="$why fourth" ;;
    esac
    [ "$n" -eq 4 ] && break
done < "$PROP"
[ "$n" -eq 4 ] || why="$why short"
: > "$DECOY_LOG"
: > "$UDHCPC_ARGV"
invoke wlan0 CONNECTED "$DECOY:/usr/bin:/bin"
rc=$?
pidf=$(pidf_for wlan0)
want="-i wlan0 -s $SCRIPT -p $pidf -t 5 -b"
got=$(tail -n 1 "$UDHCPC_ARGV" 2>/dev/null || true)
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ "$got" = "$want" ] || why="$why argv"
[ ! -s "$DECOY_LOG" ] || why="$why decoy"
if [ -n "$why" ]; then
    report 1 path-set "$why
$(detail)"
else
    report 0 path-set
fi

reset_case
invoke wlan0 CONNECTED
rc=$?
pidf=$(pidf_for wlan0)
want="-i wlan0 -s $SCRIPT -p $pidf -t 5 -b"
got=$(tail -n 1 "$UDHCPC_ARGV" 2>/dev/null || true)
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ "$got" = "$want" ] || why="$why argv"
case $got in
    *" -q "*|*" -n "*|*" -q"|"-q "*|*"-n "|*"-n") why="$why flag" ;;
esac
[ -f "$pidf" ] || why="$why no-pidfile"
pid=$(cat "$pidf" 2>/dev/null || true)
[ -n "$pid" ] || why="$why empty-pid"
[ -f "$FAKE_PROC/$pid/comm" ] || why="$why no-proc"
[ "$(live_count)" -eq 1 ] || why="$why live"
grep -E -q '^[0-9]+([.][0-9]+)? CONNECTED wlan0$' "$LOG" || why="$why stamp"
grep -F -x -q 'udhcpc rc=0' "$LOG" || why="$why udhcpc-rc"
[ ! -s "$DECONFIG_LOG" ] || why="$why deconfig"
[ ! -s "$KILL_LOG" ] || why="$why kill"
if tr '\000' '\n' < "$FAKE_PROC/$pid/cmdline" | grep -F -x -q -e "$pidf"; then
    :
else
    why="$why cmdline"
fi
if [ -n "$why" ]; then
    report 1 connected-renewing "$why
$(detail)"
else
    report 0 connected-renewing
fi

pid1=$pid
: > "$KILL_LOG"
: > "$UDHCPC_ARGV"
invoke wlan0 CONNECTED
rc=$?
pid2=$(cat "$pidf" 2>/dev/null || true)
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ -n "$pid1" ] && [ -n "$pid2" ] && [ "$pid1" != "$pid2" ] || why="$why pids"
grep -F -x -q -e "-s TERM $pid1" "$KILL_LOG" || why="$why no-term"
if grep -F -q -e "-s KILL" "$KILL_LOG"; then
    why="$why kill"
fi
if grep -F -q -e "-s TERM $pid2" "$KILL_LOG"; then
    why="$why term-new"
fi
[ ! -d "$FAKE_PROC/$pid1" ] || why="$why old-proc"
[ -d "$FAKE_PROC/$pid2" ] || why="$why new-proc"
[ "$(live_count)" -eq 1 ] || why="$why live=$(live_count)"
lines=$(wc -l < "$UDHCPC_ARGV" | tr -d ' ')
[ "$lines" -eq 1 ] || why="$why argv-lines"
got=$(tail -n 1 "$UDHCPC_ARGV")
[ "$got" = "$want" ] || why="$why argv"
if [ -n "$why" ]; then
    report 1 connected-again-one-instance "$why
$(detail)"
else
    report 0 connected-again-one-instance
fi

: > "$KILL_LOG"
: > "$UDHCPC_ARGV"
: > "$DECONFIG_LOG"
invoke wlan0 DISCONNECTED
rc=$?
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
grep -F -x -q -e "-s TERM $pid2" "$KILL_LOG" || why="$why no-term"
[ ! -e "$pidf" ] || why="$why pidfile"
[ ! -d "$FAKE_PROC/$pid2" ] || why="$why proc"
[ ! -s "$UDHCPC_ARGV" ] || why="$why udhcpc"
grep -F -x -q 'args=deconfig' "$DECONFIG_LOG" || why="$why args"
grep -F -x -q 'interface=wlan0' "$DECONFIG_LOG" || why="$why iface"
grep -E -q '^[0-9]+([.][0-9]+)? DISCONNECTED wlan0$' "$LOG" || why="$why stamp"
[ "$(live_count)" -eq 0 ] || why="$why live"
if [ -n "$why" ]; then
    report 1 disconnected-deconfig "$why
$(detail)"
else
    report 0 disconnected-deconfig
fi

reset_case
invoke wlan0 CONNECTED
pid_w0=$(cat "$(pidf_for wlan0)")
: > "$KILL_LOG"
invoke wlan1 CONNECTED
pid_w1=$(cat "$(pidf_for wlan1)")
why=
[ -d "$FAKE_PROC/$pid_w0" ] || why="$why wlan0-died"
[ -d "$FAKE_PROC/$pid_w1" ] || why="$why wlan1-missing"
[ "$pid_w0" != "$pid_w1" ] || why="$why same-pid"
[ ! -s "$KILL_LOG" ] || why="$why kill"
[ "$(live_count)" -eq 2 ] || why="$why live"
got=$(tail -n 1 "$UDHCPC_ARGV")
want1="-i wlan1 -s $SCRIPT -p $(pidf_for wlan1) -t 5 -b"
[ "$got" = "$want1" ] || why="$why argv"
: > "$KILL_LOG"
invoke wlan0 DISCONNECTED
[ ! -d "$FAKE_PROC/$pid_w0" ] || why="$why wlan0-survived"
[ -d "$FAKE_PROC/$pid_w1" ] || why="$why wlan1-died"
grep -F -x -q -e "-s TERM $pid_w0" "$KILL_LOG" || why="$why no-term-w0"
if grep -F -q -e "$pid_w1" "$KILL_LOG"; then
    why="$why killed-w1"
fi
if [ -n "$why" ]; then
    report 1 separate-ifname "$why
$(detail)"
else
    report 0 separate-ifname
fi

reset_case
pidf=$(pidf_for wlan0)
plant_proc 200 sleep udhcpc -p "$pidf"
printf '%s\n' 200 > "$pidf"
expect_stale stale-comm-not-udhcpc "$FAKE_PROC/200"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 201 udhcpc udhcpc -i wlan0 -p "$RUN/other.pid"
printf '%s\n' 201 > "$pidf"
expect_stale stale-cmdline-without-pidfile "$FAKE_PROC/201"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 202 udhcpc udhcpc -p "${pidf}.extra"
printf '%s\n' 202 > "$pidf"
expect_stale stale-cmdline-substring "$FAKE_PROC/202"

reset_case
pidf=$(pidf_for wlan0)
printf '%s\n' 'abc' > "$pidf"
expect_stale stale-pid-nonnumeric -
reset_case
printf '12x4\n' > "$pidf"
expect_stale stale-pid-nonnumeric-mixed -
reset_case
printf '12\n34\n' > "$pidf"
expect_stale stale-pid-newline -

reset_case
pidf=$(pidf_for wlan0)
printf '12345678\n' > "$pidf"
expect_stale stale-pid-huge-8digits -
reset_case
i=0
long=
while [ "$i" -lt 64 ]; do
    long=${long}9
    i=$((i + 1))
done
printf '%s\n' "$long" > "$pidf"
expect_stale stale-pid-huge-64digits -

reset_case
pidf=$(pidf_for wlan0)
: > "$pidf"
expect_stale stale-pid-empty -
reset_case
printf '\n' > "$pidf"
expect_stale stale-pid-newline-only -

reset_case
pidf=$(pidf_for wlan0)
plant_proc 1 udhcpc udhcpc -p "$pidf"
printf '%s\n' 1 > "$pidf"
expect_stale stale-pid-one "$FAKE_PROC/1"

reset_case
plant_proc 1 udhcpc udhcpc -p "$pidf"
printf '%s\n' 0 > "$pidf"
expect_stale stale-pid-zero "$FAKE_PROC/1"

reset_case
plant_proc 1 udhcpc udhcpc -p "$pidf"
printf '%s\n' 01 > "$pidf"
expect_stale stale-pid-leading-zero "$FAKE_PROC/1"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 203 udhcpc udhcpc -p "$pidf"
printf '%s\n' 203 > "$RUN/pid-target"
ln -s "$RUN/pid-target" "$pidf"
expect_stale stale-pidfile-symlink "$FAKE_PROC/203"
if [ -f "$RUN/pid-target" ]; then
    report 0 stale-pidfile-symlink-target-kept
else
    report 1 stale-pidfile-symlink-target-kept
fi

reset_case
invoke wlan0 CONNECTED
pidf=$(pidf_for wlan0)
pid1=$(cat "$pidf")
printf 'x\n' > "$FAKE_PROC/ignore-term"
: > "$KILL_LOG"
: > "$UDHCPC_ARGV"
invoke wlan0 CONNECTED
rc=$?
pid2=$(cat "$pidf" 2>/dev/null || true)
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
grep -F -x -q -e "-s TERM $pid1" "$KILL_LOG" || why="$why no-term"
grep -F -x -q -e "-s KILL $pid1" "$KILL_LOG" || why="$why no-kill"
[ ! -d "$FAKE_PROC/$pid1" ] || why="$why old-proc"
[ -d "$FAKE_PROC/$pid2" ] || why="$why new-proc"
[ "$(live_count)" -eq 1 ] || why="$why live=$(live_count)"
[ "$pid1" != "$pid2" ] || why="$why same-pid"
if [ -n "$why" ]; then
    report 1 ignores-term-then-kill "$why
$(detail)"
else
    report 0 ignores-term-then-kill
fi

reset_case
why=
for name in WLAN0 'wlan0;x' wlan012345678901 1wlan 'wlan0.1' '..'; do
    : > "$LOG"
    : > "$UDHCPC_ARGV"
    : > "$KILL_LOG"
    invoke "$name" CONNECTED
    rc=$?
    [ "$rc" -eq 0 ] || why="$why rc:$name"
    [ ! -s "$UDHCPC_ARGV" ] || why="$why started:$name"
    [ ! -s "$KILL_LOG" ] || why="$why kill:$name"
    # shellcheck disable=SC2086
    found=0
    for f in "$RUN"/pf1007-udhcpc.*.pid; do
        if [ -e "$f" ]; then
            found=1
        fi
    done
    [ "$found" -eq 0 ] || why="$why pidfile:$name"
    grep -E -q '^[0-9]+([.][0-9]+)? bad ifname$' "$LOG" || why="$why log:$name"
done
: > "$LOG"
: > "$UDHCPC_ARGV"
invoke "" CONNECTED
rc=$?
[ "$rc" -eq 0 ] || why="$why rc-empty"
[ ! -s "$UDHCPC_ARGV" ] || why="$why started-empty"
grep -E -q '^[0-9]+([.][0-9]+)? bad ifname$' "$LOG" || why="$why log-empty"
if [ -n "$why" ]; then
    report 1 bad-ifname "$why
$(detail)"
else
    report 0 bad-ifname
fi

reset_case
why=
invoke wlan0 SCAN-RESULTS
rc=$?
[ "$rc" -eq 0 ] || why="$why rc"
[ ! -s "$LOG" ] || why="$why log"
[ ! -s "$UDHCPC_ARGV" ] || why="$why udhcpc"
[ ! -s "$KILL_LOG" ] || why="$why kill"
[ ! -s "$DECONFIG_LOG" ] || why="$why deconfig"
invoke wlan0 connected
rc=$?
[ "$rc" -eq 0 ] || why="$why rc-lower"
[ ! -s "$LOG" ] || why="$why log-lower"
invoke wlan0
rc=$?
[ "$rc" -eq 0 ] || why="$why rc-missing-event"
[ ! -s "$LOG" ] || why="$why log-missing-event"
if [ -n "$why" ]; then
    report 1 unknown-event "$why
$(detail)"
else
    report 0 unknown-event
fi

reset_case
target=$T/log-target
printf 'unchanged-target\n' > "$target"
sum=$(sha1_of "$target")
rm -f "$LOG"
ln -s "$target" "$LOG"
: > "$UDHCPC_ARGV"
invoke wlan0 CONNECTED
rc=$?
now=$(sha1_of "$target")
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ "$now" = "$sum" ] || why="$why changed"
[ -s "$UDHCPC_ARGV" ] || why="$why no-udhcpc"
if grep -F -q 'out-marker' "$target" || grep -F -q 'CONNECTED' "$target"; then
    why="$why wrote-target"
fi
if [ -n "$why" ]; then
    report 1 log-symlink-refused "$why
$(detail)"
else
    report 0 log-symlink-refused
fi

reset_case
why=
rm -rf "$LOG"
mkdir "$LOG"
: > "$UDHCPC_ARGV"
invoke_bounded wlan0 CONNECTED
rc=$?
[ "$rc" -eq 0 ] || why="$why dir-rc=$rc"
[ -s "$UDHCPC_ARGV" ] || why="$why dir-no-udhcpc"
if find "$LOG" -mindepth 1 -print | grep -q .; then
    why="$why dir-wrote"
fi
if command -v mkfifo >/dev/null 2>&1; then
    rm -rf "$LOG"
    mkfifo "$LOG"
    : > "$UDHCPC_ARGV"
    invoke_bounded wlan0 CONNECTED
    rc=$?
    [ "$rc" -eq 0 ] || why="$why fifo-rc=$rc"
    [ -s "$UDHCPC_ARGV" ] || why="$why fifo-no-udhcpc"
    [ -p "$LOG" ] || why="$why fifo-kind"
else
    echo "note fifo skipped: mkfifo missing"
fi
if [ -n "$why" ]; then
    report 1 log-nonregular-refused "$why
$(detail)"
else
    report 0 log-nonregular-refused
fi

reset_case
foreign_root_copy
printf 'seed-line\n' > "$LOG"
chown_foreign "$LOG"
sum=$(sha1_of "$LOG")
: > "$UDHCPC_ARGV"
invoke wlan0 CONNECTED
rc=$?
now=$(sha1_of "$LOG")
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ "$now" = "$sum" ] || why="$why changed"
[ -s "$UDHCPC_ARGV" ] || why="$why no-udhcpc"
if grep -F -q 'CONNECTED' "$LOG" || grep -F -q 'out-marker' "$LOG"; then
    why="$why appended"
fi
if [ -n "$why" ]; then
    report 1 log-nonroot-refused "$why
$(detail)"
else
    report 0 log-nonroot-refused
fi

reset_case
rm -f "$LOG"
invoke wlan0 CONNECTED
rc=$?
mode=$(stat -c %a "$LOG" 2>/dev/null || true)
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ "$mode" = "600" ] || why="$why mode=$mode"
grep -F -x -q '123.45 CONNECTED wlan0' "$LOG" || why="$why stamp"
if [ -n "$why" ]; then
    report 1 log-created-0600 "$why
$(detail)"
else
    report 0 log-created-0600
fi

old_mask=$(umask)
umask 022
reset_case
: > "$UMASK_LOG"
invoke wlan0 CONNECTED
rc=$?
got=$(awk 'NR==1 { print $1 }' "$UMASK_LOG" 2>/dev/null || true)
parent_mask=$(umask)
umask "$old_mask"
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ "$got" = "0022" ] || why="$why umask=$got"
[ "$parent_mask" = "0022" ] || why="$why parent=$parent_mask"
if [ -n "$why" ]; then
    report 1 umask-unchanged "$why
$(detail)"
else
    report 0 umask-unchanged
fi

reset_case
why=
invoke wlan0 CONNECTED
rc=$?
[ "$rc" -eq 0 ] || why="$why rc=$rc"
grep -F -x -q 'out-marker' "$LOG" || why="$why stdout"
grep -F -x -q 'err-marker' "$LOG" || why="$why stderr"
target=$T/daemon-target
printf 'keep-daemon\n' > "$target"
sum=$(sha1_of "$target")
rm -f "$LOG"
ln -s "$target" "$LOG"
invoke wlan0 CONNECTED
rc=$?
now=$(sha1_of "$target")
[ "$rc" -eq 0 ] || why="$why refused-rc=$rc"
[ "$now" = "$sum" ] || why="$why refused-wrote"
if grep -F -q '/tmp' "$PROP"; then
    why="$why tmp-string"
fi
if [ -n "$why" ]; then
    report 1 daemon-output-not-tmp "$why
$(detail)"
else
    report 0 daemon-output-not-tmp
fi

reset_case
foreign_root_copy
pidf=$(pidf_for wlan0)
plant_proc 210 udhcpc udhcpc -p "$pidf"
# The copy's ROOT_UID is 0: every process check matches, only the owner differs.
printf 'Uid:\t0\t0\t0\t0\n' > "$FAKE_PROC/210/status"
printf '%s\n' 210 > "$pidf"
chown_foreign "$pidf"
no_kill_case pidfile-nonroot-no-kill "$FAKE_PROC/210"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 211 udhcpc udhcpc -p "$pidf"
printf 'Uid:\t%s\t%s\t%s\t%s\n' "$OTHER_UID" "$OTHER_UID" "$OTHER_UID" "$OTHER_UID" > "$FAKE_PROC/211/status"
printf '%s\n' 211 > "$pidf"
no_kill_case uid-nonroot-no-kill "$FAKE_PROC/211"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 212 udhcpc udhcpc -p "$pidf"
printf 'Uid:\t%s\t%s\t%s\t%s\n' "$MY_UID" "$OTHER_UID" "$MY_UID" "$MY_UID" > "$FAKE_PROC/212/status"
printf '%s\n' 212 > "$pidf"
no_kill_case uid-euid-differs-no-kill "$FAKE_PROC/212"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 213 udhcpc udhcpc -p "$pidf"
printf 'Uid:\t%s\t%s\t%s\t%s\n' "$MY_UID" "$MY_UID" "$OTHER_UID" "$MY_UID" > "$FAKE_PROC/213/status"
printf '%s\n' 213 > "$pidf"
no_kill_case uid-suid-differs-no-kill "$FAKE_PROC/213"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 216 udhcpc udhcpc -p "$pidf"
printf 'Uid:\t%s\t%s\t%s\t%s\n' "$OTHER_UID" "$MY_UID" "$MY_UID" "$MY_UID" > "$FAKE_PROC/216/status"
printf '%s\n' 216 > "$pidf"
no_kill_case uid-ruid-differs-no-kill "$FAKE_PROC/216"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 217 udhcpc udhcpc -p "$pidf"
printf 'Uid:\t%s\t%s\t%s\t%s\n' "$MY_UID" "$MY_UID" "$MY_UID" "$OTHER_UID" > "$FAKE_PROC/217/status"
printf '%s\n' 217 > "$pidf"
no_kill_case uid-fsuid-differs-no-kill "$FAKE_PROC/217"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 214 udhcpc udhcpc -p "$pidf"
ln -sfn "$T/not-busybox" "$FAKE_PROC/214/exe"
printf '%s\n' 214 > "$pidf"
no_kill_case exe-wrong-no-kill "$FAKE_PROC/214"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 215 udhcpc udhcpc -p "$pidf"
rm -f "$FAKE_PROC/215/exe"
printf '%s\n' 215 > "$pidf"
no_kill_case exe-missing-no-kill "$FAKE_PROC/215"

reset_case
want_path=$(copy_path)
invoke_dirty CONNECTED
rc=$?
env_why=$(check_child_env "$UDHCPC_ENV" udhcpc "$want_path") && env_ok=1 || env_ok=0
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ -s "$UDHCPC_ARGV" ] || why="$why no-udhcpc"
[ "$env_ok" -eq 1 ] || why="$why env:${env_why:-bad}"
if [ -n "$why" ]; then
    report 1 env-clean-udhcpc "$why
$(detail)"
else
    report 0 env-clean-udhcpc
fi

reset_case
want_path=$(copy_path)
invoke_dirty DISCONNECTED
rc=$?
env_why=$(check_child_env "$DECONFIG_ENV" deconfig "$want_path") && env_ok=1 || env_ok=0
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
grep -F -x -q 'args=deconfig' "$DECONFIG_LOG" || why="$why args"
grep -F -x -q 'interface=wlan0' "$DECONFIG_LOG" || why="$why iface"
if grep -F -x -q 'interface=evil0' "$DECONFIG_LOG"; then
    why="$why evil-iface"
fi
[ "$env_ok" -eq 1 ] || why="$why env:${env_why:-bad}"
if [ -n "$why" ]; then
    report 1 env-clean-deconfig "$why
$(detail)"
else
    report 0 env-clean-deconfig
fi

reset_case
pidf=$(pidf_for wlan0)
plant_proc 220 udhcpc udhcpc -p "$pidf"
rm -f "$FAKE_PROC/220/exe"
ln -s "$FAKE_BB (deleted)" "$FAKE_PROC/220/exe"
printf '%s\n' 220 > "$pidf"
: > "$KILL_LOG"
: > "$LOG"
invoke wlan0 DISCONNECTED
rc=$?
why=
c=$(grep -c -F 'exe deleted' "$LOG" || true)
[ "$rc" -eq 0 ] || why="$why rc=$rc"
grep -F -x -q -e "-s TERM 220" "$KILL_LOG" || why="$why no-term"
if grep -F -q -e "-s KILL" "$KILL_LOG"; then
    why="$why kill"
fi
[ ! -d "$FAKE_PROC/220" ] || why="$why proc"
[ "${c:-0}" -eq 1 ] || why="$why count=$c"
grep -E -q '^[0-9]+([.][0-9]+)? udhcpc 220 exe deleted$' "$LOG" || why="$why line"
grep -F -x -q 'args=deconfig' "$DECONFIG_LOG" || why="$why deconfig"
if [ -n "$why" ]; then
    report 1 exe-deleted-match "$why
$(detail)"
else
    report 0 exe-deleted-match
fi

reset_case
pidf=$(pidf_for wlan0)
plant_proc 221 udhcpc udhcpc -p "$pidf"
rm -f "$FAKE_PROC/221/exe"
ln -s "$T/not-busybox (deleted)" "$FAKE_PROC/221/exe"
printf '%s\n' 221 > "$pidf"
no_kill_case exe-other-deleted-no-kill "$FAKE_PROC/221"
if grep -F -q 'exe deleted' "$LOG"; then
    report 1 exe-other-deleted-logged
else
    report 0 exe-other-deleted-logged
fi

reset_case
make_copy LOG_MAX=1000
dd if=/dev/zero bs=5000 count=1 2>/dev/null | tr '\0' 'B' > "$LOG"
chmod 0600 "$LOG"
ino=$(stat -c %i -- "$LOG")
invoke wlan0 CONNECTED
rc=$?
sz=$(stat -c %s -- "$LOG")
mode=$(stat -c %a -- "$LOG")
ino2=$(stat -c %i -- "$LOG")
first=$(head -n 1 "$LOG" 2>/dev/null || true)
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ "$sz" -lt 1200 ] || why="$why size=$sz"
[ "$mode" = "600" ] || why="$why mode=$mode"
[ "$ino" = "$ino2" ] || why="$why inode"
[ -f "$LOG" ] && [ ! -L "$LOG" ] || why="$why kind"
case $first in
    *' log truncated') ;;
    *) why="$why first" ;;
esac
grep -E -q '^[0-9]+([.][0-9]+)? CONNECTED wlan0$' "$LOG" || why="$why connected"
if [ -n "$why" ]; then
    report 1 log-cap-truncates "$why
$(detail)"
else
    report 0 log-cap-truncates
fi

reset_case
make_copy LOG_MAX=1000
dd if=/dev/zero bs=500 count=1 2>/dev/null | tr '\0' 'K' > "$LOG"
chmod 0600 "$LOG"
invoke wlan0 CONNECTED
rc=$?
kept=$(head -c 500 "$LOG" | tr -cd 'K' | wc -c | tr -d ' ')
sz=$(stat -c %s -- "$LOG")
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ "$kept" -eq 500 ] || why="$why kept=$kept"
[ "$sz" -gt 500 ] || why="$why size=$sz"
grep -F -q 'CONNECTED wlan0' "$LOG" || why="$why connected"
if grep -F -q 'log truncated' "$LOG"; then
    why="$why truncated"
fi
if [ -n "$why" ]; then
    report 1 log-under-cap-kept "$why
$(detail)"
else
    report 0 log-under-cap-kept
fi

if sh -n "$PROP"; then
    report 0 proposed-sh-n
else
    report 1 proposed-sh-n
fi
if sh -n "$H/run.sh"; then
    report 0 run-sh-n
else
    report 1 run-sh-n
fi

sc=
if [ -x "${HOME:-/nonexistent}/.local/bin/shellcheck" ]; then
    sc="${HOME:-/nonexistent}/.local/bin/shellcheck"
else
    sc=$(command -v shellcheck 2>/dev/null || true)
fi
if [ -z "$sc" ]; then
    echo "note shellcheck skipped: not installed"
else
    sc_out=$("$sc" -s sh "$PROP" 2>&1) && sc_rc=0 || sc_rc=$?
    if [ "$sc_rc" -eq 0 ]; then
        report 0 proposed-shellcheck
    else
        report 1 proposed-shellcheck "$sc_out"
    fi
    sc_out=$("$sc" -s sh "$H/run.sh" 2>&1) && sc_rc=0 || sc_rc=$?
    if [ "$sc_rc" -eq 0 ]; then
        report 0 run-shellcheck
    else
        report 1 run-shellcheck "$sc_out"
    fi
fi

real_udhcpc() {
    py=$(command -v python3 2>/dev/null || true)
    if [ -z "$py" ]; then
        echo "note real-udhcpc skipped: python3 missing"
        return
    fi
    reset_case
    pidf=$(pidf_for wlan0)
    "$py" -c 'import time
open("/proc/self/comm", "w").write("udhcpc")
time.sleep(30)
' "$pidf" &
    rpid=$!
    REAL_PID=$rpid
    i=0
    ok=0
    while [ "$i" -lt 40 ]; do
        c=
        IFS= read -r c < "/proc/$rpid/comm" 2>/dev/null || c=
        if [ "$c" = "udhcpc" ]; then
            ok=1
            break
        fi
        sleep 0.05
        i=$((i + 1))
    done
    if [ "$ok" -ne 1 ]; then
        /bin/kill -s TERM "$rpid" 2>/dev/null || true
        wait "$rpid" 2>/dev/null || true
        REAL_PID=
        echo "note real-udhcpc skipped: comm did not become udhcpc"
        return
    fi
    if ! tr '\000' '\n' < "/proc/$rpid/cmdline" | grep -F -x -q -e "$pidf"; then
        /bin/kill -s TERM "$rpid" 2>/dev/null || true
        wait "$rpid" 2>/dev/null || true
        REAL_PID=
        echo "note real-udhcpc skipped: cmdline has no pidfile"
        return
    fi
    bb=$(readlink "/proc/$rpid/exe" 2>/dev/null || true)
    if [ -z "$bb" ]; then
        /bin/kill -s TERM "$rpid" 2>/dev/null || true
        wait "$rpid" 2>/dev/null || true
        REAL_PID=
        echo "note real-udhcpc skipped: exe unreadable"
        return
    fi
    printf '%s\n' "$rpid" > "$pidf"
    make_copy PROC=/proc ROOT_UID="$MY_UID" BB_EXE="$bb" STOP_POLLS=1
    ALLOW_PID=$rpid
    export ALLOW_PID
    : > "$KILL_LOG"
    : > "$DECONFIG_LOG"
    invoke wlan0 DISCONNECTED
    rc=$?
    unset ALLOW_PID
    wait "$rpid" 2>/dev/null || true
    REAL_PID=
    why=
    [ "$rc" -eq 0 ] || why="$why rc=$rc"
    grep -F -x -q -e "-s TERM $rpid" "$KILL_LOG" || why="$why no-term"
    if grep -F -q -e "-s KILL" "$KILL_LOG"; then
        why="$why unexpected-kill"
    fi
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        case $line in
            "-s TERM $rpid"|"-s KILL $rpid") ;;
            *) why="$why stray:$line" ;;
        esac
    done < "$KILL_LOG"
    [ ! -e "$pidf" ] || why="$why pidfile"
    grep -F -x -q 'interface=wlan0' "$DECONFIG_LOG" || why="$why iface"
    grep -F -x -q 'args=deconfig' "$DECONFIG_LOG" || why="$why args"
    if [ -n "$why" ]; then
        report 1 real-udhcpc "$why
$(detail)"
    else
        report 0 real-udhcpc
    fi
}
real_udhcpc

host_why=
if [ -z "$host_pf_sum" ]; then
    if [ -e /run/pf1007-udhcpc.wlan0.pid ]; then
        host_why="$host_why created-pidfile"
    fi
else
    now=$(sha256sum /run/pf1007-udhcpc.wlan0.pid | awk 'NR==1 { print $1 }')
    [ "$now" = "$host_pf_sum" ] || host_why="$host_why pidfile-changed"
fi
if [ -z "$host_log_sum" ]; then
    if [ -e "$HOST_LOG" ]; then
        host_why="$host_why created-log"
    fi
else
    now=$(sha256sum "$HOST_LOG" | awk 'NR==1 { print $1 }')
    [ "$now" = "$host_log_sum" ] || host_why="$host_why log-changed"
fi
if [ -n "$host_why" ]; then
    report 1 host-paths-untouched "$host_why"
else
    report 0 host-paths-untouched
fi

echo "wpa-action tests: $pass passed, $fail failed"
[ "$fail" -eq 0 ] && [ "$pass" -gt 0 ]
