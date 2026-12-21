#!/bin/sh
# installer-ro stays for the whole firstboot/.present lifetime.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cmd=$ROOT/image/boot/boot.cmd
[ -f "$cmd" ]

if grep -v '^[[:space:]]*#' "$cmd" | grep -q 'firmware.done'; then
    echo "firmware.done still selects a DTB or bootargs" >&2
    exit 1
fi

block=$(awk '
    /# mutation-anchor: boot-cmd-firstboot$/ { grab = 1; next }
    /# mutation-anchor: boot-cmd-firstboot-end$/ { grab = 0 }
    grab { print }
' "$cmd")
[ -n "$block" ] || {
    echo "boot-cmd-firstboot anchor missing" >&2
    exit 1
}

then_body=$(printf '%s\n' "$block" | awk '
    /^else$/ { grab = 0 }
    grab { print }
    /^if load .*\/firstboot\/\.present; then$/ { grab = 1 }
')
else_body=$(printf '%s\n' "$block" | awk '
    /^else$/ { grab = 1; next }
    /^fi$/ { grab = 0 }
    grab { print }
')

printf '%s\n' "$then_body" | grep -q 'sun8i-a33-pf1007-installer-ro.dtb' || {
    echo ".present path does not load installer-ro" >&2
    exit 1
}
printf '%s\n' "$then_body" | grep -q 'pf_firstboot=auto' || {
    echo ".present path does not set pf_firstboot=auto" >&2
    exit 1
}
if printf '%s\n' "$then_body" | grep -q 'blindAM'; then
    echo ".present path selects blindAM" >&2
    exit 1
fi
printf '%s\n' "$else_body" | grep -q 'sun8i-a33-pf1007-blindAM.dtb' || {
    echo "absent .present does not load blindAM" >&2
    exit 1
}
printf '%s\n' "$else_body" | grep -q 'pf_standalone' || {
    echo "absent .present does not set pf_standalone" >&2
    exit 1
}
if printf '%s\n' "$else_body" | grep -q 'pf_firstboot='; then
    echo "absent .present sets pf_firstboot=" >&2
    exit 1
fi

count_tok() {
    printf '%s\n' "$1" | grep -F -o "$2" | wc -l | tr -d ' '
}
_bootdev_tok='pf_uboot_bootdev=${mmc_bootdev}'
_script_tok='pf_uboot_script=${devtype}:${devnum}'
_nb=$(count_tok "$then_body" "$_bootdev_tok")
_ns=$(count_tok "$then_body" "$_script_tok")
if [ "$_nb" -ne 1 ] || [ "$_ns" -ne 1 ]; then
    echo "firstboot bootargs tokens bootdev=$_nb script=$_ns" >&2
    exit 1
fi
_eb=$(count_tok "$else_body" "$_bootdev_tok")
_es=$(count_tok "$else_body" "$_script_tok")
if [ "$_eb" -ne 0 ] || [ "$_es" -ne 0 ]; then
    echo "standalone bootargs contain a boot-device token" >&2
    exit 1
fi
_dtbs=$(printf '%s\n' "$then_body" | grep -E '/sun8i-.*\.dtb' || true)
_dtb_n=$(printf '%s\n' "$_dtbs" | grep -c . || true)
if [ "$_dtb_n" -ne 1 ] || ! printf '%s\n' "$_dtbs" | grep -q 'sun8i-a33-pf1007-installer-ro.dtb'; then
    echo "firstboot branch does not load only installer-ro.dtb" >&2
    exit 1
fi
if grep -n 'installer-rw' "$cmd" | grep -q .; then
    echo "boot.cmd names installer-rw" >&2
    exit 1
fi
echo "test_boot_cmd_firstboot ok"
