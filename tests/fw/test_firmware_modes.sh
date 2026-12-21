#!/bin/sh
# Dev firmware mode and the release default. Docker is not used.
# Never creates or deletes $ROOT/out/image-devfw or image-devconsole-devfw.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"
work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/bin"
printf '%s\n' '#!/bin/sh' 'echo fake-docker >&2' 'exit 1' > "$work/bin/docker"
chmod +x "$work/bin/docker"
PATH="$work/bin:$PATH"
export PATH

snap_dev_dirs() {
    _tag=$1
    for _d in image-devfw image-devconsole-devfw; do
        _p=$ROOT/out/$_d
        if [ -e "$_p" ] || [ -L "$_p" ]; then
            printf 'PRESENT\n' > "$work/state-$_tag-$_d"
            find "$_p" -print | LC_ALL=C sort > "$work/snap-$_tag-$_d"
        else
            printf 'ABSENT\n' > "$work/state-$_tag-$_d"
            : > "$work/snap-$_tag-$_d"
        fi
    done
}

snap_dev_dirs before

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
        -u PF_FIRMWARE_DIR -u PF_NO_FIRMWARE -u PF_FIRMWARE_CONFIRM \
        -u PF_RESOLVE_CHECK_ONLY -u PF_PACK_CHECK_ONLY \
        "$@" sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT"
}

want_fail() {
    _wf_rc=$1
    _wf_err=$2
    _wf_msg=$3
    _wf_why=$4
    if [ "$_wf_rc" -eq 0 ]; then
        echo "$_wf_why" >&2
        cat "$_wf_err" >&2
        exit 1
    fi
    if ! grep -q "$_wf_msg" "$_wf_err"; then
        echo "$_wf_why" >&2
        cat "$_wf_err" >&2
        exit 1
    fi
}

if run_sh PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 PF_NO_FIRMWARE=1 \
    >"$work/both.out" 2>"$work/both.err"; then
    echo "common.sh allowed PF_FIRMWARE_DIR with PF_NO_FIRMWARE" >&2
    exit 1
fi
grep -q 'PF_FIRMWARE_DIR and PF_NO_FIRMWARE cannot be set together' "$work/both.err"
if run_sh PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 PF_NO_FIRMWARE= \
    >"$work/empty.out" 2>"$work/empty.err"; then
    echo "common.sh allowed an empty PF_NO_FIRMWARE" >&2
    exit 1
fi
grep -q 'PF_FIRMWARE_DIR and PF_NO_FIRMWARE cannot be set together' "$work/empty.err"
if run_sh PF_NO_FIRMWARE=2 >"$work/two.out" 2>"$work/two.err"; then
    echo "PF_NO_FIRMWARE=2 was allowed" >&2
    exit 1
fi
grep -q 'PF_NO_FIRMWARE=1 is the only mode' "$work/two.err"
if run_sh PF_FIRMWARE_DIR=rel/fw PF_FIRMWARE_CONFIRM=1 >"$work/rel.out" 2>"$work/rel.err"; then
    echo "relative PF_FIRMWARE_DIR was allowed" >&2
    exit 1
fi
grep -q 'PF_FIRMWARE_DIR must be an absolute path' "$work/rel.err"

if run_sh PF_FIRMWARE_DIR="$abs" >"$work/noconfirm.out" 2>"$work/noconfirm.err"; then
    echo "common.sh allowed PF_FIRMWARE_DIR without confirm" >&2
    exit 1
fi
grep -q 'pass PF_FIRMWARE_DIR on the make command line' "$work/noconfirm.err"

if env -u PF_FIRMWARE_DIR -u PF_NO_FIRMWARE -u PF_GEN_OUT -u PF_DEV_CONSOLE \
    make -C "$ROOT" -n image-gen PF_FIRMWARE_DIR="$abs" PF_NO_FIRMWARE=1 \
    >"$work/make-both.out" 2>"$work/make-both.err"; then
    echo "make allowed PF_FIRMWARE_DIR with PF_NO_FIRMWARE" >&2
    exit 1
fi
grep -q 'PF_FIRMWARE_DIR and PF_NO_FIRMWARE cannot be set together' "$work/make-both.err"

if env -u PF_FIRMWARE_DIR -u PF_NO_FIRMWARE -u PF_FIRMWARE_CONFIRM \
    PF_FIRMWARE_DIR="$abs" \
    make -C "$ROOT" -n image-gen \
    >"$work/make-env.out" 2>"$work/make-env.err"; then
    echo "make allowed environment PF_FIRMWARE_DIR" >&2
    exit 1
fi
grep -q 'pass PF_FIRMWARE_DIR on the make command line' "$work/make-env.err"

env -u PF_FIRMWARE_DIR -u PF_NO_FIRMWARE -u PF_GEN_OUT -u PF_DEV_CONSOLE \
    make -C "$ROOT" -n image-gen PF_FIRMWARE_DIR="$abs" >"$work/make-dev.out"
if ! grep -F "PF_GEN_OUT='$ROOT/out/image-devfw'" "$work/make-dev.out" >/dev/null; then
    echo "dev mode does not name out/image-devfw" >&2
    cat "$work/make-dev.out" >&2
    exit 1
fi
if ! grep -F "PF_FIRMWARE_CONFIRM='1'" "$work/make-dev.out" >/dev/null; then
    echo "command-line PF_FIRMWARE_DIR did not confirm" >&2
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

devfw=$work/devfw
stub_list_sources "$ROOT" "$devfw"
env -u PF_NO_FIRMWARE -u PF_GEN_OUT -u PF_DEV_CONSOLE -u PF_DEV_CONSOLE_CONFIRM \
    PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 PF_GEN_OUT="$devfw" \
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
env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 PF_GEN_OUT="$devfw" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"; image_assert_no_firmware "$PF_GEN_OUT" 0' \
    sh "$ROOT" >"$work/exempt.out" 2>"$work/exempt.err"
printf 'x\n' > "$devfw/p1/stray.fw"
if env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 PF_GEN_OUT="$devfw" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"; image_assert_no_firmware "$PF_GEN_OUT" 0' \
    sh "$ROOT" >"$work/stray.out" 2>"$work/stray.err"; then
    echo "firmware outside p1/firmware was accepted" >&2
    exit 1
fi
rm -f "$devfw/p1/stray.fw"

mkdir -p "$work/other/p1/firmware"
printf 'x\n' > "$work/other/p1/firmware/foo.bin"
if env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 PF_GEN_OUT="$devfw" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"; image_assert_no_firmware "$2" 0' \
    sh "$ROOT" "$work/other" >"$work/other.out" 2>"$work/other.err"; then
    echo "p1/firmware exemption leaked to another root" >&2
    exit 1
fi

# pack-boot.sh deletes p1 and rebuilds it. The helper must put the files back.
rm -rf "$devfw/p1"
mkdir -p "$devfw/p1"
env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 PF_GEN_OUT="$devfw" \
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

h1=$(printf 'x\n' | sha256sum | awk '{ print $1 }')
h2=$(printf 'y\n' | sha256sum | awk '{ print $1 }')
printf '%s  %s\n' "$h1" '../x' > "$work/bad.man"
printf '%s  %s\n' "$h2" '/abs' >> "$work/bad.man"
mkdir -p "$work/idf-out"
if env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 PF_GEN_OUT="$devfw" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"; image_install_dev_firmware "$2" "$3"' \
    sh "$ROOT" "$work/idf-out" "$work/bad.man" >"$work/idf.out" 2>"$work/idf.err"; then
    echo "bad firmware names were accepted" >&2
    exit 1
fi
grep -q 'bad firmware name' "$work/idf.err"
if [ -e "$work/idf-out/p1" ]; then
    echo "bad firmware names wrote p1" >&2
    exit 1
fi

stub_list_sources "$ROOT" "$work/release"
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
if [ "$lines" != 8 ]; then
    echo "release BUILDINFO has $lines lines" >&2
    exit 1
fi
if ! grep -q '^PF_VERSION=' "$work/release/p1/BUILDINFO"; then
    echo "release BUILDINFO missing PF_VERSION" >&2
    exit 1
fi
if ! grep -q '^PF_BUILD_NUM=0$' "$work/release/p1/BUILDINFO"; then
    echo "release BUILDINFO missing PF_BUILD_NUM=0" >&2
    exit 1
fi
if ! grep -q '^PF_EMMC_BOOT0=uboot$' "$work/release/p1/BUILDINFO"; then
    echo "release BUILDINFO missing PF_EMMC_BOOT0=uboot" >&2
    exit 1
fi
if ! grep -q '/usr/bin/fwtool' "$work/release/initramfs/list.txt"; then
    echo "release list.txt missing fwtool" >&2
    exit 1
fi
for _upd in /usr/sbin/pf1007-apply /usr/sbin/fw_printenv /usr/sbin/fw_setenv \
    /etc/fw_env.config /usr/share/pf1007/update-pub.pem \
    /usr/share/pfboot/boot-emmc.cmd /usr/lib/pf1007/pf-update-commit.sh
do
    if ! grep -q "$_upd" "$work/release/initramfs/list.txt"; then
        echo "release list.txt missing $_upd" >&2
        exit 1
    fi
done
if grep -q '/run/pf-p1' "$work/release/initramfs/list.txt"; then
    echo "release list.txt contains /run/pf-p1" >&2
    exit 1
fi
if env -u PF_FIRMWARE_DIR PF_BUILD_NUM=01 PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$work/badnum" "$ROOT/image/initramfs/gen.sh" \
    >"$work/badnum.out" 2>"$work/badnum.err"; then
    echo "PF_BUILD_NUM=01 was accepted" >&2
    exit 1
fi
grep -q 'PF_BUILD_NUM must be a decimal integer' "$work/badnum.err"

rm -f "$abs/fw_patch_8800dc_u02h.bin"
mkdir -p "$work/missing"
printf 'u-boot-emmc-fixture\n' > "$work/missing/u-boot-emmc.bin"
if env -u PF_NO_FIRMWARE -u PF_DEV_CONSOLE PF_FIRMWARE_DIR="$abs" \
    PF_FIRMWARE_CONFIRM=1 PF_GEN_OUT="$work/missing" \
    "$ROOT/image/initramfs/gen.sh" >"$work/miss.out" 2>"$work/miss.err"; then
    echo "dev gen allowed a missing wifi file" >&2
    exit 1
fi

if env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_GEN_OUT="$ROOT/out/image" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT" \
    >"$work/devimg.out" 2>"$work/devimg.err"; then
    echo "dev firmware was allowed to write out/image" >&2
    exit 1
fi
grep -q 'dev firmware build must not write out/image' "$work/devimg.err"

if env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_GEN_OUT="$ROOT/out/./image" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT" \
    >"$work/dotimg.out" 2>"$work/dotimg.err"; then
    echo "out/./image was not canonicalized to out/image" >&2
    exit 1
fi
grep -q 'dev firmware build must not write out/image' "$work/dotimg.err"

if env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_GEN_OUT="$ROOT/out//image" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT" \
    >"$work/slashimg.out" 2>"$work/slashimg.err"; then
    echo "out//image was not canonicalized to out/image" >&2
    exit 1
fi
grep -q 'dev firmware build must not write out/image' "$work/slashimg.err"

if env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_GEN_OUT="$ROOT/out/image/" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT" \
    >"$work/trail.out" 2>"$work/trail.err"; then
    echo "trailing slash out/image/ was allowed" >&2
    exit 1
fi
grep -q 'dev firmware build must not write out/image' "$work/trail.err"

if env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 \
    PF_GEN_OUT="$ROOT/out/image-devconsole" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT" \
    >"$work/devcon.out" 2>"$work/devcon.err"; then
    echo "dev firmware was allowed to write out/image-devconsole" >&2
    exit 1
fi
grep -q 'dev firmware build must not write out/image-devconsole' "$work/devcon.err"

if env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_GEN_OUT="$ROOT/out/image-devfw" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT" \
    >"$work/reldevfw.out" 2>"$work/reldevfw.err"; then
    echo "release was allowed to write out/image-devfw" >&2
    exit 1
fi
grep -q 'release build must not write out/image-devfw' "$work/reldevfw.err"

if env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_GEN_OUT="$ROOT/out/image-devconsole-devfw" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT" \
    >"$work/relboth.out" 2>"$work/relboth.err"; then
    echo "release was allowed to write out/image-devconsole-devfw" >&2
    exit 1
fi
grep -q 'release build must not write out/image-devconsole-devfw' "$work/relboth.err"

if env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 \
    PF_GEN_OUT="$ROOT/out/image" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT" \
    >"$work/conimg.out" 2>"$work/conimg.err"; then
    echo "dev console was allowed to write out/image" >&2
    exit 1
fi
grep -q 'dev console build must not write out/image' "$work/conimg.err"

if env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$ROOT/out/image-devconsole" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT" \
    >"$work/relcon.out" 2>"$work/relcon.err"; then
    echo "release was allowed to write out/image-devconsole" >&2
    exit 1
fi
grep -q 'release build must not write out/image-devconsole' "$work/relcon.err"

# Nested script re-sources common.sh in a child. Dev mode must not export
# PF_NO_FIRMWARE, so the child does not see a caller-supplied pair.
if ! env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_GEN_OUT="$work/nested-out" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"; sh -c "ROOT=$ROOT; . \"$ROOT/image/common.sh\""' \
    sh "$ROOT" >"$work/nested.out" 2>"$work/nested.err"; then
    echo "nested source of common.sh failed" >&2
    cat "$work/nested.err" >&2
    exit 1
fi

# Symlink refusals use an isolated ROOT so the live out/ is not touched.
fake=$work/fake
make_script_root "$fake"
mkdir -p "$work/out-target"
ln -s "$work/out-target" "$fake/out"
if env -u PF_NO_FIRMWARE -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$fake" \
    >"$work/symout.out" 2>"$work/symout.err"; then
    echo "symlink out/ was allowed" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/symout.err"

fake2=$work/fake2
make_script_root "$fake2"
mkdir -p "$fake2/out/other"
ln -s "$work/out-target" "$fake2/out/image"
if env -u PF_NO_FIRMWARE -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 \
    PF_GEN_OUT="$fake2/out/other" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$fake2" \
    >"$work/symimg.out" 2>"$work/symimg.err"; then
    echo "symlink out/image was allowed" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/symimg.err"

fake3=$work/fake3
make_script_root "$fake3"
mkdir -p "$fake3/out/image"
ln -s "$work/out-target" "$fake3/out/image-devconsole"
if env -u PF_NO_FIRMWARE -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$fake3" \
    >"$work/symcon.out" 2>"$work/symcon.err"; then
    echo "symlink out/image-devconsole was allowed" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/symcon.err"

fake4=$work/fake4
make_script_root "$fake4"
mkdir -p "$fake4/out/image"
ln -s "$work/out-target" "$fake4/out/image-devfw"
if env -u PF_NO_FIRMWARE -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$fake4" \
    >"$work/symfw.out" 2>"$work/symfw.err"; then
    echo "symlink out/image-devfw was allowed" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/symfw.err"

fake5=$work/fake5
make_script_root "$fake5"
mkdir -p "$fake5/out/image"
ln -s "$work/out-target" "$fake5/out/image-devconsole-devfw"
if env -u PF_NO_FIRMWARE -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$fake5" \
    >"$work/symboth.out" 2>"$work/symboth.err"; then
    echo "symlink out/image-devconsole-devfw was allowed" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/symboth.err"

mkdir -p "$work/real-gen"
ln -s "$work/real-gen" "$work/link-gen"
if env -u PF_NO_FIRMWARE -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 \
    PF_GEN_OUT="$work/link-gen" \
    sh -c 'ROOT=$1; . "$ROOT/image/common.sh"' sh "$ROOT" \
    >"$work/symgen.out" 2>"$work/symgen.err"; then
    echo "symlink PF_GEN_OUT was allowed" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/symgen.err"

if env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_GEN_OUT="$work/pack-other" \
    "$ROOT/image/initramfs/pack.sh" >"$work/pack.out" 2>"$work/pack.err"; then
    echo "pack.sh allowed a temp output dir" >&2
    exit 1
fi
grep -q 'image initramfs pack uses out/image' "$work/pack.err"

if env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 \
    PF_GEN_OUT="$work/release" \
    "$ROOT/image/mk-sd-image.sh" "$ROOT/out/image/pf1007-sd.img" \
    >"$work/mksd-con.out" 2>"$work/mksd-con.err"; then
    echo "mk-sd-image allowed a release target in dev console mode" >&2
    exit 1
fi
grep -q 'dev console image must not be written to out/image/pf1007-sd.img' "$work/mksd-con.err"

if env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$work/release" \
    "$ROOT/image/mk-sd-image.sh" "$ROOT/out/image-devconsole/pf1007-sd.img" \
    >"$work/mksd-relcon.out" 2>"$work/mksd-relcon.err"; then
    echo "mk-sd-image allowed a devconsole target in release mode" >&2
    exit 1
fi
grep -q 'release image must not be written to out/image-devconsole/pf1007-sd.img' "$work/mksd-relcon.err"

if env -u PF_NO_FIRMWARE PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_GEN_OUT="$devfw" \
    "$ROOT/image/mk-sd-image.sh" "$ROOT/out/image/pf1007-sd.img" \
    >"$work/mksd-dev.out" 2>"$work/mksd-dev.err"; then
    echo "mk-sd-image allowed a release target in dev firmware mode" >&2
    exit 1
fi
grep -q 'dev firmware image must not be written to out/image/pf1007-sd.img' "$work/mksd-dev.err"

if env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_GEN_OUT="$work/release" \
    "$ROOT/image/mk-sd-image.sh" "$ROOT/out/image-devfw/pf1007-sd.img" \
    >"$work/mksd-rel.out" 2>"$work/mksd-rel.err"; then
    echo "mk-sd-image allowed a devfw target in release mode" >&2
    exit 1
fi
grep -q 'release image must not be written to out/image-devfw/pf1007-sd.img' "$work/mksd-rel.err"

if env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_GEN_OUT="$work/release" \
    "$ROOT/image/mk-sd-image.sh" "$ROOT/out/image-devconsole-devfw/pf1007-sd.img" \
    >"$work/mksd-rel2.out" 2>"$work/mksd-rel2.err"; then
    echo "mk-sd-image allowed a devconsole-devfw target in release mode" >&2
    exit 1
fi
grep -q 'release image must not be written to out/image-devconsole-devfw/pf1007-sd.img' "$work/mksd-rel2.err"

# Each named refusal runs on its own. The check-only hooks do not write.
set +e
env -u PF_FIRMWARE_DIR PF_PACK_CHECK_ONLY=1 PF_DEV_CONSOLE=1 \
    PF_GEN_OUT="$ROOT/out/image" \
    "$ROOT/image/initramfs/pack.sh" >"$work/pk1.out" 2>"$work/pk1.err"
pk1=$?
env -u PF_FIRMWARE_DIR PF_PACK_CHECK_ONLY=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$ROOT/out/image-devconsole" \
    "$ROOT/image/initramfs/pack.sh" >"$work/pk2.out" 2>"$work/pk2.err"
pk2=$?
env -u PF_FIRMWARE_DIR PF_PACK_CHECK_ONLY=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$ROOT/out/image-devfw" \
    "$ROOT/image/initramfs/pack.sh" >"$work/pk3.out" 2>"$work/pk3.err"
pk3=$?
env -u PF_FIRMWARE_DIR PF_PACK_CHECK_ONLY=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$ROOT/out/image-devconsole-devfw" \
    "$ROOT/image/initramfs/pack.sh" >"$work/pk4.out" 2>"$work/pk4.err"
pk4=$?
run_sh PF_RESOLVE_CHECK_ONLY=1 PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_GEN_OUT="$ROOT/out/image" >"$work/rs1.out" 2>"$work/rs1.err"
rs1=$?
run_sh PF_RESOLVE_CHECK_ONLY=1 PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 \
    PF_GEN_OUT="$ROOT/out/image-devconsole" >"$work/rs2.out" 2>"$work/rs2.err"
rs2=$?
run_sh PF_RESOLVE_CHECK_ONLY=1 PF_NO_FIRMWARE=1 \
    PF_GEN_OUT="$ROOT/out/image-devfw" >"$work/rs3.out" 2>"$work/rs3.err"
rs3=$?
run_sh PF_RESOLVE_CHECK_ONLY=1 PF_NO_FIRMWARE=1 \
    PF_GEN_OUT="$ROOT/out/image-devconsole-devfw" >"$work/rs4.out" 2>"$work/rs4.err"
rs4=$?
env PF_GEN_REL=out/nope "$ROOT/image/mk-sd-image.sh" --check-rel-gen \
    >"$work/rg.out" 2>"$work/rg.err"
rg=$?
set -e
want_fail "$pk1" "$work/pk1.err" 'dev build must not pack out/image' \
    'pack allowed a dev build of out/image'
want_fail "$pk2" "$work/pk2.err" 'release build must not pack out/image-devconsole' \
    'pack allowed a release build of out/image-devconsole'
want_fail "$pk3" "$work/pk3.err" 'release build must not pack out/image-devfw' \
    'pack allowed a release build of out/image-devfw'
want_fail "$pk4" "$work/pk4.err" 'release build must not pack out/image-devconsole-devfw' \
    'pack allowed a release build of out/image-devconsole-devfw'
want_fail "$rs1" "$work/rs1.err" 'dev firmware build must not resolve to out/image' \
    'resolve allowed dev firmware at out/image'
want_fail "$rs2" "$work/rs2.err" 'dev firmware build must not resolve to out/image-devconsole' \
    'resolve allowed dev firmware at out/image-devconsole'
want_fail "$rs3" "$work/rs3.err" 'release build must not resolve to out/image-devfw' \
    'resolve allowed a release build at out/image-devfw'
want_fail "$rs4" "$work/rs4.err" 'release build must not resolve to out/image-devconsole-devfw' \
    'resolve allowed a release build at out/image-devconsole-devfw'
want_fail "$rg" "$work/rg.err" 'refuse PF_GEN_REL=' \
    'inner rel allowlist allowed out/nope'
env -u PF_FIRMWARE_DIR PF_PACK_CHECK_ONLY=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$ROOT/out/image" \
    "$ROOT/image/initramfs/pack.sh" >"$work/pkok.out" 2>"$work/pkok.err"
run_sh PF_RESOLVE_CHECK_ONLY=1 PF_NO_FIRMWARE=1 \
    PF_GEN_OUT="$ROOT/out/image" >"$work/rsok.out" 2>"$work/rsok.err"
env PF_GEN_REL=out/image "$ROOT/image/mk-sd-image.sh" --check-rel-gen \
    >"$work/rgok.out" 2>"$work/rgok.err"

anchor_has "$ROOT/image/initramfs/pack.sh" pack-image-dev 'dev build must not pack out/image'
anchor_has "$ROOT/image/initramfs/pack.sh" pack-devconsole 'must not pack out/image-devconsole'
anchor_has "$ROOT/image/initramfs/pack.sh" pack-devfw 'must not pack out/image-devfw'
anchor_has "$ROOT/image/initramfs/pack.sh" pack-devconsole-devfw 'must not pack out/image-devconsole-devfw'
anchor_has "$ROOT/image/common.sh" resolve-devfw-image 'must not resolve to out/image'
anchor_has "$ROOT/image/common.sh" resolve-devfw-devconsole 'must not resolve to out/image-devconsole'
anchor_has "$ROOT/image/common.sh" resolve-release-devfw 'must not resolve to out/image-devfw'
anchor_has "$ROOT/image/common.sh" resolve-release-devconsole-devfw 'must not resolve to out/image-devconsole-devfw'
anchor_has "$ROOT/image/mk-sd-image.sh" mk-sd-inner-rel-gen 'refuse PF_GEN_REL='

snap_dev_dirs after
for _d in image-devfw image-devconsole-devfw; do
    if ! cmp "$work/state-before-$_d" "$work/state-after-$_d"; then
        echo "test changed existence of out/$_d" >&2
        exit 1
    fi
    if ! cmp "$work/snap-before-$_d" "$work/snap-after-$_d"; then
        echo "test changed contents of out/$_d" >&2
        exit 1
    fi
done

echo "test_firmware_modes ok"
