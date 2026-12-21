#!/bin/sh
# Temp cleanup: traps, a sentinel, and the installer/eMMC/mutation helpers.
# Runs under a private TMPDIR and checks that directory is empty at the end.
# shellcheck shell=sh
set -eu
export PYTHONDONTWRITEBYTECODE=1
ROOT=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
HELPER=$ROOT/tests/lib/tmpclean.sh
PF_TMP_HELPER=$HELPER
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

ORIG=${TMPDIR:-/tmp}
PARENT=$(mktemp -d "$ORIG/pf-tmpclean.XXXXXX")
kids=$PARENT/kids
: > "$kids"
cleanup_parent() {
    if [ -f "$kids" ]; then
        while IFS= read -r _p || [ -n "${_p:-}" ]; do
            [ -n "${_p:-}" ] || continue
            pf_own_group_signal KILL "$_p" || pf_own_pid_signal KILL "$_p" || true
            wait "$_p" 2>/dev/null || true
        done < "$kids"
    fi
    rm -rf "$PARENT"
}
trap cleanup_parent EXIT INT TERM HUP
mkdir -p "$PARENT/wd"
export TMPDIR=$PARENT/wd
unset PF_TMP_REGISTRY PF_TMP_REGISTRY_OWNER PF_TMP_TRAPS_ON PF_TMP_SENTINEL_ON \
    PF_TMP_SUB_TRAPS PF_TMP_OWNER_PID || true

fail() {
    printf 'FAIL %s\n' "$*" >&2
    exit 1
}
ok() {
    printf 'ok %s\n' "$1"
}

# Path checks do not register, so they do not arm a sentinel.
if pf_tmp_path_ok /; then fail "accepted /"; fi
if pf_tmp_path_ok ""; then fail "accepted empty"; fi
if pf_tmp_path_ok /tmp; then fail "accepted /tmp"; fi
if pf_tmp_path_ok "$TMPDIR"; then fail "accepted TMPDIR itself"; fi
if pf_tmp_path_ok /etc/passwd; then fail "accepted outside path"; fi
good=$(mktemp -d "$TMPDIR/good.XXXXXX")
ln -s "$good" "$TMPDIR/link"
if pf_tmp_path_ok "$TMPDIR/link"; then fail "accepted symlink"; fi
if pf_tmp_path_ok "$TMPDIR/no-such"; then fail "accepted missing"; fi
if pf_tmp_path_ok "$good/"; then fail "accepted trailing slash"; fi
if pf_tmp_path_ok "$TMPDIR/../$(basename "$TMPDIR")/$(basename "$good")"; then
    fail "accepted dotdot"
fi
mkfifo "$TMPDIR/fifo"
if pf_tmp_path_ok "$TMPDIR/fifo"; then fail "accepted fifo"; fi
regfile=$(mktemp "$TMPDIR/file.XXXXXX")
if ! pf_tmp_path_ok "$regfile"; then fail "rejected regular file"; fi
ln -s /home "$TMPDIR/escape"
if pf_tmp_path_ok "$TMPDIR/escape/pixnbits"; then fail "accepted symlink escape"; fi
pf_tmp_safe_rm "$TMPDIR/escape/pixnbits" || fail "safe_rm escape failed"
if [ ! -d /home/pixnbits ]; then fail "safe_rm removed a path outside the test dir"; fi
decoy=$(mktemp -d "$TMPDIR/decoy.XXXXXX")
if pf_tmp_register /; then fail "register accepted /"; fi
if pf_tmp_register ""; then fail "register accepted empty"; fi
if pf_tmp_register "$TMPDIR/link"; then fail "register accepted symlink"; fi
if pf_tmp_register /etc/passwd; then fail "register accepted outside"; fi
if [ ! -d "$decoy" ] || [ ! -d "$good" ]; then fail "refusal removed a directory"; fi
rm -rf "$good" "$decoy" "$TMPDIR/link" "$TMPDIR/escape" "$TMPDIR/fifo" "$regfile"
ok "path checks"

wait_gone() {
    _path=$1
    _i=0
    while [ "$_i" -lt 25 ]; do
        if [ ! -e "$_path" ]; then
            return 0
        fi
        sleep 0.2
        _i=$((_i + 1))
    done
    return 1
}

wait_empty() {
    _i=0
    while [ "$_i" -lt 25 ]; do
        _n=$(find "$TMPDIR" -mindepth 1 -print | wc -l | tr -d ' ')
        if [ "$_n" = 0 ]; then
            return 0
        fi
        sleep 0.2
        _i=$((_i + 1))
    done
    find "$TMPDIR" -mindepth 1 -print >&2
    return 1
}

run_fg() {
    _shell=$1
    _script=$2
    rm -f "$PARENT/out" "$PARENT/err" "$PARENT/dir" "$PARENT/decoy" "$PARENT/ready"
    set +e
    "$_shell" "$_script" >"$PARENT/out" 2>"$PARENT/err"
    fg_rc=$?
    set -e
}

# Foreground subject entered with SIGHUP ignored and INT/QUIT at default.
# The shell under test cannot install a HUP trap. EXIT still can.
run_fg_hup_ign() {
    _shell=$1
    _script=$2
    rm -f "$PARENT/out" "$PARENT/err" "$PARENT/dir" "$PARENT/decoy" "$PARENT/ready"
    set +e
    if command -v python3 >/dev/null 2>&1; then
        python3 -c 'import os, signal, sys
signal.signal(signal.SIGINT, signal.SIG_DFL)
signal.signal(signal.SIGQUIT, signal.SIG_DFL)
signal.signal(signal.SIGHUP, signal.SIG_IGN)
os.execv(sys.argv[1], sys.argv[1:])' \
            "$_shell" "$_script" >"$PARENT/out" 2>"$PARENT/err"
    else
        # shellcheck disable=SC2016
        perl -e '$SIG{INT}="DEFAULT"; $SIG{QUIT}="DEFAULT"; $SIG{HUP}="IGNORE"; exec @ARGV' \
            "$_shell" "$_script" >"$PARENT/out" 2>"$PARENT/err"
    fi
    fg_rc=$?
    set -e
}

# 0 when this shell is ignoring SIGHUP. SigIgn's bit 0 is signal 1
# (mask 0x1). Mask 0x2 is SIGINT, not SIGHUP. The shell reads its own
# status; an external command's /proc/self would be that command.
hup_is_ignored() {
    _ign=
    while IFS= read -r _line || [ -n "${_line:-}" ]; do
        case $_line in
            SigIgn:*)
                _ign=${_line#SigIgn:}
                ;;
        esac
    done < /proc/self/status
    _ign=${_ign#"${_ign%%[![:space:]]*}"}
    _ign=${_ign%"${_ign##*[![:space:]]}"}
    _last=${_ign#"${_ign%?}"}
    case $_last in
        1|3|5|7|9|b|d|f|B|D|F) return 0 ;;
    esac
    return 1
}

# 0 when /usr/bin/env --default-signal=HUP clears an ignored SIGHUP.
hup_env_can_reset() {
    _hex=$(/bin/sh -c 'trap "" HUP; exec /usr/bin/env --default-signal=HUP awk "/^SigIgn:/ { print \$2; exit }" /proc/self/status' 2>/dev/null) || true
    [ -n "${_hex:-}" ] || return 1
    _last=${_hex#"${_hex%?}"}
    case $_last in
        1|3|5|7|9|b|d|f|B|D|F) return 1 ;;
    esac
    return 0
}

hup_python_can_reset() {
    python3 -c 'import signal, sys
signal.signal(signal.SIGHUP, signal.SIG_IGN)
signal.signal(signal.SIGHUP, signal.SIG_DFL)
mask = None
for line in open("/proc/self/status"):
    if line.startswith("SigIgn:"):
        mask = int(line.split()[1], 16)
        break
sys.exit(0 if mask is not None and (mask & 1) == 0 else 1)
' && return 0
    return 1
}

hup_perl_can_reset() {
    # shellcheck disable=SC2016
    perl -e '$SIG{HUP}="IGNORE"; $SIG{HUP}="DEFAULT";
open my $f, "<", "/proc/self/status" or exit 1;
while (<$f>) {
  if (/^SigIgn:\s*([0-9a-fA-F]+)/) {
    exit((hex($1) & 1) == 0 ? 0 : 1);
  }
}
exit 1;' && return 0
    return 1
}

# env when that flag clears the bit, else python, else perl.
# none: a shell still cannot un-ignore SIGHUP.
hup_reset='none'
if hup_env_can_reset; then
    hup_reset='env'
elif hup_python_can_reset; then
    hup_reset='python'
elif hup_perl_can_reset; then
    hup_reset='perl'
fi

run_bg() {
    _shell=$1
    _script=$2
    _mode=${3:-dfl}
    rm -f "$PARENT/out" "$PARENT/err" "$PARENT/dir" "$PARENT/decoy" "$PARENT/ready"
    # A background job inherits SIGINT and SIGQUIT ignored, and a shell
    # cannot un-ignore them. The runner may also have been entered with
    # SIGHUP ignored, which a shell cannot reset either. Reset those,
    # then exec the shell, so the subject's traps can run. The pid stays
    # the session leader. Mode ign forces SIGHUP ignored and still resets
    # INT and QUIT, for the case that checks the other traps.
    case "$_mode" in
        ign)
            if command -v python3 >/dev/null 2>&1; then
                setsid python3 -c 'import os, signal, sys
signal.signal(signal.SIGINT, signal.SIG_DFL)
signal.signal(signal.SIGQUIT, signal.SIG_DFL)
signal.signal(signal.SIGHUP, signal.SIG_IGN)
os.execv(sys.argv[1], sys.argv[1:])' \
                    "$_shell" "$_script" >"$PARENT/out" 2>"$PARENT/err" &
            else
                # shellcheck disable=SC2016
                setsid perl -e '$SIG{INT}="DEFAULT"; $SIG{QUIT}="DEFAULT"; $SIG{HUP}="IGNORE"; exec @ARGV' \
                    "$_shell" "$_script" >"$PARENT/out" 2>"$PARENT/err" &
            fi
            ;;
        *)
            case "$hup_reset" in
                env)
                    setsid /usr/bin/env --default-signal=HUP python3 -c 'import os, signal, sys
signal.signal(signal.SIGINT, signal.SIG_DFL)
signal.signal(signal.SIGQUIT, signal.SIG_DFL)
os.execv(sys.argv[1], sys.argv[1:])' \
                        "$_shell" "$_script" >"$PARENT/out" 2>"$PARENT/err" &
                    ;;
                perl)
                    # shellcheck disable=SC2016
                    setsid perl -e '$SIG{INT}="DEFAULT"; $SIG{QUIT}="DEFAULT"; $SIG{HUP}="DEFAULT"; exec @ARGV' \
                        "$_shell" "$_script" >"$PARENT/out" 2>"$PARENT/err" &
                    ;;
                python)
                    setsid python3 -c 'import os, signal, sys
signal.signal(signal.SIGINT, signal.SIG_DFL)
signal.signal(signal.SIGQUIT, signal.SIG_DFL)
signal.signal(signal.SIGHUP, signal.SIG_DFL)
os.execv(sys.argv[1], sys.argv[1:])' \
                        "$_shell" "$_script" >"$PARENT/out" 2>"$PARENT/err" &
                    ;;
                *)
                    setsid python3 -c 'import os, signal, sys
signal.signal(signal.SIGINT, signal.SIG_DFL)
signal.signal(signal.SIGQUIT, signal.SIG_DFL)
os.execv(sys.argv[1], sys.argv[1:])' \
                        "$_shell" "$_script" >"$PARENT/out" 2>"$PARENT/err" &
                    ;;
            esac
            ;;
    esac
    bg_pid=$!
    printf '%s\n' "$bg_pid" >> "$kids"
    _i=0
    while [ ! -f "$PARENT/ready" ] && [ "$_i" -lt 1800 ]; do
        sleep 0.1
        _i=$((_i + 1))
    done
    if [ ! -f "$PARENT/ready" ]; then
        echo "ready timeout $bg_pid" >&2
        cat "$PARENT/err" >&2 || true
        pf_own_group_signal KILL "$bg_pid" || pf_own_pid_signal KILL "$bg_pid" || true
        wait "$bg_pid" 2>/dev/null || true
        return 1
    fi
    bg_pg=$(ps -o pgid= -p "$bg_pid" | tr -d ' ')
    bg_my=$(ps -o pgid= -p $$ | tr -d ' ')
    if [ -z "$bg_pg" ] || [ "$bg_pg" = "$bg_my" ] || [ "$bg_pg" != "$bg_pid" ]; then
        echo "refusing signal pg=$bg_pg pid=$bg_pid my=$bg_my" >&2
        pf_own_pid_signal KILL "$bg_pid" || true
        wait "$bg_pid" 2>/dev/null || true
        return 1
    fi
    return 0
}

signal_child() {
    _sig=$1
    if [ "$_sig" = KILL ]; then
        sleep 0.6
    fi
    pf_own_group_signal "$_sig" "$bg_pid" || true
    set +e
    wait "$bg_pid"
    fg_rc=$?
    set -e
}

# HUP the shell and require it to exit on its own.
# The subject blocks in the shell, not in an external sleep. Dash does
# not run a HUP trap while it waits for that sleep, and signaling the
# whole group kills the sleep so set -e then exits through the EXIT trap.
# A handler that does not exit would still remove the directory. Here
# that handler stays blocked, which is reported as status 0.
# _hup_dir_exists is sampled when wait returns. With no HUP trap, dash
# dies with status 129 and does not run EXIT, and the sentinel has not
# removed the path yet.
signal_child_hup() {
    rm -f "$PARENT/hup-timeout"
    kill -HUP "$bg_pid" 2>/dev/null || true
    # shellcheck disable=SC2016
    setsid sh -c 'sleep 3; printf x > "$1"; kill -KILL "$2" 2>/dev/null || true' \
        sh "$PARENT/hup-timeout" "$bg_pid" </dev/null >/dev/null 2>&1 &
    _wd=$!
    set +e
    wait "$bg_pid"
    fg_rc=$?
    set -e
    _hup_dir=
    _hup_dir_exists=0
    if [ -f "$PARENT/dir" ]; then
        _hup_dir=$(cat "$PARENT/dir")
        if [ -e "$_hup_dir" ]; then
            _hup_dir_exists=1
        fi
    fi
    pf_own_group_signal KILL "$_wd" || pf_own_pid_signal KILL "$_wd" || true
    wait "$_wd" 2>/dev/null || true
    pf_own_group_signal KILL "$bg_pid" || pf_own_pid_signal KILL "$bg_pid" || true
    if [ -f "$PARENT/hup-timeout" ]; then
        fail "hup status 0"
    fi
}

expect_gone() {
    _label=$1
    if [ ! -f "$PARENT/dir" ]; then
        fail "$_label: no dir path"
    fi
    _dir=$(cat "$PARENT/dir")
    if ! wait_gone "$_dir"; then
        fail "$_label: dir remains $_dir"
    fi
    if [ -f "$PARENT/decoy" ]; then
        _de=$(cat "$PARENT/decoy")
        if [ ! -d "$_de" ]; then
            fail "$_label: decoy removed"
        fi
        rm -rf "$_de"
    fi
    if ! wait_empty; then
        fail "$_label: scratch not empty"
    fi
}

# $(func) that registers must not keep the directory, and must not leave
# the registry file. Both shells.
cat > "$PARENT/sub-die.sh" << EOF
#!/bin/sh
set -eu
PF_TMP_HELPER=$HELPER
. "\$PF_TMP_HELPER"
mk() {
    work=\$(mktemp -d)
    pf_tmp_register "\$work"
    printf '%s\n' "\$work"
}
d=\$(mk) || true
if [ -n "\$d" ] && [ -d "\$d" ]; then
    echo SURVIVED
else
    echo DELETED
fi
EOF

# Armed caller plus handoff: the directory outlives the subshell, a
# parent-registered directory is not wiped, and both are gone at exit.
cat > "$PARENT/sub-keep.sh" << EOF
#!/bin/sh
set -eu
PF_TMP_HELPER=$HELPER
. "\$PF_TMP_HELPER"
pf_tmp_arm
keep=\$(mktemp -d)
pf_tmp_register "\$keep"
mk() {
    work=\$(mktemp -d)
    pf_tmp_register "\$work"
    pf_tmp_handoff "\$work"
    printf '%s\n' "\$work"
}
d=\$(mk)
if [ ! -d "\$d" ]; then
    echo EARLY
    exit 3
fi
if [ ! -d "\$keep" ]; then
    echo WIPED
    exit 4
fi
echo SURVIVED
printf '%s\n' "\$d" > $PARENT/dir
exit 1
EOF

# Same handoff, then a signal. The sentinel or the trap removes the
# directory. A sibling that was not registered stays.
cat > "$PARENT/sub-sleep.sh" << EOF
#!/bin/sh
set -eu
PF_TMP_HELPER=$HELPER
. "\$PF_TMP_HELPER"
pf_tmp_arm
mk() {
    work=\$(mktemp -d)
    pf_tmp_register "\$work"
    pf_tmp_handoff "\$work"
    printf '%s\n' "\$work"
}
d=\$(mk)
if [ ! -d "\$d" ]; then
    echo EARLY
    exit 3
fi
decoy=\$(mktemp -d)
printf '%s\n' "\$d" > $PARENT/dir
printf '%s\n' "\$decoy" > $PARENT/decoy
echo ready > $PARENT/ready
sleep 60
EOF

for sh in /bin/dash /bin/bash; do
    name=$(basename "$sh")
    run_fg "$sh" "$PARENT/sub-die.sh"
    if [ "$fg_rc" -ne 0 ]; then fail "$name sub-die rc=$fg_rc"; fi
    if ! grep -q '^DELETED$' "$PARENT/out"; then
        fail "$name sub-die kept the directory"
    fi
    if ! wait_empty; then fail "$name sub-die registry leak"; fi
    ok "$name sub-die"

    run_fg "$sh" "$PARENT/sub-keep.sh"
    if [ "$fg_rc" -ne 1 ]; then fail "$name sub-keep rc=$fg_rc"; fi
    if ! grep -q '^SURVIVED$' "$PARENT/out"; then
        fail "$name sub-keep output"
    fi
    expect_gone "$name sub-keep"
    ok "$name sub-keep"

    run_bg "$sh" "$PARENT/sub-sleep.sh" || fail "$name sub-term ready"
    signal_child TERM
    if [ "$fg_rc" -eq 0 ]; then fail "$name sub-term status 0"; fi
    expect_gone "$name sub-term"
    ok "$name sub-term rc=$fg_rc"

    run_bg "$sh" "$PARENT/sub-sleep.sh" || fail "$name sub-kill ready"
    signal_child KILL
    if [ "$fg_rc" -eq 0 ]; then fail "$name sub-kill status 0"; fi
    expect_gone "$name sub-kill"
    ok "$name sub-kill rc=$fg_rc"
done

# Synthetic scripts. Installer and eMMC scripts are heavier and come later.
cat > "$PARENT/exit1.sh" << EOF
#!/bin/sh
set -eu
PF_TMP_HELPER=$HELPER
. "\$PF_TMP_HELPER"
d=\$(mktemp -d)
pf_tmp_register "\$d"
printf '%s\n' "\$d" > $PARENT/dir
exit 1
EOF
cat > "$PARENT/sleep.sh" << EOF
#!/bin/sh
set -eu
PF_TMP_HELPER=$HELPER
. "\$PF_TMP_HELPER"
d=\$(mktemp -d)
decoy=\$(mktemp -d)
pf_tmp_register "\$d"
printf '%s\n' "\$d" > $PARENT/dir
printf '%s\n' "\$decoy" > $PARENT/decoy
echo ready > $PARENT/ready
sleep 60
EOF
cat > "$PARENT/before.sh" << EOF
#!/bin/sh
set -eu
PF_TMP_HELPER=$HELPER
. "\$PF_TMP_HELPER"
trap 'echo mine' EXIT
d=\$(mktemp -d)
pf_tmp_register "\$d"
printf '%s\n' "\$d" > $PARENT/dir
exit 4
EOF
cat > "$PARENT/after.sh" << EOF
#!/bin/sh
set -eu
PF_TMP_HELPER=$HELPER
. "\$PF_TMP_HELPER"
d=\$(mktemp -d)
pf_tmp_register "\$d"
printf '%s\n' "\$d" > $PARENT/dir
trap 'echo mine' EXIT
exit 0
EOF
cat > "$PARENT/quote.sh" << EOF
#!/bin/sh
set -eu
PF_TMP_HELPER=$HELPER
. "\$PF_TMP_HELPER"
trap 'echo "it'"'"'s mine"' EXIT
d=\$(mktemp -d)
pf_tmp_register "\$d"
printf '%s\n' "\$d" > $PARENT/dir
exit 4
EOF

for sh in /bin/dash /bin/bash; do
    name=$(basename "$sh")
    run_fg "$sh" "$PARENT/exit1.sh"
    if [ "$fg_rc" -eq 0 ]; then fail "$name exit1 status 0"; fi
    expect_gone "$name exit1"
    ok "$name exit1"

    run_fg "$sh" "$PARENT/before.sh"
    if [ "$fg_rc" -ne 4 ]; then fail "$name before rc=$fg_rc"; fi
    if ! grep -q '^mine$' "$PARENT/out"; then fail "$name before trap did not run"; fi
    expect_gone "$name before"
    ok "$name before"

    run_fg "$sh" "$PARENT/quote.sh"
    if [ "$fg_rc" -ne 4 ]; then fail "$name quote rc=$fg_rc"; fi
    if ! grep -q "it's mine" "$PARENT/out"; then fail "$name quote trap output"; fi
    expect_gone "$name quote"
    ok "$name quote"

    run_fg "$sh" "$PARENT/after.sh"
    if [ "$fg_rc" -ne 0 ]; then fail "$name after rc=$fg_rc"; fi
    if ! grep -q '^mine$' "$PARENT/out"; then fail "$name after trap did not run"; fi
    expect_gone "$name after"
    ok "$name after"

    run_bg "$sh" "$PARENT/sleep.sh" || fail "$name term ready"
    signal_child TERM
    if [ "$fg_rc" -eq 0 ]; then fail "$name term status 0"; fi
    expect_gone "$name term"
    ok "$name term rc=$fg_rc"

    run_bg "$sh" "$PARENT/sleep.sh" || fail "$name int ready"
    signal_child INT
    if [ "$fg_rc" -eq 0 ]; then fail "$name int status 0"; fi
    expect_gone "$name int"
    ok "$name int rc=$fg_rc"

    run_bg "$sh" "$PARENT/sleep.sh" || fail "$name kill ready"
    signal_child KILL
    if [ "$fg_rc" -eq 0 ]; then fail "$name kill status 0"; fi
    expect_gone "$name kill"
    ok "$name kill rc=$fg_rc"
done

# HUP on dash. The handler must exit and remove the directory itself.
# The subject blocks in a shell builtin. Status 0 means the handler did
# not end the process. The directory must already be gone when wait
# returns; a missing HUP trap still kills dash (status 129) and leaves
# the directory until the sentinel runs.
# Skip only this case when SIGHUP was ignored on entry and nothing here
# can reset it. Do not skip when the disposition is the default.
cat > "$PARENT/hup-wait.sh" << EOF
#!/bin/sh
set -eu
PF_TMP_HELPER=$HELPER
. "\$PF_TMP_HELPER"
d=\$(mktemp -d)
decoy=\$(mktemp -d)
pf_tmp_register "\$d"
printf '%s\n' "\$d" > $PARENT/dir
printf '%s\n' "\$decoy" > $PARENT/decoy
echo ready > $PARENT/ready
# Block in the shell so a HUP trap runs at once. An external sleep would
# hold the trap until that sleep returned.
while :; do
    read _pf_hup_hold < $PARENT/hup-fifo || true
done
EOF
rm -f "$PARENT/hup-fifo"
mkfifo "$PARENT/hup-fifo"
if hup_is_ignored && [ "$hup_reset" = none ]; then
    printf 'SKIP dash hup: SIGHUP is ignored on entry and cannot be reset\n'
else
    run_bg /bin/dash "$PARENT/hup-wait.sh" || fail "hup ready"
    signal_child_hup
    if [ "$fg_rc" -eq 0 ]; then fail "hup status 0"; fi
    if [ ! -f "$PARENT/dir" ]; then fail "hup: no dir path"; fi
    if [ "$_hup_dir_exists" != 0 ]; then
        fail "hup: dir remains ${_hup_dir:-}"
    fi
    expect_gone "hup"
    ok "dash hup rc=$fg_rc"
fi

# Entered with SIGHUP ignored: this shell cannot install a HUP trap.
# EXIT, TERM, and INT still remove the directory. HUP does not end the
# process and does not remove the directory; TERM then does.
for sh in /bin/dash /bin/bash; do
    name=$(basename "$sh")
    run_fg_hup_ign "$sh" "$PARENT/exit1.sh"
    if [ "$fg_rc" -eq 0 ]; then fail "$name hup-ign exit status 0"; fi
    expect_gone "$name hup-ign exit"
    ok "$name hup-ign exit rc=$fg_rc"

    run_bg "$sh" "$PARENT/sleep.sh" ign || fail "$name hup-ign term ready"
    kill -HUP "$bg_pid" 2>/dev/null || true
    sleep 0.3
    if ! kill -0 "$bg_pid" 2>/dev/null; then
        fail "$name hup-ign: HUP ended the process"
    fi
    _hup_dir=$(cat "$PARENT/dir")
    if [ ! -d "$_hup_dir" ]; then
        fail "$name hup-ign: HUP removed the directory"
    fi
    signal_child TERM
    if [ "$fg_rc" -eq 0 ]; then fail "$name hup-ign term status 0"; fi
    expect_gone "$name hup-ign term"
    ok "$name hup-ign term rc=$fg_rc"

    run_bg "$sh" "$PARENT/sleep.sh" ign || fail "$name hup-ign int ready"
    signal_child INT
    if [ "$fg_rc" -eq 0 ]; then fail "$name hup-ign int status 0"; fi
    expect_gone "$name hup-ign int"
    ok "$name hup-ign int rc=$fg_rc"
done

cat > "$PARENT/inst-exit.sh" << EOF
#!/bin/sh
set -eu
ROOT=$ROOT
. "\$ROOT/tests/installer/lib.sh"
installer_setup
printf '%s\n' "\$T" > $PARENT/dir
exit 1
EOF
cat > "$PARENT/inst-sleep.sh" << EOF
#!/bin/sh
set -eu
ROOT=$ROOT
. "\$ROOT/tests/installer/lib.sh"
installer_setup
printf '%s\n' "\$T" > $PARENT/dir
echo ready > $PARENT/ready
sleep 60
EOF
cat > "$PARENT/inst-before.sh" << EOF
#!/bin/sh
set -eu
ROOT=$ROOT
trap 'echo mine' EXIT
. "\$ROOT/tests/installer/lib.sh"
installer_setup
printf '%s\n' "\$T" > $PARENT/dir
exit 4
EOF
cat > "$PARENT/inst-after.sh" << EOF
#!/bin/sh
set -eu
ROOT=$ROOT
. "\$ROOT/tests/installer/lib.sh"
installer_setup
printf '%s\n' "\$T" > $PARENT/dir
trap 'echo mine' EXIT
exit 0
EOF

for sh in /bin/dash /bin/bash; do
    name=$(basename "$sh")
    printf 'run %s installer\n' "$name"
    run_fg "$sh" "$PARENT/inst-exit.sh"
    if [ "$fg_rc" -eq 0 ]; then fail "$name installer exit status 0"; fi
    expect_gone "$name installer exit"
    ok "$name installer exit"

    run_fg "$sh" "$PARENT/inst-before.sh"
    if [ "$fg_rc" -ne 4 ]; then
        cat "$PARENT/err" >&2 || true
        fail "$name installer before rc=$fg_rc"
    fi
    if ! grep -q '^mine$' "$PARENT/out"; then fail "$name installer before trap"; fi
    expect_gone "$name installer before"
    ok "$name installer before"

    run_fg "$sh" "$PARENT/inst-after.sh"
    if [ "$fg_rc" -ne 0 ]; then fail "$name installer after rc=$fg_rc"; fi
    if ! grep -q '^mine$' "$PARENT/out"; then fail "$name installer after trap"; fi
    expect_gone "$name installer after"
    ok "$name installer after"

    run_bg "$sh" "$PARENT/inst-sleep.sh" || fail "$name installer term ready"
    signal_child TERM
    if [ "$fg_rc" -eq 0 ]; then fail "$name installer term status 0"; fi
    expect_gone "$name installer term"
    ok "$name installer term"

    run_bg "$sh" "$PARENT/inst-sleep.sh" || fail "$name installer int ready"
    signal_child INT
    if [ "$fg_rc" -eq 0 ]; then fail "$name installer int status 0"; fi
    expect_gone "$name installer int"
    ok "$name installer int"

    run_bg "$sh" "$PARENT/inst-sleep.sh" || fail "$name installer kill ready"
    signal_child KILL
    if [ "$fg_rc" -eq 0 ]; then fail "$name installer kill status 0"; fi
    expect_gone "$name installer kill"
    ok "$name installer kill"
done

cat > "$PARENT/emmc-exit.sh" << EOF
#!/bin/sh
set -eu
ROOT=$ROOT
. "\$ROOT/tests/installer/lib.sh"
. "\$ROOT/tests/emmc/lib.sh"
emmc_prepare
printf '%s\n' "\$T" > $PARENT/dir
exit 1
EOF
cat > "$PARENT/emmc-sleep.sh" << EOF
#!/bin/sh
set -eu
ROOT=$ROOT
. "\$ROOT/tests/installer/lib.sh"
. "\$ROOT/tests/emmc/lib.sh"
emmc_prepare
printf '%s\n' "\$T" > $PARENT/dir
echo ready > $PARENT/ready
sleep 60
EOF

for sh in /bin/dash /bin/bash; do
    name=$(basename "$sh")
    printf 'run %s emmc\n' "$name"
    run_fg "$sh" "$PARENT/emmc-exit.sh"
    if [ "$fg_rc" -eq 0 ]; then
        cat "$PARENT/err" >&2 || true
        fail "$name emmc exit status 0"
    fi
    expect_gone "$name emmc exit"
    ok "$name emmc exit"

    run_bg "$sh" "$PARENT/emmc-sleep.sh" || fail "$name emmc term ready"
    signal_child TERM
    if [ "$fg_rc" -eq 0 ]; then fail "$name emmc term status 0"; fi
    expect_gone "$name emmc term"
    ok "$name emmc term"

    run_bg "$sh" "$PARENT/emmc-sleep.sh" || fail "$name emmc int ready"
    signal_child INT
    if [ "$fg_rc" -eq 0 ]; then fail "$name emmc int status 0"; fi
    expect_gone "$name emmc int"
    ok "$name emmc int"

    run_bg "$sh" "$PARENT/emmc-sleep.sh" || fail "$name emmc kill ready"
    signal_child KILL
    if [ "$fg_rc" -eq 0 ]; then fail "$name emmc kill status 0"; fi
    expect_gone "$name emmc kill"
    ok "$name emmc kill"
done

cat > "$PARENT/fw-exit.sh" << EOF
#!/bin/sh
set -eu
ROOT=$ROOT
. "\$ROOT/tests/fw/lib.sh"
mkdir -p "\$TMPDIR/img"
stub_list_sources "\$ROOT" "\$TMPDIR/img"
printf '%s\n' "\$PF_FRAME_DIR" > $PARENT/dir
exit 1
EOF
cat > "$PARENT/fw-sleep.sh" << EOF
#!/bin/sh
set -eu
ROOT=$ROOT
. "\$ROOT/tests/fw/lib.sh"
mkdir -p "\$TMPDIR/img"
stub_list_sources "\$ROOT" "\$TMPDIR/img"
printf '%s\n' "\$PF_FRAME_DIR" > $PARENT/dir
echo ready > $PARENT/ready
sleep 60
EOF
run_fg /bin/dash "$PARENT/fw-exit.sh"
if [ "$fg_rc" -eq 0 ]; then fail "fw exit status 0"; fi
# img is the caller's fixture. The registered temp is PF_FRAME_DIR.
rm -rf "$TMPDIR/img"
expect_gone "fw exit"
ok "fw exit"
run_bg /bin/dash "$PARENT/fw-sleep.sh" || fail "fw term ready"
signal_child TERM
if [ "$fg_rc" -eq 0 ]; then fail "fw term status 0"; fi
rm -rf "$TMPDIR/img"
expect_gone "fw term"
ok "fw term"

cat > "$PARENT/copy.sh" << EOF
#!/bin/sh
set -eu
ROOT=$ROOT
export ROOT
PF_MUTATIONS_SOURCE_ONLY=1
export PF_MUTATIONS_SOURCE_ONLY
PF_COPY_TREE_HOLD=$PARENT/ready
export PF_COPY_TREE_HOLD
# shellcheck disable=SC1090
. "\$ROOT/tools/check_installer_mutations.sh"
work=\$(copy_tree)
printf '%s\n' "\$work" > $PARENT/dir
EOF
cat > "$PARENT/copy-ok.sh" << EOF
#!/bin/sh
set -eu
ROOT=$ROOT
export ROOT
PF_MUTATIONS_SOURCE_ONLY=1
export PF_MUTATIONS_SOURCE_ONLY
# shellcheck disable=SC1090
. "\$ROOT/tools/check_installer_mutations.sh"
work=\$(copy_tree)
if [ ! -d "\$work" ]; then
    echo EARLY
    exit 3
fi
echo SURVIVED
printf '%s\n' "\$work" > $PARENT/dir
exit 1
EOF
printf 'run copy_tree\n'
run_bg /bin/dash "$PARENT/copy.sh" || fail "copy_tree ready"
signal_child TERM
if [ "$fg_rc" -eq 0 ]; then fail "copy_tree term status 0"; fi
# copy_tree prints the work dir only after the hold. The directory is the
# one mktemp created under TMPDIR. Nothing in the scratch may remain.
if ! wait_empty; then
    fail "copy_tree scratch not empty"
fi
ok "copy_tree term"
run_bg /bin/dash "$PARENT/copy.sh" || fail "copy_tree kill ready"
signal_child KILL
if [ "$fg_rc" -eq 0 ]; then fail "copy_tree kill status 0"; fi
if ! wait_empty; then
    fail "copy_tree kill scratch not empty"
fi
ok "copy_tree kill rc=$fg_rc"
run_fg /bin/dash "$PARENT/copy-ok.sh"
if [ "$fg_rc" -ne 1 ]; then fail "copy_tree return rc=$fg_rc"; fi
if ! grep -q '^SURVIVED$' "$PARENT/out"; then
    fail "copy_tree return dropped the directory"
fi
expect_gone "copy_tree return"
ok "copy_tree return"

if ! wait_empty; then
    fail "final scratch not empty"
fi
ok "scratch empty"
echo "tmpclean ok"
