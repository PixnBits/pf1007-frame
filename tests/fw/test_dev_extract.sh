#!/bin/sh
# Dev extract tool against a synthetic image. No block devices are opened.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
make -C "$ROOT" out/host/fwtool >/dev/null
fix=$(mktemp -d)
trap 'rm -rf "$fix"' EXIT
python3 "$ROOT/tests/fw/make_fixture_emmc.py" "$fix" >/dev/null
export PF_FWTOOL=$ROOT/out/host/fwtool
tool=$ROOT/tools/dev/extract-firmware.sh
before=$(sha256sum "$fix/emmc-user.img" | awk '{ print $1 }')

# (a) raw image
"$tool" "$fix/emmc-user.img" "$fix/out-a" >"$fix/a.out"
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
"$tool" "$fix/emmc-user.img.gz" "$fix/out-b" >"$fix/b.out"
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
"$tool" "$fix/emmc-user.img" "$fix/out-e" --touch-variant other >"$fix/e.out"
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
echo "test_dev_extract ok"
