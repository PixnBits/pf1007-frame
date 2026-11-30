#!/bin/sh
# Dev extract tool against a synthetic image. No block devices are opened.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"
make -C "$ROOT" out/host/fwtool >/dev/null
fix=$(mktemp -d)
pf_tmp_register "$fix"
trap 'rm -rf "$fix"' EXIT
python3 "$ROOT/tests/fw/make_fixture_emmc.py" "$fix" >/dev/null
export PF_FWTOOL=$ROOT/out/host/fwtool
tool=$ROOT/tools/dev/extract-firmware.sh
before=$(sha256sum "$fix/emmc-user.img" | awk '{ print $1 }')
man_known=$fix/known.sha256
: > "$man_known"
for name in \
    aic_userconfig_8800dc.txt \
    fmacfw_calib_8800dc_h_u02.bin \
    fmacfw_patch_8800dc_h_u02.bin \
    fmacfw_patch_tbl_8800dc_h_u02.bin \
    fw_adid_8800dc_u02h.bin \
    fw_patch_8800dc_u02h.bin \
    fw_patch_table_8800dc_u02h.bin
do
    hash=$(sha256sum "$fix/tree/vendor/modules/$name" | awk '{ print $1 }')
    printf '%s  %s\n' "$hash" "$name" >> "$man_known"
done

# (a) raw image. The known manifest keeps image mode off the unknown-hash error.
PF_FIRMWARE_MANIFEST=$man_known "$tool" "$fix/emmc-user.img" "$fix/out-a" >"$fix/a.out"
after=$(sha256sum "$fix/emmc-user.img" | awk '{ print $1 }')
if [ "$before" != "$after" ]; then
    echo "extract wrote the source image" >&2
    exit 1
fi
for name in \
    aic_userconfig_8800dc.txt \
    fmacfw_calib_8800dc_h_u02.bin \
    fmacfw_patch_8800dc_h_u02.bin \
    fmacfw_patch_tbl_8800dc_h_u02.bin \
    fw_adid_8800dc_u02h.bin \
    fw_patch_8800dc_u02h.bin \
    fw_patch_table_8800dc_u02h.bin
do
    cmp "$fix/out-a/$name" "$fix/tree/vendor/modules/$name"
done
cmp "$fix/out-a/silead/test_variant.fw" "$fix/expected/test_variant.fw"
grep -q '^ctp_name=test_variant$' "$fix/a.out"

# (b) gzip backup
PF_FIRMWARE_MANIFEST=$man_known "$tool" "$fix/emmc-user.img.gz" "$fix/out-b" >"$fix/b.out"
cmp "$fix/out-b/silead/test_variant.fw" "$fix/expected/test_variant.fw"
cmp "$fix/out-b/fw_patch_table_8800dc_u02h.bin" "$fix/tree/vendor/modules/fw_patch_table_8800dc_u02h.bin"
gz_after=$(sha256sum "$fix/emmc-user.img.gz" | awk '{ print $1 }')
gz_line=$(awk '{ print $1 }' "$fix/MANIFEST.txt")
if [ "$gz_after" != "$gz_line" ]; then
    echo "extract wrote the gzip backup" >&2
    exit 1
fi

# Directory form, then (d) on a copy that lacks one required file.
cp -a "$fix/dirform" "$fix/dir-ok"
"$tool" "$fix/dir-ok" "$fix/out-dir" >"$fix/dir.out"
cmp "$fix/out-dir/silead/test_variant.fw" "$fix/expected/test_variant.fw"
cp -a "$fix/dirform" "$fix/dir-miss"
rm -f "$fix/dir-miss/vendor/modules/fw_patch_8800dc_u02h.bin"
set +e
"$tool" "$fix/dir-miss" "$fix/out-d" >"$fix/d.out" 2>"$fix/d.err"
rc=$?
set -e
if [ "$rc" -eq 0 ]; then
    echo "missing wifi file was accepted" >&2
    exit 1
fi
grep -q 'missing required firmware fw_patch_8800dc_u02h.bin' "$fix/d.err"

# (c) unknown hash warns and exits 0. A second known hash is accepted.
mkdir -p "$fix/out-a/silead"
printf 'touch-bytes' > "$fix/out-a/silead/gsl_m86_hd.fw"
man=$fix/manifest.txt
: > "$man"
for name in \
    aic_userconfig_8800dc.txt \
    fmacfw_calib_8800dc_h_u02.bin \
    fmacfw_patch_8800dc_h_u02.bin \
    fmacfw_patch_tbl_8800dc_h_u02.bin \
    fw_adid_8800dc_u02h.bin \
    fw_patch_8800dc_u02h.bin \
    fw_patch_table_8800dc_u02h.bin \
    silead/gsl_m86_hd.fw
do
    hash=$(sha256sum "$fix/out-a/$name" | awk '{ print $1 }')
    printf '%s  %s\n' "$hash" "$name" >> "$man"
done
PF_FIRMWARE_MANIFEST=$man "$ROOT/tools/fw/check-firmware.sh" "$fix/out-a" "$fix/report-ok.txt" \
    >"$fix/c-quiet.out"
if [ -s "$fix/c-quiet.out" ]; then
    echo "known hashes warned" >&2
    cat "$fix/c-quiet.out" >&2
    exit 1
fi
grep -q '^OK$' "$fix/report-ok.txt"
printf X >> "$fix/out-a/fw_adid_8800dc_u02h.bin"
new=$(sha256sum "$fix/out-a/fw_adid_8800dc_u02h.bin" | awk '{ print $1 }')
PF_FIRMWARE_MANIFEST=$man "$ROOT/tools/fw/check-firmware.sh" "$fix/out-a" "$fix/report-warn.txt" \
    >"$fix/c-warn.out"
grep -q -x "WARNING: unknown firmware hash fw_adid_8800dc_u02h.bin $new; continuing" "$fix/c-warn.out"
grep -q -x "WARNING: unknown firmware hash fw_adid_8800dc_u02h.bin $new; continuing" "$fix/report-warn.txt"
printf '%s  %s\n' "$new" fw_adid_8800dc_u02h.bin >> "$man"
PF_FIRMWARE_MANIFEST=$man "$ROOT/tools/fw/check-firmware.sh" "$fix/out-a" "$fix/report-two.txt" \
    >"$fix/c-two.out"
if [ -s "$fix/c-two.out" ]; then
    echo "second known hash warned" >&2
    exit 1
fi

# (e) touch variant override
PF_FIRMWARE_MANIFEST=$man_known "$tool" "$fix/emmc-user.img" "$fix/out-e" --touch-variant other >"$fix/e.out"
cmp "$fix/out-e/silead/other.fw" "$fix/expected/other.fw"
grep -q '^ctp_name=other$' "$fix/e.out"
if [ -e "$fix/out-e/silead/test_variant.fw" ]; then
    echo "override also wrote the default variant" >&2
    exit 1
fi

# (f) devices are refused before the output directory is created
if "$tool" /dev/null "$fix/no-null" >"$fix/f.out" 2>"$fix/f.err"; then
    echo "/dev/null was accepted" >&2
    exit 1
fi
if [ -e "$fix/no-null" ]; then
    echo "refused run created an output directory" >&2
    exit 1
fi
if "$tool" /dev/sda "$fix/no-sda" >"$fix/f.out" 2>"$fix/f.err"; then
    echo "/dev/sda was accepted" >&2
    exit 1
fi
if [ -e "$fix/no-sda" ]; then
    echo "refused run created an output directory" >&2
    exit 1
fi

ln -s /dev/null "$fix/null.link"
if "$tool" "$fix/null.link" "$fix/no-null-link" >"$fix/nl.out" 2>"$fix/nl.err"; then
    echo "symlink to /dev/null was accepted" >&2
    exit 1
fi
grep -q 'refuse device path' "$fix/nl.err"
if [ -e "$fix/no-null-link" ]; then
    echo "device symlink run created an output directory" >&2
    exit 1
fi
if "$tool" /dev/no-such-pf-device "$fix/no-dev" >"$fix/nd.out" 2>"$fix/nd.err"; then
    echo "nonexistent /dev path was accepted" >&2
    exit 1
fi
grep -q 'refuse device path' "$fix/nd.err"
if grep -q 'missing source' "$fix/nd.err"; then
    echo "nonexistent /dev path used a later missing-source error" >&2
    exit 1
fi

if "$tool" "$fix/dir-ok" "$fix/dir-ok" >"$fix/eq.out" 2>"$fix/eq.err"; then
    echo "out == src was accepted" >&2
    exit 1
fi
grep -q 'refuse to write the source' "$fix/eq.err"
if "$tool" "$fix/dir-ok" "$fix/dir-ok/." >"$fix/dot.out" 2>"$fix/dot.err"; then
    echo "out == src/. was accepted" >&2
    exit 1
fi
grep -q 'refuse to write the source' "$fix/dot.err"
if "$tool" "$fix/dir-ok" "$fix/dir-ok/sub" >"$fix/sub.out" 2>"$fix/sub.err"; then
    echo "out inside src was accepted" >&2
    exit 1
fi
grep -q 'refuse to write the source' "$fix/sub.err"
mkdir -p "$fix/outer"
cp -a "$fix/dirform" "$fix/outer/inner"
if "$tool" "$fix/outer/inner" "$fix/outer" >"$fix/inside.out" 2>"$fix/inside.err"; then
    echo "src inside out was accepted" >&2
    exit 1
fi
grep -q 'refuse to write the source' "$fix/inside.err"

real_debugfs=$(command -v debugfs)
dbglog=$fix/debugfs.log
: > "$dbglog"
mkdir -p "$fix/dbgbin"
cat > "$fix/dbgbin/debugfs" << EOF
#!/bin/sh
printf '%s\\n' "\$*" >> '$dbglog'
exec '$real_debugfs' "\$@"
EOF
chmod +x "$fix/dbgbin/debugfs"
PATH="$fix/dbgbin:$PATH" PF_FIRMWARE_MANIFEST=$man_known "$tool" "$fix/emmc-user.img" "$fix/out-dbg" >"$fix/dbg.out"
if [ ! -s "$dbglog" ]; then
    echo "debugfs wrapper was not called" >&2
    exit 1
fi
while IFS= read -r line; do
    case "$line" in
        -c\ *) ;;
        *)
            echo "debugfs call missing -c: $line" >&2
            exit 1
            ;;
    esac
    if ! printf '%s\n' "$line" | grep -q '?offset='; then
        echo "debugfs call missing offset: $line" >&2
        exit 1
    fi
    if printf '%s\n' "$line" | grep -q ' -w'; then
        echo "debugfs call passed -w: $line" >&2
        exit 1
    fi
done < "$dbglog"

# A wifi destination that is already a symlink is replaced. The outside file stays.
printf 'outside-keep\n' > "$fix/outside-wifi"
mkdir -p "$fix/out-link"
ln -s "$fix/outside-wifi" "$fix/out-link/fw_patch_8800dc_u02h.bin"
cp -a "$fix/dirform" "$fix/dir-link"
"$tool" "$fix/dir-link" "$fix/out-link" >"$fix/link.out"
if [ -L "$fix/out-link/fw_patch_8800dc_u02h.bin" ]; then
    echo "wifi destination stayed a symlink" >&2
    exit 1
fi
cmp "$fix/out-link/fw_patch_8800dc_u02h.bin" "$fix/tree/vendor/modules/fw_patch_8800dc_u02h.bin"
printf 'outside-keep\n' | cmp - "$fix/outside-wifi"

# A symlinked output directory is refused before anything is copied.
mkdir -p "$fix/out-real"
printf 'out-keep\n' > "$fix/out-real/marker"
ln -s "$fix/out-real" "$fix/out-sym"
if "$tool" "$fix/dir-link" "$fix/out-sym" >"$fix/os.out" 2>"$fix/os.err"; then
    echo "symlinked output directory was accepted" >&2
    exit 1
fi
grep -q 'refuse symlink' "$fix/os.err"
if [ -e "$fix/out-real/fw_patch_8800dc_u02h.bin" ]; then
    echo "symlinked output directory received a wifi file" >&2
    exit 1
fi
printf 'out-keep\n' | cmp - "$fix/out-real/marker"

# A symlinked silead/ is refused.
mkdir -p "$fix/silead-out" "$fix/silead-real"
printf 'silead-keep\n' > "$fix/silead-real/marker"
ln -s "$fix/silead-real" "$fix/silead-out/silead"
if "$tool" "$fix/dir-link" "$fix/silead-out" >"$fix/sl.out" 2>"$fix/sl.err"; then
    echo "symlinked silead directory was accepted" >&2
    exit 1
fi
grep -q 'refuse symlink' "$fix/sl.err"
if [ -e "$fix/silead-real/fw_patch_8800dc_u02h.bin" ] || [ -e "$fix/silead-real/test_variant.fw" ]; then
    echo "symlinked silead directory was written" >&2
    exit 1
fi
printf 'silead-keep\n' | cmp - "$fix/silead-real/marker"

refuse() {
    _why=$1
    _img=$2
    _pat=$3
    _dir=$fix/no-out
    rm -rf "$_dir"
    if "$tool" "$_img" "$_dir" >"$fix/neg.out" 2>"$fix/neg.err"; then
        echo "$_why was accepted" >&2
        cat "$fix/neg.out" >&2
        exit 1
    fi
    if ! grep -q "$_pat" "$fix/neg.err"; then
        echo "$_why missing '$_pat'" >&2
        cat "$fix/neg.err" >&2
        exit 1
    fi
    if [ -e "$_dir" ]; then
        echo "$_why created an output directory" >&2
        exit 1
    fi
}

refuse "partition start past EOF" "$fix/bad/mbr-start-past.img" "partition exceeds image"
refuse "two logicals overlap" "$fix/bad/mbr-logical-overlap.img" "partition overlap"
refuse "logical overlaps primary" "$fix/bad/mbr-logical-primary.img" "partition overlap"
refuse "logical overlaps EBR" "$fix/bad/mbr-logical-ebr.img" "partition overlap"
refuse "extended chain loop" "$fix/bad/mbr-loop.img" "extended chain loop"
refuse "extended chain too long" "$fix/bad/mbr-chain-long.img" "extended chain too long"
refuse "boot overlaps logical" "$fix/bad/boot-overlap-logical.img" "overlaps partition"
refuse "truncated system" "$fix/bad/trunc-system.img" "past end of image"
refuse "ext4 larger than partition" "$fix/bad/ext4-oversize.img" "ext4 exceeds partition"
refuse "other ext4 label" "$fix/bad/label-other.img" "no ext4 volume named system"
refuse "FAT cluster outside partition" "$fix/bad/fat-outside.img" "outside partition"

python3 "$ROOT/tests/fw/make_fixture_emmc.py" --real "$fix/real" >/dev/null
real_before=$(sha256sum "$fix/real/emmc-user.img" | awk '{ print $1 }')
PF_FIRMWARE_MANIFEST=$man_known "$tool" "$fix/real/emmc-user.img" "$fix/out-real" >"$fix/real.out" 2>"$fix/real.err"
real_after=$(sha256sum "$fix/real/emmc-user.img" | awk '{ print $1 }')
if [ "$real_before" != "$real_after" ]; then
    echo "real-layout extract wrote the source image" >&2
    exit 1
fi
grep -q '^ctp_name=test_variant$' "$fix/real.out"
grep -qx clamped "$fix/real.out"
"$PF_FWTOOL" mbr "$fix/real/emmc-user.img" > "$fix/real-mbr.txt"
cmp "$fix/real-mbr.txt" "$fix/real/mbr-expect.txt"
for name in \
    aic_userconfig_8800dc.txt \
    fmacfw_calib_8800dc_h_u02.bin \
    fmacfw_patch_8800dc_h_u02.bin \
    fmacfw_patch_tbl_8800dc_h_u02.bin \
    fw_adid_8800dc_u02h.bin \
    fw_patch_8800dc_u02h.bin \
    fw_patch_table_8800dc_u02h.bin
do
    cmp "$fix/out-real/$name" "$fix/real/tree/vendor/modules/$name"
done
cmp "$fix/out-real/silead/test_variant.fw" "$fix/real/expected/test_variant.fw"
set -- $(awk '$1 == "fat" { print $2, $3 }' "$fix/real/layout.txt")
if "$PF_FWTOOL" fat "$fix/real/emmc-user.img" script.bin "$1" "$2" \
    >"$fix/real-fat.out" 2>"$fix/real-fat.err"; then
    echo "real-layout FAT contained script.bin" >&2
    exit 1
fi
grep -q 'path not found' "$fix/real-fat.err"
grep -q 'oversized BPB' "$fix/real-fat.err"
if [ -s "$fix/real-fat.out" ]; then
    echo "missing FAT script.bin wrote stdout" >&2
    exit 1
fi

scan=$(mktemp -d)
pf_tmp_register "$scan"
if env -u PF_FIRMWARE_MANIFEST -u PF_ALLOW_UNKNOWN_FIRMWARE TMPDIR="$scan" \
    "$tool" "$fix/bad/extent-next.img" "$fix/no-next" --touch-variant other \
    >"$fix/next.out" 2>"$fix/next.err"; then
    echo "extent into the next partition was accepted" >&2
    exit 1
fi
grep -q 'block map out of range' "$fix/next.err"
if [ -e "$fix/no-next" ]; then
    echo "next-partition extent created an output directory" >&2
    exit 1
fi
if grep -R -q -F -a 'PFMARK-NEXT-PART-BOUND' "$scan" "$fix/next.out" "$fix/next.err" 2>/dev/null; then
    echo "next-partition marker leaked" >&2
    exit 1
fi
rm -rf "$scan"

if env -u PF_FIRMWARE_MANIFEST -u PF_ALLOW_UNKNOWN_FIRMWARE \
    "$tool" "$fix/bad/extent-big.img" "$fix/no-big" --touch-variant other \
    >"$fix/big.out" 2>"$fix/big.err"; then
    echo "oversized inode was accepted" >&2
    exit 1
fi
grep -q 'file is too large' "$fix/big.err"
if [ -e "$fix/no-big" ]; then
    echo "oversized inode created an output directory" >&2
    exit 1
fi

if env -u PF_FIRMWARE_MANIFEST -u PF_ALLOW_UNKNOWN_FIRMWARE \
    "$tool" "$fix/bad/symlink.img" "$fix/no-link-ino" --touch-variant other \
    >"$fix/link-ino.out" 2>"$fix/link-ino.err"; then
    echo "symlink inode was accepted" >&2
    exit 1
fi
grep -q 'not a regular file' "$fix/link-ino.err"
if [ -e "$fix/no-link-ino" ]; then
    echo "symlink inode created an output directory" >&2
    exit 1
fi

if env -u PF_FIRMWARE_MANIFEST -u PF_ALLOW_UNKNOWN_FIRMWARE \
    "$tool" "$fix/emmc-user.img" "$fix/out-unk" >"$fix/unk.out" 2>"$fix/unk.err"; then
    echo "unknown firmware hash was accepted" >&2
    exit 1
fi
grep -qx 'unknown firmware hash' "$fix/unk.err"
if [ -e "$fix/out-unk" ]; then
    echo "unknown firmware hash left an output directory" >&2
    exit 1
fi
if env -u PF_FIRMWARE_MANIFEST -u PF_ALLOW_UNKNOWN_FIRMWARE \
    "$tool" "$fix/emmc-user.img.gz" "$fix/out-unk-gz" >"$fix/unk-gz.out" 2>"$fix/unk-gz.err"; then
    echo "unknown firmware hash in a gzip backup was accepted" >&2
    exit 1
fi
grep -qx 'unknown firmware hash' "$fix/unk-gz.err"
if [ -e "$fix/out-unk-gz" ]; then
    echo "gzip unknown hash left an output directory" >&2
    exit 1
fi
if env -u PF_FIRMWARE_MANIFEST PF_ALLOW_UNKNOWN_FIRMWARE=0 \
    "$tool" "$fix/emmc-user.img" "$fix/out-unk0" >"$fix/unk0.out" 2>"$fix/unk0.err"; then
    echo "PF_ALLOW_UNKNOWN_FIRMWARE=0 was accepted" >&2
    exit 1
fi
grep -qx 'unknown firmware hash' "$fix/unk0.err"

env -u PF_FIRMWARE_MANIFEST PF_ALLOW_UNKNOWN_FIRMWARE=1 \
    "$tool" "$fix/emmc-user.img" "$fix/out-allow" >"$fix/allow.out" 2>"$fix/allow.err"
grep -q 'unknown firmware hash' "$fix/allow.out"
for name in \
    aic_userconfig_8800dc.txt \
    fmacfw_calib_8800dc_h_u02.bin \
    fmacfw_patch_8800dc_h_u02.bin \
    fmacfw_patch_tbl_8800dc_h_u02.bin \
    fw_adid_8800dc_u02h.bin \
    fw_patch_8800dc_u02h.bin \
    fw_patch_table_8800dc_u02h.bin
do
    cmp "$fix/out-allow/$name" "$fix/tree/vendor/modules/$name"
done

mkdir -p "$fix/work dir"
old_tmpdir=${TMPDIR:-}
export TMPDIR="$fix/work dir"
PF_FIRMWARE_MANIFEST=$man_known "$tool" "$fix/emmc-user.img" "$fix/out-space" >"$fix/space.out"
if [ -n "$old_tmpdir" ]; then
    TMPDIR=$old_tmpdir
    export TMPDIR
else
    unset TMPDIR
fi
cmp "$fix/out-space/fw_adid_8800dc_u02h.bin" "$fix/tree/vendor/modules/fw_adid_8800dc_u02h.bin"

refuse "real system past EOF" "$fix/real/trunc-system.img" "past end of image"
refuse "boot bad magic" "$fix/real/neg/bad-magic.img" "bad magic"
refuse "boot bad checksum" "$fix/real/neg/bad-sum.img" "bad checksum"
refuse "boot length past EOF" "$fix/real/neg/past-eof.img" "past end of image"
refuse "boot overlaps partition" "$fix/real/neg/overlap.img" "overlaps partition"
refuse "boot uboot_length" "$fix/real/neg/bad-uboot.img" "bad uboot_length"
refuse "boot bad script" "$fix/real/neg/bad-script.img" "bad section count"

echo "test_dev_extract ok"
