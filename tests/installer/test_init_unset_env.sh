#!/bin/sh
# /init must drop installer seams before firstboot or standalone.
# Do not execute /init, mount, or reboot.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
INIT=$ROOT/image/initramfs/init

fail() {
    printf '%s\n' "test_init_unset_env: $*" >&2
    exit 1
}

[ -f "$INIT" ] || fail "missing $INIT"

# Code lines only. Comments mention pf-standalone.sh long before it is launched.
awk '
    function code(s) {
        sub(/^[ \t]+/, "", s)
        return s !~ /^#/
    }
    {
        line = $0
        if (!code(line)) {
            next
        }
        if (install == 0 && index(line, "busybox --install") > 0) {
            install = NR
        }
        if (mounts == 0 && index(line, "mount -t devtmpfs") > 0) {
            mounts = NR
        }
        if (unset_at == 0 && index(line, "unset") > 0 \
            && index(line, "PF_INSTALLER_TEST") > 0 \
            && index(line, "PF_EMMC_NODE") > 0 \
            && index(line, "PF_DATA_DISK") > 0 \
            && index(line, "PF_BOOT0_PIN") > 0) {
            unset_at = NR
        }
        if (index(line, "unset") > 0 && index(line, "PF_INSTALLER_TEST") > 0 && u_test == 0) {
            u_test = NR
        }
        if (index(line, "unset") > 0 && index(line, "PF_EMMC_NODE") > 0 && u_node == 0) {
            u_node = NR
        }
        if (index(line, "unset") > 0 && index(line, "PF_DATA_DISK") > 0 && u_disk == 0) {
            u_disk = NR
        }
        if (index(line, "unset") > 0 && index(line, "PF_BOOT0_PIN") > 0 && u_pin == 0) {
            u_pin = NR
        }
        if (firstboot == 0 && index(line, "pf-firstboot.sh") > 0) {
            firstboot = NR
        }
        if (standalone == 0 && index(line, "pf-standalone.sh") > 0) {
            standalone = NR
        }
        if (assign == 0 && index(line, "PF_DATA_DISK=") > 0) {
            assign = NR
        }
    }
    END {
        if (unset_at == 0) {
            if (u_test > 0 && u_node > 0 && u_disk > 0 && u_pin > 0) {
                unset_at = u_test
                if (u_node > unset_at) unset_at = u_node
                if (u_disk > unset_at) unset_at = u_disk
                if (u_pin > unset_at) unset_at = u_pin
                if (u_test > firstboot || u_node > firstboot || u_disk > firstboot \
                    || u_pin > firstboot) {
                    print "unset is split across the firstboot launch"
                    exit 1
                }
            }
        }
        if (install == 0 || mounts == 0) {
            print "init has no busybox install or devtmpfs mount"
            exit 1
        }
        if (unset_at == 0) {
            print "PF_INSTALLER_TEST PF_EMMC_NODE PF_DATA_DISK PF_BOOT0_PIN are not unset"
            exit 1
        }
        if (unset_at < install || unset_at < mounts) {
            print "unset is before busybox --install and the initial mounts"
            exit 1
        }
        if (firstboot == 0 || standalone == 0) {
            print "init does not launch firstboot and standalone"
            exit 1
        }
        if (unset_at > firstboot || unset_at > standalone) {
            print "unset is after an installer launch"
            exit 1
        }
        if (assign == 0) {
            print "standalone path does not set PF_DATA_DISK"
            exit 1
        }
        if (assign < unset_at) {
            print "PF_DATA_DISK is assigned before it is cleared"
            exit 1
        }
    }
' "$INIT" || fail "early unset missing or too late"

# The three names are not read back from the kernel command line before the unset.
awk '
    function code(s) {
        sub(/^[ \t]+/, "", s)
        return s !~ /^#/
    }
    {
        if (!code($0)) next
        if (unset_at == 0 && index($0, "unset") > 0 \
            && index($0, "PF_INSTALLER_TEST") > 0 \
            && index($0, "PF_EMMC_NODE") > 0 \
            && index($0, "PF_DATA_DISK") > 0 \
            && index($0, "PF_BOOT0_PIN") > 0) {
            unset_at = NR
        }
        if (unset_at == 0 && (index($0, "PF_INSTALLER_TEST=") > 0 \
            || index($0, "PF_EMMC_NODE=") > 0)) {
            print "installer env is assigned before unset: " $0
            exit 1
        }
    }
' "$INIT" || fail "installer env is taken before unset"

# A kernel command line PF_PROC= must not reach the installer.
awk '
    function code(s) {
        sub(/^[ \t]+/, "", s)
        return s !~ /^#/
    }
    {
        if (!code($0)) next
        if (index($0, "unset") > 0 && index($0, "PF_PROC") > 0 && found == 0) {
            found = NR
        }
        if (firstboot == 0 && index($0, "pf-firstboot.sh") > 0) {
            firstboot = NR
        }
    }
    END {
        if (found == 0 || firstboot == 0 || found > firstboot) {
            print "PF_PROC is not unset before the installer"
            exit 1
        }
    }
' "$INIT" || fail "PF_PROC is not unset before the installer"

# Production mode, env config, installer root, and the buildinfo path.
awk '
    function code(s) {
        sub(/^[ \t]+/, "", s)
        return s !~ /^#/
    }
    {
        if (!code($0)) next
        if (firstboot == 0 && index($0, "pf-firstboot.sh") > 0) firstboot = NR
        if (index($0, "unset") == 0) next
        if (index($0, "PF_EMMC_BOOT0") > 0 && u_boot0 == 0) u_boot0 = NR
        if (index($0, "PF_SD_FW_ENV_CONFIG") > 0 && u_cfg == 0) u_cfg = NR
        if (index($0, "PF_INSTALLER_ROOT") > 0 && u_root == 0) u_root = NR
        if (index($0, "PF_BUILDINFO") > 0 && u_info == 0) u_info = NR
    }
    END {
        if (firstboot == 0) {
            print "init does not launch firstboot"
            exit 1
        }
        if (u_boot0 == 0 || u_boot0 > firstboot) {
            print "PF_EMMC_BOOT0 is not unset before the installer"
            exit 1
        }
        if (u_cfg == 0 || u_cfg > firstboot) {
            print "PF_SD_FW_ENV_CONFIG is not unset before the installer"
            exit 1
        }
        if (u_root == 0 || u_root > firstboot) {
            print "PF_INSTALLER_ROOT is not unset before the installer"
            exit 1
        }
        if (u_info == 0 || u_info > firstboot) {
            print "PF_BUILDINFO is not unset before the installer"
            exit 1
        }
    }
' "$INIT" || fail "production env seams are not unset before the installer"

echo "test_init_unset_env ok"
