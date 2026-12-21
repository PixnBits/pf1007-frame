#!/bin/sh
# Docker-free release pipeline: gen.sh, pack-boot.sh, and mk-sd-image.sh
# outer part against an isolated ROOT. Fake docker never builds an SD image.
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
        sun8i-a33-pf1007-installer-ro.dtb \
        sun8i-a33-pf1007-emmc.dtb \
        u-boot-sunxi-with-spl.bin fel-sdboot.sunxi; do
        printf 'bin-%s\n' "$_f" > "$_wb/$_f"
    done
    printf 'bootcmd=run distro_bootcmd\n' > "$_wb/sd-uboot-initial-env"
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
        -u PF_RESOLVE_CHECK_ONLY -u PF_PACK_CHECK_ONLY -u PF_TEST_P1_UINITRD \
        "$@"
}

real_cp=$(PATH=/usr/bin:/bin command -v cp)
cat > "$work/bin/cp" << EOF
#!/bin/sh
dest=
for a in "\$@"; do
    dest=\$a
done
case "\$dest" in
    */p1/uInitrd)
        if [ -n "\${PF_TEST_P1_UINITRD:-}" ]; then
            exec '$real_cp' -f "\$PF_TEST_P1_UINITRD" "\$dest"
        fi
        ;;
esac
exec '$real_cp' "\$@"
EOF
chmod +x "$work/bin/cp"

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
mkdir -p "$work/sd-fw/p1/firmware"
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
    "$pipe/image/mk-sd-image.sh" "$work/sd-fw/card.img" \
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

prep_release_tree() {
    _pr=$1
    rm -rf "$_pr/p1" "$_pr/initramfs" "$_pr/sd-p2" "$_pr/sd-work"
    mkdir -p "$_pr/p1" "$_pr/initramfs"
    write_bins "$pipe/out/image"
    write_list "$_pr"
    write_uinitrd "$work/ui-ok" "$_pr/uInitrd"
    cp "$_pr/uInitrd" "$_pr/p1/uInitrd"
    printf 'boot\n' > "$_pr/p1/boot.scr"
    printf 'PF_NO_FIRMWARE=1\nPF_DEV_CONSOLE=0\nPF_BUILD_SHA=x\nSOURCE_DATE_EPOCH=0\n' \
        > "$_pr/p1/BUILDINFO"
    printf 'PF_NO_FIRMWARE=1\nPF_DEV_CONSOLE=0\nPF_BUILD_SHA=x\nSOURCE_DATE_EPOCH=0\n' \
        > "$_pr/initramfs/pf1007-build"
}

closed_sd() {
    _cs_why=$1
    _cs_msg=$2
    _cs_rc=$3
    _cs_err=$4
    _cs_img=$5
    if [ "$_cs_rc" -eq 0 ]; then
        echo "$_cs_why" >&2
        cat "$_cs_err" >&2
        exit 1
    fi
    if ! grep -q "$_cs_msg" "$_cs_err"; then
        echo "$_cs_why" >&2
        cat "$_cs_err" >&2
        exit 1
    fi
    if grep -q . "$work/docker.log"; then
        echo "$_cs_why called docker" >&2
        cat "$work/docker.log" >&2
        exit 1
    fi
    if [ -n "$_cs_img" ] && [ -e "$_cs_img" ]; then
        echo "$_cs_why wrote an image" >&2
        exit 1
    fi
}

run_release_sd() {
    _rr_img=$1
    _rr_out=$2
    _rr_err=$3
    : > "$work/docker.log"
    set +e
    run_pipe PF_NO_FIRMWARE=1 PF_GEN_OUT="$pipe/out/image" \
        "$pipe/image/mk-sd-image.sh" "$_rr_img" >"$_rr_out" 2>"$_rr_err"
    _rr_rc=$?
    set -e
    printf '%s\n' "$_rr_rc"
}

devhide=$work/dev-hide
rm -rf "$devhide"
mkdir -p "$devhide/firmware"
printf 'x\n' > "$devhide/firmware/x.bin"

# Release p1 symlink pointing at a tree that holds firmware.
prep_release_tree "$pipe/out/image"
rm -rf "$pipe/out/image/p1"
ln -s "$devhide" "$pipe/out/image/p1"
lp1=$(run_release_sd "$pipe/out/image/pf1007-sd.img" "$work/lp1.out" "$work/lp1.err")
closed_sd "release p1 symlink was packaged" "refuse symlink" "$lp1" \
    "$work/lp1.err" "$pipe/out/image/pf1007-sd.img"
printf 'x\n' | cmp - "$devhide/firmware/x.bin"
if [ ! -L "$pipe/out/image/p1" ]; then
    echo "release p1 symlink was replaced" >&2
    exit 1
fi

prep_release_tree "$pipe/out/image"
printf 'z\n' > "$work/z-out"
ln -s "$work/z-out" "$pipe/out/image/p1/zImage"
lz=$(run_release_sd "$pipe/out/image/pf1007-sd.img" "$work/lz.out" "$work/lz.err")
closed_sd "p1/zImage symlink was packaged" "refuse symlink" "$lz" \
    "$work/lz.err" "$pipe/out/image/pf1007-sd.img"
printf 'z\n' | cmp - "$work/z-out"

prep_release_tree "$pipe/out/image"
mkdir -p "$work/fw-link"
printf 'f\n' > "$work/fw-link/x.bin"
ln -s "$work/fw-link" "$pipe/out/image/p1/firmware"
lf=$(run_release_sd "$pipe/out/image/pf1007-sd.img" "$work/lf.out" "$work/lf.err")
closed_sd "p1/firmware symlink was packaged" "refuse symlink" "$lf" \
    "$work/lf.err" "$pipe/out/image/pf1007-sd.img"
printf 'f\n' | cmp - "$work/fw-link/x.bin"

prep_release_tree "$pipe/out/image"
mkfifo "$pipe/out/image/p1/fifo"
lff=$(run_release_sd "$pipe/out/image/pf1007-sd.img" "$work/lff.out" "$work/lff.err")
closed_sd "p1 fifo was packaged" "refuse non-regular" "$lff" \
    "$work/lff.err" "$pipe/out/image/pf1007-sd.img"

prep_release_tree "$pipe/out/image"
mkdir -p "$pipe/out/image/sd-p2"
mkfifo "$pipe/out/image/sd-p2/fifo"
lsf=$(run_release_sd "$pipe/out/image/pf1007-sd.img" "$work/lsf.out" "$work/lsf.err")
closed_sd "sd-p2 fifo was packaged" "refuse non-regular" "$lsf" \
    "$work/lsf.err" "$pipe/out/image/pf1007-sd.img"

prep_release_tree "$pipe/out/image"
mv "$pipe/out/image/initramfs" "$work/init-real"
ln -s "$work/init-real" "$pipe/out/image/initramfs"
lin=$(run_release_sd "$pipe/out/image/pf1007-sd.img" "$work/lin.out" "$work/lin.err")
closed_sd "initramfs symlink was packaged" "refuse symlink" "$lin" \
    "$work/lin.err" "$pipe/out/image/pf1007-sd.img"

prep_release_tree "$pipe/out/image"
mkdir -p "$work/sdp2-real"
printf 'p\n' > "$work/sdp2-real/marker"
ln -s "$work/sdp2-real" "$pipe/out/image/sd-p2"
lsp=$(run_release_sd "$pipe/out/image/pf1007-sd.img" "$work/lsp.out" "$work/lsp.err")
closed_sd "sd-p2 symlink was packaged" "refuse symlink" "$lsp" \
    "$work/lsp.err" "$pipe/out/image/pf1007-sd.img"
printf 'p\n' | cmp - "$work/sdp2-real/marker"

prep_release_tree "$pipe/out/image"
mkdir -p "$work/sdw-real"
printf 'w\n' > "$work/sdw-real/marker"
ln -s "$work/sdw-real" "$pipe/out/image/sd-work"
lsw=$(run_release_sd "$pipe/out/image/pf1007-sd.img" "$work/lsw.out" "$work/lsw.err")
closed_sd "sd-work symlink was packaged" "refuse symlink" "$lsw" \
    "$work/lsw.err" "$pipe/out/image/pf1007-sd.img"
printf 'w\n' | cmp - "$work/sdw-real/marker"

# Dev mode: the outer link check is what stops packaging. Release gates do not run.
prep_release_tree "$pipe/out/image-devfw"
rm -rf "$pipe/out/image-devfw/p1"
ln -s "$devhide" "$pipe/out/image-devfw/p1"
: > "$work/docker.log"
rm -f "$pipe/out/image-devfw/pf1007-sd.img"
set +e
run_pipe PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_GEN_OUT="$pipe/out/image-devfw" \
    "$pipe/image/mk-sd-image.sh" "$pipe/out/image-devfw/pf1007-sd.img" \
    >"$work/ld.out" 2>"$work/ld.err"
ld=$?
set -e
closed_sd "dev p1 symlink was packaged" "refuse symlink" "$ld" \
    "$work/ld.err" "$pipe/out/image-devfw/pf1007-sd.img"

# Dev firmware targets outside the dev output directory.
prep_release_tree "$pipe/out/image-devfw"
rm -f "$pipe/out/image/other.img" "$pipe/out/image/sub/x.img" \
    "$pipe/out/image-devconsole/x.img"
rm -rf "$pipe/out/image/sub" "$pipe/out/image-devconsole"
for _bad in \
    "$pipe/out/image/other.img" \
    "$pipe/out/image/sub/x.img" \
    "$pipe/out/image-devconsole/x.img"
do
    : > "$work/docker.log"
    set +e
    run_pipe PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
        PF_GEN_OUT="$pipe/out/image-devfw" \
        "$pipe/image/mk-sd-image.sh" "$_bad" >"$work/bd.out" 2>"$work/bd.err"
    bd=$?
    set -e
    closed_sd "dev target $_bad was accepted" \
        "dev firmware image must not be written under a release output" \
        "$bd" "$work/bd.err" "$_bad"
done
if [ -d "$pipe/out/image/sub" ] || [ -d "$pipe/out/image-devconsole" ]; then
    echo "refused dev target created a directory" >&2
    exit 1
fi

rm -rf "$pipe/out/image-devfw/sub"
: > "$work/docker.log"
set +e
run_pipe PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_GEN_OUT="$pipe/out/image-devfw" \
    "$pipe/image/mk-sd-image.sh" "$pipe/out/image-devfw/sub/x.img" \
    >"$work/bsub.out" 2>"$work/bsub.err"
bsub=$?
set -e
closed_sd "dev target in a subdirectory was accepted" \
    "dev firmware image must be in the dev output directory" \
    "$bsub" "$work/bsub.err" "$pipe/out/image-devfw/sub/x.img"
if [ -d "$pipe/out/image-devfw/sub" ]; then
    echo "refused dev subdirectory was created" >&2
    exit 1
fi

set +e
(
    # shellcheck disable=SC1091
    . "$pipe/image/gates.sh"
    pf_refuse_dev_sd_prefix "$pipe/out/image/other.img" \
        "$pipe/out/image" "$pipe/out/image-devconsole"
) >"$work/px.out" 2>"$work/px.err"
px=$?
set -e
if [ "$px" -eq 0 ]; then
    echo "prefix check allowed a release path" >&2
    exit 1
fi
grep -q 'dev firmware image must not be written under a release output' "$work/px.err"

prep_release_tree "$pipe/out/image-devfw"
: > "$work/docker.log"
set +e
run_pipe PF_FIRMWARE_DIR="$abs" PF_FIRMWARE_CONFIRM=1 \
    PF_GEN_OUT="$pipe/out/image-devfw" \
    "$pipe/image/mk-sd-image.sh" >"$work/devok.out" 2>"$work/devok.err"
devok=$?
set -e
if [ "$devok" -ne 0 ]; then
    echo "default dev target failed" >&2
    cat "$work/devok.err" >&2
    exit 1
fi
grep -q -- '--inner' "$work/docker.log"

prep_release_tree "$pipe/out/image"
rm -f "$pipe/out/image/linked.img" "$pipe/out/image/linked2.img" "$pipe/out/image/fifo.img"
: > "$work/docker.log"
set +e
run_pipe PF_NO_FIRMWARE=1 PF_GEN_OUT="$pipe/out/image" \
    "$pipe/image/mk-sd-image.sh" "$pipe/out/image/pf1007-sd.img" \
    >"$work/relok.out" 2>"$work/relok.err"
relok=$?
set -e
if [ "$relok" -ne 0 ]; then
    echo "release sd outer part failed" >&2
    cat "$work/relok.err" >&2
    exit 1
fi
grep -q -- '--inner' "$work/docker.log"

printf 'keep\n' > "$work/sd-referent"
ln -s "$work/sd-referent" "$pipe/out/image/linked.img"
lraw=$(run_release_sd "$pipe/out/image/linked.img" "$work/lraw.out" "$work/lraw.err")
closed_sd "symlink sd target was accepted" "refuse special file" "$lraw" \
    "$work/lraw.err" ""
printf 'keep\n' | cmp - "$work/sd-referent"
ln -s "$work/sd-referent" "$pipe/out/image/linked2.img"
lraw2=$(run_release_sd "$pipe/out/image/linked2.img/" "$work/lraw2.out" "$work/lraw2.err")
closed_sd "slash-stripped symlink sd target was accepted" "refuse special file" \
    "$lraw2" "$work/lraw2.err" ""
printf 'keep\n' | cmp - "$work/sd-referent"
rm -f "$pipe/out/image/linked.img" "$pipe/out/image/linked2.img"
mkfifo "$pipe/out/image/fifo.img"
lfifo=$(run_release_sd "$pipe/out/image/fifo.img" "$work/lfifo.out" "$work/lfifo.err")
closed_sd "fifo sd target was accepted" "refuse non-regular" "$lfifo" \
    "$work/lfifo.err" ""
rm -f "$pipe/out/image/fifo.img"

# gen.sh refuses an initramfs symlink before it writes through the link.
rm -rf "$pipe/out/image/initramfs" "$pipe/out/image/p1" "$work/outside-init"
mkdir -p "$work/outside-init"
printf 'marker\n' > "$work/outside-init/marker"
ln -s "$work/outside-init" "$pipe/out/image/initramfs"
set +e
run_pipe PF_NO_FIRMWARE=1 PF_GEN_OUT="$pipe/out/image" \
    "$pipe/image/initramfs/gen.sh" >"$work/gl.out" 2>"$work/gl.err"
gl=$?
set -e
if [ "$gl" -eq 0 ]; then
    echo "gen.sh followed an initramfs symlink" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/gl.err"
if [ -e "$work/outside-init/init" ]; then
    echo "gen.sh wrote through an initramfs symlink" >&2
    exit 1
fi
printf 'marker\n' | cmp - "$work/outside-init/marker"

# pack-boot refuses a p1 symlink before rm -rf replaces it.
prep_release_tree "$pipe/out/image"
rm -rf "$pipe/out/image/p1"
mkdir -p "$work/p1-keep"
printf 'm\n' > "$work/p1-keep/marker"
ln -s "$work/p1-keep" "$pipe/out/image/p1"
set +e
run_pipe PF_NO_FIRMWARE=1 PF_GEN_OUT="$pipe/out/image" \
    "$pipe/image/pack-boot.sh" >"$work/pb.out" 2>"$work/pb.err"
pb=$?
set -e
if [ "$pb" -eq 0 ]; then
    echo "pack-boot followed a p1 symlink" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/pb.err"
if [ ! -L "$pipe/out/image/p1" ]; then
    echo "pack-boot removed a p1 symlink before refusing it" >&2
    exit 1
fi
printf 'm\n' | cmp - "$work/p1-keep/marker"

mkdir -p "$work/after-tree"
ln -s "$work/p1-keep" "$work/after-tree/p1"
set +e
run_pipe PF_NO_FIRMWARE=1 \
    "$pipe/image/pack-boot.sh" --check-links "$work/after-tree" \
    >"$work/pa.out" 2>"$work/pa.err"
pa=$?
set -e
if [ "$pa" -eq 0 ]; then
    echo "pack-boot after-check allowed a p1 symlink" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/pa.err"

set +e
"$pipe/image/mk-sd-image.sh" --check-tree-links "$pipe/out/image" \
    >"$work/it.out" 2>"$work/it.err"
it=$?
set -e
if [ "$it" -eq 0 ]; then
    echo "inner link check allowed a p1 symlink" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/it.err"

mkdir -p "$work/gate-real" "$work/gate-nofw" "$work/gate-man"
printf 'z\n' > "$work/gate-real/zImage"
ln -s "$work/gate-real" "$work/gate-nofw/p1"
ln -s "$work/gate-real" "$work/gate-man/p1"
set +e
(
    ROOT=$pipe
    # shellcheck disable=SC1091
    . "$pipe/image/gates.sh"
    image_assert_no_firmware "$work/gate-nofw" 0
) >"$work/gn.out" 2>"$work/gn.err"
gn=$?
(
    ROOT=$pipe
    # shellcheck disable=SC1091
    . "$pipe/image/gates.sh"
    image_assert_release_manifest "$work/gate-man"
) >"$work/gm.out" 2>"$work/gm.err"
gm=$?
set -e
if [ "$gn" -eq 0 ]; then
    echo "no-firmware gate allowed a linked tree" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/gn.err"
if [ "$gm" -eq 0 ]; then
    echo "manifest gate allowed a linked tree" >&2
    exit 1
fi
grep -q 'refuse symlink' "$work/gm.err"

# Each uInitrd call sees a bad archive at the path that call checks.
mkdir -p "$work/ui-bad"
printf 'x\n' > "$work/ui-bad/fw_patch_8800dc_u02h.bin"
write_uinitrd "$work/ui-bad" "$work/ui-bad-file"
write_uinitrd "$work/ui-ok" "$work/ui-good-file"
prep_release_tree "$pipe/out/image"
cp "$work/ui-bad-file" "$pipe/out/image/uInitrd"
: > "$work/docker.log"
set +e
run_pipe PF_NO_FIRMWARE=1 PF_TEST_P1_UINITRD="$work/ui-good-file" \
    PF_GEN_OUT="$pipe/out/image" \
    "$pipe/image/pack-boot.sh" >"$work/ua.out" 2>"$work/ua.err"
ua=$?
set -e
if [ "$ua" -eq 0 ]; then
    echo "pack-boot accepted a bad out/image/uInitrd" >&2
    cat "$work/ua.err" >&2
    exit 1
fi
grep -q 'firmware manifest name' "$work/ua.err"
prep_release_tree "$pipe/out/image"
: > "$work/docker.log"
set +e
run_pipe PF_NO_FIRMWARE=1 PF_TEST_P1_UINITRD="$work/ui-bad-file" \
    PF_GEN_OUT="$pipe/out/image" \
    "$pipe/image/pack-boot.sh" >"$work/ub.out" 2>"$work/ub.err"
ub=$?
set -e
if [ "$ub" -eq 0 ]; then
    echo "pack-boot accepted a bad p1/uInitrd" >&2
    cat "$work/ub.err" >&2
    exit 1
fi
grep -q 'firmware manifest name' "$work/ub.err"

echo "test_release_pipeline ok"
