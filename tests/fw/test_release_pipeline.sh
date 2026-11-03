#!/bin/sh
# Docker-free release pipeline: gen.sh, pack-boot.sh, and mk-sd-image.sh
# outer part against an isolated ROOT. Fake docker never builds an SD image.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

pipe=$work/root
make_script_root "$pipe"
mkdir -p "$pipe/out/image" "$pipe/out/image-devconsole" "$pipe/out/frame"

write_fake_docker "$work/bin" "$work/docker.log" "$pipe"
PATH="$work/bin:$PATH"
export PATH

stub_list_sources "$pipe" "$pipe/out/image" "$pipe/out/frame"

write_list() {
    _wl=$1
    mkdir -p "$_wl/initramfs"
    printf '%s\n' \
        'file /lib/firmware/regulatory.db out/image/regulatory.db 644 0 0' \
        'file /lib/firmware/regulatory.db.p7s out/image/regulatory.db.p7s 644 0 0' \
        > "$_wl/initramfs/list.txt"
    printf 'db\n' > "$pipe/out/image/regulatory.db"
    printf 'p7s\n' > "$pipe/out/image/regulatory.db.p7s"
}

write_bins() {
    _wb=$1
    mkdir -p "$_wb"
    for _f in zImage sun8i-a33-pf1007-blindAM.dtb \
        u-boot-sunxi-with-spl.bin fel-sdboot.sunxi; do
        printf 'bin-%s\n' "$_f" > "$_wb/$_f"
    done
}

write_uinitrd() {
    _wu_tree=$1
    _wu_dest=$2
    mkdir -p "$_wu_tree"
    printf 'ok\n' > "$_wu_tree/hello.txt"
    make_uinitrd "$_wu_tree" "$_wu_dest"
}

run_pipe() {
    env -u PF_FIRMWARE_DIR -u PF_NO_FIRMWARE -u PF_DEV_CONSOLE \
        -u PF_DEV_CONSOLE_CONFIRM -u PF_FIRMWARE_CONFIRM \
        "$@"
}

# --- gen.sh: planted manifest name, p1 removed ---
write_list "$pipe/out/image"
printf 'x\n' > "$pipe/out/image/fw_patch_8800dc_u02h.bin"
set +e
run_pipe PF_NO_FIRMWARE=1 PF_GEN_OUT="$pipe/out/image" \
    "$pipe/image/initramfs/gen.sh" >"$work/gen.out" 2>"$work/gen.err"
gen_rc=$?
set -e
if [ "$gen_rc" -eq 0 ]; then
    echo "gen.sh accepted a planted manifest name" >&2
    cat "$work/gen.err" >&2
    exit 1
fi
grep -q 'firmware manifest name' "$work/gen.err"
if [ -e "$pipe/out/image/p1" ]; then
    echo "gen.sh left p1 after a gate failure" >&2
    exit 1
fi
rm -f "$pipe/out/image/fw_patch_8800dc_u02h.bin"

anchor_has "$pipe/image/initramfs/gen.sh" gen-release-manifest 'image_assert_release_manifest'
anchor_has "$pipe/image/initramfs/gen.sh" gen-p1-cleanup 'rm -rf "$OUT/p1"'

# --- pack-boot OUT: planted name in OUT, not in BIN ---
write_bins "$pipe/out/image"
write_list "$pipe/out/image"
write_uinitrd "$work/ui-ok" "$pipe/out/image/uInitrd"
printf 'PF_NO_FIRMWARE=1\nPF_DEV_CONSOLE=0\nPF_BUILD_SHA=x\nSOURCE_DATE_EPOCH=0\n' \
    > "$pipe/out/image/initramfs/pf1007-build"
write_list "$pipe/out/image-devconsole"
write_uinitrd "$work/ui-ok" "$pipe/out/image-devconsole/uInitrd"
cp "$pipe/out/image/initramfs/pf1007-build" "$pipe/out/image-devconsole/initramfs/pf1007-build"
printf '%s\n' "file /lib/foo $work/missing-src.bin 644 0 0" \
    >> "$pipe/out/image-devconsole/initramfs/list.txt"
: > "$work/docker.log"
set +e
run_pipe PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 \
    PF_GEN_OUT="$pipe/out/image-devconsole" \
    "$pipe/image/pack-boot.sh" >"$work/pbo.out" 2>"$work/pbo.err"
pbo_rc=$?
set -e
if [ "$pbo_rc" -eq 0 ]; then
    echo "pack-boot.sh accepted a planted name in OUT" >&2
    cat "$work/pbo.err" >&2
    exit 1
fi
grep -q 'missing list source' "$work/pbo.err"
if [ -e "$pipe/out/image-devconsole/p1" ]; then
    echo "pack-boot left OUT/p1 after a gate failure" >&2
    exit 1
fi
write_list "$pipe/out/image-devconsole"

# --- pack-boot BIN: empty p1/firmware only in BIN, OUT is clean ---
mkdir -p "$pipe/out/image/p1/firmware"
printf 'keep\n' > "$pipe/out/image/p1/marker"
: > "$work/docker.log"
set +e
run_pipe PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 \
    PF_GEN_OUT="$pipe/out/image-devconsole" \
    "$pipe/image/pack-boot.sh" >"$work/pbb.out" 2>"$work/pbb.err"
pbb_rc=$?
set -e
if [ "$pbb_rc" -eq 0 ]; then
    echo "pack-boot.sh accepted p1/firmware in BIN" >&2
    cat "$work/pbb.err" >&2
    exit 1
fi
grep -q 'firmware directory' "$work/pbb.err"
if [ -e "$pipe/out/image-devconsole/p1" ]; then
    echo "pack-boot left OUT/p1 after BIN gate failure" >&2
    exit 1
fi
if [ -e "$pipe/out/image/p1" ]; then
    echo "pack-boot left BIN/p1 after BIN gate failure" >&2
    exit 1
fi

anchor_has "$pipe/image/pack-boot.sh" pack-boot-manifest-out 'image_assert_release_manifest "$OUT"'
anchor_has "$pipe/image/pack-boot.sh" pack-boot-manifest-bin 'image_assert_release_manifest "$BIN"'
anchor_has "$pipe/image/pack-boot.sh" pack-boot-uinitrd-out 'image_assert_release_uinitrd "$OUT/uInitrd"'
anchor_has "$pipe/image/pack-boot.sh" pack-boot-uinitrd-p1 'image_assert_release_uinitrd "$OUT/p1/uInitrd"'
anchor_has "$pipe/image/pack-boot.sh" pack-p1-cleanup 'rm -rf "$OUT/p1"'

# --- pack-boot uInitrd with a manifest name inside ---
mkdir -p "$work/ui-bad"
printf 'x\n' > "$work/ui-bad/fw_patch_8800dc_u02h.bin"
write_uinitrd "$work/ui-bad" "$pipe/out/image-devconsole/uInitrd"
: > "$work/docker.log"
set +e
run_pipe PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 \
    PF_GEN_OUT="$pipe/out/image-devconsole" \
    "$pipe/image/pack-boot.sh" >"$work/pbu.out" 2>"$work/pbu.err"
pbu_rc=$?
set -e
if [ "$pbu_rc" -eq 0 ]; then
    echo "pack-boot.sh accepted a planted uInitrd" >&2
    cat "$work/pbu.err" >&2
    exit 1
fi
grep -q 'firmware manifest name' "$work/pbu.err"
if [ -e "$pipe/out/image-devconsole/p1" ]; then
    echo "pack-boot left p1 after a uInitrd gate failure" >&2
    exit 1
fi

# --- mk-sd-image release gates ---
write_uinitrd "$work/ui-ok" "$pipe/out/image/uInitrd"
mkdir -p "$pipe/out/image/p1" "$pipe/out/image/initramfs"
write_list "$pipe/out/image"
printf 'PF_NO_FIRMWARE=1\nPF_DEV_CONSOLE=0\nPF_BUILD_SHA=x\nSOURCE_DATE_EPOCH=0\n' \
    > "$pipe/out/image/p1/BUILDINFO"
cp "$pipe/out/image/uInitrd" "$pipe/out/image/p1/uInitrd"
mkdir -p "$pipe/out/image/p1/firmware"
: > "$work/docker.log"
set +e
run_pipe PF_NO_FIRMWARE=1 PF_GEN_OUT="$pipe/out/image" \
    "$pipe/image/mk-sd-image.sh" "$pipe/out/image/pf1007-sd.img" \
    >"$work/msd.out" 2>"$work/msd.err"
msd_rc=$?
set -e
if [ "$msd_rc" -eq 0 ]; then
    echo "mk-sd-image accepted a planted name" >&2
    cat "$work/msd.err" >&2
    exit 1
fi
grep -q 'firmware directory' "$work/msd.err"
if grep -q . "$work/docker.log"; then
    echo "mk-sd-image called docker after a gate failure" >&2
    cat "$work/docker.log" >&2
    exit 1
fi
rm -rf "$pipe/out/image/p1/firmware"

printf 'PF_NO_FIRMWARE=1\nPF_DEV_CONSOLE=0\nPF_BUILD_SHA=x\nSOURCE_DATE_EPOCH=0\n' \
    > "$pipe/out/image/p1/BUILDINFO"
printf 'PF_NO_FIRMWARE=0\n' > "$pipe/out/image/p1/BUILDINFO"
: > "$work/docker.log"
set +e
run_pipe PF_NO_FIRMWARE=1 PF_GEN_OUT="$pipe/out/image" \
    "$pipe/image/mk-sd-image.sh" "$pipe/out/image/pf1007-sd.img" \
    >"$work/msd0.out" 2>"$work/msd0.err"
msd0_rc=$?
set -e
if [ "$msd0_rc" -eq 0 ]; then
    echo "mk-sd-image accepted PF_NO_FIRMWARE=0 in BUILDINFO" >&2
    exit 1
fi
grep -q 'release image BUILDINFO names firmware' "$work/msd0.err"
if grep -q . "$work/docker.log"; then
    echo "mk-sd-image called docker on BUILDINFO refusal" >&2
    exit 1
fi

# --- mk-sd-image p1/firmware in a non-devfw tree ---
mkdir -p "$work/sd-fw/p1/firmware" "$pipe/out/sd-fw"
printf 'x\n' > "$work/sd-fw/p1/firmware/foo.bin"
abs=$work/fwdir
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
: > "$work/docker.log"
set +e
run_pipe PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_GEN_OUT="$work/sd-fw" \
    "$pipe/image/mk-sd-image.sh" "$pipe/out/sd-fw/card.img" \
    >"$work/msdfw.out" 2>"$work/msdfw.err"
msdfw_rc=$?
set -e
if [ "$msdfw_rc" -eq 0 ]; then
    echo "mk-sd-image packaged p1/firmware from a temp tree" >&2
    cat "$work/msdfw.err" >&2
    exit 1
fi
grep -q 'refuse to package p1/firmware' "$work/msdfw.err"
if grep -q . "$work/docker.log"; then
    echo "mk-sd-image called docker on p1/firmware refusal" >&2
    exit 1
fi

anchor_has "$pipe/image/mk-sd-image.sh" mk-sd-release-gates 'image_assert_release_uinitrd'
anchor_has "$pipe/image/mk-sd-image.sh" mk-sd-p1-firmware 'refuse to package p1/firmware'

echo "test_release_pipeline ok"
