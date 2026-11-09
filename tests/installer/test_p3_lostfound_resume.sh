#!/bin/sh
# Card already has an ext2 PFBACKUP at p3. The mount holds only lost+found
# and there are no backup markers. Resume skips mkfs, mounts, and reaches pass 1.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"

fail() {
    printf '%s\n' "$1" >&2
    cat "$T/err" 2>/dev/null >&2 || true
    cat "$T/out" 2>/dev/null >&2 || true
    cat "$PF_LOG" 2>/dev/null >&2 || true
    cat "$T/screen.txt" 2>/dev/null >&2 || true
    exit 1
}

installer_build
installer_setup
trap installer_cleanup EXIT

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/mbr-layout.env"
_p3sz=$((PF_SD_SECTORS - PF_P3_START))
installer_write_part "$T/sd.img" 2 "$PF_P3_START" "$_p3sz" 131 0

mke2fs -q -F -t ext2 -b 4096 -L PFBACKUP "$T/p3.ext2" 8192

python3 - "$T/sd.img" "$T/p3.ext2" "$PF_P3_START" << 'PY'
import sys
sd_path, ext_path, start = sys.argv[1], sys.argv[2], int(sys.argv[3])
if sd_path.startswith("/dev/") or ext_path.startswith("/dev/"):
    raise SystemExit("refusing /dev")
blob = open(ext_path, "rb").read()
off = start * 512
with open(sd_path, "r+b") as fh:
    fh.seek(off)
    fh.write(blob)
    fh.seek(off + 1080)
    magic = fh.read(2)
    fh.seek(off + 1144)
    label = fh.read(16)
if magic != bytes([0x53, 0xEF]):
    raise SystemExit("magic %r" % magic)
if label != b"PFBACKUP" + bytes(8):
    raise SystemExit("label %r" % label)
PY

python3 - "$T/p3.ext2" << 'PY'
import subprocess, sys
out = subprocess.check_output(
    ["debugfs", "-R", "ls -p /", sys.argv[1]],
    text=True, stderr=subprocess.DEVNULL,
)
names = []
for line in out.splitlines():
    line = line.strip().rstrip("/")
    if not line:
        continue
    names.append(line.split("/")[-1])
extra = [n for n in names if n not in (".", "..", "lost+found")]
if "lost+found" not in names or extra:
    raise SystemExit("listing %s" % names)
PY

rm -rf "$T/backup"
mkdir -p "$T/backup/lost+found"
_before=$(find "$T/backup" -mindepth 1 -printf '%P\n' | sort)
[ "$_before" = "lost+found" ] || fail "mount dir is not only lost+found"

rm -f "$T/p1/firstboot/backup.done" "$T/p1/firstboot/verify.fail" \
    "$T/p1/firstboot/firmware.done" \
    "$T/p3/MANIFEST.txt" "$T/p3/emmc-user.img.gz" "$T/p3/emmc-user.img.gz.partial"

_mbr=$(dd if="$T/emmc.img" bs=1 skip=510 count=2 2>/dev/null | LC_ALL=C od -An -tx1 | tr -d ' \t\n')
[ "$_mbr" = "55aa" ] || fail "fixture MBR is $_mbr"
_eg=$(dd if="$T/emmc.img" bs=1 skip=8196 count=8 2>/dev/null || true)
[ "$_eg" = "eGON.BT0" ] || fail "fixture eGON missing"

unset PF_P3
export PF_BACKUP_MP=$T/backup
export PF_MKFS_LOG=$T/mkfs.log
: > "$PF_MKFS_LOG"
PF_TEST_BLOCK_NODES="$PF_EMMC_NODE
$PF_BOOT0_NODE
$PF_BOOT1_NODE"
export PF_TEST_BLOCK_NODES

set +e
installer_run >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    fail "resume exited $_rc"
fi
if [ -s "$PF_MKFS_LOG" ]; then
    fail "resume mkfs'd p3"
fi
if grep -F -q 'mkfs start' "$PF_LOG" || grep -F -q 'p3-resume mkfs' "$PF_LOG"; then
    fail "resume logged mkfs"
fi
if grep -F -q 'E-02' "$T/screen.txt" "$PF_LOG" "$T/err"; then
    fail "resume hit E-02"
fi
grep -F -q 'pass1 sha=' "$PF_LOG" || fail "pass 1 did not finish"
[ -f "$T/backup/emmc-user.img.gz" ] || fail "pass 1 did not write the backup"
[ -d "$T/backup/lost+found" ] || fail "lost+found was removed"
if [ -f "$T/p3/emmc-user.img.gz" ]; then
    fail "backup was written outside the mount"
fi
installer_emmc_unchanged || fail "eMMC image changed"

python3 - "$T/sd.img" "$PF_P3_START" << 'PY'
import sys
sd_path, start = sys.argv[1], int(sys.argv[2])
if sd_path.startswith("/dev/"):
    raise SystemExit("refusing /dev")
off = start * 512
with open(sd_path, "rb") as fh:
    fh.seek(off + 1080)
    magic = fh.read(2)
    fh.seek(off + 1144)
    label = fh.read(16)
if magic != bytes([0x53, 0xEF]):
    raise SystemExit("magic changed")
if label != b"PFBACKUP" + bytes(8):
    raise SystemExit("label changed")
PY

echo "test_p3_lostfound_resume ok"
