#!/bin/sh
# Direct refusals for the eMMC user-path gate and the boot0 step.
# Each case must fail when that one check is removed. No block device is opened.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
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
    pf_log "FAIL $1 $2"
    exit 1
}

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-path-gate.XXXXXX")
SHM=/dev/shm/pf-emmc-r4-$$
cleanup() {
    rm -f "$SHM"
    rm -rf "$T"
}
trap cleanup EXIT

bad=0
PF_LOG=$T/gate.log
PF_SCREEN=$T/screen.txt
PF_P1=$T/p1
export PF_LOG PF_SCREEN PF_P1
: > "$PF_LOG"
: > "$PF_SCREEN"
mkdir -p "$PF_P1/install" "$PF_P1/firstboot"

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
expect_refuse "U1 unset" "not a test file"
export PF_INSTALLER_TEST=0
expect_refuse "U1 zero" "not a test file"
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

# U9. Boot0 step with test mode off must not run the sim and must not write.
printf 'boot0-bytes\n' > "$PF_P1/install/boot0.bin"
printf 'ORIG\n' > "$T/boot0-node"
export PF_BOOT0_NODE=$T/boot0-node
export PF_EMMC_BOOT0=uboot
export PF_BROM_SD_FIRST=1
export PF_EMMC_BOOT0_SIM=$T/boot0-mark.sh
export PF_EMMC_BOOT0_SIM_MARK=$T/boot0-mark.ran
cat > "$T/boot0-mark.sh" << 'EOF'
#!/bin/sh
printf 'ran\n' > "$PF_EMMC_BOOT0_SIM_MARK"
printf 'WROTE\n' > "$PF_BOOT0_NODE"
exit 0
EOF
chmod 755 "$T/boot0-mark.sh"
rm -f "$PF_EMMC_BOOT0_SIM_MARK"
: > "$PF_LOG"
_u9_bad=$bad
_u9_rc=0
(
    unset PF_INSTALLER_TEST || true
    pf_emmc_step_boot0
) || _u9_rc=$?
if [ "$_u9_rc" -eq 0 ]; then
    note_fail "U9: boot0 step returned 0 without test mode"
fi
if [ -f "$PF_EMMC_BOOT0_SIM_MARK" ]; then
    note_fail "U9: boot0 sim ran"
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

# S1. After a good gate, a symlink swapped in at dd time must not be followed.
printf 'NODE\n' > "$T/race-node"
printf 'SAFE\n' > "$T/race-victim"
printf 'PAYLOAD\n' > "$T/race-payload"
export PF_EMMC_NODE=$T/race-node
export PF_EMMC_DEV=$T/race-node
: > "$PF_LOG"
if ! _got=$(pf_emmc_user_path); then
    note_fail "S1 setup: gate refused the regular file"
elif [ "$_got" != "$T/race-node" ]; then
    note_fail "S1 setup: path $_got"
else
    _real_dd=$(command -v dd)
    mkdir -p "$T/bin"
    cat > "$T/bin/dd" << 'EOF'
#!/bin/sh
# Swap the accepted regular file for a symlink, then run the real dd.
# oflag=nofollow must fail the open. A stored path must not be followed.
set -eu
dest=
prev=
for a in "$@"; do
    case "$a" in
        of=*) dest=${a#of=} ;;
    esac
    if [ "$prev" = of ]; then
        dest=$a
    fi
    prev=$a
done
if [ -n "${PF_RACE_NODE:-}" ] && [ "$dest" = "$PF_RACE_NODE" ] \
    && [ -f "$dest" ] && [ ! -L "$dest" ]; then
    mv "$dest" "$dest.was"
    ln -s "$PF_RACE_VICTIM" "$dest"
fi
exec "$PF_REAL_DD" "$@"
EOF
    chmod 755 "$T/bin/dd"
    PF_REAL_DD=$_real_dd
    PF_RACE_NODE=$T/race-node
    PF_RACE_VICTIM=$T/race-victim
    export PF_REAL_DD PF_RACE_NODE PF_RACE_VICTIM
    PATH="$T/bin:$PATH"
    export PATH
    : > "$PF_LOG"
    if pf_emmc_dd_user if="$T/race-payload" bs=1; then
        note_fail "S1: pf_emmc_dd_user returned 0 after the swap"
    fi
    if ! cmp -s "$T/race-victim" - << 'EOF'
SAFE
EOF
    then
        note_fail "S1: write followed the swapped symlink"
    else
        printf '%s\n' "ok S1"
    fi
fi

if [ "$bad" -ne 0 ]; then
    printf '%s\n' "test_emmc_path_gate failed" >&2
    exit 1
fi
printf '%s\n' "test_emmc_path_gate ok"
