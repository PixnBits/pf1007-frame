#!/bin/sh
# Resume must not mkfs p3. Missing mountpoint directory is not a format trigger.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

# Production-like: PF_P3 unset, files live at PF_BACKUP_MP.
echo 'p3-resume-prod' >&2
installer_setup
trap installer_cleanup EXIT
installer_run >/dev/null 2>"$T/err" || true
if [ ! -f "$T/p3/emmc-user.img.gz" ] || [ ! -f "$T/p1/firstboot/backup.done" ]; then
    echo "first run did not write backup" >&2
    cat "$T/err" >&2
    exit 1
fi
gz1=$(sha256sum "$T/p3/emmc-user.img.gz" | awk '{ print $1 }')
done1=$(cat "$T/p1/firstboot/backup.done")
echo keep-me > "$T/p3/keep-me"
export PF_MKFS_LOG=$T/mkfs.log
: > "$PF_MKFS_LOG"
unset PF_P3
export PF_BACKUP_MP=$T/p3
installer_run >/dev/null 2>"$T/err2" || true
if [ -s "$PF_MKFS_LOG" ]; then
    echo "resume mkfs'd p3" >&2
    cat "$PF_MKFS_LOG" >&2
    exit 1
fi
gz2=$(sha256sum "$T/p3/emmc-user.img.gz" | awk '{ print $1 }')
done2=$(cat "$T/p1/firstboot/backup.done")
if [ "$gz1" != "$gz2" ] || [ "$done1" != "$done2" ]; then
    echo "backup did not survive resume" >&2
    exit 1
fi
if [ "$(cat "$T/p3/keep-me")" != keep-me ]; then
    echo "keep-me was destroyed" >&2
    exit 1
fi
installer_emmc_unchanged

# Missing mountpoint + existing PFBACKUP image: layout must not mkfs.
echo 'p3-resume-missing-mp' >&2
installer_cleanup
installer_setup
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/mbr-layout.env"
installer_write_part "$T/sd.img" 2 "$PF_P3_START" $((PF_SD_SECTORS - PF_P3_START)) 131 0
# Plant ext magic on the SD p3 payload so resume sees a filesystem.
python3 - "$T/sd.img" "$PF_P3_START" << 'PY'
import sys
img, start = sys.argv[1], int(sys.argv[2])
off = start * 512 + 1080
with open(img, "r+b") as f:
    f.seek(off)
    f.write(bytes([0x53, 0xEF]))
PY
mkdir -p "$T/p3src"
printf 'survive\n' > "$T/p3src/keep"
mke2fs -q -F -t ext4 -L PFBACKUP -d "$T/p3src" "$T/p3.ext4" 1M >/dev/null
img_before=$(sha256sum "$T/p3.ext4" | awk '{ print $1 }')
export PF_P3_IMG=$T/p3.ext4
export PF_MKFS_LOG=$T/mkfs.log
: > "$PF_MKFS_LOG"
unset PF_P3
export PF_P3=$T/missing-mp
export PF_SD_DEV=$T/sd.img
export PF_WORK=$T/work
export PF_LIB=$ROOT/image/installer/lib
export PF_SD_BYTES=$(stat -c %s "$T/sd.img")
# shellcheck disable=SC1091
. "$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "$PF_LIB/layout.sh"
pf_layout
if [ -s "$PF_MKFS_LOG" ]; then
    echo "missing mountpoint triggered mkfs" >&2
    cat "$PF_MKFS_LOG" >&2
    exit 1
fi
img_after=$(sha256sum "$T/p3.ext4" | awk '{ print $1 }')
if [ "$img_before" != "$img_after" ]; then
    echo "p3 filesystem image was rewritten" >&2
    exit 1
fi
if ! debugfs -R 'cat /keep' "$T/p3.ext4" 2>/dev/null | grep -q survive; then
    echo "ext4 marker missing after resume layout" >&2
    exit 1
fi

# p3 slot written, no magic, no markers: mkfs then continue.
echo 'p3-resume-empty-mkfs' >&2
installer_cleanup
installer_setup
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/mbr-layout.env"
installer_write_part "$T/sd.img" 2 "$PF_P3_START" $((PF_SD_SECTORS - PF_P3_START)) 131 0
export PF_P3_IMG=$T/p3.empty
export PF_MKFS_LOG=$T/mkfs.log
: > "$PF_MKFS_LOG"
unset PF_P3
export PF_BACKUP_MP=$T/p3
export PF_SD_DEV=$T/sd.img
export PF_WORK=$T/work
export PF_LIB=$ROOT/image/installer/lib
export PF_SD_BYTES=$(stat -c %s "$T/sd.img")
rm -f "$T/p1/firstboot/backup.done" "$T/p1/firstboot/verify.fail"
mkdir -p "$T/bin"
installer_busybox_mke2fs_stub "$T/bin/mke2fs"
export PF_MKE2FS_STUB_MODE=ok
export PF_MKE2FS_STUB_LOG=$T/mke2fs.args
: > "$PF_MKE2FS_STUB_LOG"
_saved_path=$PATH
export PATH="$T/bin:$PATH"
# shellcheck disable=SC1091
. "$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "$PF_LIB/layout.sh"
pf_layout
export PATH="$_saved_path"
unset PF_MKE2FS_STUB_MODE PF_MKE2FS_STUB_LOG
if [ ! -s "$PF_MKFS_LOG" ]; then
    echo "empty p3 slot did not mkfs" >&2
    exit 1
fi
_mg=$(dd if="$T/p3.empty" bs=1 skip=1080 count=2 2>/dev/null | od -An -tx1 | tr -d ' \n')
case "$_mg" in
    53ef|53EF) ;;
    *)
        echo "empty mkfs did not write ext magic ($_mg)" >&2
        exit 1
        ;;
esac
set --
while IFS= read -r _arg; do
    [ -n "$_arg" ] || continue
    set -- "$@" "$_arg"
done < "$PF_WORK/mke2fs.argv"
if [ "$(cat "$T/mke2fs.args")" != "$* $T/p3.empty" ]; then
    echo "mkfs argv is not pf_mke2fs_backup_argv" >&2
    cat "$T/mke2fs.args" >&2
    exit 1
fi

# No magic, but backup.done: do not mkfs (conservative).
echo 'p3-resume-marker-no-magic' >&2
installer_cleanup
installer_setup
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/mbr-layout.env"
installer_write_part "$T/sd.img" 2 "$PF_P3_START" $((PF_SD_SECTORS - PF_P3_START)) 131 0
printf 'deadbeef\n' > "$T/p1/firstboot/backup.done"
export PF_MKFS_LOG=$T/mkfs.log
: > "$PF_MKFS_LOG"
unset PF_P3
export PF_BACKUP_MP=$T/p3
export PF_SD_DEV=$T/sd.img
export PF_WORK=$T/work
export PF_LIB=$ROOT/image/installer/lib
export PF_SD_BYTES=$(stat -c %s "$T/sd.img")
# shellcheck disable=SC1091
. "$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "$PF_LIB/layout.sh"
pf_layout
if [ -s "$PF_MKFS_LOG" ]; then
    echo "backup.done did not block mkfs" >&2
    cat "$PF_MKFS_LOG" >&2
    exit 1
fi

# Partial gz without magic: do not mkfs.
echo 'p3-resume-partial' >&2
installer_cleanup
installer_setup
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/mbr-layout.env"
installer_write_part "$T/sd.img" 2 "$PF_P3_START" $((PF_SD_SECTORS - PF_P3_START)) 131 0
printf 'partial\n' > "$T/p3/emmc-user.img.gz.partial"
export PF_MKFS_LOG=$T/mkfs.log
: > "$PF_MKFS_LOG"
unset PF_P3
export PF_BACKUP_MP=$T/p3
export PF_P3=$T/p3
export PF_SD_DEV=$T/sd.img
export PF_WORK=$T/work
export PF_LIB=$ROOT/image/installer/lib
export PF_SD_BYTES=$(stat -c %s "$T/sd.img")
# shellcheck disable=SC1091
. "$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "$PF_LIB/layout.sh"
pf_layout
if [ -s "$PF_MKFS_LOG" ]; then
    echo "partial backup was reformatted" >&2
    exit 1
fi

echo "test_p3_resume ok"
installer_cleanup
