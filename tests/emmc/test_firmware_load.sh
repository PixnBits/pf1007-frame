#!/bin/sh
# Installed-system firmware load. No block devices, no real mount, no insmod.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
HELPER=$ROOT/image/initramfs/pf-firmware-load.sh
CHECKER=$ROOT/image/installer/check-firmware.sh
ORIG_PATH=$PATH

fail() {
    printf '%s\n' "test_firmware_load: $*" >&2
    exit 1
}

[ -x "$HELPER" ] || fail "helper missing"
[ -x "$CHECKER" ] || fail "checker missing"

T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
BIN=$T/bin
mkdir -p "$BIN"
PF_GUARD_LOG=$T/guard.log
export PF_GUARD_LOG
: > "$PF_GUARD_LOG"

for cmd in mount umount insmod reboot; do
    printf '%s\n' '#!/bin/sh' \
        'printf "%s\n" "invoked '"$cmd"' $*" >> "$PF_GUARD_LOG"' \
        'exit 99' > "$BIN/$cmd"
    chmod 755 "$BIN/$cmd"
done
printf '%s\n' '#!/bin/sh' \
    'printf "%s\n" "invoked installer $*" >> "$PF_GUARD_LOG"' \
    'exit 99' > "$BIN/pf1007-installer"
chmod 755 "$BIN/pf1007-installer"

names="aic_userconfig_8800dc.txt
fmacfw_calib_8800dc_h_u02.bin
fmacfw_patch_8800dc_h_u02.bin
fmacfw_patch_tbl_8800dc_h_u02.bin
fw_adid_8800dc_u02h.bin
fw_patch_8800dc_u02h.bin
fw_patch_table_8800dc_u02h.bin"

make_sysfs() {
    _s=$1
    mkdir -p "$_s/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001"
    mkdir -p "$_s/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001"
    mkdir -p "$_s/block/mmcblk0" "$_s/block/mmcblk2"
    ln -sfn ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001 \
        "$_s/block/mmcblk0/device"
    ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
        "$_s/block/mmcblk2/device"
    printf 'SD\n' > "$_s/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/type"
    printf 'MMC\n' > "$_s/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/type"
    mkdir -p "$_s/class/input/event0/device"
    printf 'silead_ts\n' > "$_s/class/input/event0/device/name"
}

make_fw() {
    _dir=$1
    _man=$2
    _n=
    mkdir -p "$_dir/silead"
    printf '%s\n' "$names" | while IFS= read -r _n; do
        [ -n "$_n" ] || continue
        printf 'pf1007-test-%s\n' "$_n" > "$_dir/$_n"
    done
    printf 'pf1007-test-touch\n' > "$_dir/silead/gsl_m86_hd.fw"
    printf 'pf1007-test-extra\n' > "$_dir/extra.txt"
    (
        cd "$_dir"
        # shellcheck disable=SC2086
        sha256sum $names silead/gsl_m86_hd.fw > "$_man"
    )
}

guard_clean() {
    : > "$PF_GUARD_LOG"
    if [ -s "$PF_GUARD_LOG" ]; then
        fail "guard log"
    fi
}

assert_guard() {
    if [ -s "$PF_GUARD_LOG" ]; then
        fail "real command invoked: $(cat "$PF_GUARD_LOG")"
    fi
}

assert_absent() {
    _dest=$1
    _n=
    if [ -e "$_dest/aic_userconfig_8800dc.txt" ] || [ -e "$_dest/silead/gsl_m86_hd.fw" ] \
        || [ -e "$_dest/extra.txt" ]; then
        fail "dest received firmware: $_dest"
    fi
    printf '%s\n' "$names" | while IFS= read -r _n; do
        [ -n "$_n" ] || continue
        if [ -e "$_dest/$_n" ]; then
            fail "copied $_n"
        fi
    done
}

run_load() {
    _work=$1
    shift
    mkdir -p "$_work"
    rc=0
    env \
        PF_FIRMWARE_LOAD_TEST=1 \
        PF_GUARD_LOG="$PF_GUARD_LOG" \
        PF_UI="$BIN/pf1007-installer" \
        PF_CHECK_FIRMWARE="$CHECKER" \
        PF_WORK="$_work" \
        PATH="$BIN:$ORIG_PATH" \
        "$@" \
        "$HELPER" >"$_work/stdout" 2>"$_work/stderr" || rc=$?
}

# a) happy path through the mmc2 mount, including p1 unmount.
guard_clean
SYS=$T/sys-a
MNT=$T/mnt-a
FW=$MNT/firmware
DEST=$T/dest-a
WORK=$T/work-a
MAN=$T/man-a
make_sysfs "$SYS"
make_fw "$FW" "$MAN"
printf 'NEW\n' > "$FW/regulatory.db"
printf 'NEW2\n' > "$FW/regulatory.db.p7s"
mkdir -p "$DEST"
printf 'OLD\n' > "$DEST/regulatory.db"
printf 'OLD2\n' > "$DEST/regulatory.db.p7s"
printf 'KEEP\n' > "$DEST/keep-me"
: > "$T/silead.ko"
run_load "$WORK" \
    PF_SYSFS="$SYS" \
    PF_CMDLINE="pf_boot=mmc2 pf_standalone pf_stay" \
    PF_BOOT_MEDIUM_WAIT=0 \
    PF_FIRMWARE_MOUNTPOINT="$MNT" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$MAN" \
    PF_SILEAD_KO="$T/silead.ko"
if [ "$rc" -ne 0 ]; then
    fail "happy rc $rc $(cat "$WORK/stdout" "$WORK/stderr")"
fi
assert_guard
printf '%s\n' "$names" | while IFS= read -r _n; do
    [ -n "$_n" ] || continue
    printf 'pf1007-test-%s\n' "$_n" | cmp - "$DEST/$_n" || fail "staged $_n"
done
printf 'pf1007-test-touch\n' | cmp - "$DEST/silead/gsl_m86_hd.fw" || fail "staged touch"
printf 'pf1007-test-extra\n' | cmp - "$DEST/extra.txt" || fail "staged extra"
printf 'OLD\n' | cmp - "$DEST/regulatory.db" || fail "regulatory.db replaced"
printf 'OLD2\n' | cmp - "$DEST/regulatory.db.p7s" || fail "regulatory.db.p7s replaced"
printf 'KEEP\n' | cmp - "$DEST/keep-me" || fail "dest wiped"
if [ ! -f "$WORK/umount.log" ] || ! grep -q "$MNT" "$WORK/umount.log"; then
    fail "p1 was not unmounted"
fi
if ! grep -q "/dev/mmcblk2p1" "$WORK/mount.log"; then
    fail "happy path did not mount mmcblk2p1"
fi
if grep -q "mmcblk0" "$WORK/mount.log"; then
    fail "happy path mounted mmcblk0"
fi
if [ -e "$WORK/error-code" ]; then
    fail "installer error on success"
fi
if grep -q -- '--error' "$WORK/actions.log" 2>/dev/null; then
    fail "error action on success"
fi
if ! grep -q "insmod $T/silead.ko" "$WORK/touch.log"; then
    fail "touch load not recorded"
fi
if grep -q 'E-32' "$WORK/stdout"; then
    fail "E-32 printed on success"
fi

# b) firmware directory missing. Nothing is copied.
guard_clean
DEST=$T/dest-b
WORK=$T/work-b
mkdir -p "$DEST"
printf 'CANARY\n' > "$DEST/canary"
run_load "$WORK" \
    PF_FIRMWARE_SRC="$T/no-such-firmware" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$MAN" \
    PF_SYSFS="$SYS" \
    PF_SILEAD_KO="$T/silead.ko"
if [ "$rc" -ne 1 ]; then
    fail "missing dir rc $rc"
fi
assert_guard
printf 'E-32\n' | cmp - "$WORK/error-code" || fail "missing dir code"
if ! grep -q 'firmware directory' "$WORK/error-why"; then
    fail "missing dir why: $(cat "$WORK/error-why")"
fi
if ! grep -q 'E-32' "$WORK/stdout" || ! grep -q -- '--error' "$WORK/actions.log"; then
    fail "missing dir did not record the error screen"
fi
assert_absent "$DEST"
printf 'CANARY\n' | cmp - "$DEST/canary" || fail "canary lost"
if [ -e "$WORK/mount.log" ]; then
    fail "missing dir mounted a disk"
fi

# c) known name, wrong sha256. The mismatched file is not staged.
guard_clean
FW=$T/fw-c
DEST=$T/dest-c
WORK=$T/work-c
MAN=$T/man-c
make_fw "$FW" "$MAN"
printf 'changed\n' > "$FW/fw_patch_8800dc_u02h.bin"
bad_hash=$(sha256sum "$FW/fw_patch_8800dc_u02h.bin" | awk '{ print $1 }')
mkdir -p "$DEST"
printf 'CANARY\n' > "$DEST/canary"
run_load "$WORK" \
    PF_FIRMWARE_SRC="$FW" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$MAN" \
    PF_SYSFS="$SYS" \
    PF_SILEAD_KO="$T/silead.ko"
if [ "$rc" -ne 1 ]; then
    fail "hash rc $rc $(cat "$WORK/stderr" "$WORK/stdout")"
fi
assert_guard
printf 'E-32\n' | cmp - "$WORK/error-code" || fail "hash code"
if ! grep -q 'does not match' "$WORK/error-why"; then
    fail "hash why: $(cat "$WORK/error-why")"
fi
if grep -E -q '[0-9a-f]{64}' "$WORK/error-why" "$WORK/error-what" "$WORK/error-need"; then
    fail "hash leaked onto the error screen text"
fi
if ! grep -q "$bad_hash" "$WORK/firmware-load.log"; then
    fail "hash missing from the log"
fi
assert_absent "$DEST"
if [ -e "$DEST/fw_patch_8800dc_u02h.bin" ]; then
    fail "mismatched file was copied"
fi

# d) required Wi-Fi file missing.
guard_clean
FW=$T/fw-d
DEST=$T/dest-d
WORK=$T/work-d
MAN=$T/man-d
make_fw "$FW" "$MAN"
rm -f "$FW/fw_adid_8800dc_u02h.bin"
mkdir -p "$DEST"
run_load "$WORK" \
    PF_FIRMWARE_SRC="$FW" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$MAN" \
    PF_SYSFS="$SYS" \
    PF_SILEAD_KO="$T/silead.ko"
if [ "$rc" -ne 1 ]; then
    fail "missing wifi rc $rc"
fi
assert_guard
printf 'E-32\n' | cmp - "$WORK/error-code" || fail "missing wifi code"
if ! grep -q 'Wi-Fi file' "$WORK/error-why"; then
    fail "missing wifi why: $(cat "$WORK/error-why")"
fi
assert_absent "$DEST"

# e) touch blob missing, Wi-Fi files present.
guard_clean
FW=$T/fw-e
DEST=$T/dest-e
WORK=$T/work-e
MAN=$T/man-e
make_fw "$FW" "$MAN"
rm -f "$FW/silead/gsl_m86_hd.fw"
mkdir -p "$DEST"
run_load "$WORK" \
    PF_FIRMWARE_SRC="$FW" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$MAN" \
    PF_SYSFS="$SYS" \
    PF_SILEAD_KO="$T/silead.ko"
if [ "$rc" -ne 1 ]; then
    fail "missing touch rc $rc $(cat "$WORK/stdout" "$WORK/stderr")"
fi
assert_guard
printf 'E-32\n' | cmp - "$WORK/error-code" || fail "missing touch code"
if ! grep -q 'touch screen file' "$WORK/error-why"; then
    fail "missing touch why: $(cat "$WORK/error-why")"
fi
assert_absent "$DEST"

# f) symlink in the source, a symlinked source directory, and a symlink dest.
guard_clean
FW=$T/fw-f
DEST=$T/dest-f
WORK=$T/work-f
MAN=$T/man-f
make_fw "$FW" "$MAN"
printf 'OUTSIDE-BYTES\n' > "$T/outside"
rm -f "$FW/fw_patch_8800dc_u02h.bin"
ln -s "$T/outside" "$FW/fw_patch_8800dc_u02h.bin"
mkdir -p "$DEST"
run_load "$WORK" \
    PF_FIRMWARE_SRC="$FW" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$MAN" \
    PF_SYSFS="$SYS" \
    PF_SILEAD_KO="$T/silead.ko"
if [ "$rc" -ne 1 ]; then
    fail "source symlink rc $rc $(cat "$WORK/stdout")"
fi
assert_guard
printf 'E-32\n' | cmp - "$WORK/error-code" || fail "source symlink code"
assert_absent "$DEST"
if grep -R -q 'OUTSIDE-BYTES' "$DEST"; then
    fail "source symlink was followed"
fi
printf 'OUTSIDE-BYTES\n' | cmp - "$T/outside" || fail "outside file changed"

guard_clean
ln -s "$T/fw-a-real" "$T/fw-link" 2>/dev/null || true
rm -f "$T/fw-link"
FW=$T/fw-flink
mkdir -p "$T/fw-real"
make_fw "$T/fw-real" "$T/man-flink"
ln -s "$T/fw-real" "$T/fw-link"
DEST=$T/dest-flink
WORK=$T/work-flink
mkdir -p "$DEST"
run_load "$WORK" \
    PF_FIRMWARE_SRC="$T/fw-link" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$T/man-flink" \
    PF_SYSFS="$SYS" \
    PF_SILEAD_KO="$T/silead.ko"
if [ "$rc" -ne 1 ]; then
    fail "dir symlink rc $rc"
fi
assert_guard
assert_absent "$DEST"
printf 'E-32\n' | cmp - "$WORK/error-code" || fail "dir symlink code"

guard_clean
FW=$T/fw-fdst
DEST=$T/dest-fdst
WORK=$T/work-fdst
MAN=$T/man-fdst
make_fw "$FW" "$MAN"
mkdir -p "$DEST"
printf 'SECRET-BYTES\n' > "$T/secret"
ln -s "$T/secret" "$DEST/aic_userconfig_8800dc.txt"
run_load "$WORK" \
    PF_FIRMWARE_SRC="$FW" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$MAN" \
    PF_SYSFS="$SYS" \
    PF_SILEAD_KO="$T/silead.ko"
if [ "$rc" -ne 1 ]; then
    fail "dest symlink rc $rc $(cat "$WORK/stdout" "$WORK/stderr")"
fi
assert_guard
if [ ! -L "$DEST/aic_userconfig_8800dc.txt" ]; then
    fail "dest symlink was replaced"
fi
printf 'SECRET-BYTES\n' | cmp - "$T/secret" || fail "dest symlink was followed"
if [ -e "$DEST/extra.txt" ] || [ -e "$DEST/silead/gsl_m86_hd.fw" ]; then
    fail "copied through a symlink dest"
fi

# g) pf_boot=mmc2 selects mmcblk2p1, not mmcblk0p1. Empty p1 fails closed.
guard_clean
SYS=$T/sys-g
MNT=$T/mnt-g
DEST=$T/dest-g
WORK=$T/work-g
make_sysfs "$SYS"
mkdir -p "$MNT" "$DEST"
run_load "$WORK" \
    PF_SYSFS="$SYS" \
    PF_CMDLINE="pf_boot=mmc2 pf_standalone pf_stay" \
    PF_BOOT_MEDIUM_WAIT=0 \
    PF_FIRMWARE_MOUNTPOINT="$MNT" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$T/man-a" \
    PF_SILEAD_KO="$T/silead.ko"
if [ "$rc" -ne 1 ]; then
    fail "mmc2 rc $rc $(cat "$WORK/stdout" "$WORK/stderr")"
fi
assert_guard
if ! grep -q "/dev/mmcblk2p1 $MNT" "$WORK/mount.log"; then
    fail "mmc2 mount log: $(cat "$WORK/mount.log" 2>/dev/null || true)"
fi
if grep -q "mmcblk0" "$WORK/mount.log"; then
    fail "mmc2 selected mmcblk0"
fi
if ! grep -q "$MNT" "$WORK/umount.log"; then
    fail "mmc2 did not unmount"
fi
printf 'E-32\n' | cmp - "$WORK/error-code" || fail "mmc2 code"
assert_absent "$DEST"

# Touch does not start after a good stage. Files are staged, then E-32.
guard_clean
FW=$T/fw-touch
DEST=$T/dest-touch
WORK=$T/work-touch
MAN=$T/man-touch
make_fw "$FW" "$MAN"
mkdir -p "$DEST"
run_load "$WORK" \
    PF_FIRMWARE_SRC="$FW" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$MAN" \
    PF_SYSFS="$SYS" \
    PF_SILEAD_KO="$T/silead.ko" \
    PF_TOUCH_FAIL=1
if [ "$rc" -ne 1 ]; then
    fail "touch fail rc $rc"
fi
assert_guard
printf 'E-32\n' | cmp - "$WORK/error-code" || fail "touch fail code"
if ! grep -q 'did not start' "$WORK/error-why"; then
    fail "touch fail why: $(cat "$WORK/error-why")"
fi
printf 'pf1007-test-touch\n' | cmp - "$DEST/silead/gsl_m86_hd.fw" || fail "touch fail did not stage"
if ! grep -q "insmod $T/silead.ko" "$WORK/touch.log"; then
    fail "touch fail did not record insmod"
fi

echo "test_firmware_load ok"
