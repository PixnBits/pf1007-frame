#!/bin/sh
# An identify failure still stores the report on a proven SD p4.
# If that p4 cannot be proved or mounted, persistence is unavailable.
# eMMC is never the report disk. RAM is not described as persistent.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "$1" >&2
    if [ -n "${WORK:-}" ]; then
        printf '%s\n' "---- mount.log" >&2
        cat "$WORK/mount.log" >&2 2>/dev/null || true
        printf '%s\n' "---- outer" >&2
        cat "$WORK/outer.log" >&2 2>/dev/null || true
        printf '%s\n' "---- report" >&2
        cat "$WORK/card/pf1007-report.txt" "$WORK/ram/pf1007-report.txt" >&2 2>/dev/null || true
    fi
    exit 1
}

if ! command -v bwrap >/dev/null 2>&1; then
    fail "bwrap is required"
fi
BB=/bin/busybox
[ -x "$BB" ] || fail "busybox is required"

WORK=
trap 'rm -rf "$WORK"' EXIT

plant_prod() {
    _sys=$1
    _with_sd=$2
    _soc=$_sys/devices/platform/soc
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot0"
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot1"
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2p4"
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:3333/block/mmcblk9/mmcblk9p4"
    mkdir -p "$_soc/1c10000.mmc/mmc_host/mmc3/mmc3:4444/block/mmcblk3"
    mkdir -p "$_sys/class/mmc_host" "$_sys/block" "$_sys/bus/platform/devices"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2 \
        "$_sys/block/mmcblk2"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot0 \
        "$_sys/block/mmcblk2boot0"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot1 \
        "$_sys/block/mmcblk2boot1"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:3333/block/mmcblk9 \
        "$_sys/block/mmcblk9"
    ln -s ../devices/platform/soc/1c10000.mmc/mmc_host/mmc3/mmc3:4444/block/mmcblk3 \
        "$_sys/block/mmcblk3"
    ln -s ../.. "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/device"
    ln -s .. "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot0/device"
    ln -s .. "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot1/device"
    ln -s ../.. "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:3333/block/mmcblk9/device"
    ln -s ../.. "$_soc/1c10000.mmc/mmc_host/mmc3/mmc3:4444/block/mmcblk3/device"
    printf 'MMC\n' > "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/type"
    printf 'SD\n' > "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:3333/type"
    printf 'SDIO\n' > "$_soc/1c10000.mmc/mmc_host/mmc3/mmc3:4444/type"
    ln -s ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2 "$_sys/class/mmc_host/mmc2"
    ln -s ../../devices/platform/soc/1c10000.mmc/mmc_host/mmc3 "$_sys/class/mmc_host/mmc3"
    if [ "$_with_sd" != 1 ]; then
        return 0
    fi
    mkdir -p "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0/mmcblk0p1"
    mkdir -p "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0/mmcblk0p2"
    mkdir -p "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0/mmcblk0p4"
    ln -s ../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0 \
        "$_sys/block/mmcblk0"
    ln -s ../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0/mmcblk0p1 \
        "$_sys/block/mmcblk0p1"
    ln -s ../.. "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0/device"
    printf 'SD\n' > "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/type"
    ln -s ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0 "$_sys/class/mmc_host/mmc0"
}

run_case() {
    _name=$1
    _with_sd=$2
    _compat=$3
    _fault=$4
    _fail_p4=$5
    _want=$6
    rm -rf "$WORK"
    WORK=$(mktemp -d)
    pf_tmp_register "$WORK"
    mkdir -p "$WORK/root/tmp" "$WORK/ram" "$WORK/card" "$WORK/bin" \
        "$WORK/w" "$WORK/sys" "$WORK/proc/device-tree"
    # /report starts as RAM. A successful fake mount retargets the symlink
    # at the card directory. This user namespace cannot mount.
    ln -s "$WORK/ram" "$WORK/root/report"
    ln -s "$BB" "$WORK/bin/readlink"
    plant_prod "$WORK/sys" "$_with_sd"
    if [ "$_compat" = 1 ]; then
        printf 'pixnbits,pf1007\0allwinner,sun8i-a33\0' \
            > "$WORK/proc/device-tree/compatible"
    else
        printf 'allwinner,sun8i-a33\0' > "$WORK/proc/device-tree/compatible"
    fi
    : > "$WORK/proc/mounts"
    : > "$WORK/mount.log"
    cat > "$WORK/bin/mount" << EOF
#!/bin/sh
spec=
prev=
for a in "\$@"; do
    spec=\$prev
    prev=\$a
done
mp=\$prev
printf '%s\n' "\$*" >> "$WORK/mount.log"
if [ "$_fail_p4" = 1 ]; then
    echo "fail p4" >&2
    exit 32
fi
case "\$spec" in
    /dev/mmcblk0p4)
        [ "\$mp" = /report ] || exit 33
        rm -f /report
        ln -s "$WORK/card" /report
        printf 'fake %s fake rw 0 0\n' "\$mp" >> "$WORK/proc/mounts"
        exit 0
        ;;
esac
echo "refused \$spec" >&2
exit 34
EOF
    chmod +x "$WORK/bin/mount"
    _ui=$(readlink -f "$ROOT/out/bin/pf1007-installer")
    cat > "$WORK/run.sh" << EOF
#!/bin/sh
set -eu
export PF_INSTALLER_TEST=0
export PATH="$WORK/bin:/usr/bin:/bin"
export PF_SYSFS="$WORK/sys"
export PF_PROC="$WORK/proc"
export PF_MMC_WAIT_S=0
export PF_WORK="$WORK/w"
export PF_SCREEN="$WORK/screen.txt"
export PF_UI="$_ui"
export PF_MOUNT_LOG="$WORK/mount.log"
export PF_FAIL_P4="$_fail_p4"
export PF_FAULT="$_fault"
unset PF_P1 PF_P2 PF_P3 PF_P4 PF_LOG PF_REPORT PF_REPORT_PERSIST \
    PF_FAIL_CONTEXT PF_DMESG PF_SD_DEV PF_EMMC_DEV
mkdir -p "\$PF_WORK"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/report.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/identify.sh"
pf_identify
echo IDENTIFY_RETURNED > "$WORK/returned"
EOF
    chmod +x "$WORK/run.sh"
    set +e
    timeout -k 2 12 bwrap \
        --die-with-parent \
        --bind "$WORK/root" / \
        --ro-bind /bin /bin \
        --ro-bind /usr /usr \
        --ro-bind /lib /lib \
        --ro-bind /lib64 /lib64 \
        --ro-bind /etc /etc \
        --ro-bind "$ROOT" "$ROOT" \
        --ro-bind "$(dirname "$_ui")" "$(dirname "$_ui")" \
        --bind "$WORK" "$WORK" \
        --proc /proc \
        --dev /dev \
        -- /bin/sh "$WORK/run.sh" >"$WORK/outer.log" 2>&1
    set -e
    if [ -f "$WORK/returned" ]; then
        fail "$_name: identify returned"
    fi
    _card=$WORK/card/pf1007-report.txt
    _ram=$WORK/ram/pf1007-report.txt
    case "$_want" in
        card)
            [ -f "$_card" ] || fail "$_name: report is not on SD p4"
            [ ! -f "$_ram" ] || fail "$_name: report stayed on RAM"
            grep -q 'report_persist=sd-p4' "$_card" || fail "$_name: persist is not sd-p4"
            grep -q "error=$_compat_code" "$_card" || fail "$_name: missing error"
            grep -q '/dev/mmcblk0p4' "$WORK/mount.log" || fail "$_name: SD p4 was not mounted"
            if grep -E 'mmcblk2|mmcblk9|mmcblk3| /boot| /data' "$WORK/mount.log"; then
                fail "$_name: mounted something other than SD p4"
            fi
            ;;
        unavailable)
            [ -f "$_ram" ] || fail "$_name: report missing"
            [ ! -f "$_card" ] || fail "$_name: report was written onto a card"
            grep -q 'report_persist=unavailable' "$_ram" || fail "$_name: persist was not unavailable"
            if grep -q 'sd-p4' "$_ram"; then
                fail "$_name: RAM report claims SD persistence"
            fi
            grep -q 'sd_size=unknown' "$_ram" || fail "$_name: sd_size was not unknown"
            grep -q 'emmc_size=unknown' "$_ram" || fail "$_name: emmc_size was not unknown"
            grep -q 'firmware_status=unavailable' "$_ram" || fail "$_name: firmware_status was blank"
            if grep -E 'mmcblk2|mmcblk9|mmcblk3' "$WORK/mount.log"; then
                fail "$_name: eMMC or wifi was selected"
            fi
            ;;
    esac
}

# Early resolve failure, SD p4 still proved.
_compat_code=E-04
run_case resolve-fail 1 1 'resolve:fail' 0 card

# Missing compatible dies before resolve. The proved p4 still holds the report.
_compat_code=E-01
run_case no-compat 1 0 '' 0 card

# No safe SD. eMMC, its SD-typed decoy, and wifi are not a report disk.
_compat_code=E-04
run_case no-sd 0 1 '' 0 unavailable
if [ -s "$WORK/mount.log" ]; then
    fail "no-sd: a mount was attempted"
fi

# Proved SD whose p4 mount fails. Not E-07, and not a persistent claim.
_compat_code=E-04
run_case mount-fail 1 1 'resolve:fail' 1 unavailable
grep -q 'error=E-04' "$WORK/ram/pf1007-report.txt" || fail "mount-fail: not E-04"
if grep -q 'error=E-07' "$WORK/ram/pf1007-report.txt"; then
    fail "mount-fail: early p4 failure became E-07"
fi
grep -q '/dev/mmcblk0p4' "$WORK/mount.log" || fail "mount-fail: SD p4 was not attempted"

echo "test_report_persist ok"
