#!/bin/sh
# pf_firstboot= must match a whole cmdline token.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/cmdline.sh"

check() {
    sample=$1
    want=$2
    if pf_cmdline_has_firstboot "$sample"; then
        got=1
    else
        got=0
    fi
    if [ "$got" != "$want" ]; then
        echo "token match got $got want $want for [$sample]" >&2
        exit 1
    fi
}

check "pf_firstboot=auto" 1
check "pf_firstboot=" 1
check "loglevel=4 pf_firstboot=auto pf_stay" 1
check "pf_firstboot=auto extra" 1
check "notpf_firstboot=1" 0
check "xpf_firstboot=1" 0
check "pf_firstboot" 0
check "" 0
check "pf_standalone" 0
check "pf_firstbootx=1" 0

init=$ROOT/image/initramfs/init
grep -q 'pf_cmdline_has_firstboot' "$init" || {
    echo "init does not call pf_cmdline_has_firstboot" >&2
    exit 1
}
if grep -q 'grep -q pf_firstboot=' "$init"; then
    echo "init still uses a substring match" >&2
    exit 1
fi
echo "test_init_firstboot_token ok"
