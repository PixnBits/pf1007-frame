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
echo "test_boot_cmd_firstboot ok"
