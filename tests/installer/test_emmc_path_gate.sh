#!/bin/sh
# Direct refusals for the eMMC user-path gate and the boot0 step.
# Each case must fail when that one check is removed. No block device is opened.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
pf_firstboot_dir() {
    printf '%s\n' "${PF_P1:?}/firstboot"
}
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"

# pf_die sleeps forever outside test mode. The boot0 case needs a nonzero exit.
pf_die() {
    pf_log "FAIL $1 $2 $3"
    exit 1
}

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-path-gate.XXXXXX")
pf_tmp_register "$T"
SHM=/dev/shm/pf-emmc-r4-$$
cleanup() {
    rm -f "$SHM"
    rm -rf "$T"
    pf_tmp_shutdown
}
trap cleanup EXIT

bad=0
PF_LOG=$T/gate.log
PF_SCREEN=$T/screen.txt
PF_P1=$T/p1
PF_P4=$T/p4
export PF_LOG PF_SCREEN PF_P1 PF_P4
: > "$PF_LOG"
: > "$PF_SCREEN"
mkdir -p "$PF_P1/install" "$PF_P1/firstboot" "$PF_P4"
printf 'PF_EMMC_BOOT0=uboot\n' > "$PF_P1/BUILDINFO"

note_fail() {
    printf '%s\n' "FAIL $*" >&2
    if [ -f "$PF_LOG" ]; then
        cat "$PF_LOG" >&2
    fi
    bad=1
}

expect_refuse() {
    _er_name=$1
    _er_msg=$2
    : > "$PF_LOG"
    if pf_emmc_user_path >/dev/null 2>"$T/path.err"; then
        note_fail "$_er_name: accepted ${PF_EMMC_NODE:-}"
        return 0
    fi
    if ! grep -q "$_er_msg" "$PF_LOG"; then
        note_fail "$_er_name: log missing: $_er_msg"
        return 0
    fi
    printf '%s\n' "ok $_er_name"
}

# U1. Test mode is off. The node is an otherwise valid regular file.
printf 'plain\n' > "$T/plain"
export PF_EMMC_NODE=$T/plain
export PF_EMMC_DEV=$T/plain
unset PF_INSTALLER_TEST || true
unset PF_TEST_BLOCK_NODES || true
expect_refuse "U1 unset" "not armed"
export PF_INSTALLER_TEST=0
expect_refuse "U1 zero" "not armed"
export PF_INSTALLER_TEST=1

# U2. The name contains mmcblk and the file is not under /dev.
printf 'blk\n' > "$T/mmcblk2.img"
printf 'bar\n' > "$T/foo-mmcblk-bar"
export PF_EMMC_DEV=$T/mmcblk2.img
export PF_EMMC_NODE=$T/mmcblk2.img
expect_refuse "U2 mmcblk2.img" "device path"
export PF_EMMC_DEV=$T/foo-mmcblk-bar
export PF_EMMC_NODE=$T/foo-mmcblk-bar
expect_refuse "U2 foo-mmcblk-bar" "device path"

# U3. A regular file under /dev/shm. The name does not contain mmcblk.
printf 'shm\n' > "$SHM"
export PF_EMMC_NODE=$SHM
export PF_EMMC_DEV=$SHM
if [ -L "$SHM" ] || [ ! -f "$SHM" ]; then
    note_fail "U3 setup: $SHM is not a regular file"
else
    expect_refuse "U3 /dev/shm" "device path"
fi
rm -f "$SHM"

# U4. Block-listed regular file.
printf 'listed\n' > "$T/listed"
export PF_EMMC_NODE=$T/listed
export PF_EMMC_DEV=$T/listed
export PF_TEST_BLOCK_NODES=$T/listed
expect_refuse "U4 block list" "block device"
unset PF_TEST_BLOCK_NODES

# U5. Symlink to a regular file. [ -f ] is true through the link.
printf 'target\n' > "$T/target"
ln -s "$T/target" "$T/link"
if [ ! -f "$T/link" ] || [ ! -L "$T/link" ]; then
    note_fail "U5 setup: link is not a symlink to a regular file"
else
    export PF_EMMC_NODE=$T/link
    export PF_EMMC_DEV=$T/link
    expect_refuse "U5 symlink" "not a regular file"
fi

# U6. Directory, missing path, and a fifo. None of them is a symlink.
mkdir -p "$T/dir"
export PF_EMMC_NODE=$T/dir
export PF_EMMC_DEV=$T/dir
expect_refuse "U6 directory" "not a regular file"
export PF_EMMC_NODE=$T/missing-no-such
export PF_EMMC_DEV=$T/missing-no-such
expect_refuse "U6 missing" "not a regular file"
mkfifo "$T/fifo"
export PF_EMMC_NODE=$T/fifo
export PF_EMMC_DEV=$T/fifo
if [ -L "$T/fifo" ]; then
    note_fail "U6 setup: fifo is a symlink"
else
    expect_refuse "U6 fifo" "not a regular file"
fi

# U7. Node and PF_EMMC_DEV are different regular files.
printf 'A\n' > "$T/fileA"
printf 'B\n' > "$T/fileB"
export PF_EMMC_NODE=$T/fileA
export PF_EMMC_DEV=$T/fileB
expect_refuse "U7 mismatch" "node mismatch"

# A matching regular file is still accepted. This is the control.
export PF_EMMC_NODE=$T/plain
export PF_EMMC_DEV=$T/plain
: > "$PF_LOG"
if ! _got=$(pf_emmc_user_path); then
    note_fail "control: regular file refused"
elif [ "$_got" != "$T/plain" ]; then
    note_fail "control: path $_got"
else
    printf '%s\n' "ok control"
fi

# U8. dd_user must refuse and must not write the of= target.
printf 'PAYLOAD\n' > "$T/payload"
dd_unchanged() {
    _du_name=$1
    _du_node=$2
    _before=$(sha256sum "$_du_node" | awk '{ print $1 }')
    export PF_EMMC_NODE=$_du_node
    export PF_EMMC_DEV=$_du_node
    : > "$PF_LOG"
    if pf_emmc_dd_user if="$T/payload" bs=1; then
        note_fail "$_du_name: pf_emmc_dd_user returned 0"
    fi
    _after=$(sha256sum "$_du_node" | awk '{ print $1 }')
    if [ "$_before" != "$_after" ]; then
        note_fail "$_du_name: of= target was written"
        return 0
    fi
    if [ ! -f "$_du_node" ]; then
        note_fail "$_du_name: of= target disappeared"
        return 0
    fi
    printf '%s\n' "ok $_du_name"
}

export PF_INSTALLER_TEST=1
printf 'ORIGINAL\n' > "$T/mmcblk-target"
dd_unchanged "U8 mmcblk" "$T/mmcblk-target"
printf 'ORIGINAL\n' > "$T/plain-dd"
export PF_INSTALLER_TEST=0
dd_unchanged "U8 not-test" "$T/plain-dd"
export PF_INSTALLER_TEST=1
printf 'shm-orig\n' > "$SHM"
dd_unchanged "U8 /dev/shm" "$SHM"
rm -f "$SHM"

# U9. Boot0 step with test mode off must stop at the pin re-verify.
# It must not run the sim and must not write. A later E-23 from the
# unverified SD env is a different guard. Reaching it means the pin
# re-verify was skipped. The one-shot request must not run.
printf 'boot0-bytes\n' > "$PF_P1/install/boot0.bin"
printf 'ORIG\n' > "$T/boot0-node"
export PF_BOOT0_NODE=$T/boot0-node
export PF_EMMC_BOOT0=uboot
export PF_BROM_SD_FIRST=1
export PF_EMMC_BOOT0_SIM=$T/boot0-mark.sh
export PF_EMMC_BOOT0_SIM_MARK=$T/boot0-mark.ran
mkdir -p "$T/bin"
cat > "$T/bin/reboot" << 'EOF'
#!/bin/sh
printf 'U9 reboot invoked\n' > "${PF_U9_REBOOT_MARK:-${TMPDIR:-/tmp}/u9-reboot}"
exit 99
EOF
chmod 755 "$T/bin/reboot"
cat > "$T/boot0-mark.sh" << 'EOF'
#!/bin/sh
printf 'ran\n' > "$PF_EMMC_BOOT0_SIM_MARK"
printf 'WROTE\n' > "$PF_BOOT0_NODE"
exit 0
EOF
chmod 755 "$T/boot0-mark.sh"
rm -f "$PF_EMMC_BOOT0_SIM_MARK" "$PF_P4/uboot.env"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"
# Production ignores PF_BROM_SD_FIRST. A marker alone is not proof.
# Runtime cmdline, sysfs, and the p1 mount pass the proof so the pin
# re-verify is the guard that must stop the step.
if ! pf_boot_proof_none "$T/proof"; then
    note_fail "U9 setup: proof none"
fi
printf 'sd-before-emmc\n' > "$PF_P1/firstboot/brom-sd-first"
: > "$PF_LOG"
_u9_bad=$bad
_u9_rc=0
PF_U9_REBOOT_MARK=$T/u9-reboot
export PF_U9_REBOOT_MARK
(
    unset PF_INSTALLER_TEST || true
    unset PF_BROM_SD_FIRST || true
    PATH="$T/bin:$PATH"
    pf_emmc_step_boot0
) || _u9_rc=$?
if [ "$_u9_rc" -eq 0 ]; then
    note_fail "U9 marker: boot0 step returned 0"
fi
if [ -f "$PF_EMMC_BOOT0_SIM_MARK" ]; then
    note_fail "U9 marker: boot0 sim ran"
fi
if [ -f "$T/u9-reboot" ]; then
    note_fail "U9 marker: reboot was invoked"
fi
if [ -f "$PF_P4/uboot.env" ]; then
    note_fail "U9 marker: SD env request was written"
fi
if ! cmp -s "$T/boot0-node" - << 'EOF'
ORIG
EOF
then
    note_fail "U9 marker: boot0 node was written"
fi
if ! grep -q 'boot0 proof' "$PF_LOG"; then
    note_fail "U9 marker: log missing boot0 proof"
fi
rm -f "$PF_P1/firstboot/brom-sd-first"
if ! pf_boot_proof_plant "$T/proof"; then
    note_fail "U9 setup: proof plant"
fi
rm -f "$PF_EMMC_BOOT0_SIM_MARK" "$PF_P4/uboot.env" "$T/u9-reboot"
: > "$PF_LOG"
_u9_rc=0
(
    unset PF_INSTALLER_TEST || true
    unset PF_BROM_SD_FIRST || true
    PATH="$T/bin:$PATH"
    pf_emmc_step_boot0
) || _u9_rc=$?
if [ "$_u9_rc" -eq 0 ]; then
    note_fail "U9: boot0 step returned 0 without test mode"
fi
if [ -f "$PF_EMMC_BOOT0_SIM_MARK" ]; then
    note_fail "U9: boot0 sim ran"
fi
if [ -f "$T/u9-reboot" ]; then
    note_fail "U9: reboot was invoked"
fi
if [ -f "$PF_P4/uboot.env" ]; then
    note_fail "U9: SD env request was written"
fi
if ! cmp -s "$T/boot0-node" - << 'EOF'
ORIG
EOF
then
    note_fail "U9: boot0 node was written"
fi
if ! grep -q 'FAIL E-23' "$PF_LOG"; then
    note_fail "U9: log missing FAIL E-23"
fi
if grep -q 'sd env unverified' "$PF_LOG"; then
    note_fail "U9: pin re-verify did not stop the step"
fi
if grep -q 'boot0 proof' "$PF_LOG"; then
    note_fail "U9: stopped at the proof, not the pin re-verify"
fi
if [ "$bad" -eq "$_u9_bad" ]; then
    printf '%s\n' "ok U9"
fi
export PF_INSTALLER_TEST=1

# S4. Real regular files under /proc and /sys. Do not write them.
for _s4 in /proc/uptime /sys/kernel/uevent_seqnum; do
    if [ ! -f "$_s4" ] || [ -L "$_s4" ] || [ -b "$_s4" ]; then
        note_fail "S4 setup: $_s4 is not a plain regular file"
        continue
    fi
    case "$_s4" in
        *mmcblk*)
            note_fail "S4 setup: $_s4 contains mmcblk"
            continue
            ;;
    esac
    export PF_EMMC_NODE=$_s4
    export PF_EMMC_DEV=$_s4
    expect_refuse "S4 $_s4" "device path"
done

# Swap the accepted regular file for a symlink on the write open.
# open/openat in the writer (dd or pf-ofd-dd) sees the link. O_NOFOLLOW
# must fail the open. A following open changes the symlink target.
cat > "$T/race-open.c" << 'EOF'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int swapped;

static int should_swap(const char *path, int flags) {
    const char *race = getenv("PF_RACE_NODE");
    const char *base;
    if (!race || !path || swapped)
        return 0;
    if ((flags & O_ACCMODE) != O_RDWR || (flags & O_DIRECTORY))
        return 0;
    if (strcmp(path, race) == 0)
        return 1;
    base = strrchr(race, '/');
    base = base ? base + 1 : race;
    return strcmp(path, base) == 0;
}

static void do_swap(void) {
    const char *race = getenv("PF_RACE_NODE");
    const char *victim = getenv("PF_RACE_VICTIM");
    char was[4096];
    if (!race || !victim)
        return;
    if (snprintf(was, sizeof was, "%s.was", race) >= (int)sizeof was)
        return;
    if (rename(race, was) != 0)
        return;
    if (symlink(victim, race) != 0)
        return;
    swapped = 1;
}

static int real_open_fd(int dirfd, const char *path, int flags, mode_t mode) {
    static int (*real_openat)(int, const char *, int, ...) = NULL;
    if (!real_openat)
        real_openat = dlsym(RTLD_NEXT, "openat");
    if (should_swap(path, flags))
        do_swap();
    if (flags & O_CREAT)
        return real_openat(dirfd, path, flags, mode);
    return real_openat(dirfd, path, flags);
}

int open(const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    return real_open_fd(AT_FDCWD, path, flags, mode);
}

int open64(const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    return real_open_fd(AT_FDCWD, path, flags, mode);
}

int openat(int fd, const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    return real_open_fd(fd, path, flags, mode);
}

int openat64(int fd, const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    return real_open_fd(fd, path, flags, mode);
}

int __openat64_2(int fd, const char *path, int flags) {
    return real_open_fd(fd, path, flags, 0);
}
EOF
gcc -shared -fPIC -o "$T/race-open.so" "$T/race-open.c" -ldl

# Compile into this test's temp dir. A shared out/host binary is rebuilt
# from whichever tree last had a newer .c, which lets one mutant poison
# the next. The helper is optional until the source exists.
if [ -f "$ROOT/image/installer/pf-ofd-dd.c" ]; then
    gcc -O2 -o "$T/pf-ofd-dd" "$ROOT/image/installer/pf-ofd-dd.c"
    PF_OFD_DD=$T/pf-ofd-dd
    export PF_OFD_DD
fi

# $1 label. The gate must accept the regular file. The write open swaps it.
run_swap_write() {
    _sw_label=$1
    rm -f "$T/race-node" "$T/race-node.was"
    printf 'NODE\n' > "$T/race-node"
    printf 'SAFE\n' > "$T/race-victim"
    printf 'PAYLOAD\n' > "$T/race-payload"
    # The payload must fit in both files. A followed write then changes
    # the victim, so a refusal is the nofollow open rather than a short of=.
    _sw_need=$(stat -c %s "$T/race-payload")
    _sw_node=$(stat -c %s "$T/race-node")
    if [ "$_sw_node" -lt "$_sw_need" ]; then
        dd if=/dev/zero bs=1 count=$((_sw_need - _sw_node)) status=none >> "$T/race-node"
    fi
    _sw_vic=$(stat -c %s "$T/race-victim")
    if [ "$_sw_vic" -lt "$_sw_need" ]; then
        dd if=/dev/zero bs=1 count=$((_sw_need - _sw_vic)) status=none >> "$T/race-victim"
    fi
    cp "$T/race-victim" "$T/race-victim.exp"
    export PF_EMMC_NODE=$T/race-node
    export PF_EMMC_DEV=$T/race-node
    export PF_RACE_NODE=$T/race-node
    export PF_RACE_VICTIM=$T/race-victim
    : > "$PF_LOG"
    if ! _got=$(pf_emmc_user_path); then
        note_fail "$_sw_label setup: gate refused the regular file"
        return 0
    fi
    if [ "$_got" != "$T/race-node" ]; then
        note_fail "$_sw_label setup: path $_got"
        return 0
    fi
    : > "$PF_LOG"
    LD_PRELOAD=$T/race-open.so \
        pf_emmc_dd_user if="$T/race-payload" bs=1 && _sw_rc=0 || _sw_rc=$?
    if [ "$_sw_rc" -eq 0 ]; then
        note_fail "$_sw_label: pf_emmc_dd_user returned 0 after the swap"
    fi
    if ! cmp -s "$T/race-victim" "$T/race-victim.exp"; then
        note_fail "$_sw_label: write followed the swapped symlink"
    else
        printf '%s\n' "ok $_sw_label"
    fi
}

# S1. Probe left on. oflag=nofollow, or the nofollow fd, must refuse.
unset PF_DD_NOFOLLOW || true
run_swap_write "S1"

# S1 nofollow-off. BusyBox rejects oflag=nofollow and the old fallback
# follows the swap. The write must still fail closed.
PF_DD_NOFOLLOW=0
export PF_DD_NOFOLLOW
run_swap_write "S1 nofollow-off"
unset PF_DD_NOFOLLOW || true

# Parent symlink. The gate itself must refuse. A later helper refusal is
# not this check: deleting only the shell walk would still fail the write.
mkdir -p "$T/id-base/sub" "$T/id-else"
printf 'INTENDED\n' > "$T/id-base/sub/node"
printf 'VICTIM\n' > "$T/id-else/node"
mv "$T/id-base/sub" "$T/id-base/sub.real"
ln -s "$T/id-else" "$T/id-base/sub"
export PF_EMMC_NODE=$T/id-base/sub/node
export PF_EMMC_DEV=$T/id-base/sub/node
: > "$PF_LOG"
if pf_emmc_user_path >/dev/null 2>"$T/path.err"; then
    note_fail "parent-symlink: gate accepted the path"
else
    if ! grep -q 'path identity' "$PF_LOG"; then
        note_fail "parent-symlink: log missing path identity"
    else
        printf '%s\n' "ok parent-symlink"
    fi
fi
if ! cmp -s "$T/id-base/sub.real/node" - << 'EOF'
INTENDED
EOF
then
    note_fail "parent-symlink: intended node changed"
fi
if ! cmp -s "$T/id-else/node" - << 'EOF'
VICTIM
EOF
then
    note_fail "parent-symlink: victim changed"
fi

# p → /proc/self. The gate must refuse before any write.
mkdir -p "$T/id-proc"
ln -s /proc/self "$T/id-proc/p"
export PF_EMMC_NODE=$T/id-proc/p/status
export PF_EMMC_DEV=$T/id-proc/p/status
expect_refuse "parent-proc" "path identity"

# Control still accepts a regular file in a real directory.
export PF_EMMC_NODE=$T/plain
export PF_EMMC_DEV=$T/plain
: > "$PF_LOG"
if ! _got=$(pf_emmc_user_path); then
    note_fail "parent-control: regular file refused"
elif [ "$_got" != "$T/plain" ]; then
    note_fail "parent-control: path $_got"
else
    printf '%s\n' "ok parent-control"
fi

# The shell stat runs, then the helper is swapped for a wrapper that
# replaces the inode and execs the real helper. Without dev= and ino=
# the new inode is written. With them the write is refused.
if [ -x "$T/pf-ofd-dd" ]; then
    cat > "$T/swap-ofd" << EOF
#!/bin/sh
set -eu
path=
_has_dev=0
_has_ino=0
for a in "\$@"; do
    case \$a in
        of=*) path=\${a#of=} ;;
        dev=*) _has_dev=1 ;;
        ino=*) _has_ino=1 ;;
    esac
done
if [ "\$_has_dev" != 1 ] || [ "\$_has_ino" != 1 ]; then
    printf 'missing\\n' > "$T/ident.missing"
fi
if [ -n "\$path" ] && [ -f "\$path" ] && [ ! -L "\$path" ]; then
    n=0
    if [ -f "$T/swap.count" ]; then
        n=\$(cat "$T/swap.count")
    fi
    n=\$((n + 1))
    printf '%s\\n' "\$n" > "$T/swap.count"
    sz=\$(stat -c %s "\$path")
    mv "\$path" "\$path.was.\$n"
    dd if=/dev/zero bs=1 count="\$sz" status=none | tr '\\000' 'Z' > "\$path"
fi
exec "$T/pf-ofd-dd" "\$@"
EOF
    chmod 755 "$T/swap-ofd"
    printf 'ORIGINAL-NODE\n' > "$T/bind-node"
    printf 'PAYLOAD\n' > "$T/bind-payload"
    _need=$(stat -c %s "$T/bind-payload")
    _have=$(stat -c %s "$T/bind-node")
    if [ "$_have" -lt "$_need" ]; then
        dd if=/dev/zero bs=1 count=$((_need - _have)) status=none >> "$T/bind-node"
    fi
    cp "$T/bind-node" "$T/bind-node.exp"
    export PF_EMMC_NODE=$T/bind-node
    export PF_EMMC_DEV=$T/bind-node
    export PF_OFD_DD=$T/swap-ofd
    rm -f "$T/swap.count" "$T/ident.missing"
    : > "$PF_LOG"
    if pf_emmc_dd_user if="$T/bind-payload" bs=1; then
        note_fail "devino-swap: pf_emmc_dd_user returned 0"
    elif [ -f "$T/ident.missing" ]; then
        note_fail "devino-swap: helper invoked without identity"
    elif [ ! -f "$T/bind-node.was.1" ]; then
        note_fail "devino-swap: original inode was not preserved"
    elif ! cmp -s "$T/bind-node.was.1" "$T/bind-node.exp"; then
        note_fail "devino-swap: original inode changed"
    else
        _landed=$(dd if="$T/bind-node" bs=1 count="$_need" status=none 2>/dev/null || true)
        _pay=$(dd if="$T/bind-payload" bs=1 count="$_need" status=none)
        if [ "$_landed" = "$_pay" ]; then
            note_fail "devino-swap: payload landed on the new inode"
        else
            printf '%s\n' "ok devino-swap"
        fi
    fi
    export PF_OFD_DD=$T/pf-ofd-dd
fi

# The gate's dev/ino must be what dd_once passes. Swap the node on the
# first emmc ioerr, which runs after the gate and before dd_once, and
# return 1 so that call still uses the first identity. A later emmc
# ioerr returns 0: the retry would re-run the gate on the new file and
# write it, which is not this interval.
if [ ! -x "${PF_OFD_DD:-}" ] || [ "$PF_OFD_DD" != "$T/pf-ofd-dd" ]; then
    note_fail "restat-dd-once: pf-ofd-dd missing from the temp dir"
else
    printf 'PAYLOAD\n' > "$T/restat-payload"
    printf 'ORIGINAL-NODE\n' > "$T/restat-node"
    printf 'SWAPPED-NODE\n' > "$T/restat-swapexp"
    _need=$(stat -c %s "$T/restat-payload")
    _have=$(stat -c %s "$T/restat-node")
    if [ "$_have" -lt "$_need" ]; then
        dd if=/dev/zero bs=1 count=$((_need - _have)) status=none >> "$T/restat-node"
    fi
    _have=$(stat -c %s "$T/restat-swapexp")
    if [ "$_have" -lt "$_need" ]; then
        dd if=/dev/zero bs=1 count=$((_need - _have)) status=none >> "$T/restat-swapexp"
    fi
    cp "$T/restat-node" "$T/restat-node.exp"
    _orig_dev=$(stat -c %d "$T/restat-node")
    _orig_ino=$(stat -c %i "$T/restat-node")
    export PF_INSTALLER_TEST=1
    export PF_EMMC_NODE=$T/restat-node
    export PF_EMMC_DEV=$T/restat-node
    export PF_OFD_DD=$T/pf-ofd-dd
    unset PF_FAULT || true
    printf '0\n' > "$T/restat.faults"
    pf_fault() {
        _fs=$1
        _fk=$2
        if [ "$_fs" = emmc ] && [ "$_fk" = ioerr ]; then
            _rf_n=$(cat "$T/restat.faults")
            _rf_n=$((_rf_n + 1))
            printf '%s\n' "$_rf_n" > "$T/restat.faults"
            if [ "$_rf_n" -eq 1 ]; then
                mv "$T/restat-node" "$T/restat-node.orig"
                cp "$T/restat-swapexp" "$T/restat-node"
                return 1
            fi
            return 0
        fi
        case "${PF_FAULT:-}" in
            "$_fs:$_fk") return 0 ;;
            *) return 1 ;;
        esac
    }
    : > "$PF_LOG"
    # timeout(1) cannot exec a shell function. ulimit -f is the write
    # backstop, same idea as the ofd cases that can be made to write.
    (
        trap '' XFSZ
        ulimit -c 0
        ulimit -f 256
        pf_emmc_dd_user if="$T/restat-payload" bs=1
    ) && _rs_rc=0 || _rs_rc=$?
    pf_fault() {
        _fs=$1
        _fk=$2
        case "${PF_FAULT:-}" in
            "$_fs:$_fk") return 0 ;;
            *) return 1 ;;
        esac
    }
    _rf_seen=$(cat "$T/restat.faults")
    if [ "$_rs_rc" -eq 0 ]; then
        note_fail "restat-dd-once: pf_emmc_dd_user returned 0"
    elif [ "$_rf_seen" != 2 ]; then
        note_fail "restat-dd-once: expected 2 emmc ioerr faults, got $_rf_seen"
    elif [ ! -f "$T/restat-node.orig" ]; then
        note_fail "restat-dd-once: original inode was not preserved"
    elif [ "$(stat -c %d "$T/restat-node.orig")" != "$_orig_dev" ] || \
        [ "$(stat -c %i "$T/restat-node.orig")" != "$_orig_ino" ]; then
        note_fail "restat-dd-once: original inode identity changed"
    elif ! cmp -s "$T/restat-node.orig" "$T/restat-node.exp"; then
        note_fail "restat-dd-once: original inode changed"
    elif [ ! -f "$T/restat-node" ] || [ -L "$T/restat-node" ]; then
        note_fail "restat-dd-once: swapped-in node is not a regular file"
    elif [ "$(stat -c %i "$T/restat-node")" = "$_orig_ino" ]; then
        note_fail "restat-dd-once: swap did not replace the inode"
    elif ! cmp -s "$T/restat-node" "$T/restat-swapexp"; then
        note_fail "restat-dd-once: swapped-in node changed"
    else
        printf '%s\n' "ok restat-dd-once"
    fi
fi

# SHOULD-2: rdev is derived from the identified user-area node only.
rdev_refuse() {
    _rr_name=$1
    _rr_node=$2
    if ! type pf_emmc_user_rdev >/dev/null 2>&1; then
        note_fail "$_rr_name: pf_emmc_user_rdev missing"
        return 0
    fi
    if pf_emmc_user_rdev "$_rr_node" >/dev/null 2>"$T/rdev.err"; then
        note_fail "$_rr_name: accepted $_rr_node"
        return 0
    fi
    printf '%s\n' "ok $_rr_name"
}
rdev_refuse "rdev-boot0" "/tmp/mmcblk2boot0"
rdev_refuse "rdev-boot1" "/tmp/mmcblk2boot1"
rdev_refuse "rdev-boot" "/tmp/mmcblk2boot"
rdev_refuse "rdev-rpmb" "/tmp/mmcblk2rpmb"
rdev_refuse "rdev-not-mmc" "$T/plain"
printf 'x\n' > "$T/mmcblk2"
rdev_refuse "rdev-regular-mmcblk" "$T/mmcblk2"

if [ "$bad" -ne 0 ]; then
    printf '%s\n' "test_emmc_path_gate failed" >&2
    exit 1
fi
printf '%s\n' "test_emmc_path_gate ok"
