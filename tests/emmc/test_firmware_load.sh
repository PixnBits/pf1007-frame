#!/bin/sh
# Installed-system firmware load. No block devices, no real mount, no insmod.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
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
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT
BIN=$T/bin
mkdir -p "$BIN"
PF_GUARD_LOG=$T/guard.log
PF_MOUNT_LOG=$T/mount.log
PF_UMOUNT_LOG=$T/umount.log
PF_INSTALLER_LOG=$T/installer.log
export PF_GUARD_LOG PF_MOUNT_LOG PF_UMOUNT_LOG PF_INSTALLER_LOG
: > "$PF_GUARD_LOG"
: > "$PF_MOUNT_LOG"
: > "$PF_UMOUNT_LOG"
: > "$PF_INSTALLER_LOG"

cat > "$BIN/mount" << 'EOF'
#!/bin/sh
printf '%s\n' "$0 $*" >> "$PF_MOUNT_LOG"
exit 0
EOF
cat > "$BIN/umount" << 'EOF'
#!/bin/sh
printf '%s\n' "$0 $*" >> "$PF_UMOUNT_LOG"
exit 0
EOF
cat > "$BIN/pf1007-installer" << 'EOF'
#!/bin/sh
printf '%s\n' "$0 $*" >> "$PF_INSTALLER_LOG"
exit 0
EOF
for cmd in insmod reboot; do
    printf '%s\n' '#!/bin/sh' \
        'printf "%s\n" "invoked '"$cmd"' $*" >> "$PF_GUARD_LOG"' \
        'exit 99' > "$BIN/$cmd"
done
chmod 755 "$BIN/mount" "$BIN/umount" "$BIN/pf1007-installer" \
    "$BIN/insmod" "$BIN/reboot"

cat > "$BIN/check-firmware-wrap" << EOF
#!/bin/sh
set -eu
printf '%s\n' "\$1" > "\$PF_CHECK_DIR_LOG"
if [ -d "\$1" ]; then
    stat -c %a "\$1" > "\$PF_CHECK_MODE_LOG"
fi
if [ -n "\${PF_FIRMWARE_DEST_LIB:-}" ] && [ -e "\$PF_FIRMWARE_DEST_LIB/aic_userconfig_8800dc.txt" ]; then
    printf '%s\n' populated > "\$PF_CHECK_DEST_LOG"
else
    printf '%s\n' empty > "\$PF_CHECK_DEST_LOG"
fi
set +e
"$CHECKER" "\$@"
rc=\$?
set -e
if [ -n "\${PF_FW_TAMPER:-}" ]; then
    printf '%s\n' TAMPERED > "\$PF_FW_TAMPER"
fi
exit "\$rc"
EOF
chmod 755 "$BIN/check-firmware-wrap"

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
    (
        cd "$_dir"
        # shellcheck disable=SC2086
        sha256sum $names silead/gsl_m86_hd.fw > "$_man"
    )
}

guard_clean() {
    : > "$PF_GUARD_LOG"
    : > "$PF_MOUNT_LOG"
    : > "$PF_UMOUNT_LOG"
    : > "$PF_INSTALLER_LOG"
    if [ -s "$PF_GUARD_LOG" ]; then
        fail "guard log"
    fi
}

assert_guard() {
    if [ -s "$PF_GUARD_LOG" ]; then
        fail "real command invoked: $(cat "$PF_GUARD_LOG")"
    fi
}

assert_mount_p1() {
    _disk=$1
    _point=$2
    if [ ! -s "$PF_MOUNT_LOG" ]; then
        fail "mount was not called"
    fi
    if ! grep -F -q -- '-t ext4' "$PF_MOUNT_LOG"; then
        fail "mount missing -t ext4: $(cat "$PF_MOUNT_LOG")"
    fi
    if ! grep -F -q -- '-o ro,nosuid,nodev,noexec,noatime' "$PF_MOUNT_LOG"; then
        fail "mount flags: $(cat "$PF_MOUNT_LOG")"
    fi
    if ! grep -F -q -- "/dev/${_disk}p1" "$PF_MOUNT_LOG"; then
        fail "mount device: $(cat "$PF_MOUNT_LOG")"
    fi
    if ! grep -F -q -- "$_point" "$PF_MOUNT_LOG"; then
        fail "mountpoint: $(cat "$PF_MOUNT_LOG")"
    fi
    if grep -E -q '/dev/[^[:space:]]+p2([[:space:]]|$)' "$PF_MOUNT_LOG"; then
        fail "mounted p2: $(cat "$PF_MOUNT_LOG")"
    fi
}

assert_umount_point() {
    _point=$1
    if [ ! -s "$PF_UMOUNT_LOG" ] || ! grep -F -q -- "$_point" "$PF_UMOUNT_LOG"; then
        fail "umount of $_point missing: $(cat "$PF_UMOUNT_LOG" 2>/dev/null || true)"
    fi
}

assert_no_mount() {
    if [ -s "$PF_MOUNT_LOG" ]; then
        fail "mount was called: $(cat "$PF_MOUNT_LOG")"
    fi
}

assert_e32() {
    _why=$1
    _i=0
    if [ "$rc" -ne 1 ]; then
        fail "E-32 rc $rc for $_why"
    fi
    while [ ! -s "$PF_INSTALLER_LOG" ] && [ "$_i" -lt 40 ]; do
        sleep 0.05
        _i=$((_i + 1))
    done
    if [ ! -s "$PF_INSTALLER_LOG" ]; then
        fail "installer was not invoked for $_why"
    fi
    if ! grep -F -q -- '--error' "$PF_INSTALLER_LOG" \
        || ! grep -F -q -- 'E-32' "$PF_INSTALLER_LOG" \
        || ! grep -F -q -- '--what' "$PF_INSTALLER_LOG" \
        || ! grep -F -q -- '--why' "$PF_INSTALLER_LOG" \
        || ! grep -F -q -- '--need' "$PF_INSTALLER_LOG"; then
        fail "installer argv for $_why: $(cat "$PF_INSTALLER_LOG")"
    fi
    if ! grep -F -q -- "$_why" "$PF_INSTALLER_LOG"; then
        fail "installer why for $_why: $(cat "$PF_INSTALLER_LOG")"
    fi
    if grep -E -q '[0-9a-f]{64}' "$PF_INSTALLER_LOG"; then
        fail "sha256 leaked onto the screen text"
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
        PF_CHECK_FIRMWARE="$BIN/check-firmware-wrap" \
        PF_CHECK_DIR_LOG="$_work/checker-dir" \
        PF_CHECK_MODE_LOG="$_work/checker-mode" \
        PF_CHECK_DEST_LOG="$_work/checker-dest" \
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
    PF_SILEAD_KO="$T/silead.ko" \
    PF_FW_TAMPER="$FW/fw_patch_8800dc_u02h.bin"
if [ "$rc" -ne 0 ]; then
    fail "happy rc $rc $(cat "$WORK/stdout" "$WORK/stderr")"
fi
assert_guard
if [ ! -s "$WORK/checker-dir" ]; then
    fail "checker was not invoked"
fi
check_dir=$(cat "$WORK/checker-dir")
if [ "$check_dir" = "$FW" ]; then
    fail "checker hashed the source, not a staging directory"
fi
check_mode=$(cat "$WORK/checker-mode")
if [ "$check_mode" != 700 ]; then
    fail "staging mode is $check_mode, want 0700"
fi
printf 'empty\n' | cmp - "$WORK/checker-dest" || fail "dest was populated before the staged hash"
if [ -d "$check_dir" ]; then
    fail "staging directory was left behind: $check_dir"
fi
printf 'TAMPERED\n' | cmp - "$FW/fw_patch_8800dc_u02h.bin" || fail "source was not changed after the hash"
printf '%s\n' "$names" | while IFS= read -r _n; do
    [ -n "$_n" ] || continue
    printf 'pf1007-test-%s\n' "$_n" | cmp - "$DEST/$_n" || fail "staged $_n"
done
printf 'pf1007-test-touch\n' | cmp - "$DEST/silead/gsl_m86_hd.fw" || fail "staged touch"
if [ -e "$DEST/extra.txt" ]; then
    fail "happy path staged an unlisted file"
fi
printf 'OLD\n' | cmp - "$DEST/regulatory.db" || fail "regulatory.db replaced"
printf 'OLD2\n' | cmp - "$DEST/regulatory.db.p7s" || fail "regulatory.db.p7s replaced"
printf 'KEEP\n' | cmp - "$DEST/keep-me" || fail "dest wiped"
assert_mount_p1 mmcblk2 "$MNT"
if grep -q "mmcblk0" "$PF_MOUNT_LOG"; then
    fail "happy path mounted mmcblk0"
fi
assert_umount_point "$MNT"
if [ -s "$PF_INSTALLER_LOG" ]; then
    fail "installer error on success: $(cat "$PF_INSTALLER_LOG")"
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
assert_guard
assert_e32 "firmware directory"
assert_absent "$DEST"
printf 'CANARY\n' | cmp - "$DEST/canary" || fail "canary lost"
assert_no_mount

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
assert_guard
assert_e32 "does not match"
if ! grep -q "$bad_hash" "$WORK/firmware-load.log"; then
    fail "hash missing from the log"
fi
if [ ! -s "$WORK/checker-dir" ]; then
    fail "hash mismatch did not invoke the checker"
fi
check_dir=$(cat "$WORK/checker-dir")
if [ "$check_dir" = "$FW" ]; then
    fail "hash mismatch was checked on the source"
fi
check_mode=$(cat "$WORK/checker-mode")
if [ "$check_mode" != 700 ]; then
    fail "hash mismatch staging mode is $check_mode"
fi
printf 'empty\n' | cmp - "$WORK/checker-dest" || fail "hash mismatch populated dest before the check"
if [ -d "$check_dir" ]; then
    fail "hash mismatch left the staging directory"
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
assert_guard
assert_e32 "Wi-Fi file"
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
assert_guard
assert_e32 "touch screen file"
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
assert_guard
assert_e32 "not a normal file"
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
assert_guard
assert_e32 "not a normal file"
assert_absent "$DEST"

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
assert_guard
assert_e32 "not a normal file"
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
assert_guard
assert_mount_p1 mmcblk2 "$MNT"
if grep -q "mmcblk0" "$PF_MOUNT_LOG"; then
    fail "mmc2 selected mmcblk0"
fi
assert_umount_point "$MNT"
assert_e32 "firmware directory"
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
assert_guard
assert_e32 "did not start"
printf 'pf1007-test-touch\n' | cmp - "$DEST/silead/gsl_m86_hd.fw" || fail "touch fail did not stage"
if ! grep -q "insmod $T/silead.ko" "$WORK/touch.log"; then
    fail "touch fail did not record insmod"
fi

# An unlisted regular file beside the manifest names is refused.
# Nothing from that tree is copied. regulatory.db is not an unlisted file.
guard_clean
FW=$T/fw-extra
DEST=$T/dest-extra
WORK=$T/work-extra
MAN=$T/man-extra
make_fw "$FW" "$MAN"
printf 'pf1007-test-extra\n' > "$FW/extra.txt"
mkdir -p "$DEST"
printf 'CANARY\n' > "$DEST/canary"
run_load "$WORK" \
    PF_FIRMWARE_SRC="$FW" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$MAN" \
    PF_SYSFS="$SYS" \
    PF_SILEAD_KO="$T/silead.ko"
assert_guard
assert_e32 "not one of the expected"
assert_no_mount
assert_absent "$DEST"
if [ -e "$DEST/extra.txt" ]; then
    fail "unlisted extra.txt was copied"
fi
printf 'CANARY\n' | cmp - "$DEST/canary" || fail "unlisted canary lost"
printf 'pf1007-test-extra\n' | cmp - "$FW/extra.txt" || fail "source extra changed"

# Moving the touch file fails because silead is a regular file. The error
# command is in an || list, so a return from the error path would continue
# and exit 0. exit 1 must stop the helper.
guard_clean
FW=$T/fw-mv
DEST=$T/dest-mv
WORK=$T/work-mv
MAN=$T/man-mv
make_fw "$FW" "$MAN"
mkdir -p "$DEST"
printf 'not-a-directory\n' > "$DEST/silead"
run_load "$WORK" \
    PF_FIRMWARE_SRC="$FW" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$MAN" \
    PF_SYSFS="$T/sys-a" \
    PF_SILEAD_KO="$T/silead.ko"
assert_guard
assert_e32 "could not be copied"
if [ -e "$DEST/silead/gsl_m86_hd.fw" ]; then
    fail "touch file copied onto a non-directory"
fi
if grep -q 'pf-firmware-load: ok' "$WORK/firmware-load.log" 2>/dev/null; then
    fail "error path continued to success"
fi

# A name that is not mmcblkN never reaches mount. mmcblk2boot0 still
# matches the sysfs glob, so dropping the disk-name check would call mount.
guard_clean
SYS=$T/sys-disk
MNT=$T/mnt-disk
DEST=$T/dest-disk
WORK=$T/work-disk
mkdir -p "$SYS/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001"
mkdir -p "$SYS/block/mmcblk2boot0"
ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
    "$SYS/block/mmcblk2boot0/device"
printf 'MMC\n' > "$SYS/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/type"
mkdir -p "$MNT" "$DEST"
run_load "$WORK" \
    PF_SYSFS="$SYS" \
    PF_CMDLINE="pf_boot=mmc2 pf_standalone pf_stay" \
    PF_BOOT_MEDIUM_WAIT=0 \
    PF_FIRMWARE_MOUNTPOINT="$MNT" \
    PF_FIRMWARE_DEST_LIB="$DEST" \
    PF_FIRMWARE_MANIFEST="$MAN" \
    PF_SILEAD_KO="$T/silead.ko"
assert_guard
assert_no_mount
assert_e32 "could not be opened"
assert_absent "$DEST"

# Kernel-relative device links. The stored target does not name the
# controller. pf_boot=mmc2 mounts the eMMC disk. The SD default mounts
# the SD disk. Boot nodes stay in the glob and are not mounted.
make_sysfs_kernel() {
    _s=$1
    _soc=$_s/devices/platform/soc
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot0"
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot1"
    mkdir -p "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/block/mmcblk0"
    mkdir -p "$_s/block"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2 \
        "$_s/block/mmcblk2"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot0 \
        "$_s/block/mmcblk2boot0"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot1 \
        "$_s/block/mmcblk2boot1"
    ln -s ../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/block/mmcblk0 \
        "$_s/block/mmcblk0"
    ln -s ../../../mmc2:0001 \
        "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/device"
    ln -s ../.. \
        "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/block/mmcblk0/device"
    ln -s .. \
        "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot0/device"
    ln -s .. \
        "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot1/device"
    printf 'MMC\n' > "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/type"
    printf 'SD\n' > "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/type"
    mkdir -p "$_s/class/input/event0/device"
    printf 'silead_ts\n' > "$_s/class/input/event0/device/name"
}

run_kernel_load() {
    _label=$1
    _cmd=$2
    _disk=$3
    _sys=$4
    _mnt=$5
    _dest=$6
    _work=$7
    _man=$8
    _fw=$_mnt/firmware
    guard_clean
    make_sysfs_kernel "$_sys"
    make_fw "$_fw" "$_man"
    mkdir -p "$_dest"
    _raw=$(readlink "$_sys/block/$_disk/device" || true)
    _canon=$(readlink -f "$_sys/block/$_disk/device" || true)
    case $_raw in
        *1c11000.mmc*|*1c0f000.mmc*)
            fail "$_label raw names a controller ($_raw)"
            ;;
    esac
    run_load "$_work" \
        PF_SYSFS="$_sys" \
        PF_CMDLINE="$_cmd" \
        PF_BOOT_MEDIUM_WAIT=0 \
        PF_FIRMWARE_MOUNTPOINT="$_mnt" \
        PF_FIRMWARE_DEST_LIB="$_dest" \
        PF_FIRMWARE_MANIFEST="$_man" \
        PF_SILEAD_KO="$T/silead.ko"
    if [ "$rc" -ne 0 ]; then
        _i=0
        while [ ! -s "$PF_INSTALLER_LOG" ] && [ "$_i" -lt 40 ]; do
            sleep 0.05
            _i=$((_i + 1))
        done
        fail "$_label rc $rc raw=$_raw canon=$_canon installer=$(cat "$PF_INSTALLER_LOG" 2>/dev/null || true) stderr=$(cat "$_work/stderr" 2>/dev/null || true)"
    fi
    assert_guard
    assert_mount_p1 "$_disk" "$_mnt"
    if grep -q '/dev/mmcblk2boot' "$PF_MOUNT_LOG"; then
        fail "$_label mounted a boot partition: $(cat "$PF_MOUNT_LOG")"
    fi
    if [ "$_disk" = mmcblk2 ] && grep -q '/dev/mmcblk0p1' "$PF_MOUNT_LOG"; then
        fail "$_label mounted the SD disk"
    fi
    if [ "$_disk" = mmcblk0 ] && grep -q '/dev/mmcblk2p1' "$PF_MOUNT_LOG"; then
        fail "$_label mounted the eMMC disk"
    fi
}

if [ ! -e "$T/silead.ko" ]; then
    : > "$T/silead.ko"
fi
run_kernel_load kernel-mmc2 "pf_boot=mmc2 pf_standalone pf_stay" mmcblk2 \
    "$T/sys-k2" "$T/mnt-k2" "$T/dest-k2" "$T/work-k2" "$T/man-k2"
run_kernel_load kernel-sd "pf_standalone pf_stay" mmcblk0 \
    "$T/sys-k0" "$T/mnt-k0" "$T/dest-k0" "$T/work-k0" "$T/man-k0"

echo "test_firmware_load ok"
