#!/bin/sh
# p3 slot already written, magic is not ext: mkfs with the initrd argv, mount -t ext2.
set -eu
unset PF_SD_SECTORS PF_SD_BYTES PF_INSTALLER_TEST PF_FAULT PF_ADDP3 \
    PF_DEV_ROOT PF_MKFS_LOG PF_P3_IMG PF_SD_DEV PF_SD_NAME PF_SYSFS || true
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "$1" >&2
    cat "$T/err" 2>/dev/null >&2 || true
    cat "$T/out" 2>/dev/null >&2 || true
    cat "$PF_REPORT" 2>/dev/null >&2 || true
    cat "$PF_LOG" 2>/dev/null >&2 || true
    exit 1
}

plant_kernel() {
    _phys=$T/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001
    mkdir -p "$_phys/block" "$T/dev" "$T/bin"
    rm -f "$T/sys/block/mmcblk0/device"
    if [ -d "$T/sys/block/mmcblk0" ] && [ ! -L "$T/sys/block/mmcblk0" ]; then
        rm -rf "$_phys/block/mmcblk0"
        mv "$T/sys/block/mmcblk0" "$_phys/block/mmcblk0"
    fi
    ln -sfn ../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/block/mmcblk0 \
        "$T/sys/block/mmcblk0"
    ln -sfn ../.. "$_phys/block/mmcblk0/device"
    mkdir -p "$_phys/block/mmcblk0/mmcblk0p3"
    printf '179:3\n' > "$_phys/block/mmcblk0/mmcblk0p3/dev"
    ln -sfn ../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/block/mmcblk0/mmcblk0p3 \
        "$T/sys/block/mmcblk0p3"
    _bytes=$(stat -c %s "$T/dev/mmcblk0")
    _secs=$(awk -v b="$_bytes" 'BEGIN { printf "%.0f\n", int(b / 512) }')
    printf '%s\n' "$_secs" > "$_phys/block/mmcblk0/size"
    printf 'SD\n' > "$_phys/type"
    [ "$(readlink "$_phys/block/mmcblk0/device")" = "../.." ] || fail "device link"
    _canon=$(readlink -f "$_phys/block/mmcblk0/device")
    case "$_canon" in
        *1c0f000.mmc*) ;;
        *) fail "kernel canon $_canon" ;;
    esac
    case "$_canon" in
        *1c11000.mmc* | *1c10000.mmc*) fail "eMMC in kernel canon" ;;
    esac
    if [ -L "$_phys/block/mmcblk0/mmcblk0p3/dev" ]; then
        fail "partition dev file is a symlink"
    fi
}

plant_mocks() {
    cat > "$T/bin/pf1007-addp3" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$T/addp3.args"
exit 0
EOF
    cat > "$T/bin/mdev" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$T/mdev.args"
exit 0
EOF
    cat > "$T/bin/mknod" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$T/mknod.args"
for a in "\$@"; do
    case "\$a" in
        /dev/*) echo "refusing /dev mknod" >&2; exit 1 ;;
    esac
    if [ -b "\$a" ]; then
        echo "refusing block mknod" >&2
        exit 1
    fi
done
: > "\$1"
exit 0
EOF
    installer_busybox_mke2fs_stub "$T/bin/mke2fs"
    cat > "$T/bin/mount" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$T/mount.args"
for a in "\$@"; do
    case "\$a" in
        /dev/*) echo "refusing /dev mount" >&2; exit 1 ;;
    esac
    if [ -b "\$a" ]; then
        echo "refusing block mount" >&2
        exit 1
    fi
done
exit 0
EOF
    chmod 755 "$T/bin/pf1007-addp3" "$T/bin/mdev" "$T/bin/mknod" \
        "$T/bin/mke2fs" "$T/bin/mount"
    : > "$T/addp3.args"
    : > "$T/mdev.args"
    : > "$T/mknod.args"
    : > "$T/mke2fs.args"
    : > "$T/mount.args"
}

write_runner() {
    _bytes=$(stat -c %s "$T/dev/mmcblk0")
    cat > "$T/run_hw.sh" << EOF
#!/bin/sh
set -eu
unset PF_FAULT PF_P3_IMG PF_MKFS_LOG
export PF_INSTALLER_TEST=0
export PF_SD_SECTORS=1
export PF_SD_BYTES=$_bytes
export PF_SD_NAME=mmcblk0
export PF_SD_DEV="$T/dev/mmcblk0"
export PF_DEV_ROOT="$T/dev"
export PF_ADDP3="$T/bin/pf1007-addp3"
export PF_P3_NODE_WAIT_S=0
export PF_SYSFS="$T/sys"
export PF_PROC="$T/proc"
export PF_WORK="$T/work"
export PF_LIB="$ROOT/image/installer/lib"
export PF_P1="$T/p1"
export PF_P3="$T/p3"
export PF_P4="$T/p4"
export PF_REPORT="$PF_REPORT"
export PF_LOG="$PF_LOG"
export PF_SCREEN="$T/screen.txt"
export PF_UI="$PF_UI"
export PF_BUILDINFO="$PF_BUILDINFO"
export PATH="$T/bin:\$PATH"
export PF_MKE2FS_STUB_LOG="$T/mke2fs.args"
export PF_MKE2FS_STUB_MODE=ok
# shellcheck disable=SC1091
. "\$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/sanitize.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/report.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/markers.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/layout.sh"
pf_layout
EOF
    chmod 755 "$T/run_hw.sh"
}

prepare_disk() {
    installer_setup
    mkdir -p "$T/dev"
    mv "$T/sd.img" "$T/dev/mmcblk0"
    if [ -b "$T/dev/mmcblk0" ]; then
        fail "disk image is a block device"
    fi
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/mbr-layout.env"
    _bytes=$(stat -c %s "$T/dev/mmcblk0")
    _psz=$(awk -v b="$_bytes" -v a="$PF_P3_START" 'BEGIN { printf "%.0f\n", int(b / 512) - a }')
    installer_write_part "$T/dev/mmcblk0" 2 "$PF_P3_START" "$_psz" 131 0
    python3 - "$T/dev/mmcblk0" "$PF_P3_START" << 'PY'
import sys
path, start = sys.argv[1], int(sys.argv[2])
if path.startswith("/dev/"):
    raise SystemExit(1)
off = start * 512 + 1080
with open(path, "r+b") as f:
    f.seek(off)
    f.write(bytes([0x04, 0x29]))
    f.seek(off)
    got = f.read(2)
if got != bytes([0x04, 0x29]) or got == bytes([0x53, 0xEF]):
    raise SystemExit("magic")
PY
    rm -f "$T/p1/firstboot/backup.done" "$T/p1/firstboot/verify.fail" \
        "$T/p3/MANIFEST.txt" "$T/p3/emmc-user.img.gz" \
        "$T/p3/emmc-user.img.gz.partial"
    rm -f "$T/dev/mmcblk0p3"
    plant_kernel
    plant_mocks
    write_runner
}

trap installer_cleanup EXIT

echo 'resume-hw-mismatch' >&2
prepare_disk
python3 - "$T/dev/mmcblk0" << 'PY'
import sys
path = sys.argv[1]
if path.startswith("/dev/"):
    raise SystemExit(1)
with open(path, "r+b") as f:
    f.seek(482)
    f.write(bytes([0x07]))
PY
set +e
timeout 15 sh "$T/run_hw.sh" >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    fail "bad p3 entry was accepted"
fi
grep -q '^error=E-04.01$' "$PF_REPORT" || fail "bad entry was not E-04.01"
if [ -s "$T/mke2fs.args" ] || [ -s "$T/mount.args" ] || [ -s "$T/addp3.args" ]; then
    fail "bad entry reached mkfs, mount, or the helper"
fi
if [ -e "$T/dev/mmcblk0p3" ]; then
    fail "bad entry created a node"
fi
installer_emmc_unchanged || fail "bad entry changed eMMC"

echo 'resume-hw-format' >&2
installer_cleanup
prepare_disk
[ ! -e "$T/dev/mmcblk0p3" ] || fail "node existed before resume"
set +e
timeout 30 sh "$T/run_hw.sh" >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    fail "resume did not finish ($_rc)"
fi
if [ -f "$PF_REPORT" ] && grep -q '^error=' "$PF_REPORT"; then
    fail "resume wrote an error"
fi
[ -e "$T/dev/mmcblk0p3" ] || fail "node was not added"
[ ! -b "$T/dev/mmcblk0p3" ] || fail "node is a real block device"
grep -F -q "$T/dev/mmcblk0" "$T/addp3.args" || fail "helper was not called"
if grep -q mmcblk2 "$T/addp3.args"; then
    fail "helper saw eMMC"
fi
grep -q -- '-s' "$T/mdev.args" || fail "mdev was not called"
grep -F -q "$T/dev/mmcblk0p3" "$T/mknod.args" || fail "mknod path"
grep -q ' b 179 3' "$T/mknod.args" || fail "mknod major/minor"
grep -F -q "$T/dev/mmcblk0p3" "$T/mke2fs.args" || fail "mkfs path"
grep -q -- '-F' "$T/mke2fs.args" || fail "mkfs force"
grep -q -- '-b' "$T/mke2fs.args" || fail "mkfs block"
grep -q 4096 "$T/mke2fs.args" || fail "mkfs block size"
grep -q -- '-L' "$T/mke2fs.args" || fail "mkfs label flag"
grep -q PFBACKUP "$T/mke2fs.args" || fail "mkfs label"
if grep -E -q -- '(^|[[:space:]])-t([[:space:]]|$)' "$T/mke2fs.args"; then
    fail "mkfs passed -t"
fi
grep -F -q "$T/dev/mmcblk0p3" "$T/mount.args" || fail "mount device"
grep -E -q -- '(^|[[:space:]])-t([[:space:]]|$)' "$T/mount.args" || fail "mount type flag"
grep -q ext2 "$T/mount.args" || fail "mount ext2"
grep -q rw "$T/mount.args" || fail "mount mode"
grep -F -q "$T/p3" "$T/mount.args" || fail "mount point"
grep -F -q 'mkfs rc=0' "$PF_LOG" || fail "mkfs rc"
grep -F -q 'p3-resume mkfs' "$PF_LOG" || fail "resume mkfs log"
grep -F -q 'p3-node mknod ok' "$PF_LOG" || fail "mknod log"
installer_emmc_unchanged || fail "resume changed eMMC"

echo 'resume-hw-node-present' >&2
installer_cleanup
installer_setup
mkdir -p "$T/dev"
mv "$T/sd.img" "$T/dev/mmcblk0"
if [ -b "$T/dev/mmcblk0" ]; then
    fail "disk image is a block device"
fi
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/mbr-layout.env"
[ "$PF_P3_START" = 2295808 ] || fail "p3 start"
_p3sz=60038144
_total=$(awk -v a="$PF_P3_START" -v z="$_p3sz" 'BEGIN { printf "%.0f\n", (a + 0) + (z + 0) }')
[ "$_total" = 62333952 ] || fail "sector total"
_bytes=$(awk -v s="$_total" 'BEGIN { printf "%.0f\n", (s + 0) * 512 }')
[ "$_bytes" = 31914983424 ] || fail "byte total"
truncate -s "$_bytes" "$T/dev/mmcblk0"
installer_write_part "$T/dev/mmcblk0" 2 "$PF_P3_START" "$_p3sz" 131 0
python3 - "$T/dev/mmcblk0" "$PF_P3_START" "$_p3sz" << 'PY'
import sys
path, start, size = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
if path.startswith("/dev/"):
    raise SystemExit(1)
off = start * 512 + 1080
with open(path, "r+b") as f:
    f.seek(478)
    ent = f.read(16)
    if ent[0] != 0 or ent[4] != 0x83:
        raise SystemExit("entry flags")
    if int.from_bytes(ent[8:12], "little") != start:
        raise SystemExit("start")
    if int.from_bytes(ent[12:16], "little") != size:
        raise SystemExit("size")
    f.seek(off)
    f.write(bytes([0x04, 0x29]))
    f.seek(off)
    got = f.read(2)
if got != bytes([0x04, 0x29]):
    raise SystemExit("magic")
PY
rm -f "$T/p1/firstboot/backup.done" "$T/p1/firstboot/verify.fail" \
    "$T/p3/MANIFEST.txt" "$T/p3/emmc-user.img.gz" \
    "$T/p3/emmc-user.img.gz.partial"
: > "$T/dev/mmcblk0p3"
if [ -b "$T/dev/mmcblk0p3" ]; then
    fail "node is a real block device"
fi
plant_kernel
plant_mocks
write_runner
dd if="$T/dev/mmcblk0" of="$T/mbr.before" bs=512 count=1 status=none
set +e
timeout 30 sh "$T/run_hw.sh" >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    fail "node-present resume did not finish ($_rc)"
fi
if [ -f "$PF_REPORT" ] && grep -q '^error=' "$PF_REPORT"; then
    fail "node-present resume wrote an error"
fi
if [ -s "$T/addp3.args" ] || [ -s "$T/mdev.args" ] || [ -s "$T/mknod.args" ]; then
    fail "node-present resume created a node"
fi
[ ! -b "$T/dev/mmcblk0p3" ] || fail "node became a block device"
_joined=$(tr '\n' ' ' < "$T/work/mke2fs.argv" | sed 's/ *$//')
_got=$(cat "$T/mke2fs.args")
[ "$_got" = "$_joined $T/dev/mmcblk0p3" ] || fail "mkfs argv $_got"
case " $_got " in
    *" -t "*) fail "mkfs passed -t" ;;
esac
grep -q -- '-F' "$T/mke2fs.args" || fail "mkfs force"
grep -q -- '-b' "$T/mke2fs.args" || fail "mkfs block"
grep -q 4096 "$T/mke2fs.args" || fail "mkfs block size"
grep -q -- '-L' "$T/mke2fs.args" || fail "mkfs label flag"
grep -q PFBACKUP "$T/mke2fs.args" || fail "mkfs label"
grep -E -q -- '(^|[[:space:]])-t([[:space:]]|$)' "$T/mount.args" || fail "mount type flag"
grep -q ext2 "$T/mount.args" || fail "mount ext2"
grep -q rw "$T/mount.args" || fail "mount mode"
grep -F -q "$T/dev/mmcblk0p3" "$T/mount.args" || fail "mount device"
grep -F -q "$T/p3" "$T/mount.args" || fail "mount point"
grep -F -q 'mkfs rc=0' "$PF_LOG" || fail "mkfs rc"
grep -F -q 'p3-resume mkfs' "$PF_LOG" || fail "resume mkfs log"
dd if="$T/dev/mmcblk0" of="$T/mbr.after" bs=512 count=1 status=none
cmp "$T/mbr.before" "$T/mbr.after" >/dev/null || fail "MBR changed"
python3 - "$T/dev/mmcblk0" "$PF_P3_START" << 'PY'
import sys
path, start = sys.argv[1], int(sys.argv[2])
if path.startswith("/dev/"):
    raise SystemExit(1)
with open(path, "rb") as f:
    f.seek(start * 512 + 1080)
    got = f.read(2)
if got != bytes([0x04, 0x29]):
    raise SystemExit("disk magic changed")
PY
_mg=$(dd if="$T/dev/mmcblk0p3" bs=1 skip=1080 count=2 2>/dev/null | od -An -tx1 | tr -d ' \n')
case "$_mg" in
    53ef|53EF) ;;
    *) fail "node magic $_mg" ;;
esac
_hex=$(dd if="$T/dev/mmcblk0p3" bs=1 skip=1144 count=16 2>/dev/null | od -An -tx1 | tr -d ' \n\t' | tr 'A-F' 'a-f')
[ "$_hex" = 50464241434b55500000000000000000 ] || fail "node label"
installer_emmc_unchanged || fail "node-present resume changed eMMC"

echo "test_p3_resume_hw ok"
installer_cleanup
