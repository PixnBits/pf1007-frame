#!/bin/sh
# Direct checks for pf-ofd-dd guards. No block device is opened.
# of= targets are pre-sized. A write that would grow the file must fail.
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
T=$(mktemp -d "${TMPDIR:-/tmp}/ofd-guard.XXXXXX")
pf_tmp_register "$T"
shm=
cleanup() {
    if [ -n "${shm:-}" ]; then
        rm -rf "$shm"
    fi
    if [ -n "${shallow1:-}" ]; then
        rm -f "$shallow1"
    fi
    if [ -n "${shallow2:-}" ]; then
        rm -f "$shallow2"
    fi
    if [ -n "${shallowdir:-}" ]; then
        rm -rf "$shallowdir"
    fi
    rm -rf "$T"
    pf_tmp_shutdown
}
trap cleanup EXIT

fail() {
    printf '%s\n' "test_ofd_guards: $*" >&2
    exit 1
}

SRC=${PF_OFD_DD_SRC:-$ROOT/image/installer/pf-ofd-dd.c}
# shellcheck disable=SC2086
# -DPF_OFD_TEST stays on even when PF_OFD_CFLAGS replaces the defaults.
# The image build does not pass this flag.
gcc ${PF_OFD_CFLAGS:--O2 -Wall -Wextra} -DPF_OFD_TEST -o "$T/pf-ofd-dd" "$SRC" || \
    fail "compile pf-ofd-dd"
cat > "$T/shim.c" << 'EOF'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/vfs.h>
#include <unistd.h>

static int (*real_open)(const char *, int, ...);
static int (*real_open64)(const char *, int, ...);
static int (*real_openat64)(int, const char *, int, ...);
static int (*real_fstat64)(int, struct stat64 *);
static int (*real_lstat64)(const char *, struct stat64 *);
static int (*real_fstatat64)(int, const char *, struct stat64 *, int);
static int (*real_fstatfs64)(int, struct statfs64 *);
static int (*real_ioctl)(int, unsigned long, void *);
static ssize_t (*real_write)(int, const void *, size_t);
static int (*real_stat64)(const char *, struct stat64 *);
static int out_fd = -1;
static int short_left = 1;
static int eintr_left = 1;

static int mode_is(const char *want) {
    const char *v = getenv("PF_OFD_MODE");
    return v && strcmp(v, want) == 0;
}

static int is_out(const char *path) {
    const char *want = getenv("PF_OFD_OUT");
    return want && path && strcmp(path, want) == 0;
}

static void init_syms(void) {
    if (real_write)
        return;
    real_open = dlsym(RTLD_NEXT, "open");
    real_open64 = dlsym(RTLD_NEXT, "open64");
    real_openat64 = dlsym(RTLD_NEXT, "openat64");
    real_fstat64 = dlsym(RTLD_NEXT, "fstat64");
    real_lstat64 = dlsym(RTLD_NEXT, "lstat64");
    real_fstatat64 = dlsym(RTLD_NEXT, "fstatat64");
    real_fstatfs64 = dlsym(RTLD_NEXT, "fstatfs64");
    real_ioctl = dlsym(RTLD_NEXT, "ioctl");
    real_write = dlsym(RTLD_NEXT, "write");
    real_stat64 = dlsym(RTLD_NEXT, "stat64");
}

/* Record a path that resolves under /proc or /sys and refuse the open.
 * realpath is only used so the red case does not open that file itself. */
static int block_proc(const char *path) {
    char resolved[4096];
    const char *mark;
    int fd;
    if (!mode_is("procopen") || path == NULL || realpath(path, resolved) == NULL)
        return 0;
    if (strcmp(resolved, "/proc") != 0 && strncmp(resolved, "/proc/", 6) != 0 &&
        strcmp(resolved, "/sys") != 0 && strncmp(resolved, "/sys/", 5) != 0)
        return 0;
    mark = getenv("PF_OFD_PROCMARK");
    if (mark != NULL) {
        fd = real_open(mark, O_CREAT | O_WRONLY | O_TRUNC, 0644);
        if (fd >= 0)
            close(fd);
    }
    errno = EPERM;
    return 1;
}

static void note_out(const char *path, int fd) {
    if (fd >= 0 && is_out(path))
        out_fd = fd;
}

static int call_open(const char *path, int flags, mode_t mode, int is64) {
    int fd;
    init_syms();
    if (block_proc(path))
        return -1;
    if (mode_is("blkbusy") && (flags & O_EXCL) &&
        ((flags & O_ACCMODE) == O_RDWR) && is_out(path)) {
        errno = EBUSY;
        return -1;
    }
    if (mode_is("unlink") && is_out(path))
        unlink(path);
    if (is64) {
        if (flags & O_CREAT)
            fd = real_open64(path, flags, mode);
        else
            fd = real_open64(path, flags);
    } else if (flags & O_CREAT) {
        fd = real_open(path, flags, mode);
    } else {
        fd = real_open(path, flags);
    }
    note_out(path, fd);
    return fd;
}

#ifndef RENAME_EXCHANGE
#define RENAME_EXCHANGE 2
#endif

static int is_out_base(const char *path) {
    const char *want = getenv("PF_OFD_OUT");
    const char *base;

    if (!want || !path)
        return 0;
    if (is_out(path))
        return 1;
    base = strrchr(want, '/');
    base = base ? base + 1 : want;
    return strcmp(path, base) == 0;
}

static int is_parent_base(const char *path) {
    const char *parent = getenv("PF_OFD_PARENT");
    const char *base;

    if (!parent || !path)
        return 0;
    base = strrchr(parent, '/');
    base = base ? base + 1 : parent;
    return strcmp(path, base) == 0;
}

int openat64(int dirfd, const char *path, int flags, ...) {
    mode_t mode = 0;
    int fd;
    init_syms();
    if (block_proc(path))
        return -1;
    if (mode_is("unlink") && is_out_base(path) &&
        ((flags & O_ACCMODE) == O_RDWR) && !(flags & O_DIRECTORY)) {
        if (dirfd == AT_FDCWD)
            unlink(path);
        else
            unlinkat(dirfd, path, 0);
    }
    if (mode_is("blkbusy") && (flags & O_EXCL) &&
        ((flags & O_ACCMODE) == O_RDWR) && is_out_base(path)) {
        errno = EBUSY;
        return -1;
    }
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
        fd = real_openat64(dirfd, path, flags, mode);
    } else {
        fd = real_openat64(dirfd, path, flags);
    }
    if (fd >= 0 && mode_is("parentswap") && (flags & O_DIRECTORY) &&
        is_parent_base(path)) {
        const char *parent = getenv("PF_OFD_PARENT");
        const char *elsep = getenv("PF_OFD_ELSEWHERE");
        if (parent && elsep)
            syscall(SYS_renameat2, AT_FDCWD, parent, AT_FDCWD, elsep,
                    RENAME_EXCHANGE);
    }
    if (fd >= 0 && ((flags & O_ACCMODE) == O_RDWR) && !(flags & O_DIRECTORY) &&
        is_out_base(path))
        out_fd = fd;
    return fd;
}

/* glibc fortify: openat without O_CREAT is redirected here. */
int __openat64_2(int dirfd, const char *path, int flags) {
    return openat64(dirfd, path, flags);
}

int open(const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    return call_open(path, flags, mode, 0);
}

int open64(const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    return call_open(path, flags, mode, 1);
}

static void force_kind(struct stat64 *st, const char *path, int fd, int use_fd) {
    mode_t kind = 0;
    if (st == NULL)
        return;
    if (use_fd) {
        if (fd != out_fd)
            return;
    } else if (!is_out_base(path)) {
        return;
    }
    if (mode_is("blk") || mode_is("blkbusy"))
        kind = S_IFBLK;
    else if (!use_fd && mode_is("chr"))
        kind = S_IFCHR;
    else if (!use_fd && mode_is("sock"))
        kind = S_IFSOCK;
    else if (use_fd && mode_is("fifo"))
        kind = S_IFIFO;
    if (kind != 0)
        st->st_mode = (st->st_mode & ~S_IFMT) | kind;
    if (kind == S_IFBLK)
        st->st_rdev = makedev(179, 0);
    if (use_fd && mode_is("ino"))
        st->st_ino += 1;
}

int lstat64(const char *path, struct stat64 *st) {
    int rc;
    init_syms();
    rc = real_lstat64(path, st);
    if (rc == 0)
        force_kind(st, path, -1, 0);
    return rc;
}

int fstatat64(int dirfd, const char *path, struct stat64 *st, int flags) {
    int rc;
    const char *parent;
    init_syms();
    rc = real_fstatat64(dirfd, path, st, flags);
    parent = getenv("PF_OFD_PARENT");
    if (rc == 0 && mode_is("coverstat") && parent && path &&
        dirfd == AT_FDCWD && (flags & AT_SYMLINK_NOFOLLOW) &&
        strcmp(path, parent) == 0)
        st->st_ino += 1;
    if (rc == 0 && is_out_base(path))
        force_kind(st, path, -1, 0);
    return rc;
}

int fstat64(int fd, struct stat64 *st) {
    int rc;
    init_syms();
    rc = real_fstat64(fd, st);
    if (rc == 0)
        force_kind(st, NULL, fd, 1);
    return rc;
}

int fstatfs64(int fd, struct statfs64 *st) {
    int rc;
    init_syms();
    rc = real_fstatfs64(fd, st);
    if (rc == 0 && st && fd == out_fd && mode_is("procfs"))
        st->f_type = 0x9fa0;
    if (rc == 0 && st && fd == out_fd && mode_is("sysfs"))
        st->f_type = 0x62656572;
    if (rc == 0 && st && fd == out_fd && mode_is("debugfs"))
        st->f_type = 0x64626720;
    return rc;
}

int ioctl(int fd, unsigned long req, ...) {
    void *arg;
    va_list ap;
    init_syms();
    va_start(ap, req);
    arg = va_arg(ap, void *);
    va_end(ap);
    if (fd == out_fd && (mode_is("blk") || mode_is("blkbusy")) && arg != NULL) {
        unsigned long long sz = strtoull(getenv("PF_OFD_BLKSIZE") ? getenv("PF_OFD_BLKSIZE") : "0", NULL, 10);
        memcpy(arg, &sz, sizeof sz);
        return 0;
    }
    return real_ioctl(fd, req, arg);
}

ssize_t write(int fd, const void *buf, size_t n) {
    init_syms();
    if (fd == out_fd && mode_is("short") && short_left && n > 1) {
        short_left = 0;
        return real_write(fd, buf, 1);
    }
    if (fd == out_fd && mode_is("eintr") && eintr_left) {
        eintr_left = 0;
        errno = EINTR;
        return -1;
    }
    return real_write(fd, buf, n);
}

/* Shell [ -b ] (dash) calls stat64. A fifo then looks like a block node.
 * fstatat used by the writer is unchanged, so the writer still sees a fifo. */
int stat64(const char *path, struct stat64 *st) {
    int rc;
    init_syms();
    if (!real_stat64) {
        errno = ENOSYS;
        return -1;
    }
    rc = real_stat64(path, st);
    if (rc == 0 && mode_is("dashb") && is_out(path) && st) {
        st->st_mode = (st->st_mode & ~S_IFMT) | S_IFBLK;
        st->st_rdev = makedev(7, 7);
    }
    return rc;
}
EOF
gcc -shared -fPIC -o "$T/shim.so" "$T/shim.c" -ldl || fail "compile shim.so"

fill() {
    dd if=/dev/zero bs=1 count="$3" status=none | tr '\000' "$2" > "$1"
}

bad=0
note_fail() {
    printf '%s\n' "FAIL $*" >&2
    if [ -s "$T/dd.err" ]; then
        cat "$T/dd.err" >&2
    fi
    bad=1
}

run_of() {
    set +e
    env "$@" >"$T/dd.out" 2>"$T/dd.err"
    _run_rc=$?
    set -e
    return "$_run_rc"
}

# Refuse, and leave an existing target byte-for-byte unchanged.
expect_keep() {
    _ek_name=$1
    _ek_out=$2
    shift 2
    rm -f "$T/snap" "$T/snap.miss"
    if [ -e "$_ek_out" ]; then
        cp "$_ek_out" "$T/snap"
        _ek_sz=$(stat -c %s "$_ek_out")
    else
        : > "$T/snap.miss"
        _ek_sz=
    fi
    if [ "${PF_OFD_NOIDENT:-}" != 1 ]; then
        _ek_has=0
        for _ek_a in "$@"; do
            case $_ek_a in
                dev=*|ino=*) _ek_has=1 ;;
            esac
        done
        if [ "$_ek_has" = 0 ] && [ -e "$_ek_out" ]; then
            set -- "$@" "dev=$(stat -c %d "$_ek_out")" "ino=$(stat -c %i "$_ek_out")"
        fi
    fi
    if run_of "$@"; then
        note_fail "$_ek_name: returned 0"
        return 0
    fi
    if [ -f "$T/snap.miss" ]; then
        if [ -e "$_ek_out" ]; then
            note_fail "$_ek_name: created $_ek_out"
        else
            printf '%s\n' "ok $_ek_name"
        fi
        return 0
    fi
    if ! cmp -s "$_ek_out" "$T/snap"; then
        note_fail "$_ek_name: target bytes changed"
        return 0
    fi
    if [ "$(stat -c %s "$_ek_out")" != "$_ek_sz" ]; then
        note_fail "$_ek_name: target size changed"
        return 0
    fi
    if ! grep -q 'pf-ofd-dd: write failed' "$T/dd.err"; then
        note_fail "$_ek_name: missing write-failed message"
        return 0
    fi
    if [ -s "$T/dd.out" ]; then
        note_fail "$_ek_name: wrote stdout"
        return 0
    fi
    printf '%s\n' "ok $_ek_name"
}

# Refuse, and leave the path absent. Used when of= must not be created,
# including after a shim unlinks a file that lstat already accepted.
expect_absent() {
    _ea_name=$1
    _ea_out=$2
    shift 2
    if [ "${PF_OFD_NOIDENT:-}" != 1 ]; then
        _ea_has=0
        for _ea_a in "$@"; do
            case $_ea_a in
                dev=*|ino=*) _ea_has=1 ;;
            esac
        done
        if [ "$_ea_has" = 0 ] && [ -e "$_ea_out" ]; then
            set -- "$@" "dev=$(stat -c %d "$_ea_out")" "ino=$(stat -c %i "$_ea_out")"
        fi
    fi
    if run_of "$@"; then
        note_fail "$_ea_name: returned 0"
        return 0
    fi
    if [ -e "$_ea_out" ]; then
        note_fail "$_ea_name: path exists"
        return 0
    fi
    if ! grep -q 'pf-ofd-dd: write failed' "$T/dd.err"; then
        note_fail "$_ea_name: missing write-failed message"
        return 0
    fi
    printf '%s\n' "ok $_ea_name"
}

expect_ok_file() {
    _eo_name=$1
    _eo_out=$2
    _eo_exp=$3
    shift 3
    if [ "${PF_OFD_NOIDENT:-}" != 1 ]; then
        _eo_has=0
        for _eo_a in "$@"; do
            case $_eo_a in
                dev=*|ino=*) _eo_has=1 ;;
            esac
        done
        if [ "$_eo_has" = 0 ] && [ -e "$_eo_out" ]; then
            set -- "$@" "dev=$(stat -c %d "$_eo_out")" "ino=$(stat -c %i "$_eo_out")"
        fi
    fi
    if ! run_of "$@"; then
        note_fail "$_eo_name: returned $_run_rc"
        return 0
    fi
    if ! cmp -s "$_eo_out" "$_eo_exp"; then
        note_fail "$_eo_name: output mismatch"
        return 0
    fi
    if [ -s "$T/dd.out" ] || [ -s "$T/dd.err" ]; then
        note_fail "$_eo_name: unexpected output"
        return 0
    fi
    printf '%s\n' "ok $_eo_name"
}

BIN=$T/pf-ofd-dd
SHIM=$T/shim.so

fill "$T/in16" B 16
fill "$T/in32" B 32
fill "$T/in100" B 100
fill "$T/in512" B 512
printf '01234567' > "$T/in8"
printf 'hello-ofd\n' > "$T/in10"

# Post-open fstat must see a fifo even when lstat saw a regular file.
fill "$T/fifo-of" A 64
expect_keep "fstat-fifo" "$T/fifo-of" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=fifo PF_OFD_OUT="$T/fifo-of" \
    "$BIN" if="$T/in16" of="$T/fifo-of" bs=512 conv=notrunc status=none

# A short write is retried. Every input byte lands.
fill "$T/short-of" A 32
cp "$T/in32" "$T/short-exp"
expect_ok_file "short-write" "$T/short-of" "$T/short-exp" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=short PF_OFD_OUT="$T/short-of" \
    "$BIN" if="$T/in32" of="$T/short-of" bs=512 conv=notrunc status=none

# One EINTR is retried. Every input byte lands.
fill "$T/eintr-of" A 32
cp "$T/in32" "$T/eintr-exp"
expect_ok_file "eintr-write" "$T/eintr-of" "$T/eintr-exp" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=eintr PF_OFD_OUT="$T/eintr-of" \
    "$BIN" if="$T/in32" of="$T/eintr-of" bs=512 conv=notrunc status=none

# count= asks for more bytes than the input has. Target stays intact.
fill "$T/count-of" A 1024
expect_keep "count-short" "$T/count-of" \
    "$BIN" if="$T/in100" of="$T/count-of" bs=512 count=2 conv=notrunc status=none

# seek*bs wraps to 0 in uint64 and would otherwise write at offset 0.
fill "$T/ovf-of" A 64
expect_keep "seek-overflow" "$T/ovf-of" \
    "$BIN" if="$T/in16" of="$T/ovf-of" bs=512 seek=36028797018963968 \
    conv=notrunc status=none

fill "$T/unk-of" A 64
expect_keep "unknown-skip" "$T/unk-of" \
    "$BIN" if="$T/in16" of="$T/unk-of" bs=512 skip=1 conv=notrunc status=none
expect_keep "unknown-oflag" "$T/unk-of" \
    "$BIN" if="$T/in16" of="$T/unk-of" bs=512 oflag=direct conv=notrunc status=none

# Missing path: refuse, and do not create it.
expect_absent "missing-of" "$T/missing-of" \
    "$BIN" if="$T/in16" of="$T/missing-of" bs=512 conv=notrunc status=none

# lstat sees a regular file. open unlinks it. O_CREAT would recreate it.
fill "$T/creat-of" A 64
expect_absent "nocreat-unlink" "$T/creat-of" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=unlink PF_OFD_OUT="$T/creat-of" \
    "$BIN" if="$T/in16" of="$T/creat-of" bs=512 conv=notrunc status=none

# Digits only. A leading plus or a leading space is not a number.
# The target is large enough that accepting the number would change it.
fill "$T/plus-of" A 2048
expect_keep "seek-plus" "$T/plus-of" \
    "$BIN" if="$T/in16" of="$T/plus-of" bs=512 seek=+1 conv=notrunc status=none
expect_keep "seek-space" "$T/plus-of" \
    "$BIN" if="$T/in16" of="$T/plus-of" bs=512 "seek= 1" conv=notrunc status=none
expect_keep "bs-plus" "$T/plus-of" \
    "$BIN" if="$T/in16" of="$T/plus-of" bs=+512 conv=notrunc status=none
fill "$T/count-plus-of" A 1024
expect_keep "count-plus" "$T/count-plus-of" \
    "$BIN" if="$T/in512" of="$T/count-plus-of" bs=512 count=+1 \
    conv=notrunc status=none

# 0x is not decimal. Already refused; keep it that way.
expect_keep "bs-hex" "$T/plus-of" \
    "$BIN" if="$T/in16" of="$T/plus-of" bs=0x200 conv=notrunc status=none

# Duplicate keys are refused. Last-wins would change the last target.
fill "$T/dup-a" A 64
fill "$T/dup-b" A 64
expect_keep "dup-of" "$T/dup-b" \
    "$BIN" if="$T/in16" of="$T/dup-a" of="$T/dup-b" bs=512 conv=notrunc status=none
fill "$T/dup-a-exp" A 64
if ! cmp -s "$T/dup-a" "$T/dup-a-exp"; then
    note_fail "dup-of: first of= was written"
fi
fill "$T/dup-seek" A 2048
expect_keep "dup-seek" "$T/dup-seek" \
    "$BIN" if="$T/in16" of="$T/dup-seek" bs=512 seek=0 seek=1 \
    conv=notrunc status=none
fill "$T/dup-if-a" C 16
fill "$T/dup-if-b" D 16
fill "$T/dup-if-of" A 64
expect_keep "dup-if" "$T/dup-if-of" \
    "$BIN" if="$T/dup-if-a" if="$T/dup-if-b" of="$T/dup-if-of" bs=512 \
    conv=notrunc status=none
fill "$T/dup-bs" A 64
expect_keep "dup-bs" "$T/dup-bs" \
    "$BIN" if="$T/in16" of="$T/dup-bs" bs=8 bs=16 conv=notrunc status=none
fill "$T/dup-count" A 1024
expect_keep "dup-count" "$T/dup-count" \
    "$BIN" if="$T/in512" of="$T/dup-count" bs=512 count=1 count=2 \
    conv=notrunc status=none
fill "$T/dup-conv" A 64
expect_keep "dup-conv" "$T/dup-conv" \
    "$BIN" if="$T/in16" of="$T/dup-conv" bs=512 conv=notrunc conv=notrunc \
    status=none

# A seek or write past EOF must not grow the file.
fill "$T/past" A 32
expect_keep "seek-past-eof" "$T/past" \
    "$BIN" if="$T/in16" of="$T/past" bs=64 seek=1 conv=notrunc status=none
fill "$T/at-eof" A 512
expect_keep "seek-at-eof" "$T/at-eof" \
    "$BIN" if="$T/in16" of="$T/at-eof" bs=512 seek=1 conv=notrunc status=none
fill "$T/extend" A 16
expect_keep "write-extends" "$T/extend" \
    "$BIN" if="$T/in32" of="$T/extend" bs=512 conv=notrunc status=none

# A write that fits entirely inside a pre-sized target succeeds.
fill "$T/fit" A 32
fill "$T/fit-exp" A 32
printf '01234567' | dd of="$T/fit-exp" bs=1 seek=8 conv=notrunc status=none
expect_ok_file "in-bounds" "$T/fit" "$T/fit-exp" \
    "$BIN" if="$T/in8" of="$T/fit" bs=8 seek=1 conv=notrunc status=none

# Leading zeros are decimal. seek=0 is a lone zero.
fill "$T/zero" A 64
fill "$T/zero-exp" A 64
dd if="$T/in16" of="$T/zero-exp" bs=1 conv=notrunc status=none
expect_ok_file "leading-zero" "$T/zero" "$T/zero-exp" \
    "$BIN" if="$T/in16" of="$T/zero" bs=0512 seek=0 conv=notrunc status=none

# count*bs must not wrap. bs=2 and count=2^63 multiply to 2^64, which is 0
# in uint64, so the write loop would not stop. timeout is the hang backstop.
# ulimit -f is 512-byte blocks in dash: 256 blocks is 128 KiB, above this
# pre-sized target, so a deleted guard cannot fill tmpfs. SIGXFSZ is
# ignored so the over-limit write returns EFBIG instead of dumping core.
# A grown target is not a refusal.
fill "$T/cbs-of" A 4096
expect_keep "count-bs-overflow" "$T/cbs-of" \
    sh -c 'trap "" XFSZ; ulimit -c 0; ulimit -f 256; exec timeout 3 "$@"' sh \
    "$BIN" if=/dev/zero of="$T/cbs-of" bs=2 \
    count=9223372036854775808 conv=notrunc status=none

# Count mode must refuse a write that would end past the current EOF.
fill "$T/cgrow-of" A 4096
expect_keep "count-no-grow" "$T/cgrow-of" \
    "$BIN" if=/dev/zero of="$T/cgrow-of" bs=512 count=16 \
    conv=notrunc status=none

# No count= copies the whole input. /dev/zero has no length. Same backstop.
fill "$T/nreg-of" A 4096
expect_keep "nocount-nonreg" "$T/nreg-of" \
    sh -c 'trap "" XFSZ; ulimit -c 0; ulimit -f 256; exec timeout 3 "$@"' sh \
    "$BIN" if=/dev/zero of="$T/nreg-of" bs=512 \
    conv=notrunc status=none

# 2^64+1 is not a uint64. Without the overflow check it wraps to 1, and
# these targets are large enough for that write to succeed.
fill "$T/pseek-of" A 64
expect_keep "seek-parse-overflow" "$T/pseek-of" \
    "$BIN" if="$T/in16" of="$T/pseek-of" bs=1 \
    seek=18446744073709551617 conv=notrunc status=none
fill "$T/pcount-of" A 64
expect_keep "count-parse-overflow" "$T/pcount-of" \
    "$BIN" if="$T/in16" of="$T/pcount-of" bs=1 \
    count=18446744073709551617 conv=notrunc status=none

# An empty value is not a number. seek= must not write at offset 0.
# count= must not succeed as a zero-length copy.
fill "$T/bs-empty-of" A 64
expect_keep "bs-empty" "$T/bs-empty-of" \
    "$BIN" if="$T/in16" of="$T/bs-empty-of" "bs=" \
    conv=notrunc status=none
fill "$T/seek-empty-of" A 64
expect_keep "seek-empty" "$T/seek-empty-of" \
    "$BIN" if="$T/in16" of="$T/seek-empty-of" bs=512 "seek=" \
    conv=notrunc status=none
fill "$T/count-empty-of" A 64
expect_keep "count-empty" "$T/count-empty-of" \
    "$BIN" if="$T/in16" of="$T/count-empty-of" bs=512 "count=" \
    conv=notrunc status=none

# Parent directory is a symlink to another regular file. Following it
# writes the elsewhere node. Both nodes must stay unchanged.
mkdir -p "$T/base/sub" "$T/elsewhere"
fill "$T/base/sub/node" A 64
fill "$T/elsewhere/node" A 64
mv "$T/base/sub" "$T/base/sub.real"
ln -s "$T/elsewhere" "$T/base/sub"
expect_keep "parent-symlink" "$T/elsewhere/node" \
    "$BIN" if="$T/in16" of="$T/base/sub/node" bs=512 conv=notrunc status=none
if ! cmp -s "$T/base/sub.real/node" "$T/elsewhere/node.keep" 2>/dev/null; then
    fill "$T/parent-exp" A 64
    if ! cmp -s "$T/base/sub.real/node" "$T/parent-exp"; then
        note_fail "parent-symlink: intended node changed"
    fi
fi

# Middle component is a symlink. The final parent component is a real
# directory, so fstatat(AT_FDCWD, parent, AT_SYMLINK_NOFOLLOW) still sees
# that directory. Only O_NOFOLLOW on the walk's component openat refuses
# this. Following it writes the real node.
mkdir -p "$T/mid-real/sub"
fill "$T/mid-real/sub/node" A 64
ln -s "$T/mid-real" "$T/mid-link"
if [ ! -L "$T/mid-link" ] || [ -L "$T/mid-link/sub" ] || \
    [ ! -d "$T/mid-link/sub" ] || [ ! -f "$T/mid-real/sub/node" ]; then
    note_fail "walk-nofollow setup: need a symlinked middle directory"
else
    expect_keep "walk-nofollow" "$T/mid-real/sub/node" \
        sh -c 'trap "" XFSZ; ulimit -c 0; ulimit -f 256; exec timeout 3 "$@"' sh \
        "$BIN" if="$T/in16" of="$T/mid-link/sub/node" bs=512 \
        conv=notrunc status=none
fi

# p → /proc/self. Refusal must not open the proc file.
mkdir -p "$T/pbase"
ln -s /proc/self "$T/pbase/p"
rm -f "$T/proc-opened"
_pproc_dev=$(stat -c %d "$T/pbase/p/status" 2>/dev/null || printf '%s' 0)
_pproc_ino=$(stat -c %i "$T/pbase/p/status" 2>/dev/null || printf '%s' 0)
if run_of env LD_PRELOAD="$SHIM" PF_OFD_MODE=procopen PF_OFD_PROCMARK="$T/proc-opened" \
    sh -c 'trap "" XFSZ; ulimit -c 0; ulimit -f 256; exec timeout 3 "$@"' sh \
    "$BIN" if="$T/in16" of="$T/pbase/p/status" bs=512 \
    dev="$_pproc_dev" ino="$_pproc_ino" conv=notrunc status=none
then
    note_fail "parent-proc: returned 0"
elif [ -f "$T/proc-opened" ]; then
    note_fail "parent-proc: opened a proc or sys path"
elif ! grep -q 'pf-ofd-dd: write failed' "$T/dd.err"; then
    note_fail "parent-proc: missing write-failed message"
else
    printf '%s\n' "ok parent-proc"
fi

# fstat inode disagrees with lstat. Passing dev= on the old helper is an
# unknown arg and would refuse without a write, so this case does not.
fill "$T/ino-of" A 64
expect_keep "fstat-ino" "$T/ino-of" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=ino PF_OFD_OUT="$T/ino-of" \
    "$BIN" if="$T/in16" of="$T/ino-of" bs=512 conv=notrunc status=none

# A supplied identity that matches still writes. A wrong ino does not.
fill "$T/bind-of" A 32
fill "$T/bind-exp" A 32
printf '01234567' | dd of="$T/bind-exp" bs=1 conv=notrunc status=none
_bind_dev=$(stat -c %d "$T/bind-of")
_bind_ino=$(stat -c %i "$T/bind-of")
expect_ok_file "devino-match" "$T/bind-of" "$T/bind-exp" \
    "$BIN" if="$T/in8" of="$T/bind-of" bs=8 dev="$_bind_dev" ino="$_bind_ino" \
    conv=notrunc status=none
fill "$T/bind-bad" A 64
expect_keep "devino-wrong" "$T/bind-bad" \
    "$BIN" if="$T/in16" of="$T/bind-bad" bs=512 dev="$_bind_dev" ino=1 \
    conv=notrunc status=none
expect_keep "devino-half" "$T/bind-bad" \
    "$BIN" if="$T/in16" of="$T/bind-bad" bs=512 dev="$_bind_dev" \
    conv=notrunc status=none

# Block size is the ioctl size. The happy path is the one the old helper
# refuses, because lstat of a block node is not a regular file.
fill "$T/blk-of" A 64
fill "$T/blk-exp" A 64
printf '01234567' | dd of="$T/blk-exp" bs=1 conv=notrunc status=none
_blk_sz=$(stat -c %s "$T/blk-of")
expect_ok_file "blk-size-write" "$T/blk-of" "$T/blk-exp" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=blk PF_OFD_OUT="$T/blk-of" \
    PF_OFD_BLKSIZE="$_blk_sz" \
    "$BIN" if="$T/in8" of="$T/blk-of" bs=8 rdev=179:0 \
    conv=notrunc status=none
# st_size is large. The ioctl size is smaller than the write. Using st_size
# would change the file. A timeout is the hang backstop.
fill "$T/blk-small" A 4096
expect_keep "blk-size-small" "$T/blk-small" \
    sh -c 'trap "" XFSZ; ulimit -c 0; ulimit -f 256; exec timeout 3 "$@"' sh \
    env LD_PRELOAD="$SHIM" PF_OFD_MODE=blk PF_OFD_OUT="$T/blk-small" \
    PF_OFD_BLKSIZE=8 \
    "$BIN" if="$T/in16" of="$T/blk-small" bs=512 rdev=179:0 \
    conv=notrunc status=none

# procfs magic on a regular file whose path is not under /proc or /sys.
fill "$T/procfs-of" A 64
expect_keep "fstatfs-proc" "$T/procfs-of" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=procfs PF_OFD_OUT="$T/procfs-of" \
    "$BIN" if="$T/in16" of="$T/procfs-of" bs=512 conv=notrunc status=none
fill "$T/sysfs-of" A 64
expect_keep "fstatfs-sys" "$T/sysfs-of" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=sysfs PF_OFD_OUT="$T/sysfs-of" \
    "$BIN" if="$T/in16" of="$T/sysfs-of" bs=512 conv=notrunc status=none

# Not a regular file and not a block device.
mkdir -p "$T/dir-of"
printf 'keep\n' > "$T/dir-of/sentinel"
_dir_dev=$(stat -c %d "$T/dir-of")
_dir_ino=$(stat -c %i "$T/dir-of")
if run_of "$BIN" if="$T/in16" of="$T/dir-of" bs=512 \
    dev="$_dir_dev" ino="$_dir_ino" conv=notrunc status=none; then
    note_fail "dir-of: returned 0"
elif ! cmp -s "$T/dir-of/sentinel" - << 'EOF'
keep
EOF
then
    note_fail "dir-of: sentinel changed"
elif ! grep -q 'pf-ofd-dd: write failed' "$T/dd.err"; then
    note_fail "dir-of: missing write-failed message"
else
    printf '%s\n' "ok dir-of"
fi
mkfifo "$T/fifo-node"
_fifo_dev=$(stat -c %d "$T/fifo-node")
_fifo_ino=$(stat -c %i "$T/fifo-node")
if run_of "$BIN" if="$T/in16" of="$T/fifo-node" bs=512 \
    dev="$_fifo_dev" ino="$_fifo_ino" conv=notrunc status=none; then
    note_fail "fifo-of: returned 0"
elif [ ! -p "$T/fifo-node" ]; then
    note_fail "fifo-of: fifo disappeared"
elif ! grep -q 'pf-ofd-dd: write failed' "$T/dd.err"; then
    note_fail "fifo-of: missing write-failed message"
else
    printf '%s\n' "ok fifo-of"
fi
fill "$T/chr-of" A 64
expect_keep "chr-of" "$T/chr-of" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=chr PF_OFD_OUT="$T/chr-of" \
    "$BIN" if="$T/in16" of="$T/chr-of" bs=512 conv=notrunc status=none
fill "$T/sock-of" A 64
expect_keep "sock-of" "$T/sock-of" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=sock PF_OFD_OUT="$T/sock-of" \
    "$BIN" if="$T/in16" of="$T/sock-of" bs=512 conv=notrunc status=none

# SHOULD-1: both halves of the identity are required. A missing pair used
# to write. ino= alone and a wrong dev= with the right ino= must refuse.
fill "$T/noid-of" A 64
PF_OFD_NOIDENT=1 expect_keep "devino-omitted" "$T/noid-of" \
    "$BIN" if="$T/in16" of="$T/noid-of" bs=512 conv=notrunc status=none
fill "$T/ino-only-of" A 64
_ino_only_ino=$(stat -c %i "$T/ino-only-of")
expect_keep "devino-ino-only" "$T/ino-only-of" \
    "$BIN" if="$T/in16" of="$T/ino-only-of" bs=512 ino="$_ino_only_ino" \
    conv=notrunc status=none
fill "$T/skip-dev-of" A 64
_skip_dev_ino=$(stat -c %i "$T/skip-dev-of")
expect_keep "devino-wrong-dev" "$T/skip-dev-of" \
    "$BIN" if="$T/in16" of="$T/skip-dev-of" bs=512 dev=1 ino="$_skip_dev_ino" \
    conv=notrunc status=none

# SHOULD-1: parent directory exchanged after the last walk openat, with
# no identity. The current path-based open writes the victim.
mkdir -p "$T/swap0/int/dir" "$T/swap0/vic/dir"
fill "$T/swap0/int/dir/node" A 64
fill "$T/swap0/vic/dir/node" V 64
if run_of \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=parentswap \
    PF_OFD_OUT="$T/swap0/int/dir/node" \
    PF_OFD_PARENT="$T/swap0/int/dir" \
    PF_OFD_ELSEWHERE="$T/swap0/vic/dir" \
    "$BIN" if="$T/in16" of="$T/swap0/int/dir/node" bs=512 \
    conv=notrunc status=none
then
    note_fail "parent-swap-noid: returned 0"
elif grep -q BBBBBBBBBBBBBBBB "$T/swap0/int/dir/node" "$T/swap0/vic/dir/node" \
    2>/dev/null
then
    note_fail "parent-swap-noid: input bytes landed outside the intended dir"
elif ! grep -q 'pf-ofd-dd: write failed' "$T/dd.err"; then
    note_fail "parent-swap-noid: missing write-failed message"
else
    printf '%s\n' "ok parent-swap-noid"
fi

# SHOULD-1: parent directory exchanged after the last walk openat. The
# write must not land on the victim, and the helper must refuse.
# expect_keep cannot snapshot the path: RENAME_EXCHANGE moves the inodes.
mkdir -p "$T/swap/int/dir" "$T/swap/vic/dir"
fill "$T/swap/int/dir/node" A 64
fill "$T/swap/vic/dir/node" V 64
cp "$T/swap/int/dir/node" "$T/swap/int.node.exp"
cp "$T/swap/vic/dir/node" "$T/swap/vic.node.exp"
_swap_dev=$(stat -c %d "$T/swap/int/dir/node")
_swap_ino=$(stat -c %i "$T/swap/int/dir/node")
if run_of \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=parentswap \
    PF_OFD_OUT="$T/swap/int/dir/node" \
    PF_OFD_PARENT="$T/swap/int/dir" \
    PF_OFD_ELSEWHERE="$T/swap/vic/dir" \
    "$BIN" if="$T/in16" of="$T/swap/int/dir/node" bs=512 \
    dev="$_swap_dev" ino="$_swap_ino" conv=notrunc status=none
then
    note_fail "parent-swap: returned 0"
elif ! grep -q 'pf-ofd-dd: write failed' "$T/dd.err"; then
    note_fail "parent-swap: missing write-failed message"
elif grep -q BBBBBBBBBBBBBBBB "$T/swap/int/dir/node" "$T/swap/vic/dir/node" \
    2>/dev/null
then
    note_fail "parent-swap: input bytes landed outside the intended dir"
else
    _int_now=$(cat "$T/swap/int/dir/node")
    _vic_now=$(cat "$T/swap/vic/dir/node")
    _int_exp=$(cat "$T/swap/int.node.exp")
    _vic_exp=$(cat "$T/swap/vic.node.exp")
    case "$_int_now$_vic_now" in
        "$_int_exp$_vic_exp"|"$_vic_exp$_int_exp")
            printf '%s\n' "ok parent-swap"
            ;;
        *)
            note_fail "parent-swap: an inode was written"
            ;;
    esac
fi

# SHOULD-2: a block of= needs matching rdev=MAJ:MIN. Missing or wrong
# rdev is a refusal. O_EXCL EBUSY is a refusal.
fill "$T/blk-nordv" A 64
_nordv_sz=$(stat -c %s "$T/blk-nordv")
expect_keep "blk-rdev-missing" "$T/blk-nordv" \
    sh -c 'trap "" XFSZ; ulimit -c 0; ulimit -f 256; exec timeout 3 "$@"' sh \
    env LD_PRELOAD="$SHIM" PF_OFD_MODE=blk PF_OFD_OUT="$T/blk-nordv" \
    PF_OFD_BLKSIZE="$_nordv_sz" \
    "$BIN" if="$T/in16" of="$T/blk-nordv" bs=512 conv=notrunc status=none
fill "$T/blk-badrdv" A 64
_badrdv_sz=$(stat -c %s "$T/blk-badrdv")
_badrdv_dev=$(stat -c %d "$T/blk-badrdv")
_badrdv_ino=$(stat -c %i "$T/blk-badrdv")
expect_keep "blk-rdev-wrong" "$T/blk-badrdv" \
    sh -c 'trap "" XFSZ; ulimit -c 0; ulimit -f 256; exec timeout 3 "$@"' sh \
    env LD_PRELOAD="$SHIM" PF_OFD_MODE=blk PF_OFD_OUT="$T/blk-badrdv" \
    PF_OFD_BLKSIZE="$_badrdv_sz" \
    "$BIN" if="$T/in16" of="$T/blk-badrdv" bs=512 \
    dev="$_badrdv_dev" ino="$_badrdv_ino" rdev=179:1 \
    conv=notrunc status=none
fill "$T/blk-okrdv" A 32
fill "$T/blk-okrdv-exp" A 32
printf '01234567' | dd of="$T/blk-okrdv-exp" bs=1 conv=notrunc status=none
_okrdv_sz=$(stat -c %s "$T/blk-okrdv")
_okrdv_dev=$(stat -c %d "$T/blk-okrdv")
_okrdv_ino=$(stat -c %i "$T/blk-okrdv")
expect_ok_file "blk-rdev-match" "$T/blk-okrdv" "$T/blk-okrdv-exp" \
    sh -c 'trap "" XFSZ; ulimit -c 0; ulimit -f 256; exec timeout 3 "$@"' sh \
    env LD_PRELOAD="$SHIM" PF_OFD_MODE=blk PF_OFD_OUT="$T/blk-okrdv" \
    PF_OFD_BLKSIZE="$_okrdv_sz" \
    "$BIN" if="$T/in8" of="$T/blk-okrdv" bs=8 \
    dev="$_okrdv_dev" ino="$_okrdv_ino" rdev=179:0 \
    conv=notrunc status=none
fill "$T/blk-busy" A 64
_busy_sz=$(stat -c %s "$T/blk-busy")
_busy_dev=$(stat -c %d "$T/blk-busy")
_busy_ino=$(stat -c %i "$T/blk-busy")
expect_keep "blk-oexcl-ebusy" "$T/blk-busy" \
    sh -c 'trap "" XFSZ; ulimit -c 0; ulimit -f 256; exec timeout 3 "$@"' sh \
    env LD_PRELOAD="$SHIM" PF_OFD_MODE=blkbusy PF_OFD_OUT="$T/blk-busy" \
    PF_OFD_BLKSIZE="$_busy_sz" \
    "$BIN" if="$T/in16" of="$T/blk-busy" bs=512 \
    dev="$_busy_dev" ino="$_busy_ino" rdev=179:0 \
    conv=notrunc status=none

# Path-stage reason tokens. Logical refuses must name the check.
expect_keep "lexical-dotdot" "$T/fit" \
    "$BIN" if="$T/in16" of="$T/no-such/../fit" bs=512 conv=notrunc status=none
if ! grep -q 'reason=lexical' "$T/dd.err"; then
    note_fail "lexical-dotdot: missing reason=lexical"
fi

expect_absent "missing-of-reason" "$T/missing-of-reason" \
    "$BIN" if="$T/in16" of="$T/missing-of-reason" bs=512 \
    dev=1 ino=1 conv=notrunc status=none
if ! grep -q 'reason=fstatat' "$T/dd.err"; then
    note_fail "missing-of-reason: missing reason=fstatat"
fi

run_of "$BIN" if="$T/in16" of="$T/base/sub/node" bs=512 \
    "dev=$(stat -c %d "$T/elsewhere/node")" \
    "ino=$(stat -c %i "$T/elsewhere/node")" conv=notrunc status=none || true
if ! grep -q 'reason=walk' "$T/dd.err"; then
    note_fail "parent-symlink: missing reason=walk"
fi

fill "$T/chr-reason" A 64
expect_keep "chr-reason" "$T/chr-reason" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=chr PF_OFD_OUT="$T/chr-reason" \
    "$BIN" if="$T/in16" of="$T/chr-reason" bs=512 conv=notrunc status=none
if ! grep -q 'reason=type' "$T/dd.err"; then
    note_fail "chr-reason: missing reason=type"
elif ! grep -q 'kind=chr' "$T/dd.err"; then
    note_fail "chr-reason: missing kind=chr"
elif ! grep -q 'leaf=chr-reason' "$T/dd.err"; then
    note_fail "chr-reason: missing leaf"
elif ! grep -q 'rdev=0:0' "$T/dd.err"; then
    note_fail "chr-reason: missing rdev"
fi
if run_of "$BIN" if="$T/in16" of="$T/fifo-node" bs=512 \
    "dev=$(stat -c %d "$T/fifo-node")" "ino=$(stat -c %i "$T/fifo-node")" \
    conv=notrunc status=none
then
    note_fail "fifo-reason: returned 0"
elif ! grep -q 'reason=type' "$T/dd.err"; then
    note_fail "fifo-reason: missing reason=type"
elif ! grep -q 'kind=fifo' "$T/dd.err"; then
    note_fail "fifo-reason: missing kind=fifo"
elif ! grep -q 'leaf=fifo-node' "$T/dd.err"; then
    note_fail "fifo-reason: missing leaf"
elif ! grep -q 'rdev=0:0' "$T/dd.err"; then
    note_fail "fifo-reason: missing rdev"
else
    printf '%s\n' "ok fifo-reason"
fi

# Parent path fstatat disagrees with the walked dirfd. The production
# /dev node is a mount root; a path lstat/fstatat of that parent can
# disagree with the O_NOFOLLOW walk. Identity must use the same open
# as the walk, so this write still lands.
fill "$T/cover-of" A 32
fill "$T/cover-exp" A 32
printf '01234567' | dd of="$T/cover-exp" bs=1 conv=notrunc status=none
_cover_parent=$(dirname "$T/cover-of")
expect_ok_file "coverstat-parent" "$T/cover-of" "$T/cover-exp" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=coverstat PF_OFD_OUT="$T/cover-of" \
    PF_OFD_PARENT="$_cover_parent" \
    "$BIN" if="$T/in8" of="$T/cover-of" bs=8 conv=notrunc status=none

# Real /dev parent, char leaf. Never /dev/mmcblk*. Type refuse before open.
if [ -c /dev/null ] && [ ! -L /dev/null ]; then
    _n_dev=$(stat -c %d /dev/null)
    _n_ino=$(stat -c %i /dev/null)
    _n_rdev=$(printf '%d:%d' "0x$(stat -c %t /dev/null)" "0x$(stat -c %T /dev/null)")
    if run_of "$BIN" if="$T/in16" of=/dev/null bs=512 \
        dev="$_n_dev" ino="$_n_ino" conv=notrunc status=none
    then
        note_fail "dev-null: returned 0"
    elif ! grep -q 'reason=type' "$T/dd.err"; then
        note_fail "dev-null: missing reason=type"
    elif ! grep -q 'stage=path' "$T/dd.err"; then
        note_fail "dev-null: missing stage=path"
    elif ! grep -q 'kind=chr' "$T/dd.err"; then
        note_fail "dev-null: missing kind=chr"
    elif ! grep -q 'parent=/dev leaf=null' "$T/dd.err"; then
        note_fail "dev-null: parent or leaf"
    elif ! grep -q "rdev=$_n_rdev" "$T/dd.err"; then
        note_fail "dev-null: rdev"
    else
        printf '%s\n' "ok dev-null"
    fi
else
    note_fail "dev-null: /dev/null is not a char node"
fi

# Mount-root parent, regular file. /dev/shm is tmpfs like the frame /dev
# overmount. Must not open a block device.
if [ -d /dev/shm ] && [ -w /dev/shm ]; then
    shm=$(mktemp -d /dev/shm/pf-ofd.XXXXXX) || fail "shm tmpdir"
    fill "$shm/node" A 32
    fill "$shm/node.exp" A 32
    printf '01234567' | dd of="$shm/node.exp" bs=1 conv=notrunc status=none
    expect_ok_file "shm-mount-parent" "$shm/node" "$shm/node.exp" \
        "$BIN" if="$T/in8" of="$shm/node" bs=8 conv=notrunc status=none
    rm -rf "$shm"
    shm=
else
    printf '%s\n' "skip shm-mount-parent: no writable /dev/shm"
fi

# Parent-swap must name ident so a walk-open fail is not the same token.
mkdir -p "$T/swapid/int/dir" "$T/swapid/vic/dir"
fill "$T/swapid/int/dir/node" A 64
fill "$T/swapid/vic/dir/node" V 64
_swapid_dev=$(stat -c %d "$T/swapid/int/dir/node")
_swapid_ino=$(stat -c %i "$T/swapid/int/dir/node")
if run_of \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=parentswap \
    PF_OFD_OUT="$T/swapid/int/dir/node" \
    PF_OFD_PARENT="$T/swapid/int/dir" \
    PF_OFD_ELSEWHERE="$T/swapid/vic/dir" \
    "$BIN" if="$T/in16" of="$T/swapid/int/dir/node" bs=512 \
    dev="$_swapid_dev" ino="$_swapid_ino" conv=notrunc status=none
then
    note_fail "parent-swap-ident: returned 0"
elif ! grep -q 'reason=ident' "$T/dd.err"; then
    note_fail "parent-swap-ident: missing reason=ident"
else
    printf '%s\n' "ok parent-swap-ident"
fi

# SOFT-1: debugfs magic on a path outside /proc and /sys.
fill "$T/debugfs-of" A 64
_dbg_dev=$(stat -c %d "$T/debugfs-of")
_dbg_ino=$(stat -c %i "$T/debugfs-of")
expect_keep "fstatfs-debugfs" "$T/debugfs-of" \
    LD_PRELOAD="$SHIM" PF_OFD_MODE=debugfs PF_OFD_OUT="$T/debugfs-of" \
    "$BIN" if="$T/in16" of="$T/debugfs-of" bs=512 \
    dev="$_dbg_dev" ino="$_dbg_ino" conv=notrunc status=none

# Parent directly under /. A wrong leaf would fstatat a directory and
# refuse reason=type. These files are not under the deep mktemp tree.
shallow1=$(mktemp /tmp/ofd-shallow.XXXXXX)
shallow2=$(mktemp /tmp/ofd-shallow.XXXXXX)
shallowdir=$(mktemp -d /tmp/ofd-shdir.XXXXXX)
pf_tmp_register "$shallow1"
pf_tmp_register "$shallow2"
pf_tmp_register "$shallowdir"
dd if=/dev/zero of="$shallow1" bs=16 count=1 status=none
dd if=/dev/zero of="$shallow2" bs=16 count=1 status=none
expect_ok_file "shallow-two" "$shallow1" "$T/in16" \
    "$BIN" if="$T/in16" of="$shallow1" bs=16 conv=notrunc status=none
expect_ok_file "shallow-slash" "$shallow2" "$T/in16" \
    "$BIN" if="$T/in16" of="$shallow2/" bs=16 conv=notrunc status=none
dd if=/dev/zero of="$shallow1" bs=16 count=1 status=none
_sh_leaf=$(basename "$shallow1")
expect_ok_file "shallow-ss" "$shallow1" "$T/in16" \
    "$BIN" if="$T/in16" of="//tmp//$_sh_leaf" bs=16 conv=notrunc status=none
_sd_leaf=$(basename "$shallowdir")
if run_of "$BIN" if="$T/in16" of="$shallowdir" bs=16 \
    "dev=$(stat -c %d "$shallowdir")" "ino=$(stat -c %i "$shallowdir")" \
    conv=notrunc status=none
then
    note_fail "shallow-dir: returned 0"
elif ! grep -q 'reason=type' "$T/dd.err"; then
    note_fail "shallow-dir: missing reason=type"
elif ! grep -q 'kind=dir' "$T/dd.err"; then
    note_fail "shallow-dir: missing kind=dir"
elif ! grep -q "parent=/tmp leaf=$_sd_leaf" "$T/dd.err"; then
    note_fail "shallow-dir: parent or leaf"
elif ! grep -q 'rdev=0:0' "$T/dd.err"; then
    note_fail "shallow-dir: missing rdev"
else
    printf '%s\n' "ok shallow-dir"
fi

# One-component and two-component paths against a stand-in for /.
# Layout is /<dir>/<node> inside the stand-in. No real /dev node.
FAKE=$T/fakeroot
mkdir -p "$FAKE/pod"
fill "$FAKE/x" A 16
fill "$FAKE/pod/node" A 16
printf 'sentinel\n' > "$FAKE/pod/sentinel"
_sent=$(cat "$FAKE/pod/sentinel")
expect_ok_file "depth-one" "$FAKE/x" "$T/in16" \
    PF_OFD_TEST_ROOT="$FAKE" \
    "$BIN" if="$T/in16" of=/x bs=16 conv=notrunc status=none
fill "$FAKE/x" A 16
expect_ok_file "depth-one-slash" "$FAKE/x" "$T/in16" \
    PF_OFD_TEST_ROOT="$FAKE" \
    "$BIN" if="$T/in16" of=/x/ bs=16 conv=notrunc status=none
fill "$FAKE/x" A 16
expect_ok_file "depth-one-ss" "$FAKE/x" "$T/in16" \
    PF_OFD_TEST_ROOT="$FAKE" \
    "$BIN" if="$T/in16" of=//x bs=16 conv=notrunc status=none
expect_ok_file "depth-two" "$FAKE/pod/node" "$T/in16" \
    PF_OFD_TEST_ROOT="$FAKE" \
    "$BIN" if="$T/in16" of=/pod/node bs=16 conv=notrunc status=none
fill "$FAKE/pod/node" A 16
expect_ok_file "depth-two-slash" "$FAKE/pod/node" "$T/in16" \
    PF_OFD_TEST_ROOT="$FAKE" \
    "$BIN" if="$T/in16" of=/pod/node/ bs=16 conv=notrunc status=none
fill "$FAKE/pod/node" A 16
expect_ok_file "depth-two-ss" "$FAKE/pod/node" "$T/in16" \
    PF_OFD_TEST_ROOT="$FAKE" \
    "$BIN" if="$T/in16" of=//pod//node bs=16 conv=notrunc status=none
if [ "$(cat "$FAKE/pod/sentinel")" != "$_sent" ]; then
    note_fail "depth-two: sentinel changed"
fi
if run_of PF_OFD_TEST_ROOT="$FAKE" \
    "$BIN" if="$T/in16" of=/pod bs=16 \
    "dev=$(stat -c %d "$FAKE/pod")" "ino=$(stat -c %i "$FAKE/pod")" \
    conv=notrunc status=none
then
    note_fail "depth-pod-dir: returned 0"
elif ! grep -q 'reason=type' "$T/dd.err"; then
    note_fail "depth-pod-dir: missing reason=type"
elif ! grep -q 'kind=dir' "$T/dd.err"; then
    note_fail "depth-pod-dir: missing kind=dir"
elif ! grep -q 'parent=/ leaf=pod' "$T/dd.err"; then
    note_fail "depth-pod-dir: parent or leaf"
elif ! grep -q 'rdev=0:0' "$T/dd.err"; then
    note_fail "depth-pod-dir: missing rdev"
else
    printf '%s\n' "ok depth-pod-dir"
fi

# A symlink of= is not a regular file and not a block node.
printf 'keep-target\n' > "$T/sym-target"
ln -s sym-target "$T/sym-of"
_sym_sum=$(sha256sum "$T/sym-target" | awk '{ print $1 }')
if run_of "$BIN" if="$T/in16" of="$T/sym-of" bs=16 \
    dev=1 ino=1 conv=notrunc status=none
then
    note_fail "symlink-of: returned 0"
elif ! grep -q 'reason=type' "$T/dd.err"; then
    note_fail "symlink-of: missing reason=type"
elif ! grep -q 'kind=lnk' "$T/dd.err"; then
    note_fail "symlink-of: missing kind=lnk"
elif ! grep -q 'leaf=sym-of' "$T/dd.err"; then
    note_fail "symlink-of: missing leaf"
elif [ "$(sha256sum "$T/sym-target" | awk '{ print $1 }')" != "$_sym_sum" ]; then
    note_fail "symlink-of: target changed"
elif [ "$(readlink "$T/sym-of")" != sym-target ]; then
    note_fail "symlink-of: link changed"
else
    printf '%s\n' "ok symlink-of"
fi

# The shell can be told this fifo is a block node. The writer still refuses.
mkfifo "$T/trap-fifo"
if [ -b "$T/trap-fifo" ]; then
    note_fail "dashb: fifo is a real block device"
elif ! env LD_PRELOAD="$SHIM" PF_OFD_MODE=dashb PF_OFD_OUT="$T/trap-fifo" \
    sh -c '[ -b "$1" ]' sh "$T/trap-fifo"
then
    note_fail "dashb: [ -b ] did not pass under the shim"
else
    if run_of "$BIN" if="$T/in16" of="$T/trap-fifo" bs=16 \
        "dev=$(stat -c %d "$T/trap-fifo")" \
        "ino=$(stat -c %i "$T/trap-fifo")" \
        conv=notrunc status=none
    then
        note_fail "dashb-writer: returned 0"
    elif ! grep -q 'reason=type' "$T/dd.err"; then
        note_fail "dashb-writer: missing reason=type"
    elif ! grep -q 'kind=fifo' "$T/dd.err"; then
        note_fail "dashb-writer: missing kind=fifo"
    elif ! grep -q 'leaf=trap-fifo' "$T/dd.err"; then
        note_fail "dashb-writer: missing leaf"
    elif [ ! -p "$T/trap-fifo" ]; then
        note_fail "dashb-writer: fifo disappeared"
    else
        printf '%s\n' "ok dashb-trap"
    fi
fi

if [ "$bad" -ne 0 ]; then
    fail "one or more guards failed"
fi
echo "test_ofd_guards ok"
