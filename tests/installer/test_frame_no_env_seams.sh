#!/bin/sh
# The frame installer build has no environment or argv decision override.
# Consent, progress, done, error, and not-now always call the UI.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
CC=${CC:-gcc}
T=$(mktemp -d)
pf_tmp_register "$T"
# Frame --dump accepts only /tmp and /run, not a TMPDIR outside those.
dump=$(mktemp /tmp/pf-seam-check-dump.XXXXXX)
pf_tmp_register "$dump"
trap 'rm -rf "$T"; rm -f "$dump"; pf_tmp_shutdown' EXIT

fail() {
    printf '%s\n' "test_frame_no_env_seams: $*" >&2
    if [ -f "$T/err" ]; then
        printf '%s\n' '--- err ---' >&2
        cat "$T/err" >&2 || true
    fi
    if [ -f "$T/out" ]; then
        printf '%s\n' '--- out ---' >&2
        cat "$T/out" >&2 || true
    fi
    exit 1
}

BIN=$T/pf1007-installer-frame
"$CC" -std=c11 -Wall -Wextra -Werror -O2 -D_GNU_SOURCE -DPF_TARGET_FRAME \
    -I "$ROOT/src/installer" \
    -o "$BIN" \
    "$ROOT/src/installer/main.c" \
    "$ROOT/src/installer/screens_copy.c" \
    "$ROOT/src/installer/qr.c" \
    "$ROOT/src/installer/ui_log.c" \
    "$ROOT/tests/installer/frame_main_stub.c"

"$CC" -E -std=c11 -D_GNU_SOURCE -DPF_TARGET_FRAME -I "$ROOT/src/installer" \
    "$ROOT/src/installer/main.c" -o "$T/main.i"
_n=$(grep -c -E 'PF_INSTALLER_DECISION|PF_INSTALLER_TEST' "$T/main.i" || true)
if [ "$_n" != 0 ]; then
    fail "preprocessed frame main mentions an env seam ($_n)"
fi
if grep -a -E -q 'PF_INSTALLER_DECISION|PF_INSTALLER_TEST' "$BIN"; then
    fail "frame binary contains an env seam"
fi

run_bin() {
    set +e
    env PF_INSTALLER_DECISION=notnow PF_INSTALLER_TEST=1 "$BIN" "$@" \
        >"$T/out" 2>"$T/err"
    _rc=$?
    set -e
}

run_bin --consent --sha abc --size 1 --fw OK --question q
if [ "$_rc" -ne 0 ]; then
    fail "consent rc $_rc"
fi
if ! grep -q 'STUB run_consent' "$T/err"; then
    fail "consent did not call the UI"
fi
if ! grep -qx 'DECISION install-from-ui' "$T/out"; then
    fail "consent decision was not the UI value"
fi
if grep -qx 'DECISION notnow' "$T/out"; then
    fail "consent followed the environment"
fi

run_bin --consent --sha abc --size 1 --fw OK --question q --decision install
if [ "$_rc" -ne 2 ]; then
    fail "argv decision rc $_rc"
fi
if ! grep -q 'usage:' "$T/err"; then
    fail "argv decision did not print usage"
fi

run_bin --progress ready
if [ "$_rc" -ne 0 ]; then
    fail "progress rc $_rc"
fi
if ! grep -q 'STUB run_progress ready' "$T/err"; then
    fail "progress did not call the UI"
fi

run_bin --done
if [ "$_rc" -ne 0 ]; then
    fail "done rc $_rc"
fi
if ! grep -q 'STUB run_done' "$T/err"; then
    fail "done did not call the UI"
fi

run_bin --error E-01 --what what --why why
if [ "$_rc" -ne 0 ]; then
    fail "error rc $_rc"
fi
if ! grep -q 'STUB run_error' "$T/err"; then
    fail "error did not call the UI"
fi

run_bin --notnow
if [ "$_rc" -ne 0 ]; then
    fail "notnow rc $_rc"
fi
if ! grep -q 'STUB run_notnow' "$T/err"; then
    fail "notnow did not call the UI"
fi

run_bin --ui-events
if [ "$_rc" -ne 2 ]; then
    fail "ui-events rc $_rc"
fi
if ! grep -q 'usage:' "$T/err"; then
    fail "ui-events did not print usage"
fi

run_bin --ui-spam 3
if [ "$_rc" -ne 2 ]; then
    fail "ui-spam rc $_rc"
fi
if ! grep -q 'usage:' "$T/err"; then
    fail "ui-spam did not print usage"
fi

# Outside test mode the shell must not forward a decision. In test mode it must.
mkdir -p "$T/p1/firstboot" "$T/p3" "$T/work" "$T/p4"
cat > "$T/ui-log" << 'EOF'
#!/bin/sh
set -eu
printf '%s\n' "$*" >> "${PF_UI_LOG:?}"
case " $* " in
    *" --consent "*) printf 'DECISION notnow\n' ;;
esac
exit 0
EOF
chmod 755 "$T/ui-log"
sed '/^pf_run$/,$d' "$ROOT/image/installer/pf-firstboot.sh" > "$T/fb-lib.sh"
(
    set -eu
    export PF_INSTALLER_TEST=1
    export PF_INSTALLER_ROOT=$ROOT/image/installer
    export PF_INSTALLER_DECISION=install
    export PF_WORK_DIR=$T/work
    export PF_WORK=$T/work
    export PF_P1=$T/p1
    export PF_P3=$T/p3
    export PF_P4=$T/p4
    export PF_LOG=$T/shell.log
    export PF_SCREEN=$T/screen.txt
    export PF_TRACE_SPOOL=$T/spool.log
    export PF_UI=$T/ui-log
    export PF_EMMC_TARGET=install
    # shellcheck disable=SC1091
    . "$T/fb-lib.sh"
    PF_UI_LOG=$T/args-test
    export PF_UI_LOG
    : > "$PF_UI_LOG"
    pf_consent
    PF_UI_LOG=$T/args-prod
    export PF_UI_LOG
    : > "$PF_UI_LOG"
    unset PF_INSTALLER_TEST
    pf_consent
    exit 0
) >"$T/shell.out" 2>"$T/shell.err" || fail "shell consent harness failed"
if ! grep -F -q -- '--decision install' "$T/args-test"; then
    fail "test mode did not pass --decision"
fi
if grep -F -q -- '--decision' "$T/args-prod"; then
    fail "non-test mode forwarded a decision"
fi

# Frame builds cap a live percent at 99 and refuse a dump outside /tmp and /run.
if grep -a -q 'checking-est' "$BIN"; then
    fail "frame binary has the estimate seam"
fi
run_bin --checking-est 1000 100
if [ "$_rc" -ne 2 ]; then
    fail "checking-est rc $_rc"
fi
rm -f "$dump"
run_bin --checking 2 100 left:1 --dump "$dump"
if [ "$_rc" -ne 0 ]; then
    fail "checking dump rc $_rc"
fi
if ! grep -q 'PCT 99' "$dump"; then
    fail "frame checking percent was not capped"
fi
if ! grep -q 'STUB run_checking 2 99 left:1' "$T/err"; then
    fail "checking did not call the UI"
fi
rm -f "$dump"
out=$ROOT/tests/installer/seam-outside-dump.txt
case $out in
    /tmp/* | /run/*)
        if [ -L "$ROOT/image-src" ]; then
            _src=$(readlink -f "$ROOT/image-src") || _src=
            _src=${_src%/*}
            if [ -n "$_src" ]; then
                out=$_src/tests/installer/seam-outside-dump.txt
            fi
        fi
        ;;
esac
rm -f "$out"
run_bin --checking 2 40 left:6 --dump "$out"
if [ "$_rc" -eq 0 ] || [ -f "$out" ]; then
    rm -f "$out"
    fail "frame dump accepted a path outside /tmp and /run"
fi

# The frame poll period is fixed. The test override stays in the other branch.
awk '
    /check_poll_period/ { fn = 1 }
    fn && /#ifdef PF_TARGET_FRAME/ { frame = 1 }
    frame && /PF_CHECK_POLL_MS/ { bad = 1 }
    frame && /#else/ { frame = 0; fn = 0 }
    END { exit bad ? 1 : 0 }
' "$ROOT/src/installer/screens.c" || fail "frame poll reads PF_CHECK_POLL_MS"

echo "test_frame_no_env_seams ok"
