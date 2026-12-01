#!/bin/sh
# pf-ofd-dd must fsync the output fd and treat an output close error as
# failure. Input close errors are not this test. No block device is opened.
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
T=$(mktemp -d "${TMPDIR:-/tmp}/ofd-sync.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
    pf_tmp_shutdown
}
trap cleanup EXIT

fail() {
    printf '%s\n' "test_ofd_sync: $*" >&2
    exit 1
}

gcc -O2 -Wall -Wextra -o "$T/pf-ofd-dd" "$ROOT/image/installer/pf-ofd-dd.c" || \
    fail "compile pf-ofd-dd"
cat > "$T/fail.c" << 'EOF'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int (*real_open)(const char *, int, ...);
static int (*real_open64)(const char *, int, ...);
static int (*real_openat64)(int, const char *, int, ...);
static int (*real_fsync)(int);
static int (*real_close)(int);
static int out_fd = -1;

static void init_syms(void) {
    if (real_close)
        return;
    real_open = dlsym(RTLD_NEXT, "open");
    real_open64 = dlsym(RTLD_NEXT, "open64");
    real_openat64 = dlsym(RTLD_NEXT, "openat64");
    real_fsync = dlsym(RTLD_NEXT, "fsync");
    real_close = dlsym(RTLD_NEXT, "close");
}

static int mode_is(const char *want) {
    const char *v = getenv("PF_OFD_FAIL");
    return v && strcmp(v, want) == 0;
}

static int is_out_base(const char *path) {
    const char *want = getenv("PF_OFD_FAIL_PATH");
    const char *base;
    if (!want || !path)
        return 0;
    if (strcmp(path, want) == 0)
        return 1;
    base = strrchr(want, '/');
    base = base ? base + 1 : want;
    return strcmp(path, base) == 0;
}

static void note_out(const char *path, int fd) {
    if (fd >= 0 && is_out_base(path))
        out_fd = fd;
}

int openat64(int dirfd, const char *path, int flags, ...) {
    mode_t mode = 0;
    int fd;
    init_syms();
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
        fd = real_openat64(dirfd, path, flags, mode);
    } else {
        fd = real_openat64(dirfd, path, flags);
    }
    if (fd >= 0 && ((flags & O_ACCMODE) == O_RDWR) && !(flags & O_DIRECTORY))
        note_out(path, fd);
    return fd;
}

int __openat64_2(int dirfd, const char *path, int flags) {
    return openat64(dirfd, path, flags);
}

int open(const char *path, int flags, ...) {
    mode_t mode = 0;
    int fd;
    init_syms();
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
        fd = real_open(path, flags, mode);
    } else {
        fd = real_open(path, flags);
    }
    note_out(path, fd);
    return fd;
}

int open64(const char *path, int flags, ...) {
    mode_t mode = 0;
    int fd;
    init_syms();
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
        fd = real_open64(path, flags, mode);
    } else {
        fd = real_open64(path, flags);
    }
    note_out(path, fd);
    return fd;
}

int fsync(int fd) {
    init_syms();
    if (mode_is("fsync") && fd == out_fd) {
        errno = EIO;
        return -1;
    }
    return real_fsync(fd);
}

int close(int fd) {
    int rc;
    init_syms();
    rc = real_close(fd);
    if (mode_is("close") && fd == out_fd) {
        errno = EIO;
        return -1;
    }
    return rc;
}
EOF
gcc -shared -fPIC -o "$T/fail.so" "$T/fail.c" -ldl || fail "compile fail.so"

printf 'hello-ofd\n' > "$T/in"

run_dd() {
    _out=$1
    shift
    # hello-ofd is 10 bytes. of= must already be that long.
    dd if=/dev/zero of="$_out" bs=1 count=10 status=none
    _sync_dev=$(stat -c %d "$_out")
    _sync_ino=$(stat -c %i "$_out")
    set +e
    env "$@" "$T/pf-ofd-dd" \
        if="$T/in" of="$_out" bs=512 \
        dev="$_sync_dev" ino="$_sync_ino" conv=notrunc status=none \
        >"$T/dd.out" 2>"$T/dd.err"
    _rc=$?
    set -e
    return "$_rc"
}

run_dd "$T/out-ok"
ok_rc=$?
cmp -s "$T/in" "$T/out-ok" || fail "success contents differ"
if [ -s "$T/dd.out" ] || [ -s "$T/dd.err" ]; then
    fail "success run wrote output"
fi
if [ "$ok_rc" -ne 0 ]; then
    fail "success run returned $ok_rc"
fi

bad=0
run_dd "$T/out-fsync" LD_PRELOAD="$T/fail.so" PF_OFD_FAIL=fsync PF_OFD_FAIL_PATH="$T/out-fsync" \
    && fsync_rc=0 || fsync_rc=$?
cp "$T/dd.err" "$T/fsync.err"
cp "$T/dd.out" "$T/fsync.out"
if [ "$fsync_rc" -eq 0 ]; then
    printf '%s\n' "FAIL fsync error still returned 0" >&2
    bad=1
elif ! grep -q 'pf-ofd-dd: write failed' "$T/fsync.err"; then
    printf '%s\n' "FAIL fsync error did not report failure" >&2
    cat "$T/fsync.err" >&2
    bad=1
fi
if [ -s "$T/fsync.out" ]; then
    printf '%s\n' "FAIL fsync error wrote stdout" >&2
    bad=1
fi

run_dd "$T/out-close" LD_PRELOAD="$T/fail.so" PF_OFD_FAIL=close PF_OFD_FAIL_PATH="$T/out-close" \
    && close_rc=0 || close_rc=$?
cp "$T/dd.err" "$T/close.err"
cp "$T/dd.out" "$T/close.out"
if [ "$close_rc" -eq 0 ]; then
    printf '%s\n' "FAIL close error on the output fd still returned 0" >&2
    bad=1
elif ! grep -q 'pf-ofd-dd: write failed' "$T/close.err"; then
    printf '%s\n' "FAIL close error did not report failure" >&2
    cat "$T/close.err" >&2
    bad=1
fi
if [ -s "$T/close.out" ]; then
    printf '%s\n' "FAIL close error wrote stdout" >&2
    bad=1
fi

if [ "$bad" -ne 0 ]; then
    fail "output fsync or close error was treated as success"
fi
echo "test_ofd_sync ok"
