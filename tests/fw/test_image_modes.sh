#!/bin/sh
# p1 and sd-p2 populate modes do not follow the caller umask.
# Runs pack-boot.sh and the outer mk-sd-image.sh staging with a fake
# docker, then the same pf_stage_sorted --inner uses. No SD image is built.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"
# shellcheck disable=SC1091
. "$ROOT/image/modes.sh"

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
pipe=$work/root
make_script_root "$pipe"
rm "$pipe/image"
mkdir -p "$pipe/image/boot"
for entry in "$ROOT/image"/*; do
    base=$(basename "$entry")
    if [ "$base" = boot ]; then
        continue
    fi
    ln -s "$entry" "$pipe/image/$base"
done
cp "$ROOT/image/boot/boot.cmd" "$pipe/image/boot/boot.cmd"
cp "$ROOT/image/boot/boot-emmc.cmd" "$pipe/image/boot/boot-emmc.cmd"
# 0600 is not repaired by umask 022. The populate chmod must add the bits.
chmod 0600 "$pipe/image/boot/boot.cmd" "$pipe/image/boot/boot-emmc.cmd"

real_boot=$(stat -c '%a' "$ROOT/image/boot/boot.cmd")
if [ -d "$ROOT/out/image/p1" ]; then
    find "$ROOT/out/image/p1" -printf '%m %p\n' | LC_ALL=C sort > "$work/real-p1"
else
    printf 'ABSENT\n' > "$work/real-p1"
fi

write_fake_docker "$work/bin" "$work/docker.log" "$pipe"
PATH="$work/bin:$PATH"
export PATH

mkdir -p "$work/ui-src"
printf 'ok\n' > "$work/ui-src/hello.txt"
chmod 0644 "$work/ui-src/hello.txt"
make_uinitrd "$work/ui-src" "$work/uinitrd.master"
chmod 0644 "$work/uinitrd.master"

run_as() {
    env -u PF_FIRMWARE_DIR -u PF_DEV_CONSOLE -u PF_DEV_CONSOLE_CONFIRM \
        -u PF_FIRMWARE_CONFIRM -u PF_RESOLVE_CHECK_ONLY -u PF_PACK_CHECK_ONLY \
        -u PF_GEN_REL \
        PF_NO_FIRMWARE=1 PF_GEN_OUT="$pipe/out/image" \
        "$@"
}

manifest() {
    _mf_root=$1
    (
        cd "$_mf_root"
        find . -print | LC_ALL=C sort | while IFS= read -r _mf_p; do
            _mf_mode=$(stat -c '%a' "$_mf_p")
            if [ -L "$_mf_p" ]; then
                printf 'l %s %s\n' "$_mf_mode" "$_mf_p"
            elif [ -d "$_mf_p" ]; then
                printf 'd %s %s\n' "$_mf_mode" "$_mf_p"
            elif [ -f "$_mf_p" ]; then
                _mf_hash=$(sha256sum "$_mf_p" | awk '{print $1}')
                printf 'f %s %s %s\n' "$_mf_mode" "$_mf_hash" "$_mf_p"
            else
                printf 'o %s %s\n' "$_mf_mode" "$_mf_p"
            fi
        done
    )
}

want_mode() {
    _wm_path=$1
    _wm_mode=$2
    _wm_got=$(stat -c '%a' "$_wm_path")
    if [ "$_wm_got" != "$_wm_mode" ]; then
        echo "$_wm_path mode $_wm_got want $_wm_mode" >&2
        exit 1
    fi
}

populate_once() {
    _po_mask=$1
    _po_tag=$2
    umask "$_po_mask"
    _po_gen=$pipe/out/image
    # A second run must not keep the first run's modes: truncating an
    # existing file does not change its mode.
    rm -rf "$_po_gen"
    mkdir -p "$_po_gen/initramfs"
    printf '%s\n' \
        'file /lib/firmware/regulatory.db out/image/regulatory.db 644 0 0' \
        'file /lib/firmware/regulatory.db.p7s out/image/regulatory.db.p7s 644 0 0' \
        > "$_po_gen/initramfs/list.txt"
    printf 'db\n' > "$_po_gen/regulatory.db"
    printf 'p7s\n' > "$_po_gen/regulatory.db.p7s"
    printf 'PF_NO_FIRMWARE=1\nPF_DEV_CONSOLE=0\nPF_BUILD_SHA=x\nSOURCE_DATE_EPOCH=0\n' \
        > "$_po_gen/initramfs/pf1007-build"
    for _po_f in zImage sun8i-a33-pf1007-blindAM.dtb \
        sun8i-a33-pf1007-installer-ro.dtb \
        sun8i-a33-pf1007-emmc.dtb \
        u-boot-sunxi-with-spl.bin fel-sdboot.sunxi; do
        printf 'bin-%s\n' "$_po_f" > "$_po_gen/$_po_f"
    done
    printf 'bootcmd=run distro_bootcmd\n' > "$_po_gen/sd-uboot-initial-env"
    cp "$work/uinitrd.master" "$_po_gen/uInitrd"
    if ! run_as "$pipe/image/pack-boot.sh" >"$work/pack.out" 2>"$work/pack.err"; then
        echo "pack-boot failed under umask $_po_mask" >&2
        cat "$work/pack.err" >&2
        exit 1
    fi
    if [ ! -f "$_po_gen/p1/BUILDINFO" ]; then
        echo "pack-boot did not write the isolated p1" >&2
        exit 1
    fi
    if ! run_as "$pipe/image/mk-sd-image.sh" >"$work/sd.out" 2>"$work/sd.err"; then
        echo "mk-sd-image failed under umask $_po_mask" >&2
        cat "$work/sd.err" >&2
        exit 1
    fi
    _po_hostile=$work/hostile
    rm -rf "$_po_hostile"
    mkdir -p "$_po_hostile/sub" "$_po_hostile/emptydir"
    printf 'hz\n' > "$_po_hostile/zImage"
    printf 'note\n' > "$_po_hostile/note"
    printf 'sub\n' > "$_po_hostile/sub/file"
    _po_stage=$work/stage-$_po_tag
    rm -rf "$_po_stage"
    pf_stage_sorted "$_po_gen/p1" "$_po_stage/p1" 0
    pf_stage_sorted "$_po_gen/sd-p2" "$_po_stage/p2" 0
    pf_stage_sorted "$_po_hostile" "$_po_stage/hostile" 0
    rm -rf "$work/snap-$_po_tag"
    mkdir -p "$work/snap-$_po_tag"
    cp -a "$_po_gen/p1" "$work/snap-$_po_tag/p1"
    cp -a "$_po_gen/sd-p2" "$work/snap-$_po_tag/p2"
    umask 022
}

populate_once 002 002
populate_once 077 077

if [ -d "$ROOT/out/image/p1" ]; then
    find "$ROOT/out/image/p1" -printf '%m %p\n' | LC_ALL=C sort > "$work/real-p1-after"
else
    printf 'ABSENT\n' > "$work/real-p1-after"
fi
if ! cmp -s "$work/real-p1" "$work/real-p1-after"; then
    echo "populate wrote the repo out/image/p1" >&2
    exit 1
fi
if [ "$(stat -c '%a' "$ROOT/image/boot/boot.cmd")" != "$real_boot" ]; then
    echo "populate changed image/boot/boot.cmd" >&2
    exit 1
fi
if [ "$(stat -c '%a' "$pipe/image/boot/boot.cmd")" != 600 ]; then
    echo "boot.cmd fixture mode changed" >&2
    exit 1
fi

{
    printf '== p1 ==\n'
    manifest "$work/snap-002/p1"
    printf '== p2 ==\n'
    manifest "$work/snap-002/p2"
    printf '== stage-p1 ==\n'
    manifest "$work/stage-002/p1"
    printf '== stage-p2 ==\n'
    manifest "$work/stage-002/p2"
    printf '== stage-hostile ==\n'
    manifest "$work/stage-002/hostile"
} > "$work/man-002"
{
    printf '== p1 ==\n'
    manifest "$work/snap-077/p1"
    printf '== p2 ==\n'
    manifest "$work/snap-077/p2"
    printf '== stage-p1 ==\n'
    manifest "$work/stage-077/p1"
    printf '== stage-p2 ==\n'
    manifest "$work/stage-077/p2"
    printf '== stage-hostile ==\n'
    manifest "$work/stage-077/hostile"
} > "$work/man-077"
if ! cmp -s "$work/man-002" "$work/man-077"; then
    echo "populate trees differ between umask 002 and 077" >&2
    diff -u "$work/man-002" "$work/man-077" >&2 || true
    exit 1
fi

# The 077 run is the one umask 022 cannot repair: copied sources are 0600.
snap=$work/snap-077
want_mode "$snap/p1" 755
want_mode "$snap/p1/zImage" 755
want_mode "$snap/p1/boot.scr" 644
if [ ! -f "$snap/p1/boot-emmc.scr" ]; then
    echo "p1/boot-emmc.scr was not staged" >&2
    exit 1
fi
want_mode "$snap/p1/boot-emmc.scr" 644
if [ ! -f "$pipe/out/image/boot-emmc.scr" ]; then
    echo "OUT/boot-emmc.scr was not written" >&2
    exit 1
fi
want_mode "$pipe/out/image/boot-emmc.scr" 644
want_mode "$snap/p1/BUILDINFO" 644
want_mode "$snap/p1/SHA256SUMS" 644
want_mode "$snap/p1/firstboot" 755
want_mode "$snap/p1/firstboot/.present" 644
want_mode "$snap/p1/pfboot" 755
want_mode "$snap/p1/pfboot/boot.cmd" 644
if [ ! -f "$snap/p1/pfboot/boot-emmc.cmd" ]; then
    echo "p1/pfboot/boot-emmc.cmd was not staged" >&2
    exit 1
fi
want_mode "$snap/p1/pfboot/boot-emmc.cmd" 644
want_mode "$snap/p1/pfboot/fel-sdboot.sunxi" 644
want_mode "$snap/p1/pfboot/u-boot-sunxi-with-spl.bin" 644
want_mode "$snap/p1/sun8i-a33-pf1007-blindAM.dtb" 644
want_mode "$snap/p1/sun8i-a33-pf1007-installer-ro.dtb" 644
want_mode "$snap/p1/sun8i-a33-pf1007-emmc.dtb" 644
want_mode "$snap/p1/uInitrd" 644
want_mode "$snap/p2" 755
want_mode "$snap/p2/config" 755
want_mode "$snap/p2/photos" 755
want_mode "$snap/p2/log" 755
want_mode "$snap/p2/config/prefs.txt" 644
want_mode "$snap/p2/config/photo_dir" 644
want_mode "$work/stage-077/p1/zImage" 755
want_mode "$work/stage-077/p1/BUILDINFO" 644
want_mode "$work/stage-077/p1/pfboot/boot.cmd" 644
want_mode "$work/stage-077/p1/boot-emmc.scr" 644
want_mode "$work/stage-077/p1/pfboot/boot-emmc.cmd" 644
want_mode "$work/stage-077/p2/config/prefs.txt" 644
want_mode "$work/stage-077/p2/config/photo_dir" 644
want_mode "$work/stage-002/p1" 755
want_mode "$work/stage-002/p2" 755
want_mode "$work/stage-002/hostile" 755
want_mode "$work/stage-077/p1" 755
want_mode "$work/stage-077/p2" 755
want_mode "$work/stage-077/hostile" 755
want_mode "$work/stage-077/hostile/zImage" 755
want_mode "$work/stage-077/hostile/note" 644
want_mode "$work/stage-077/hostile/sub" 755
want_mode "$work/stage-077/hostile/sub/file" 644
want_mode "$work/stage-077/hostile/emptydir" 755

printf '1\n' | cmp - "$snap/p1/firstboot/.present"
printf 'setup_done=1\n' | cmp - "$snap/p2/config/prefs.txt"
printf '/data/photos\n' | cmp - "$snap/p2/config/photo_dir"
cmp "$pipe/image/boot/boot.cmd" "$snap/p1/pfboot/boot.cmd"
cmp "$pipe/image/boot/boot-emmc.cmd" "$snap/p1/pfboot/boot-emmc.cmd"
cmp "$pipe/out/image/boot-emmc.scr" "$snap/p1/boot-emmc.scr"
printf 'PF_NO_FIRMWARE=1\nPF_DEV_CONSOLE=0\nPF_BUILD_SHA=x\nSOURCE_DATE_EPOCH=0\n' \
    | cmp - "$snap/p1/BUILDINFO"
printf 'bin-zImage\n' | cmp - "$snap/p1/zImage"
printf 'hz\n' | cmp - "$work/stage-077/hostile/zImage"

umask_lines() {
    grep -c -E '^[[:space:]]*umask 022$' "$1"
}
if [ "$(umask_lines "$ROOT/image/pack-boot.sh")" -ne 1 ]; then
    echo "pack-boot.sh umask 022 count" >&2
    exit 1
fi
if [ "$(umask_lines "$ROOT/image/mk-sd-image.sh")" -lt 2 ]; then
    echo "mk-sd-image.sh umask 022 count" >&2
    exit 1
fi
# shellcheck disable=SC2016 # the needle is the chmod text, not an expansion
anchor_has "$ROOT/image/modes.sh" populate-file-mode 'chmod "$_pc_mode"'
# shellcheck disable=SC2016 # the needle is the chmod text, not an expansion
anchor_has "$ROOT/image/modes.sh" stage-root-mode 'pf_populate_chmod 0755 "$_dst"'

echo "test_image_modes ok"
