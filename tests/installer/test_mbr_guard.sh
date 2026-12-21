#!/bin/sh
# MBR fields stay put while partition payloads change. A changed table byte is E-04.
set -eu
unset PF_SD_SECTORS PF_SD_BYTES PF_INSTALLER_TEST PF_FAULT PF_ADDP3 \
    PF_DEV_ROOT PF_MKFS_LOG PF_P3_IMG PF_SD_DEV PF_SD_NAME PF_SYSFS \
    PF_FLIP_OFF PF_RW_MARK PF_KEEP_SD_SECTORS PF_SD_BYTES_FIXED \
    PF_LIB_CASE || true
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "$1" >&2
    cat "$T/err" 2>/dev/null >&2 || true
    cat "$PF_REPORT" 2>/dev/null >&2 || true
    exit 1
}

if grep -n -E 'pf_hash_p124|pf_range_hash' "$ROOT/image/installer/lib/layout.sh"; then
    fail "mounted partition hash remains"
fi
if grep -n -E 'PF_SD_SECTORS[:?]' "$ROOT/image/installer/lib/layout.sh"; then
    fail "layout.sh reads PF_SD_SECTORS"
fi

installer_setup
trap installer_cleanup EXIT
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/mbr-layout.env"
disk=$T/sd.img
export PF_REAL_DD=$(command -v dd)
export PF_RW_OFFS=$T/rw-offs
printf '%s\n' "$PF_P1_START" "$PF_P2_START" "$PF_P4_START" > "$PF_RW_OFFS"
"$PF_REAL_DD" if="$disk" of="$T/mbr.bak" bs=512 count=1 status=none
export PF_MKFS_LOG=$T/mkfs.log
export PF_SD_DEV=$disk
export PF_WORK=$T/work
export PF_LIB=$ROOT/image/installer/lib
export PF_LIB_SRC=$ROOT/image/installer/lib

mkdir -p "$T/bin"
cat > "$T/bin/dd" << 'EOF'
#!/bin/sh
set -eu
real=${PF_REAL_DD:?}
of=
seek=
for a in "$@"; do
    case "$a" in
        of=*) of=${a#of=} ;;
        seek=*) seek=${a#seek=} ;;
    esac
done
if [ -n "$of" ]; then
    case "$of" in
        /dev/*)
            echo "refusing /dev write" >&2
            exit 1
            ;;
    esac
    if [ -b "$of" ]; then
        echo "refusing block write" >&2
        exit 1
    fi
fi
"$real" "$@"
if [ "$seek" = 478 ] && [ -n "${PF_FLIP_OFF:-}" ]; then
    python3 - "$of" "$PF_FLIP_OFF" << 'PY'
import sys
path, off = sys.argv[1], int(sys.argv[2])
if path.startswith("/dev/") or off < 0:
    raise SystemExit(1)
with open(path, "r+b") as f:
    f.seek(off)
    b = f.read(1)
    if len(b) != 1:
        raise SystemExit(1)
    f.seek(off)
    f.write(bytes([b[0] ^ 1]))
PY
fi
if [ "$seek" = 478 ] && [ "${PF_RW_MARK:-}" = 1 ]; then
    python3 - "$of" "${PF_RW_OFFS:?}" << 'PY'
import sys
path, offs = sys.argv[1], sys.argv[2]
if path.startswith("/dev/"):
    raise SystemExit(1)
with open(offs) as src, open(path, "r+b") as f:
    for line in src:
        off = int(line.strip()) * 512
        if off < 512:
            raise SystemExit(1)
        f.seek(off)
        f.write(b"\xa5")
PY
fi
EOF
chmod 755 "$T/bin/dd"

cat > "$T/run_layout.sh" << EOF
#!/bin/sh
set -eu
unset PF_FAULT PF_ADDP3 PF_SD_NAME PF_P3_IMG PF_DEV_ROOT
export PF_INSTALLER_TEST=1
if [ "\${PF_KEEP_SD_SECTORS:-}" != 1 ]; then
    unset PF_SD_SECTORS
fi
export PF_SD_DEV="$disk"
if [ -n "\${PF_SD_BYTES_FIXED:-}" ]; then
    export PF_SD_BYTES=\$PF_SD_BYTES_FIXED
else
    export PF_SD_BYTES=\$(stat -c %s "$disk")
fi
export PF_WORK="$T/work"
export PF_LIB="\${PF_LIB_CASE:-$ROOT/image/installer/lib}"
export PF_P1="$T/p1"
export PF_P3="$T/p3"
export PF_P4="$T/p4"
export PF_REPORT="$PF_REPORT"
export PF_LOG="$PF_LOG"
export PF_SCREEN="$T/screen.txt"
export PF_UI="$PF_UI"
export PF_TRACE_SPOOL="$PF_TRACE_SPOOL"
export PF_SYSFS="$T/sys"
export PF_PROC="$T/proc"
export PF_MKFS_LOG="$PF_MKFS_LOG"
export PATH="$T/bin:\$PATH"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/trace.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/report.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"
pf_layout
EOF
chmod 755 "$T/run_layout.sh"

restore_mbr() {
    "$PF_REAL_DD" if="$T/mbr.bak" of="$disk" bs=512 count=1 conv=notrunc status=none
}

run_layout() {
    : > "$PF_MKFS_LOG"
    rm -f "$PF_REPORT" "$T/screen.txt"
    set +e
    sh "$T/run_layout.sh" >"$T/out" 2>"$T/err"
    _rc=$?
    set -e
    return "$_rc"
}

p3_is_zero() {
    _hx=$("$PF_REAL_DD" if="$disk" bs=1 skip=478 count=16 status=none | od -An -tx1 | tr -d ' \n')
    case "$_hx" in
        00000000000000000000000000000000) return 0 ;;
    esac
    return 1
}

expect_e04_clean() {
    _why=$1
    if run_layout; then
        fail "$_why was accepted"
    fi
    grep -q '^error=E-04.01$' "$PF_REPORT" || fail "$_why was not E-04.01"
    if [ -s "$PF_MKFS_LOG" ]; then
        fail "$_why ran mkfs"
    fi
}

# Payload bytes move during the write. The table fields do not.
echo 'mbr-rw-payload' >&2
restore_mbr
unset PF_FLIP_OFF PF_LIB_CASE PF_SD_BYTES_FIXED
export PF_RW_MARK=1
export PF_KEEP_SD_SECTORS=1
export PF_SD_SECTORS=1
if ! run_layout; then
    fail "payload writes were rejected"
fi
unset PF_RW_MARK PF_KEEP_SD_SECTORS PF_SD_SECTORS
if [ ! -s "$PF_MKFS_LOG" ]; then
    fail "payload writes skipped mkfs"
fi
if [ -f "$PF_REPORT" ] && grep -q '^error=' "$PF_REPORT"; then
    fail "payload writes wrote an error report"
fi
python3 - "$T/mbr.bak" "$disk" "$PF_P1_START" "$PF_P2_START" "$PF_P4_START" "$PF_P3_START" << 'PY'
import struct, sys
bak, now = sys.argv[1], sys.argv[2]
starts = [int(x) for x in sys.argv[3:6]]
p3 = int(sys.argv[6])
b = open(bak, "rb").read(512)
n = open(now, "rb").read(512)
if b[:478] != n[:478] or b[494:] != n[494:]:
    raise SystemExit("MBR changed outside the p3 slot")
ent = n[478:494]
if ent[4] != 0x83 or ent[0] != 0:
    raise SystemExit("p3 entry type/boot")
start, size = struct.unpack_from("<II", ent, 8)
disk = open(now, "rb")
disk.seek(0, 2)
secs = disk.tell() // 512
if start != p3 or size != secs - p3:
    raise SystemExit("p3 start/size %s %s" % (start, size))
for s in starts:
    disk.seek(s * 512)
    if disk.read(1) != b"\xa5":
        raise SystemExit("payload mark missing at %s" % s)
PY

flip_one() {
    _off=$1
    restore_mbr
    unset PF_RW_MARK PF_KEEP_SD_SECTORS PF_SD_SECTORS PF_LIB_CASE PF_SD_BYTES_FIXED
    export PF_FLIP_OFF=$_off
    expect_e04_clean "flip $_off"
    unset PF_FLIP_OFF
}

echo 'mbr-flip-label' >&2
flip_one 440
echo 'mbr-flip-p3' >&2
flip_one 482

echo 'mbr-overlap-disk' >&2
restore_mbr
unset PF_FLIP_OFF PF_RW_MARK PF_KEEP_SD_SECTORS PF_SD_SECTORS PF_LIB_CASE PF_SD_BYTES_FIXED
_ov=$((PF_P3_START - PF_P2_START + 1))
installer_write_part "$disk" 1 "$PF_P2_START" "$_ov" 131 0
expect_e04_clean "on-disk overlap"
p3_is_zero || fail "overlap wrote p3"

echo 'mbr-overlap-config' >&2
restore_mbr
mkdir -p "$T/lib"
sed 's/^PF_P4_SIZE=.*/PF_P4_SIZE=70000/' \
    "$ROOT/image/installer/lib/mbr-layout.env" > "$T/lib/mbr-layout.env"
export PF_LIB_CASE=$T/lib
expect_e04_clean "configured overlap"
unset PF_LIB_CASE
p3_is_zero || fail "configured overlap wrote p3"

echo 'mbr-overflow' >&2
restore_mbr
python3 - "$disk" << 'PY'
import struct, sys
path = sys.argv[1]
if path.startswith("/dev/"):
    raise SystemExit(1)
with open(path, "r+b") as f:
    f.seek(470)
    f.write(struct.pack("<II", 3000000000, 2000000000))
PY
expect_e04_clean "overflow range"
p3_is_zero || fail "overflow wrote p3"

echo 'mbr-too-small' >&2
restore_mbr
export PF_SD_BYTES_FIXED=$((PF_P3_START * 512))
: > "$PF_MKFS_LOG"
rm -f "$PF_REPORT"
if run_layout; then
    fail "too-small card was accepted"
fi
grep -q '^error=E-03.01$' "$PF_REPORT" || fail "too-small was not E-03.01"
if [ -s "$PF_MKFS_LOG" ]; then
    fail "too-small ran mkfs"
fi
p3_is_zero || fail "too-small wrote p3"
unset PF_SD_BYTES_FIXED

echo 'mbr-flip-rest' >&2
_o=441
while [ "$_o" -le 443 ]; do
    flip_one "$_o"
    _o=$((_o + 1))
done
_o=446
while [ "$_o" -le 461 ]; do
    flip_one "$_o"
    _o=$((_o + 1))
done
_o=462
while [ "$_o" -le 477 ]; do
    flip_one "$_o"
    _o=$((_o + 1))
done
_o=478
while [ "$_o" -le 493 ]; do
    if [ "$_o" != 482 ]; then
        flip_one "$_o"
    fi
    _o=$((_o + 1))
done
_o=494
while [ "$_o" -le 511 ]; do
    flip_one "$_o"
    _o=$((_o + 1))
done

bytes=$(stat -c %s "$disk")
psz=$(awk -v b="$bytes" -v a="$PF_P3_START" 'BEGIN { printf "%.0f\n", int(b / 512) - a }')

resume_bad() {
    _why=$1
    restore_mbr
    installer_write_part "$disk" 2 "$PF_P3_START" "$psz" 131 0
    shift
    python3 - "$disk" "$@" << 'PY'
import sys
path = sys.argv[1]
if path.startswith("/dev/"):
    raise SystemExit(1)
with open(path, "r+b") as f:
    args = sys.argv[2:]
    i = 0
    while i < len(args):
        f.seek(int(args[i]))
        f.write(bytes([int(args[i + 1])]))
        i += 2
PY
    expect_e04_clean "$_why"
}

echo 'mbr-resume-type' >&2
resume_bad "resume type" 482 7
echo 'mbr-resume-boot' >&2
resume_bad "resume boot" 478 128
echo 'mbr-resume-chs' >&2
resume_bad "resume chs" 479 1
echo 'mbr-resume-size' >&2
restore_mbr
installer_write_part "$disk" 2 "$PF_P3_START" $((psz - 1)) 131 0
expect_e04_clean "resume short size"
echo 'mbr-resume-huge' >&2
restore_mbr
installer_write_part "$disk" 2 "$PF_P3_START" "$psz" 131 0
python3 - "$disk" << 'PY'
import sys
path = sys.argv[1]
if path.startswith("/dev/"):
    raise SystemExit(1)
with open(path, "r+b") as f:
    f.seek(490)
    f.write(b"\xff\xff\xff\xff")
PY
expect_e04_clean "resume huge size"

echo "test_mbr_guard ok"
installer_cleanup
