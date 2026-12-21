#!/bin/sh
# UI breadcrumbs: screens, ignored taps, hold, decision.
# Lines stay in the RAM spool and PF_UI_LOG_PERSIST. No /dev node.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# The work directory follows TMPDIR. This binary is built with
# PF_INSTALLER_TEST, which allows that directory. Production allowlist
# strings stay literal: /tmp/pf-boot.log is only compared, and
# /tmp/pf-ui-escape/... is a path the allowlist must refuse.
work=$(mktemp -d "${TMPDIR:-/tmp}/pf-ui-log.XXXXXX")
pf_tmp_register "$work"
trap 'rm -rf "$work"; pf_tmp_shutdown' EXIT

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

# Mutation copies symlink out/bin at the real tree. Never compile into that link.
build_ui() {
    if [ -L "$ROOT/out/bin" ] || [ -L "$ROOT/out/bin/pf1007-installer" ]; then
        gcc -std=c11 -Wall -Wextra -Werror -O2 -D_GNU_SOURCE -DPF_INSTALLER_TEST \
            -I "$ROOT/src/installer" \
            -o "$work/pf1007-installer" \
            "$ROOT/src/installer/main.c" \
            "$ROOT/src/installer/screens.c" \
            "$ROOT/src/installer/screens_copy.c" \
            "$ROOT/src/installer/qr.c" \
            "$ROOT/src/installer/ui_log.c"
        UI=$work/pf1007-installer
        SCREENS=
        return 0
    fi
    make -C "$ROOT" -s out/bin/pf1007-installer out/bin/pf1007-installer-screens
    UI=$ROOT/out/bin/pf1007-installer
    SCREENS=$ROOT/out/bin/pf1007-installer-screens
}

cat > "$work/devguard.c" << 'EOF'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int (*real_open)(const char *, int, ...);
static int (*real_openat)(int, const char *, int, ...);
static FILE *(*real_fopen)(const char *, const char *);

static void init_syms(void)
{
    if (real_open == NULL) {
        real_open = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, "open");
    }
    if (real_openat == NULL) {
        real_openat = (int (*)(int, const char *, int, ...))dlsym(RTLD_NEXT, "openat");
    }
    if (real_fopen == NULL) {
        real_fopen = (FILE *(*)(const char *, const char *))dlsym(RTLD_NEXT, "fopen");
    }
}

static void mark_dev(const char *path)
{
    const char *m;
    int fd;

    if (path == NULL || strncmp(path, "/dev/", 5) != 0) {
        return;
    }
    m = getenv("PF_UI_DEV_MARK");
    if (m == NULL || m[0] == '\0') {
        return;
    }
    init_syms();
    fd = real_open(m, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        (void)write(fd, path, strlen(path));
        (void)write(fd, "\n", 1);
        (void)close(fd);
    }
}

static int blocked(const char *path)
{
    return path != NULL && strncmp(path, "/dev/", 5) == 0;
}

int open(const char *path, int flags, ...)
{
    mode_t mode = 0;
    va_list ap;

    init_syms();
    mark_dev(path);
    if (blocked(path)) {
        errno = EACCES;
        return -1;
    }
    if (flags & O_CREAT) {
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
        return real_open(path, flags, mode);
    }
    return real_open(path, flags);
}

int openat(int dirfd, const char *path, int flags, ...)
{
    mode_t mode = 0;
    va_list ap;

    init_syms();
    mark_dev(path);
    if (blocked(path)) {
        errno = EACCES;
        return -1;
    }
    if (flags & O_CREAT) {
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
        return real_openat(dirfd, path, flags, mode);
    }
    return real_openat(dirfd, path, flags);
}

FILE *fopen(const char *path, const char *mode)
{
    init_syms();
    mark_dev(path);
    if (blocked(path)) {
        errno = EACCES;
        return NULL;
    }
    return real_fopen(path, mode);
}
EOF
gcc -shared -fPIC -o "$work/devguard.so" "$work/devguard.c" -ldl
cat > "$work/opener.c" << 'EOF'
#include <stdio.h>
int main(void)
{
    FILE *f = fopen("/dev/null", "r");
    return f != NULL ? 0 : 1;
}
EOF
gcc -o "$work/opener" "$work/opener.c"
: > "$work/dev-mark"
if env LD_PRELOAD="$work/devguard.so" PF_UI_DEV_MARK="$work/dev-mark" "$work/opener"; then
    fail "guard allowed fopen /dev/null"
fi
grep -q '/dev/null' "$work/dev-mark" || fail "guard did not record /dev/null"
: > "$work/dev-mark"

build_ui

assert_shape() {
    _sf=$1
    awk '
        function bad(msg) { printf "%s\n", msg; exit 1 }
        {
            n++
            if ($0 !~ /^[A-Za-z0-9_=.:,\/ -]+$/) bad("charset " $0)
            if ($0 !~ /^ui t=[0-9]+ boot=[0-9]+ /) bad("shape " $0)
            t = $2
            sub(/^t=/, "", t)
            b = $3
            sub(/^boot=/, "", b)
            if (t + 0 < prev) bad("t went backwards")
            if (b + 0 < 1) bad("boot time missing")
            prev = t + 0
        }
        END { if (n < 1) bad("no ui lines") }
    ' "$_sf" || fail "event shape in $_sf"
}

need_line() {
    grep -F -q "$2" "$1" || fail "missing [$2] in $1"
}

run_script() {
    _dir=$1
    mkdir -p "$_dir"
    _spool=$_dir/spool.log
    _persist=$_dir/ui-events.log
    _err=$_dir/stderr.txt
    if [ -e /tmp/pf-boot.log ]; then
        _tmp_sig=$(cksum /tmp/pf-boot.log)
    else
        _tmp_sig=missing
    fi
    strace -o "$work/strace.txt" -e trace=open,openat,openat2 \
        env LD_PRELOAD="$work/devguard.so" PF_UI_DEV_MARK="$work/dev-mark" \
            PF_TRACE_SPOOL="$_spool" PF_UI_LOG_PERSIST="$_persist" \
            "$UI" --ui-events >"$_dir/stdout.txt" 2>"$_err" \
        || fail "ui-events script failed"
    if [ -s "$work/dev-mark" ]; then
        fail "ui opened a /dev path"
    fi
    if grep -F '"/dev/' "$work/strace.txt"; then
        fail "strace saw a /dev open"
    fi
    if [ "$_tmp_sig" = missing ]; then
        if [ -e /tmp/pf-boot.log ]; then
            fail "ui created /tmp/pf-boot.log"
        fi
    elif [ "$(cksum /tmp/pf-boot.log)" != "$_tmp_sig" ]; then
        fail "ui changed /tmp/pf-boot.log"
    fi
    cmp -s "$_spool" "$_err" || fail "stderr is not the spool"
    cmp -s "$_spool" "$_persist" || fail "persist file is not the spool"
    _list=$(find "$_dir" -type f -printf '%f\n' | sort)
    _want='spool.log
stderr.txt
stdout.txt
ui-events.log'
    if [ "$_list" != "$_want" ]; then
        printf '%s\n' "$_list" >&2
        fail "log dir gained an unexpected file"
    fi
    if [ -s "$_dir/stdout.txt" ]; then
        fail "ui-events wrote stdout"
    fi
    assert_shape "$_spool"
    _n=$(wc -l < "$_spool" | tr -d ' ')
    if [ "$_n" -ne 24 ]; then
        fail "script event count $_n want 24"
    fi
    need_line "$_spool" "event=screen screen=progress step=ready"
    need_line "$_spool" "event=screen screen=progress step=pass1"
    need_line "$_spool" "event=screen screen=progress step=pass2"
    need_line "$_spool" "event=screen screen=progress step=verify"
    need_line "$_spool" "event=screen screen=progress step=extract"
    need_line "$_spool" "event=screen screen=consent-1"
    need_line "$_spool" "event=click button=next"
    need_line "$_spool" "event=screen screen=consent-2"
    need_line "$_spool" "event=click_ignored reason=arm_guard button=install elapsed=120 guard=500"
    need_line "$_spool" "event=click_ignored reason=arm_guard button=back elapsed=200 guard=500"
    need_line "$_spool" "event=click_ignored reason=arm_guard button=notnow elapsed=300 guard=500"
    need_line "$_spool" "event=click button=install"
    need_line "$_spool" "event=screen screen=confirm"
    need_line "$_spool" "event=confirm_lock state=armed ms=1000"
    need_line "$_spool" "event=hold button=yes unlocked=0"
    need_line "$_spool" "event=click_ignored reason=locked button=yes unlocked=0 yes_armed=0"
    need_line "$_spool" "event=confirm_lock state=unlocked"
    need_line "$_spool" "event=hold button=yes unlocked=1"
    need_line "$_spool" "event=click button=yes"
    need_line "$_spool" "event=decision value=install"
    need_line "$_spool" "event=screen screen=notnow"
    need_line "$_spool" "event=screen screen=error code=E-01"
    need_line "$_spool" "event=screen screen=done"
    need_line "$_spool" "event=screen screen=unavailable"
}

run_script "$work/script"

if [ -n "$SCREENS" ]; then
    _sdir=$work/screens
    mkdir -p "$_sdir"
    strace -o "$work/strace-screens.txt" -e trace=open,openat,openat2 \
        env LD_PRELOAD="$work/devguard.so" PF_UI_DEV_MARK="$work/dev-mark" \
            PF_TRACE_SPOOL="$_sdir/spool.log" PF_UI_LOG_PERSIST="$_sdir/ui-events.log" \
            "$SCREENS" --ui-events >"$_sdir/stdout.txt" 2>"$_sdir/stderr.txt" \
        || fail "screens ui-events failed"
    if [ -s "$work/dev-mark" ]; then
        fail "screens ui opened a /dev path"
    fi
    if grep -F '"/dev/' "$work/strace-screens.txt"; then
        fail "screens strace saw a /dev open"
    fi
    cmp -s "$_sdir/spool.log" "$_sdir/ui-events.log" || fail "screens persist diverged"
    assert_shape "$_sdir/spool.log"
    need_line "$_sdir/spool.log" "event=click_ignored reason=arm_guard"
    need_line "$_sdir/spool.log" "event=click button=install"
    need_line "$_sdir/spool.log" "event=click button=next"
    need_line "$_sdir/spool.log" "event=click_ignored reason=locked"
    need_line "$_sdir/spool.log" "event=hold button=yes"
    need_line "$_sdir/spool.log" "event=decision value=install"
    need_line "$_sdir/spool.log" "event=screen screen=consent-2"
    need_line "$_sdir/spool.log" "event=screen screen=confirm"
    need_line "$_sdir/spool.log" "event=screen screen=progress step=ready"
    need_line "$_sdir/spool.log" "event=screen screen=error code=E-01"
    _list=$(find "$_sdir" -type f -printf '%f\n' | sort)
    _want='spool.log
stderr.txt
stdout.txt
ui-events.log'
    if [ "$_list" != "$_want" ]; then
        printf '%s\n' "$_list" >&2
        fail "screens dir gained an unexpected file"
    fi
fi

# Shell: consent publishes the persist path, rotates once, then persists the spool.
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/trace.sh"
export PF_INSTALLER_TEST=1
S=$work/shell
mkdir -p "$S/p4" "$S/bin"
cat > "$S/bin/ui" << 'EOF'
#!/bin/sh
printf '%s\n' "persist=${PF_UI_LOG_PERSIST-UNSET}" >> "${PF_STUB_ENV:?}"
printf '%s\n' "spool=${PF_TRACE_SPOOL-UNSET}" >> "${PF_STUB_ENV:?}"
exit 0
EOF
chmod 0755 "$S/bin/ui"
export PF_UI=$S/bin/ui
export PF_STUB_ENV=$S/stub-env
export PF_P4=$S/p4
export PF_TRACE_SPOOL=$S/spool.log
export PF_TRACE_STATE=$S/state
export PF_BOOT_LOG_CAP=262144
unset PF_LOG PF_UI_LOG_PERSIST PF_MIRROR
: > "$PF_STUB_ENV"
printf 'shell-spool-line\n' > "$PF_TRACE_SPOOL"
python3 - "$PF_P4/pf-ui-events.log" << 'PY'
import pathlib, sys
path = pathlib.Path(sys.argv[1])
body = b"OLD-UI-EVENTS\n"
path.write_bytes(body + b"A" * (262144 - len(body)))
PY
pf_ui --consent || fail "consent ui failed"
grep -q 'persist='"$PF_P4"'/pf-ui-events.log' "$PF_STUB_ENV" || fail "consent did not set persist path"
grep -q 'spool='"$PF_TRACE_SPOOL" "$PF_STUB_ENV" || fail "child missed the spool path"
grep -q 'OLD-UI-EVENTS' "$PF_P4/pf-ui-events.log.1" || fail "consent did not rotate the ui log"
if [ -e "$PF_P4/pf-ui-events.log.2" ]; then
    fail "ui log kept two old copies"
fi
if [ -e "$PF_P4/pf-ui-events.log" ]; then
    fail "rotated ui log left the live file in place"
fi
grep -q 'shell-spool-line' "$PF_P4/pf-boot.log" || fail "consent did not persist the spool"
grep -E -q '^=== boot id=[A-Za-z0-9-]+ up=[0-9.]+ n=1 ===$' "$PF_P4/pf-boot.log" \
    || fail "consent persist omitted the boot separator"
python3 - "$PF_P4/pf-ui-events.log" << 'PY'
import pathlib, sys
path = pathlib.Path(sys.argv[1])
body = b"NEW-UI-EVENTS\n"
path.write_bytes(body + b"B" * (262144 - len(body)))
PY
: > "$PF_STUB_ENV"
pf_ui --consent || fail "second consent failed"
grep -q 'NEW-UI-EVENTS' "$PF_P4/pf-ui-events.log.1" || fail "second rotation did not replace .1"
if grep -q 'OLD-UI-EVENTS' "$PF_P4/pf-ui-events.log.1"; then
    fail "second rotation kept the older ui log"
fi
if [ -e "$PF_P4/pf-ui-events.log.2" ]; then
    fail "second rotation kept two old copies"
fi
python3 - "$PF_P4/pf-ui-events.log" << 'PY'
import pathlib, sys
path = pathlib.Path(sys.argv[1])
body = b"MARK-PROGRESS\n"
path.write_bytes(body + b"C" * (262144 - len(body)))
PY
pf_ui --progress ready || fail "progress ui failed"
grep -q 'MARK-PROGRESS' "$PF_P4/pf-ui-events.log" || fail "progress rotated the ui log"
grep -q 'NEW-UI-EVENTS' "$PF_P4/pf-ui-events.log.1" || fail "progress replaced the old ui log"
rm -rf "$PF_P4"
unset PF_P4
: > "$PF_STUB_ENV"
saved_spool=$PF_TRACE_SPOOL
unset PF_TRACE_SPOOL
if [ -e /tmp/pf-boot.log ]; then
    _tmp_sig=$(cksum /tmp/pf-boot.log)
else
    _tmp_sig=missing
fi
pf_ui --consent || fail "consent without p4 failed"
grep -q 'persist=UNSET' "$PF_STUB_ENV" || fail "missing p4 still set persist path"
grep -q 'spool=/tmp/pf-boot.log' "$PF_STUB_ENV" || fail "unset spool was not passed to the ui"
if [ "$_tmp_sig" = missing ]; then
    if [ -e /tmp/pf-boot.log ]; then
        fail "unset spool created /tmp/pf-boot.log"
    fi
elif [ "$(cksum /tmp/pf-boot.log)" != "$_tmp_sig" ]; then
    fail "unset spool changed /tmp/pf-boot.log"
fi
export PF_TRACE_SPOOL=$saved_spool

count_sync() {
    grep -cE 'fsync\(|fdatasync\(' "$1" 2>/dev/null || true
}

count_ci() {
    grep -c 'event=click_ignored ' "$1" 2>/dev/null || true
}

# Byte cap: small override, then the default 64 KiB bound.
echo 'ui-log-byte-cap' >&2
_capdir=$work/cap
mkdir -p "$_capdir"
env PF_TRACE_SPOOL="$_capdir/spool.log" PF_UI_LOG_PERSIST="$_capdir/ui-events.log" \
    PF_UI_LOG_CAP_BYTES=600 \
    "$UI" --ui-spam 80 >"$_capdir/stdout.txt" 2>"$_capdir/stderr.txt" \
    || fail "ui-spam cap run failed"
_psz=$(wc -c < "$_capdir/ui-events.log" | tr -d ' ')
if [ "$_psz" -gt $((600 + 4096 + 512)) ]; then
    fail "persist size $_psz exceeds cap+reserve"
fi
_nc=$(grep -c 'event=log_capped ' "$_capdir/ui-events.log" || true)
if [ "$_nc" -ne 1 ]; then
    fail "expected one log_capped, got $_nc"
fi
grep -q 'event=decision value=install' "$_capdir/ui-events.log" \
    || fail "capped persist dropped the decision"
grep -q 'event=log_capped bytes=600' "$_capdir/ui-events.log" \
    || fail "log_capped missing bytes="

echo 'ui-log-byte-cap-default' >&2
_flood=$work/flood
mkdir -p "$_flood"
env PF_TRACE_SPOOL="$_flood/spool.log" PF_UI_LOG_PERSIST="$_flood/ui-events.log" \
    "$UI" --ui-spam 5000 >"$_flood/stdout.txt" 2>"$_flood/stderr.txt" \
    || fail "ui-spam flood failed"
_psz=$(wc -c < "$_flood/ui-events.log" | tr -d ' ')
if [ "$_psz" -gt $((65536 + 4096 + 512)) ]; then
    fail "default-cap persist size $_psz exceeds 64KiB+reserve"
fi
_nc=$(grep -c 'event=log_capped ' "$_flood/ui-events.log" || true)
if [ "$_nc" -ne 1 ]; then
    fail "flood expected one log_capped, got $_nc"
fi
grep -q 'event=decision value=install' "$_flood/ui-events.log" \
    || fail "flood persist dropped the decision"

# Rate limit: 100 click_ignored in a tight loop.
echo 'ui-log-rate-limit' >&2
_ratedir=$work/rate
mkdir -p "$_ratedir"
_t0=$(date +%s)
env PF_TRACE_SPOOL="$_ratedir/spool.log" PF_UI_LOG_PERSIST="$_ratedir/ui-events.log" \
    "$UI" --ui-spam 100 clicks >"$_ratedir/stdout.txt" 2>"$_ratedir/stderr.txt" \
    || fail "ui-spam clicks failed"
_t1=$(date +%s)
_elapsed=$((_t1 - _t0))
if [ "$_elapsed" -lt 0 ]; then
    _elapsed=0
fi
_ci=$(count_ci "$_ratedir/ui-events.log")
if [ "$_ci" -gt 64 ]; then
    fail "click_ignored total $_ci exceeds process cap 64"
fi
_win=$((8 * (_elapsed + 1)))
if [ "$_ci" -gt "$_win" ]; then
    fail "click_ignored $_ci exceeds 8*(${_elapsed}+1)=$_win"
fi
if [ "$_elapsed" -le 1 ] && [ "$_ci" -gt 8 ]; then
    fail "click_ignored $_ci exceeds 8 in ${_elapsed}s"
fi
grep -q 'event=click_ignored_suppressed ' "$_ratedir/ui-events.log" \
    || fail "missing click_ignored_suppressed"

# fsync only on the decision (one persist, one spool).
echo 'ui-log-fsync' >&2
_fsdir=$work/fsync
mkdir -p "$_fsdir"
strace -f -o "$_fsdir/events.strace" -e trace=fsync,fdatasync \
    env PF_TRACE_SPOOL="$_fsdir/spool.log" PF_UI_LOG_PERSIST="$_fsdir/ui-events.log" \
        "$UI" --ui-events >"$_fsdir/stdout.txt" 2>"$_fsdir/stderr.txt" \
    || fail "ui-events fsync run failed"
_ns=$(count_sync "$_fsdir/events.strace")
if [ "$_ns" -ne 2 ]; then
    fail "ui-events fsync count $_ns want 2"
fi
strace -f -o "$_fsdir/clicks.strace" -e trace=fsync,fdatasync \
    env PF_TRACE_SPOOL="$_fsdir/clicks-spool.log" PF_UI_LOG_PERSIST="$_fsdir/clicks-persist.log" \
        "$UI" --ui-spam 40 clicks >"$_fsdir/clicks-out.txt" 2>"$_fsdir/clicks-err.txt" \
    || fail "click-only spam failed"
_ns=$(count_sync "$_fsdir/clicks.strace")
if [ "$_ns" -ne 0 ]; then
    fail "click_ignored-only fsync count $_ns want 0"
fi

# Allowlist: /dev/null is never opened. Symlink is not followed. `..` is rejected.
echo 'ui-log-allowlist' >&2
: > "$work/dev-mark"
_aldir=$work/allow
mkdir -p "$_aldir"
strace -o "$work/strace-devnull.txt" -e trace=open,openat,openat2 \
    env LD_PRELOAD="$work/devguard.so" PF_UI_DEV_MARK="$work/dev-mark" \
        PF_TRACE_SPOOL="$_aldir/spool.log" PF_UI_LOG_PERSIST=/dev/null \
        "$UI" --ui-events >"$_aldir/stdout.txt" 2>"$_aldir/stderr.txt" \
    || fail "persist=/dev/null ui-events failed"
if [ -s "$work/dev-mark" ]; then
    fail "persist=/dev/null opened a /dev path"
fi
if grep -F '"/dev/' "$work/strace-devnull.txt"; then
    fail "strace saw a /dev open for persist=/dev/null"
fi
[ -s "$_aldir/stderr.txt" ] || fail "stderr empty with persist=/dev/null"

echo 'ui-log-nofollow' >&2
_nfdir=$work/nofollow
mkdir -p "$_nfdir"
printf 'KEEP\n' > "$_nfdir/target"
ln -s "$_nfdir/target" "$_nfdir/link"
env PF_TRACE_SPOOL="$_nfdir/spool.log" PF_UI_LOG_PERSIST="$_nfdir/link" \
    "$UI" --ui-events >"$_nfdir/stdout.txt" 2>"$_nfdir/stderr.txt" \
    || fail "symlink persist ui-events failed"
if grep -q 'event=' "$_nfdir/target"; then
    fail "symlink persist was followed"
fi
grep -q 'KEEP' "$_nfdir/target" || fail "symlink target was clobbered"
[ -s "$_nfdir/stderr.txt" ] || fail "stderr empty with symlink persist"

echo 'ui-log-dotdot' >&2
: > "$work/dev-mark"
_ddir=$work/dotdot
mkdir -p "$_ddir"
strace -o "$work/strace-dotdot.txt" -e trace=open,openat,openat2 \
    env LD_PRELOAD="$work/devguard.so" PF_UI_DEV_MARK="$work/dev-mark" \
        PF_TRACE_SPOOL="$_ddir/spool.log" \
        PF_UI_LOG_PERSIST=/tmp/pf-ui-escape/../../dev/null \
        "$UI" --ui-events >"$_ddir/stdout.txt" 2>"$_ddir/stderr.txt" \
    || fail "dotdot persist ui-events failed"
if [ -s "$work/dev-mark" ]; then
    fail "dotdot persist opened a /dev path"
fi
if grep -F '"/dev/' "$work/strace-dotdot.txt"; then
    fail "strace saw a /dev open for dotdot persist"
fi

echo "test_ui_event_log ok"
