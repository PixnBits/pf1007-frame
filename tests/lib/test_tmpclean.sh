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
            kill -KILL -"$_p" 2>/dev/null || true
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

run_bg() {
    _shell=$1
    _script=$2
    rm -f "$PARENT/out" "$PARENT/err" "$PARENT/dir" "$PARENT/decoy" "$PARENT/ready"
    # A background job inherits SIGINT ignored, and a shell cannot un-ignore
    # it. Python resets the disposition, then execs the shell, so an INT
    # trap in the subject can run. The pid stays the session leader.
    setsid python3 -c 'import os, signal, sys
signal.signal(signal.SIGINT, signal.SIG_DFL)
signal.signal(signal.SIGQUIT, signal.SIG_DFL)
os.execv(sys.argv[1], sys.argv[1:])' \
        "$_shell" "$_script" >"$PARENT/out" 2>"$PARENT/err" &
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
        kill -KILL -"$bg_pid" 2>/dev/null || true
        wait "$bg_pid" 2>/dev/null || true
        return 1
    fi
    bg_pg=$(ps -o pgid= -p "$bg_pid" | tr -d ' ')
    bg_my=$(ps -o pgid= -p $$ | tr -d ' ')
    if [ -z "$bg_pg" ] || [ "$bg_pg" = "$bg_my" ] || [ "$bg_pg" != "$bg_pid" ]; then
        echo "refusing signal pg=$bg_pg pid=$bg_pid my=$bg_my" >&2
        kill -KILL -"$bg_pid" 2>/dev/null || true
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
    kill -"$_sig" -"$bg_pid" 2>/dev/null || true
    set +e
    wait "$bg_pid"
    fg_rc=$?
    set -e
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

# HUP on dash: exit 129 and the directory is gone.
run_bg /bin/dash "$PARENT/sleep.sh" || fail "hup ready"
signal_child HUP
if [ "$fg_rc" -eq 0 ]; then fail "hup status 0"; fi
expect_gone "hup"
ok "dash hup rc=$fg_rc"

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
