#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
"$ROOT/image/fetch.sh"
mkdir -p "$ROOT/out/src" "$ROOT/out/build" "$ROOT/out/image"

stamp=$(hash_files "$PF_SRC_CACHE/busybox" "$PF_SRC_CACHE/libnl" "$PF_SRC_CACHE/iw" \
    "$PF_SRC_CACHE/wpa" "$PF_SRC_CACHE/regdb" "$PF_SRC_CACHE/e2fsprogs" \
    "$ROOT/image/initramfs/busybox.config" \
    "$ROOT/image/wifi/wpa_supplicant.config" \
    "$ROOT/image/userspace-inner.sh")
stamp_id="$stamp $IMAGE_TAG $(image_stamp_suffix)"
built=$ROOT/out/build/userspace.built
need="$ROOT/out/image/busybox $ROOT/out/image/iw $ROOT/out/image/wpa_supplicant $ROOT/out/image/wpa_cli $ROOT/out/image/regulatory.db $ROOT/out/image/regulatory.db.p7s $ROOT/out/image/debugfs $ROOT/out/image/pf-mke2fs"
if [ -f "$built" ] && [ "$(cat "$built")" = "$stamp_id" ]; then
    ok=1
    for f in $need; do
        [ -f "$f" ] || ok=0
    done
    if [ "$ok" = 1 ]; then
        echo "image-userspace cached"
        exit 0
    fi
fi

extract_src regdb "$ROOT/out/src/wireless-regdb"
cp -f "$ROOT/out/src/wireless-regdb/regulatory.db" "$ROOT/out/image/regulatory.db"
cp -f "$ROOT/out/src/wireless-regdb/regulatory.db.p7s" "$ROOT/out/image/regulatory.db.p7s"

rm -rf "$ROOT/out/src/busybox" "$ROOT/out/src/busybox.stamp" \
    "$ROOT/out/src/libnl" "$ROOT/out/src/libnl.stamp" \
    "$ROOT/out/src/iw" "$ROOT/out/src/iw.stamp" \
    "$ROOT/out/src/wpa" "$ROOT/out/src/wpa.stamp" \
    "$ROOT/out/src/e2fsprogs" "$ROOT/out/src/e2fsprogs.stamp"
extract_src busybox "$ROOT/out/src/busybox"
extract_src libnl "$ROOT/out/src/libnl"
extract_src iw "$ROOT/out/src/iw"
extract_src wpa "$ROOT/out/src/wpa"
extract_src e2fsprogs "$ROOT/out/src/e2fsprogs"
rm -f "$built"
image_docker sh image/userspace-inner.sh
printf '%s\n' "$stamp_id" > "$built"
echo "image-userspace ok"
