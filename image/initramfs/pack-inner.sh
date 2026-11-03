#!/bin/sh
# Cpio, gzip -9n, and uInitrd. Separate steps so a gen_init_cpio failure is visible.
set -eu
cd /src
umask 022
GEN=/src/out/build/linux/usr/gen_init_cpio
LIST=/src/out/image/initramfs/list.txt
CPIO=/src/out/image/initramfs/initrd.cpio
GZ=/src/out/image/initramfs/initrd.cpio.gz
[ -x "$GEN" ]
[ -f "$LIST" ]
rm -f "$CPIO" "$GZ" /src/out/image/uInitrd
"$GEN" -t "$SOURCE_DATE_EPOCH" "$LIST" > "$CPIO"
test -s "$CPIO"
gzip -9n -c "$CPIO" > "$GZ"
test -s "$GZ"
mkimage -A arm -O linux -T ramdisk -C none -n pf1007-sd -d "$GZ" /src/out/image/uInitrd
test -s /src/out/image/uInitrd
echo "uInitrd ready"
