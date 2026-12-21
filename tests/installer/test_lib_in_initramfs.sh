#!/bin/sh
# Every file that pf-firstboot.sh sources from $PF_LIB must be in the
# initramfs file list, or the installer cannot start on the device.
set -eu
cd "$(dirname "$0")/../.."
list=image/initramfs/list.txt.in
fail=0
for f in $(sed -n 's|^\. "\$PF_LIB/\([A-Za-z0-9_.-]*\)"$|\1|p' image/installer/pf-firstboot.sh) check-job.sh; do
    if [ ! -f "image/installer/lib/$f" ]; then
        echo "FAIL: image/installer/lib/$f missing" >&2
        fail=1
        continue
    fi
    if ! grep -q "^file /usr/lib/pf1007/installer/lib/$f image/installer/lib/$f " "$list"; then
        echo "FAIL: $f not in $list" >&2
        fail=1
    fi
done
[ "$fail" = 0 ] || exit 1
echo "ok: installer libs are in the initramfs list"
