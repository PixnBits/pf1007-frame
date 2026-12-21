#!/bin/sh
# After p3 MBR write: helper, bounded wait, mdev/mknod, E-17. Fake sysfs and /dev.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "$1" >&2
    cat "$T/err" 2>/dev/null >&2 || true
    cat "$PF_TRACE_SPOOL" 2>/dev/null >&2 || true
    exit 1
}

if grep -n 'rereadpt' "$ROOT/image/installer/lib/layout.sh" | grep -q '|| true'; then
    fail "swallowed rereadpt remains"
fi
if grep -q 'blockdev --rereadpt' "$ROOT/image/installer/lib/layout.sh"; then
    fail "rereadpt path remains"
fi

installer_setup
trap installer_cleanup EXIT
export PF_LIB=$ROOT/image/installer/lib
export PF_SD_DEV=$T/sd.img
export PF_SD_NAME=mmcblk0
export PF_WORK=$T/work
export PF_DEV_ROOT=$T/dev
export PF_P3_NODE_WAIT_S=0
export PF_ADDP3=$T/bin/pf1007-addp3
export PF_SD_BYTES=$(stat -c %s "$T/sd.img")
mkdir -p "$T/dev" "$T/bin" "$T/sys/block/mmcblk0" \
    "$T/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001" \
    "$T/sys/block/mmcblk0p3"
ln -sfn ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001 \
    "$T/sys/block/mmcblk0/device"
printf 'SD\n' > "$T/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/type"
printf '179:3\n' > "$T/sys/block/mmcblk0p3/dev"
# shellcheck disable=SC1091
. "$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "$PF_LIB/sanitize.sh"
# shellcheck disable=SC1091
. "$PF_LIB/trace.sh"
# shellcheck disable=SC1091
. "$PF_LIB/wdt.sh"
# shellcheck disable=SC1091
. "$PF_LIB/layout.sh"

cat > "$T/bin/pf1007-addp3" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$T/addp3.args"
exit 0
EOF
chmod 755 "$T/bin/pf1007-addp3"
cat > "$T/bin/mknod" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$T/mknod.args"
# \$1 path \$2 b \$3 maj \$4 min
: > "\$1"
exit 0
EOF
chmod 755 "$T/bin/mknod"
cat > "$T/bin/mdev" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$T/mdev.args"
exit 0
EOF
chmod 755 "$T/bin/mdev"
PATH="$T/bin:$PATH"
export PATH

: > "$T/addp3.args"
: > "$T/mknod.args"
: > "$PF_TRACE_SPOOL"
pf_ensure_p3_node || fail "ensure p3 node failed"
[ -e "$T/dev/mmcblk0p3" ] || fail "p3 node missing"
grep -F -q "$T/sd.img" "$T/addp3.args" || fail "helper not called with SD"
if grep -q mmcblk2 "$T/addp3.args"; then
    fail "helper saw eMMC"
fi
grep -F -q 'p3-node add start' "$PF_TRACE_SPOOL" || fail "add start"
grep -F -q 'p3-node wait start' "$PF_TRACE_SPOOL" || fail "wait start"
grep -F -q 'p3-node mknod ok' "$PF_TRACE_SPOOL" || fail "mknod ok"
grep -q ' b 179 3' "$T/mknod.args" || fail "mknod major/minor"

# Helper refuse -> E-17 from pf_die in test mode (exit 1)
cat > "$T/bin/pf1007-addp3" << EOF
#!/bin/sh
echo refused >> "$T/addp3.args"
exit 1
EOF
chmod 755 "$T/bin/pf1007-addp3"
rm -f "$T/dev/mmcblk0p3"
: > "$PF_TRACE_SPOOL"
set +e
pf_ensure_p3_node
erc=$?
set -e
[ "$erc" -ne 0 ] || fail "helper refuse succeeded"
grep -F -q 'p3-node add refuse' "$PF_TRACE_SPOOL" || fail "refuse log"

# mknod must refuse eMMC disk name
rm -f "$T/dev/mmcblk2p3"
set +e
pf_mknod_p3_from_sysfs mmcblk2
mrc=$?
set -e
[ "$mrc" -ne 0 ] || fail "mknod eMMC accepted"
if [ -e "$T/dev/mmcblk2p3" ]; then
    fail "mknod created eMMC p3"
fi

# mknod refuse p1-style name
set +e
pf_mknod_p3_from_sysfs mmcblk0p1
mrc=$?
set -e
[ "$mrc" -ne 0 ] || fail "mknod partition name accepted"

# Missing helper executable: ensure fails (E-17 path)
PF_ADDP3=$T/bin/missing-addp3
export PF_ADDP3
rm -f "$T/dev/mmcblk0p3"
set +e
pf_ensure_p3_node
erc=$?
set -e
[ "$erc" -ne 0 ] || fail "missing helper succeeded"

# Layout in production mode: helper fail is E-17, not a swallowed reread.
# pf_die holds; bound the wait. No real block device is opened.
installer_cleanup
installer_setup
: > "$T/mkfs.log"
mkdir -p "$T/dev"
cat > "$T/mock-addp3" << EOF
#!/bin/sh
echo refuse >> "$T/addp3.args"
exit 1
EOF
chmod 755 "$T/mock-addp3"
: > "$T/addp3.args"
_bytes=$(stat -c %s "$T/sd.img")
cat > "$T/run_layout.sh" << EOF
#!/bin/sh
set -eu
export PF_INSTALLER_TEST=0
export PF_DEV_ROOT="$T/dev"
export PF_P3_NODE_WAIT_S=0
export PF_ADDP3="$T/mock-addp3"
export PF_SD_DEV="$T/sd.img"
export PF_SD_NAME=mmcblk0
export PF_SD_BYTES=$_bytes
export PF_WORK="$T/work"
export PF_LIB="$ROOT/image/installer/lib"
export PF_MKFS_LOG="$T/mkfs.log"
export PF_UI="$ROOT/out/bin/pf1007-installer"
export PF_SYSFS="$T/sys"
export PF_PROC="$T/proc"
export PF_P1="$T/p1"
export PF_P3="$T/p3"
export PF_P4="$T/p4"
export PF_REPORT="$PF_REPORT"
export PF_LOG="$PF_LOG"
export PF_SCREEN="$T/screen.txt"
export PF_TRACE_SPOOL="$PF_TRACE_SPOOL"
# shellcheck disable=SC1091
. "\$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/sanitize.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/trace.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/report.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/wdt.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/identify.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/layout.sh"
pf_layout
EOF
set +e
timeout 30 sh "$T/run_layout.sh" >"$T/out" 2>"$T/err"
set -e
grep -q '^error=E-17.01$' "$PF_REPORT" || fail "layout helper fail was not E-17.01"
if grep -q '^error=E-07' "$PF_REPORT"; then
    fail "E-17 remapped to E-07"
fi
if [ -s "$T/mkfs.log" ]; then
    fail "E-17 ran mkfs"
fi
grep -F -q 'E-17' "$T/screen.txt" || fail "screen E-17"
installer_emmc_unchanged || fail "E-17 changed eMMC"

echo "test_p3_node ok"
installer_cleanup
