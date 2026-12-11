#!/bin/sh
# Progress views are painted at ready, pass1, pass2, verify, and extract.
# ready is the first paint, before identify. Exit codes stay the same.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

ui_real=$ROOT/out/bin/pf1007-installer

fail() {
    echo "test_progress_ui: $*" >&2
    exit 1
}

expect_rc() {
    _want=$1
    shift
    _out=$(mktemp)
    pf_tmp_register "$_out"
    _err=$(mktemp)
    pf_tmp_register "$_err"
    set +e
    "$@" >"$_out" 2>"$_err"
    _rc=$?
    set -e
    if [ "$_rc" != "$_want" ]; then
        echo "rc $_rc want $_want: $*" >&2
        cat "$_err" >&2 || true
        rm -f "$_out" "$_err"
        fail "direct rc"
    fi
    rm -f "$_out" "$_err"
}

expect_rc 2 "$ui_real" --progress no-such
expect_rc 2 "$ui_real" --progress
expect_rc 2 "$ui_real" --progress space
expect_rc 0 "$ui_real" --progress ready
expect_rc 0 "$ui_real" --progress install
expect_rc 0 "$ui_real" --progress install:1:preflight
expect_rc 0 "$ui_real" --progress install:2:stage
expect_rc 0 "$ui_real" --progress install:3:zero
expect_rc 2 "$ui_real" --progress install:9:zero
expect_rc 2 "$ui_real" --progress install:3:nope
expect_rc 0 "$ui_real" --done
_dump=$(mktemp)
pf_tmp_register "$_dump"
rm -f "$_dump"
if "$ui_real" --progress ready --dump "$_dump"; then
    :
else
    fail "progress with dump flag failed"
fi
if [ -e "$_dump" ]; then
    fail "progress wrote a dump file"
fi
rm -f "$_dump"
if "$ui_real" --done --dump "$_dump"; then
    :
else
    fail "done with dump flag failed"
fi
if [ -e "$_dump" ]; then
    fail "done wrote a dump file"
fi

wrap_ui() {
    cat > "$T/uiwrap" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "${PF_UI_LOG:?}"
exec "$PF_UI_REAL" "$@"
EOF
    chmod 0755 "$T/uiwrap"
    export PF_UI="$T/uiwrap"
    export PF_UI_REAL="$ui_real"
    export PF_UI_LOG="$T/ui.log"
    : > "$PF_UI_LOG"
}

progress_lines() {
    awk '$1=="--progress" { print $2 }' "$T/ui.log"
}

check_seq() {
    _got=$(progress_lines)
    if [ "$_got" != "$1" ]; then
        echo "progress calls:" >&2
        printf '%s\n' "$_got" >&2
        echo "--- ui.log ---" >&2
        cat "$T/ui.log" >&2 || true
        fail "progress sequence"
    fi
}

check_five() {
    check_seq 'ready
pass1
pass2
verify
extract'
}

# step ready must be logged before identify. Moving the paint later still
# lists ready in the UI call order, so the log order is the check.
check_ready_before_identify() {
    _ok=$(awk '
        /result=step ready/ && !r { r = NR }
        /result=identify sd=/ && !i { i = NR }
        END { if (r && i && r < i) print "ok" }
    ' "$PF_LOG")
    if [ "$_ok" != ok ]; then
        echo "--- log ---" >&2
        cat "$PF_LOG" >&2 || true
        fail "ready was not painted before identify"
    fi
}

run_fresh() {
    _dec=$1
    if [ -n "${T:-}" ]; then
        installer_cleanup
        unset T
    fi
    installer_setup
    trap installer_cleanup EXIT
    wrap_ui
    export PF_INSTALLER_DECISION="$_dec"
    set +e
    installer_run >"$T/out" 2>"$T/err"
    _rc=$?
    set -e
    if [ "$_rc" != 0 ]; then
        echo "--- err ---" >&2
        cat "$T/err" >&2 || true
        echo "--- log ---" >&2
        cat "$PF_LOG" >&2 || true
        fail "installer_run rc $_rc decision $_dec"
    fi
    if [ ! -f "$T/p1/firstboot/backup.done" ] || [ ! -f "$T/p1/firstboot/firmware.done" ]; then
        fail "markers missing for $_dec"
    fi
    installer_emmc_unchanged || fail "eMMC changed for $_dec"
    check_five
    check_ready_before_identify
}

run_fresh notnow
if [ "$(cat "$T/p1/firstboot/decision")" != notnow ]; then
    fail "notnow decision missing"
fi
if ! grep -q -- '--consent' "$T/ui.log" || ! grep -q -- '--notnow' "$T/ui.log"; then
    fail "consent or notnow screen was not shown"
fi
_dec_out=$("$ui_real" --consent --sha abc --size 1 --fw OK --question q --decision notnow)
printf '%s\n' "$_dec_out" | grep -qx 'DECISION notnow' || fail "decision line missing"

run_fresh install
if ! grep -q 'not available' "$T/screen.txt" "$T/err" "$PF_LOG" 2>/dev/null; then
    echo "--- screen ---" >&2
    cat "$T/screen.txt" >&2 || true
    echo "--- log ---" >&2
    cat "$PF_LOG" >&2 || true
    fail "install stub did not refuse"
fi

# Crash between MANIFEST and backup.done still paints verify and skips the
# two copy passes. ready stays the first paint.
if [ -n "${T:-}" ]; then
    installer_cleanup
    unset T
fi
installer_setup
trap installer_cleanup EXIT
wrap_ui
export PF_FAULT=manifest:kill
set +e
installer_run >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" != 137 ]; then
    echo "--- err ---" >&2
    cat "$T/err" >&2 || true
    fail "manifest kill rc $_rc"
fi
check_ready_before_identify
if [ ! -f "$T/p3/MANIFEST.txt" ] || [ -f "$T/p1/firstboot/backup.done" ]; then
    fail "manifest kill did not leave a resume point"
fi
: > "$T/ui.log"
: > "$PF_TRACE_SPOOL"
: > "$PF_LOG"
unset PF_FAULT
set +e
installer_run >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" != 0 ]; then
    echo "--- err ---" >&2
    cat "$T/err" >&2 || true
    echo "--- log ---" >&2
    cat "$PF_LOG" >&2 || true
    fail "resume rc $_rc"
fi
check_seq 'ready
verify
extract'
check_ready_before_identify
if progress_lines | grep -qx pass1 || progress_lines | grep -qx pass2; then
    fail "resume painted a copy pass"
fi
installer_emmc_unchanged || fail "resume changed eMMC"

echo "test_progress_ui ok"
