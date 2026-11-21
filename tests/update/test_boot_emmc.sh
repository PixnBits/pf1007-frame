#!/bin/sh
# Source image/boot/boot-emmc.cmd unmodified. Shell functions stand in for
# the U-Boot commands. Runs once under dash and once under busybox sh.
set -eu
if [ "${PF_BOOT_INNER:-}" != 1 ]; then
    PF_BOOT_INNER=1 dash "$0"
    PF_BOOT_INNER=1 busybox sh "$0"
    exit 0
fi

ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
SCRIPT=$ROOT/image/boot/boot-emmc.cmd
SD=$ROOT/image/boot/boot.cmd
WANT_SD=4c9886256cece3c25a851e8dd3dc7f7d93a4c75e1ee08c1d274d11a6c4c48a3f
got_sd=$(sha256sum "$SD" | awk '{print $1}')
if [ "$got_sd" != "$WANT_SD" ]; then
    echo "image/boot/boot.cmd changed ($got_sd)" >&2
    exit 1
fi

BASE='loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_standalone'
fail=0

say() {
    echo "FAIL $1" >&2
    if [ -n "${2:-}" ]; then
        printf '%s\n' "$2" >&2
    fi
    fail=1
}

anchor_has() {
    _id=$1
    _needle=$2
    awk -v id="$_id" -v needle="$_needle" '
        index($0, "# mutation-anchor: " id "-end") { inside = 0; next }
        index($0, "# mutation-anchor: " id) && !index($0, "# mutation-anchor: " id "-") {
            inside = 1
            next
        }
        inside && index($0, needle) { found = 1 }
        END { exit found ? 0 : 1 }
    ' "$SCRIPT"
}

setenv() {
    _sn=$1
    if [ $# -lt 2 ]; then
        unset "$_sn" || true
        return 0
    fi
    shift
    # One quoted assignment: bootargs contains spaces and equals signs.
    export "$_sn=$1"
}

setexpr() {
    _se_name=$1
    _se_a=$2
    _se_op=$3
    _se_b=$4
    case "$_se_op" in
        +) _se_r=$((_se_a + _se_b)) ;;
        *) echo "bad setexpr $_se_op" >&2; return 1 ;;
    esac
    eval "$_se_name=\$_se_r"
    export "$_se_name"
}

itest() {
    test "$1" "$2" "$3"
}

saveenv() {
    mkdir -p "$PF_ENV_DISK"
    rm -f "$PF_ENV_DISK/boot_slot" "$PF_ENV_DISK/bootcount" \
        "$PF_ENV_DISK/bootlimit" "$PF_ENV_DISK/upgrade_available" \
        "$PF_ENV_DISK/rollback" "$PF_ENV_DISK/altbootcmd" \
        "$PF_ENV_DISK/bootargs" "$PF_ENV_DISK/pf_try"
    for _k in boot_slot bootcount bootlimit upgrade_available rollback; do
        eval "_set=\${$_k+x}"
        if [ "$_set" = x ]; then
            eval "_v=\$$_k"
            printf '%s\n' "$_v" > "$PF_ENV_DISK/$_k"
        fi
    done
    echo 1 >> "$PF_ENV_SAVES"
}

load() {
    _lp=$4
    printf '%s\n' "$*" >> "$PF_LOAD_LOG"
    if [ -f "$PF_TREE$_lp" ]; then
        return 0
    fi
    return 1
}

run() {
    # Expand once, then parse. A single eval treats the first word as a command.
    eval "eval \"\$$1\""
}

bootz() {
    printf '%s\n' "$*" > "$PF_BOOT_LOG"
    printf '%s\n' "$bootargs" > "$PF_BOOTARGS"
}

disk_get() {
    _dg=$1
    if [ -f "$PF_ENV_DISK/$_dg" ]; then
        cat "$PF_ENV_DISK/$_dg"
        return 0
    fi
    return 1
}

saves() {
    if [ -f "$PF_ENV_SAVES" ]; then
        wc -l < "$PF_ENV_SAVES" | tr -d ' '
    else
        echo 0
    fi
}

prepare_tree() {
    PF_TREE=$1
    for _s in a b; do
        mkdir -p "$PF_TREE/slot-$_s"
        printf '%s\n' "$_s-z" > "$PF_TREE/slot-$_s/zImage"
        printf '%s\n' "$_s-d" > "$PF_TREE/slot-$_s/sun8i-a33-pf1007-emmc.dtb"
        printf '%s\n' "$_s-i" > "$PF_TREE/slot-$_s/uInitrd"
        printf '%s\n' "$_s-c" > "$PF_TREE/slot-$_s/COMPLETE"
    done
}

reset_logs() {
    : > "$PF_LOAD_LOG"
    : > "$PF_ENV_SAVES"
    rm -f "$PF_BOOTARGS" "$PF_BOOT_LOG"
}

import_disk() {
    unset boot_slot bootcount bootlimit upgrade_available rollback altbootcmd
    unset bootargs pf_try fdt_high initrd_high
    for _k in boot_slot bootcount bootlimit upgrade_available rollback; do
        if [ -f "$PF_ENV_DISK/$_k" ]; then
            _v=$(cat "$PF_ENV_DISK/$_k")
            eval "$_k=\$_v"
            export "$_k"
        fi
    done
}

boot_once() {
    reset_logs
    set +u
    # shellcheck disable=SC1090
    . "$SCRIPT"
    set -u
}

export devtype=mmc devnum=0 distro_bootpart=1

if ! anchor_has boot-slot-select 'setenv pf_try'; then
    say "boot-slot-select anchor missing pf_try"
fi
if ! anchor_has boot-slot-select 'COMPLETE'; then
    say "boot-slot-select anchor missing COMPLETE"
fi
if ! anchor_has boot-rollback 'setenv altbootcmd'; then
    say "boot-rollback anchor missing altbootcmd"
fi
if ! anchor_has boot-rollback 'rollback 1'; then
    say "boot-rollback anchor missing rollback flip"
fi
if grep -v '^#' "$SCRIPT" | grep -q 'gpio'; then
    say "boot-emmc.cmd uses gpio"
fi

WORK=$(mktemp -d "${TMPDIR:-/tmp}/boot-emmc.XXXXXX")
trap 'rm -rf "$WORK"' EXIT

# Normal: slot a, upgrade unset, both slots complete. No saveenv.
(
    set +u
    PF_TREE=$WORK/normal
    PF_ENV_DISK=$WORK/normal-disk
    PF_LOAD_LOG=$WORK/normal.load
    PF_ENV_SAVES=$WORK/normal.saves
    PF_BOOTARGS=$WORK/normal.args
    PF_BOOT_LOG=$WORK/normal.boot
    prepare_tree "$PF_TREE"
    mkdir -p "$PF_ENV_DISK"
    unset boot_slot bootcount upgrade_available rollback altbootcmd bootargs pf_try
    boot_slot=a
    export boot_slot
    boot_once
    [ "$boot_slot" = a ]
    [ "$pf_try" = 0 ]
    [ "$upgrade_available" = 0 ]
    [ "$(saves)" = 0 ]
    [ ! -f "$PF_ENV_DISK/boot_slot" ]
    [ "$(cat "$PF_BOOTARGS")" = "$BASE pf_boot=mmc2 pf_slot=a pf_try=0" ]
    grep -q 'mmc 0:1 0x42000000 /slot-a/zImage' "$PF_LOAD_LOG"
    grep -q '0x43300000 /slot-a/uInitrd' "$PF_LOAD_LOG"
    [ "$(cat "$PF_BOOT_LOG")" = "0x42000000 0x43300000 0x43000000" ]
) || say "normal boot"

# Empty env defaults to slot a, pf_try=0, no saveenv.
(
    set +u
    PF_TREE=$WORK/empty
    PF_ENV_DISK=$WORK/empty-disk
    PF_LOAD_LOG=$WORK/empty.load
    PF_ENV_SAVES=$WORK/empty.saves
    PF_BOOTARGS=$WORK/empty.args
    PF_BOOT_LOG=$WORK/empty.boot
    prepare_tree "$PF_TREE"
    mkdir -p "$PF_ENV_DISK"
    unset boot_slot bootcount upgrade_available rollback altbootcmd bootargs pf_try bootlimit
    boot_once
    [ "$boot_slot" = a ]
    [ "$bootcount" = 0 ]
    [ "$upgrade_available" = 0 ]
    [ "$pf_try" = 0 ]
    [ "$(saves)" = 0 ]
    [ "$(cat "$PF_BOOTARGS")" = "$BASE pf_boot=mmc2 pf_slot=a pf_try=0" ]
) || say "empty env"

# Invalid slot and upgrade value. Corrected in RAM only.
(
    set +u
    PF_TREE=$WORK/bad
    PF_ENV_DISK=$WORK/bad-disk
    PF_LOAD_LOG=$WORK/bad.load
    PF_ENV_SAVES=$WORK/bad.saves
    PF_BOOTARGS=$WORK/bad.args
    PF_BOOT_LOG=$WORK/bad.boot
    prepare_tree "$PF_TREE"
    mkdir -p "$PF_ENV_DISK"
    boot_slot=zzz
    upgrade_available=2
    bootcount=9
    export boot_slot upgrade_available bootcount
    unset rollback altbootcmd bootargs pf_try
    boot_once
    [ "$boot_slot" = a ]
    [ "$upgrade_available" = 0 ]
    [ "$pf_try" = 0 ]
    [ "$(saves)" = 0 ]
    [ "$(cat "$PF_BOOTARGS")" = "$BASE pf_boot=mmc2 pf_slot=a pf_try=0" ]
) || say "invalid env"

# Missing COMPLETE on the selected slot: other slot, pf_try=fallback, no saveenv.
(
    set +u
    PF_TREE=$WORK/miss
    PF_ENV_DISK=$WORK/miss-disk
    PF_LOAD_LOG=$WORK/miss.load
    PF_ENV_SAVES=$WORK/miss.saves
    PF_BOOTARGS=$WORK/miss.args
    PF_BOOT_LOG=$WORK/miss.boot
    prepare_tree "$PF_TREE"
    rm -f "$PF_TREE/slot-a/COMPLETE"
    mkdir -p "$PF_ENV_DISK"
    boot_slot=a
    upgrade_available=0
    bootcount=0
    export boot_slot upgrade_available bootcount
    unset rollback altbootcmd bootargs pf_try
    boot_once
    # The subshell is the left side of ||, so a failed test does not abort it.
    # Each check exits the subshell itself.
    [ "$boot_slot" = b ] || exit 1
    [ "$pf_try" = fallback ] || exit 1
    [ "$(saves)" = 0 ] || exit 1
    [ ! -f "$PF_ENV_DISK/boot_slot" ] || exit 1
    [ "$(cat "$PF_BOOTARGS")" = "$BASE pf_boot=mmc2 pf_slot=b pf_try=fallback" ] || exit 1
    grep -q 'mmc 0:1 0x42000000 /slot-b/zImage' "$PF_LOAD_LOG" || exit 1
    if grep -q '/slot-a/zImage' "$PF_LOAD_LOG"; then
        exit 1
    fi
) || say "missing COMPLETE"

# Pending slot b: counts 1, 2, 3, then the 4th boot rolls back to a.
(
    set +u
    PF_TREE=$WORK/pend
    PF_ENV_DISK=$WORK/pend-disk
    PF_LOAD_LOG=$WORK/pend.load
    PF_ENV_SAVES=$WORK/pend.saves
    PF_BOOTARGS=$WORK/pend.args
    PF_BOOT_LOG=$WORK/pend.boot
    prepare_tree "$PF_TREE"
    mkdir -p "$PF_ENV_DISK"
    boot_slot=b
    upgrade_available=1
    export boot_slot upgrade_available
    unset bootcount rollback altbootcmd bootargs pf_try
    n=1
    while [ "$n" -le 3 ]; do
        boot_once
        [ "$boot_slot" = b ]
        [ "$pf_try" = 1 ]
        [ "$(saves)" = 1 ]
        [ "$(disk_get bootcount)" = "$n" ]
        [ "$(disk_get boot_slot)" = b ]
        [ "$(disk_get upgrade_available)" = 1 ]
        [ ! -f "$PF_ENV_DISK/rollback" ]
        [ ! -f "$PF_ENV_DISK/altbootcmd" ]
        [ "$(cat "$PF_BOOTARGS")" = "$BASE pf_boot=mmc2 pf_slot=b pf_try=1" ]
        grep -q "/slot-b/zImage" "$PF_LOAD_LOG"
        import_disk
        n=$((n + 1))
    done
    boot_once
    [ "$boot_slot" = a ]
    [ "$pf_try" = 0 ]
    [ "$rollback" = 1 ]
    [ "$(saves)" = 2 ]
    [ "$(disk_get boot_slot)" = a ]
    [ "$(disk_get bootcount)" = 0 ]
    [ "$(disk_get upgrade_available)" = 0 ]
    [ "$(disk_get rollback)" = 1 ]
    [ ! -f "$PF_ENV_DISK/altbootcmd" ]
    [ "$(cat "$PF_BOOTARGS")" = "$BASE pf_boot=mmc2 pf_slot=a pf_try=0 pf_rollback=1" ]
    # Linux sees pf_try=0 and pf_rollback=1. The failed build is not on the
    # command line. The commit script reads /data/update/pending_build.
    grep -q "/slot-a/zImage" "$PF_LOAD_LOG"
    if grep -q '/slot-b/zImage' "$PF_LOAD_LOG"; then
        exit 1
    fi
    import_disk
    boot_once
    [ "$(saves)" = 0 ]
    [ "$(disk_get bootcount)" = 0 ]
    [ "$(disk_get boot_slot)" = a ]
    [ "$(cat "$PF_BOOTARGS")" = "$BASE pf_boot=mmc2 pf_slot=a pf_try=0 pf_rollback=1" ]
) || say "pending counts and rollback"

# A stored bootcmd, bootargs, preboot, or altbootcmd is not used.
(
    set +u
    PF_TREE=$WORK/evil
    PF_ENV_DISK=$WORK/evil-disk
    PF_LOAD_LOG=$WORK/evil.load
    PF_ENV_SAVES=$WORK/evil.saves
    PF_BOOTARGS=$WORK/evil.args
    PF_BOOT_LOG=$WORK/evil.boot
    prepare_tree "$PF_TREE"
    mkdir -p "$PF_ENV_DISK"
    unset boot_slot bootcount upgrade_available rollback pf_try
    bootcmd='echo EVIL_BOOTCMD'
    preboot='echo EVIL_PREBOOT'
    bootargs='EVIL_BOOTARGS'
    altbootcmd='echo EVIL_ALT'
    export bootcmd preboot bootargs altbootcmd
    boot_once >"$WORK/evil.out" 2>&1 || true
    out=$(cat "$WORK/evil.out")
    case "$bootargs" in
        *EVIL*) exit 1 ;;
        *"pf_boot=mmc2 pf_slot=a pf_try=0"*) ;;
        *) exit 1 ;;
    esac
    case "$altbootcmd" in
        *EVIL*) exit 1 ;;
        *'setenv boot_slot'*) ;;
        *) exit 1 ;;
    esac
    case "$out" in
        *EVIL_*) exit 1 ;;
    esac
    [ "$(cat "$PF_BOOTARGS")" = "$BASE pf_boot=mmc2 pf_slot=a pf_try=0" ]
) || say "stored bootcmd bootargs preboot"

if [ "$fail" != 0 ]; then
    exit 1
fi
echo "test_boot_emmc ok"
