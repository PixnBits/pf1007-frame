#!/bin/sh
# Production identify (PF_INSTALLER_TEST=0) must fail closed when p1 or p2
# cannot be mounted. No real mount, node, or serial access: a private root
# and a fake mount on PATH. tools/check_installer_mutations.sh reverts the
# required-mount anchor to "|| true" plus path publish. That must fail here.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "$1" >&2
    if [ -n "${CASE_LOG:-}" ] && [ -f "$CASE_LOG" ]; then
        cat "$CASE_LOG" >&2
    fi
    exit 1
}

if ! command -v bwrap >/dev/null 2>&1; then
    fail "bwrap is required for the production mount test"
fi

# Persistence: an unmounted directory is not card state.
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/trace.sh"
P=$(mktemp -d)
pf_tmp_register "$P"
trap 'rm -rf "$P"' EXIT
export PF_INSTALLER_TEST=0
export PF_PROC=$P/proc
mkdir -p "$PF_PROC" "$P/ram/p4" "$P/ram/p2/log"
: > "$PF_PROC/mounts"
export PF_P4=$P/ram/p4
export PF_P2=$P/ram/p2
export PF_LOG=$P/ram/p2/log/firstboot.log
export PF_TRACE_SPOOL=$P/spool
printf 'spool-line\n' > "$PF_TRACE_SPOOL"
if pf_trace_persist; then
    fail "unmounted RAM directory was accepted as p4"
fi
if [ -e "$PF_P4/pf-boot.log" ] || [ -e "$PF_LOG" ]; then
    fail "persist wrote card files on an unmounted directory"
fi
printf 'fake %s fake rw 0 0\n' "$PF_P4" > "$PF_PROC/mounts"
printf 'fake %s fake rw 0 0\n' "$PF_P2" >> "$PF_PROC/mounts"
pf_trace_persist || fail "listed mountpoints were refused"
grep -q 'spool-line' "$PF_P4/pf-boot.log" || fail "p4 copy missing"
grep -q 'spool-line' "$PF_LOG" || fail "p2 copy missing"
# File-only test seam stays.
export PF_INSTALLER_TEST=1
rm -f "$PF_P4/pf-boot.log" "$PF_LOG"
: > "$PF_PROC/mounts"
pf_trace_persist || fail "test mode refused a regular directory"
grep -q 'spool-line' "$PF_P4/pf-boot.log" || fail "test mode did not copy p4"
rm -rf "$P"
trap - EXIT
unset PF_P4 PF_P2 PF_LOG PF_TRACE_SPOOL PF_PROC

plant_sys() {
    _sys=$1
    mkdir -p "$_sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001"
    mkdir -p "$_sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001"
    mkdir -p "$_sys/block/mmcblk0" "$_sys/block/mmcblk2"
    mkdir -p "$_sys/block/mmcblk2boot0" "$_sys/block/mmcblk2boot1"
    ln -sfn ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001 \
        "$_sys/block/mmcblk0/device"
    ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
        "$_sys/block/mmcblk2/device"
    ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
        "$_sys/block/mmcblk2boot0/device"
    ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
        "$_sys/block/mmcblk2boot1/device"
    printf 'SD\n' > "$_sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/type"
    printf 'MMC\n' > "$_sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/type"
    printf '1\n' > "$_sys/block/mmcblk0/ro"
    printf '1\n' > "$_sys/block/mmcblk2/ro"
    printf '1\n' > "$_sys/block/mmcblk2boot0/ro"
    printf '1\n' > "$_sys/block/mmcblk2boot1/ro"
}

run_part() {
    _part=$1
    _work=$(mktemp -d)
    pf_tmp_register "$_work"
    CASE_LOG=$_work/outer.log
    mkdir -p \
        "$_work/root/boot" "$_work/root/data" "$_work/root/report" \
        "$_work/root/tmp" "$_work/root/proc" "$_work/root/dev" \
        "$_work/mnt/boot" "$_work/mnt/data" "$_work/mnt/report" \
        "$_work/bin" "$_work/w" "$_work/sys" "$_work/proc/device-tree"
    plant_sys "$_work/sys"
    printf 'pixnbits,pf1007\0allwinner,sun8i-a33\0' \
        > "$_work/proc/device-tree/compatible"
    : > "$_work/proc/mounts"
    printf '%s\n' '[    1.0] mmc0: error -110 whilst initialising SD card' \
        > "$_work/dmesg.txt"
    cat > "$_work/bin/mount" << 'EOF'
#!/bin/sh
mp=
for a in "$@"; do
    mp=$a
done
printf '%s\n' "$*" >> "$PF_MOUNT_LOG"
case "$mp" in
    /boot)
        if [ "$PF_FAIL_PART" = p1 ]; then
            echo "fail p1" >&2
            exit 32
        fi
        ;;
    /data)
        if [ "$PF_FAIL_PART" = p2 ]; then
            echo "fail p2" >&2
            exit 32
        fi
        ;;
esac
printf 'fake %s fake rw 0 0\n' "$mp" >> "$PF_PROC/mounts"
exit 0
EOF
    cat > "$_work/bin/dmesg" << 'EOF'
#!/bin/sh
echo called >> "$PF_DMESG_STAMP"
exit 0
EOF
    chmod +x "$_work/bin/mount" "$_work/bin/dmesg"
    _ui=$(readlink -f "$ROOT/out/bin/pf1007-installer")
    cat > "$_work/run.sh" << EOF
#!/bin/sh
set -eu
export PF_INSTALLER_TEST=0
export PATH="$_work/bin:/usr/bin:/bin"
export PF_SYSFS="$_work/sys"
export PF_PROC="$_work/proc"
export PF_MMC_WAIT_S=0
export PF_TRACE_SPOOL="$_work/spool.log"
export PF_WORK="$_work/w"
export PF_SCREEN="$_work/screen.txt"
export PF_UI="$_ui"
export PF_DMESG="$_work/dmesg.txt"
export PF_DMESG_STAMP="$_work/dmesg.stamp"
export PF_MOUNT_LOG="$_work/mount.log"
export PF_FAIL_PART="$_part"
unset PF_P1 PF_P2 PF_P3 PF_P4 PF_LOG PF_FIRMWARE_DEST PF_REPORT PF_FAIL_CONTEXT
mkdir -p "\$PF_WORK"
: > "\$PF_TRACE_SPOOL"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/trace.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/report.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/identify.sh"
if pf_is_test; then
    echo yes > "$_work/mode"
else
    echo no > "$_work/mode"
fi
command -v mount > "$_work/mount-which"
pf_identify
echo IDENTIFY_RETURNED > "$_work/returned"
exit 0
EOF
    chmod +x "$_work/run.sh"
    set +e
    timeout -k 2 8 bwrap \
        --die-with-parent \
        --bind "$_work/root" / \
        --ro-bind /bin /bin \
        --ro-bind /usr /usr \
        --ro-bind /lib /lib \
        --ro-bind /lib64 /lib64 \
        --ro-bind "$ROOT" "$ROOT" \
        --ro-bind "$(dirname "$_ui")" "$(dirname "$_ui")" \
        --bind "$_work" "$_work" \
        --bind "$_work/mnt/boot" /boot \
        --bind "$_work/mnt/data" /data \
        --bind "$_work/mnt/report" /report \
        --proc /proc \
        --dev /dev \
        -- /bin/sh "$_work/run.sh" >"$_work/outer.log" 2>&1
    _rc=$?
    set -e
    if [ "$_rc" -eq 0 ] || [ -f "$_work/returned" ]; then
        fail "$_part: identify returned instead of E-07 (rc=$_rc)"
    fi
    if [ ! -f "$_work/mode" ] || [ "$(cat "$_work/mode")" != no ]; then
        fail "$_part: pf_is_test was not false"
    fi
    if [ "$(cat "$_work/mount-which")" != "$_work/bin/mount" ]; then
        fail "$_part: real mount was on PATH"
    fi
    if [ ! -s "$_work/mount.log" ]; then
        fail "$_part: fake mount was not called"
    fi
    if [ -e "$_work/dmesg.stamp" ]; then
        fail "$_part: live dmesg ran"
    fi
    if [ -d "$_work/mnt/boot/firstboot" ] || [ -d "$_work/mnt/boot/firmware" ] \
        || [ -d "$_work/mnt/data/log" ]; then
        fail "$_part: marker, firmware, or log dir was created"
    fi
    if grep -q 'identify sd=' "$_work/spool.log" 2>/dev/null; then
        fail "$_part: identify finished after the mount failure"
    fi
    if ! grep -q 'E-07' "$_work/screen.txt" "$_work/mnt/report/pf1007-report.txt"; then
        fail "$_part: E-07 was not reported"
    fi
    case "$_part" in
        p1)
            if grep -q ' /data ' "$_work/proc/mounts"; then
                fail "p1: continued to the data mount"
            fi
            grep -q '/boot' "$_work/mount.log" || fail "p1: boot mount was not attempted"
            if ! grep -q 'boot partition' "$_work/screen.txt"; then
                fail "p1: screen did not name the boot partition"
            fi
            ;;
        p2)
            grep -q ' /boot ' "$_work/proc/mounts" || fail "p2: boot mount was not recorded"
            if grep -q ' /data ' "$_work/proc/mounts"; then
                fail "p2: data mount was recorded as success"
            fi
            if ! grep -q 'data partition' "$_work/screen.txt"; then
                fail "p2: screen did not name the data partition"
            fi
            ;;
    esac
    rm -rf "$_work"
    CASE_LOG=
}

run_part p1
run_part p2
echo "test_mount_required ok"
