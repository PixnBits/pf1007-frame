#!/bin/sh
# Installed-system init runs the firmware helper before pf-standalone.sh
# and does not start pf-standalone.sh when that helper fails or is missing.
# Code lines only. Do not execute /init, mount, or reboot.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
INIT=$ROOT/image/initramfs/init
LIST=$ROOT/image/initramfs/list.txt.in

fail() {
    printf '%s\n' "test_init_firmware_gate: $*" >&2
    exit 1
}

[ -f "$INIT" ] || fail "missing $INIT"
grep -qx 'file /usr/lib/pf1007/pf-firmware-load.sh image/initramfs/pf-firmware-load.sh 755 0 0' "$LIST" \
    || fail "list.txt.in does not pack pf-firmware-load.sh"

awk '
    {
        line = $0
        sub(/^[ \t]+/, "", line)
        if (line == "" || line ~ /^#/) {
            next
        }
        ncode++
        lines[ncode] = line
        nums[ncode] = NR
        if (branch == 0 && index($0, "elif") > 0 && index($0, "pf_standalone") > 0) {
            branch = ncode
        }
        if (helper == 0 && index($0, "pf-firmware-load.sh") > 0) {
            helper = ncode
        }
        if (index($0, "pf-standalone.sh") > 0) {
            launches++
            if (launch == 0) {
                launch = ncode
            }
        }
        if (index($0, "unset") > 0 && index($0, "PF_FIRMWARE_LOAD_TEST") > 0 \
            && index($0, "PF_FIRMWARE_SRC") > 0) {
            unset_fw = ncode
        }
    }
    END {
        if (branch == 0) {
            print "no pf_standalone branch"
            exit 1
        }
        if (helper == 0 || launch == 0) {
            print "helper or standalone launch missing"
            exit 1
        }
        if (helper < branch || launch < helper) {
            print "firmware helper is not before pf-standalone.sh on the standalone branch"
            exit 1
        }
        if (launches != 1) {
            print "pf-standalone.sh is launched more than once"
            exit 1
        }
        if (launch != helper + 1) {
            print "pf-standalone.sh is not the body of the firmware-load if"
            exit 1
        }
        if (index(lines[helper], "-x") == 0 || index(lines[helper], "&&") == 0 \
            || index(lines[helper], "then") == 0) {
            print "missing helper is not fail-closed"
            exit 1
        }
        if (index(lines[launch], "&") == 0) {
            print "pf-standalone.sh is not started in the background"
            exit 1
        }
        if (launch + 1 > ncode || lines[launch + 1] != "fi") {
            print "standalone launch is not closed before other work"
            exit 1
        }
        if (unset_fw == 0 || unset_fw > branch) {
            print "firmware test seams are not unset before standalone"
            exit 1
        }
    }
' "$INIT" || fail "init gate"

echo "test_init_firmware_gate ok"
