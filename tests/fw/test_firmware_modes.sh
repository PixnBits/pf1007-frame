#!/bin/sh
# Dev firmware mode and the release default. Docker is not used.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
work=$(mktemp -d)
devfw=$ROOT/out/image-devfw
trap 'rm -rf "$work" "$devfw"' EXIT

abs=$work/fw
mkdir -p "$abs"
for name in \
    aic_userconfig_8800dc.txt \
    fmacfw_calib_8800dc_h_u02.bin \
    fmacfw_patch_8800dc_h_u02.bin \
    fmacfw_patch_tbl_8800dc_h_u02.bin \
    fw_adid_8800dc_u02h.bin \
    fw_patch_8800dc_u02h.bin \
    fw_patch_table_8800dc_u02h.bin
do
    printf 'bytes-%s\n' "$name" > "$abs/$name"
done

run_sh() {
    env -u PF_DEV_CONSOLE -u PF_DEV_CONSOLE_CONFIRM -u PF_GEN_OUT -u PF_GEN_REL \
        -u PF_FIRMWARE_DIR -u PF_NO_FIRMWARE \
        "$@" sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT"
}

if run_sh PF_FIRMWARE_DIR="$abs" PF_NO_FIRMWARE=1 >"$work/both.out" 2>"$work/both.err"; then
    echo "common.sh allowed PF_FIRMWARE_DIR with PF_NO_FIRMWARE" >&2
    exit 1
fi
grep -q 'PF_FIRMWARE_DIR and PF_NO_FIRMWARE cannot be set together' "$work/both.err"
if run_sh PF_FIRMWARE_DIR="$abs" PF_NO_FIRMWARE= >"$work/empty.out" 2>"$work/empty.err"; then
    echo "common.sh allowed an empty PF_NO_FIRMWARE" >&2
    exit 1
fi
grep -q 'PF_FIRMWARE_DIR and PF_NO_FIRMWARE cannot be set together' "$work/empty.err"
if run_sh PF_NO_FIRMWARE=2 >"$work/two.out" 2>"$work/two.err"; then
    echo "PF_NO_FIRMWARE=2 was allowed" >&2
    exit 1
fi
grep -q 'PF_NO_FIRMWARE=1 is the only mode' "$work/two.err"
if run_sh PF_FIRMWARE_DIR=rel/fw >"$work/rel.out" 2>"$work/rel.err"; then
    echo "relative PF_FIRMWARE_DIR was allowed" >&2
    exit 1
fi
grep -q 'PF_FIRMWARE_DIR must be an absolute path' "$work/rel.err"

if env -u PF_FIRMWARE_DIR -u PF_NO_FIRMWARE -u PF_GEN_OUT -u PF_DEV_CONSOLE \
    make -C "$ROOT" -n image-gen PF_FIRMWARE_DIR="$abs" PF_NO_FIRMWARE=1 \
    >"$work/make-both.out" 2>"$work/make-both.err"; then
    echo "make allowed PF_FIRMWARE_DIR with PF_NO_FIRMWARE" >&2
    exit 1
fi
grep -q 'PF_FIRMWARE_DIR and PF_NO_FIRMWARE cannot be set together' "$work/make-both.err"

env -u PF_FIRMWARE_DIR -u PF_NO_FIRMWARE -u PF_GEN_OUT -u PF_DEV_CONSOLE \
    make -C "$ROOT" -n image-gen PF_FIRMWARE_DIR="$abs" >"$work/make-dev.out"
if ! grep -F "PF_GEN_OUT='$ROOT/out/image-devfw'" "$work/make-dev.out" >/dev/null; then
    echo "dev mode does not name out/image-devfw" >&2
    cat "$work/make-dev.out" >&2
    exit 1
fi
if grep -F "PF_GEN_OUT='$ROOT/out/image'" "$work/make-dev.out" >/dev/null; then
    echo "dev mode names out/image" >&2
    exit 1
fi
env -u PF_FIRMWARE_DIR -u PF_NO_FIRMWARE -u PF_GEN_OUT \
    make -C "$ROOT" -n image-gen PF_FIRMWARE_DIR="$abs" PF_DEV_CONSOLE=1 \
    >"$work/make-both-dev.out"
if ! grep -F "PF_GEN_OUT='$ROOT/out/image-devconsole-devfw'" "$work/make-both-dev.out" >/dev/null; then
    echo "dev console firmware mode does not name out/image-devconsole-devfw" >&2
    exit 1
fi

rm -rf "$devfw"
env -u PF_NO_FIRMWARE -u PF_GEN_OUT -u PF_DEV_CONSOLE -u PF_DEV_CONSOLE_CONFIRM \
    PF_FIRMWARE_DIR="$abs" \
    "$ROOT/image/initramfs/gen.sh" >"$work/gen.out" 2>"$work/gen.err"
grep -q 'DEV FIRMWARE BUILD: contains vendor firmware. Never publish.' "$work/gen.err"
grep -q '^PF_NO_FIRMWARE=0$' "$devfw/p1/BUILDINFO"
grep -q '^PF_FIRMWARE=dev-supplied$' "$devfw/p1/BUILDINFO"
grep -q '^PF_NO_FIRMWARE=0$' "$devfw/initramfs/pf1007-build"
for name in \
    aic_userconfig_8800dc.txt \
    fmacfw_calib_8800dc_h_u02.bin \
    fmacfw_patch_8800dc_h_u02.bin \
    fmacfw_patch_tbl_8800dc_h_u02.bin \
    fw_adid_8800dc_u02h.bin \
    fw_patch_8800dc_u02h.bin \
    fw_patch_table_8800dc_u02h.bin
do
    cmp "$abs/$name" "$devfw/p1/firmware/$name"
done
if [ -d "$ROOT/out/image/p1/firmware" ]; then
    echo "dev gen wrote out/image/p1/firmware" >&2
    exit 1
fi
env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_GEN_OUT="$devfw" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"; image_assert_no_firmware "$PF_GEN_OUT" 0' \
    sh "$ROOT" >"$work/exempt.out" 2>"$work/exempt.err"
printf 'x\n' > "$devfw/p1/stray.fw"
if env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_GEN_OUT="$devfw" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"; image_assert_no_firmware "$PF_GEN_OUT" 0' \
    sh "$ROOT" >"$work/stray.out" 2>"$work/stray.err"; then
    echo "firmware outside p1/firmware was accepted" >&2
    exit 1
fi
rm -f "$devfw/p1/stray.fw"

# pack-boot.sh deletes p1 and rebuilds it. The helper must put the files back.
rm -rf "$devfw/p1"
mkdir -p "$devfw/p1"
env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_GEN_OUT="$devfw" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"; image_install_dev_firmware "$2"' \
    sh "$ROOT" "$devfw" >"$work/recopy.out" 2>"$work/recopy.err"
for name in \
    aic_userconfig_8800dc.txt \
    fmacfw_calib_8800dc_h_u02.bin \
    fmacfw_patch_8800dc_h_u02.bin \
    fmacfw_patch_tbl_8800dc_h_u02.bin \
    fw_adid_8800dc_u02h.bin \
    fw_patch_8800dc_u02h.bin \
    fw_patch_table_8800dc_u02h.bin
do
    cmp "$abs/$name" "$devfw/p1/firmware/$name"
done

env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$work/release" \
    "$ROOT/image/initramfs/gen.sh" >"$work/rel.out"
if [ -e "$work/release/p1/firmware" ]; then
    echo "release gen created p1/firmware" >&2
    exit 1
fi
grep -q '^PF_NO_FIRMWARE=1$' "$work/release/p1/BUILDINFO"
if grep -q '^PF_FIRMWARE=' "$work/release/p1/BUILDINFO"; then
    echo "release BUILDINFO names firmware" >&2
    exit 1
fi
lines=$(wc -l < "$work/release/p1/BUILDINFO" | tr -d ' ')
if [ "$lines" != 4 ]; then
    echo "release BUILDINFO has $lines lines" >&2
    exit 1
fi
grep -q '/usr/bin/fwtool' "$work/release/initramfs/list.txt"

rm -f "$abs/fw_patch_8800dc_u02h.bin"
if env -u PF_NO_FIRMWARE -u PF_DEV_CONSOLE PF_FIRMWARE_DIR="$abs" \
    PF_GEN_OUT="$work/missing" \
    "$ROOT/image/initramfs/gen.sh" >"$work/miss.out" 2>"$work/miss.err"; then
    echo "dev gen allowed a missing wifi file" >&2
    exit 1
fi
echo "test_firmware_modes ok"
