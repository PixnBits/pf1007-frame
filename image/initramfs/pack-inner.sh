#!/bin/sh
# Cpio, gzip -9n, and uInitrd. Separate steps so a gen_init_cpio failure is visible.
set -eu
cd /src
umask 022
GEN=/src/out/build/linux/usr/gen_init_cpio
GEN_REL=${PF_GEN_REL:-out/image}
# mutation-anchor: pack-inner-rel-gen
case "$GEN_REL" in
    out/image | out/image-devconsole | out/image-devfw | out/image-devconsole-devfw) ;;
    *)
        echo "refuse PF_GEN_REL=$GEN_REL" >&2
        exit 1
        ;;
esac
# mutation-anchor: pack-inner-rel-gen-end
LIST=/src/$GEN_REL/initramfs/list.txt
CPIO=/src/$GEN_REL/initramfs/initrd.cpio
GZ=/src/$GEN_REL/initramfs/initrd.cpio.gz
[ -x "$GEN" ]
[ -f "$LIST" ]
rm -f "$CPIO" "$GZ" "/src/$GEN_REL/uInitrd"
"$GEN" -t "$SOURCE_DATE_EPOCH" "$LIST" > "$CPIO"
test -s "$CPIO"
gzip -9n -c "$CPIO" > "$GZ"
test -s "$GZ"
mkimage -A arm -O linux -T ramdisk -C none -n pf1007-sd -d "$GZ" "/src/$GEN_REL/uInitrd"
test -s "/src/$GEN_REL/uInitrd"
echo "uInitrd ready"
