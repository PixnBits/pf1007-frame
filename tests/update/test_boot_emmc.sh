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
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
SCRIPT=$ROOT/image/boot/boot-emmc.cmd
SD=$ROOT/image/boot/boot.cmd
WANT_SD=fe1c067f07e33618c0a66cb05a1454f08bfd43c7dba0c68ece4fe20d98a331b7
got_sd=$(sha256sum "$SD" | awk '{print $1}')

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

# U-Boot v2025.10 store_result: with HASH_FLAG_ENV, a dest that starts with
# '*' is a memory address (the '*' is stripped). Any other dest is an
# environment variable name and is not written to RAM.
hash() {
    if [ "$1" != sha256 ]; then
        echo "bad hash $1" >&2
        return 1
    fi
    _haddr=$2
    _hlen=$(printf '%d' "0x$3") || return 1
    _hdest=$4
    if [ -z "${PF_RAM:-}" ] || [ ! -f "$PF_RAM/$_haddr" ]; then
        return 1
    fi
    _hhex=$(dd if="$PF_RAM/$_haddr" bs=1 count="$_hlen" status=none | sha256sum | awk '{ print $1 }')
    case "$_hdest" in
        \**)
            _hmem=${_hdest#\*}
            mkdir -p "$PF_RAM"
            python3 -c 'import sys
open(sys.argv[1], "wb").write(bytes.fromhex(sys.argv[2]))
' "$PF_RAM/$_hmem" "$_hhex"
            ;;
        [A-Za-z_]*)
            export "$_hdest=$_hhex" || return 1
            ;;
        *)
            ;;
    esac
}

# Sim self-check. A star dest writes 32 raw bytes. A bare dest does not.
_sim_ram=$(mktemp -d "${TMPDIR:-/tmp}/boot-hash-sim.XXXXXX")
pf_tmp_register "$_sim_ram"
printf 'abc' > "$_sim_ram/0x10"
PF_RAM=$_sim_ram
hash sha256 0x10 3 '*0x20' || {
    echo "star dest hash failed" >&2
    exit 1
}
_sim_expect=$(dd if="$_sim_ram/0x10" bs=1 count=3 status=none | sha256sum | awk '{ print $1 }')
_sim_got=$(python3 -c 'import sys; print(open(sys.argv[1],"rb").read().hex())' "$_sim_ram/0x20")
if [ "$_sim_got" != "$_sim_expect" ]; then
    echo "star dest did not write the digest to RAM" >&2
    exit 1
fi
hash sha256 0x10 3 pf_sim_digest || {
    echo "bare dest hash failed" >&2
    exit 1
}
if [ "${pf_sim_digest:-}" != "$_sim_expect" ]; then
    echo "bare dest did not export the digest" >&2
    exit 1
fi
if [ -e "$_sim_ram/pf_sim_digest" ]; then
    echo "bare dest wrote RAM at the variable name" >&2
    exit 1
fi
hash sha256 0x10 3 0x99 || {
    echo "numeric bare dest hash failed" >&2
    exit 1
}
if [ -e "$_sim_ram/0x99" ]; then
    echo "numeric bare dest wrote RAM" >&2
    exit 1
fi
unset pf_sim_digest PF_RAM
rm -rf "$_sim_ram"
unset _sim_ram _sim_expect _sim_got

setexpr() {
    _se_name=$1
    _se_a=${2:-0}
    _se_op=$3
    _se_b=${4:-0}
    # U-Boot setexpr parses operands as hexadecimal and stores hex.
    _se_a=$(printf '%d' "0x${_se_a}") || return 1
    _se_b=$(printf '%d' "0x${_se_b}") || return 1
    case "$_se_op" in
        +) _se_r=$((_se_a + _se_b)) ;;
        /) _se_r=$((_se_a / _se_b)) ;;
        %) _se_r=$((_se_a % _se_b)) ;;
        \*) _se_r=$((_se_a * _se_b)) ;;
        *) echo "bad setexpr $_se_op" >&2; return 1 ;;
    esac
    _se_hex=$(printf '%x' "$_se_r")
    eval "$_se_name=\$_se_hex"
    export "$_se_name"
}

itest() {
    test "$1" "$2" "$3"
}

# Decimal operands stay decimal, so boot-emmc itest keeps its values.
# A filesize such as 7b878 is hex from setexpr and is not a shell integer.
test() {
    if [ "$#" -eq 3 ]; then
        case "$2" in
            -eq|-ne|-gt|-ge|-lt|-le)
                case "$1$3" in
                    *[A-Fa-f]*)
                        _ta=$(printf '%d' "0x$1") || return 1
                        _tb=$(printf '%d' "0x$3") || return 1
                        command test "$_ta" "$2" "$_tb"
                        return
                        ;;
                esac
                ;;
        esac
    fi
    command test "$@"
}

# U-Boot size sets filesize and does not write the load buffer.
size() {
    _sp=$3
    if [ -f "$PF_TREE$_sp" ]; then
        filesize=$(stat -c %s "$PF_TREE$_sp")
        filesize=$(printf '%x' "$filesize")
        export filesize
        return 0
    fi
    return 1
}

saveenv() {
    mkdir -p "$PF_ENV_DISK"
    rm -f "$PF_ENV_DISK/boot_slot" "$PF_ENV_DISK/bootcount" \
        "$PF_ENV_DISK/bootlimit" "$PF_ENV_DISK/upgrade_available" \
        "$PF_ENV_DISK/rollback" "$PF_ENV_DISK/altbootcmd" \
        "$PF_ENV_DISK/bootargs" "$PF_ENV_DISK/pf_try" \
        "$PF_ENV_DISK/pf_emmc_boot0"
    for _k in boot_slot bootcount bootlimit upgrade_available rollback \
        pf_emmc_boot0; do
        eval "_set=\${$_k+x}"
        if [ "$_set" = x ]; then
            eval "_v=\$$_k"
            printf '%s\n' "$_v" > "$PF_ENV_DISK/$_k"
        fi
    done
    echo 1 >> "$PF_ENV_SAVES"
}

load() {
    _laddr=$3
    _lp=$4
    printf '%s\n' "$*" >> "$PF_LOAD_LOG"
    if [ -f "$PF_TREE$_lp" ]; then
        filesize=$(stat -c %s "$PF_TREE$_lp")
        filesize=$(printf '%x' "$filesize")
        export filesize
        if [ -n "${PF_RAM:-}" ]; then
            mkdir -p "$PF_RAM"
            # A mw.b before this load leaves a rounded buffer. Overlay the
            # file and keep that tail; do not replace the buffer.
            if [ -f "$PF_RAM/$_laddr" ]; then
                dd if="$PF_TREE$_lp" of="$PF_RAM/$_laddr" conv=notrunc status=none
            else
                cp "$PF_TREE$_lp" "$PF_RAM/$_laddr"
            fi
        fi
        return 0
    fi
    return 1
}

gpio() {
    if [ -n "${PF_GPIO_LOG:-}" ]; then
        printf '%s\n' "$*" >> "$PF_GPIO_LOG"
    fi
    return 0
}

_boot0_refuse() {
    case "$1" in
        /dev|/dev/*|*mmcblk*)
            return 1
            ;;
    esac
    if [ -L "$1" ] || [ -b "$1" ] || [ ! -f "$1" ]; then
        return 1
    fi
    return 0
}

mmc() {
    if [ -n "${PF_MMC_LOG:-}" ]; then
        printf '%s\n' "$*" >> "$PF_MMC_LOG"
    fi
    case "$1" in
        dev)
            if [ "${PF_MMC_DEV_FAIL:-}" = 1 ]; then
                return 1
            fi
            return 0
            ;;
        write)
            # Fail before any copy so the boot0 node stays unchanged.
            if [ "${PF_MMC_WRITE_FAIL:-}" = 1 ]; then
                return 1
            fi
            _ma=$2
            _mb=$4
            if [ -z "${PF_BOOT0_NODE:-}" ] || [ -z "${PF_RAM:-}" ]; then
                return 1
            fi
            _boot0_refuse "$PF_BOOT0_NODE" || return 1
            _msrc=$PF_RAM/$_ma
            if [ ! -f "$_msrc" ]; then
                return 1
            fi
            _mblocks=$(printf '%d' "0x$_mb") || return 1
            dd if="$_msrc" of="$PF_RAM/boot0-write.bin" bs=512 count="$_mblocks" status=none
            sh "$ROOT/tests/emmc/boot0-sim.sh" "$PF_RAM/boot0-write.bin" || return 1
            return 0
            ;;
        read)
            if [ "${PF_MMC_READ_FAIL:-}" = 1 ]; then
                return 1
            fi
            _ma=$2
            _mb=$4
            if [ -z "${PF_BOOT0_NODE:-}" ] || [ -z "${PF_RAM:-}" ]; then
                return 1
            fi
            _boot0_refuse "$PF_BOOT0_NODE" || return 1
            mkdir -p "$PF_RAM"
            _mdst=$PF_RAM/$_ma
            _mblocks=$(printf '%d' "0x$_mb") || return 1
            if [ -n "${PF_BOOT0_SIM_READBACK:-}" ] && [ -f "$PF_BOOT0_SIM_READBACK" ]; then
                dd if="$PF_BOOT0_SIM_READBACK" of="$_mdst" bs=512 count="$_mblocks" status=none
            else
                dd if="$PF_BOOT0_NODE" of="$_mdst" bs=512 count="$_mblocks" status=none
                if [ "${PF_BOOT0_SIM_MISMATCH:-}" = 1 ]; then
                    _flip=$(dd if="$_mdst" bs=1 count=1 status=none)
                    if [ "$_flip" = X ]; then
                        printf 'Y'
                    else
                        printf 'X'
                    fi | dd of="$_mdst" bs=1 count=1 conv=notrunc status=none
                fi
            fi
            return 0
            ;;
        *)
            return 1
            ;;
    esac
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
    if [ -n "${PF_MMC_LOG:-}" ]; then
        : > "$PF_MMC_LOG"
    fi
    if [ -n "${PF_GPIO_LOG:-}" ]; then
        : > "$PF_GPIO_LOG"
    fi
    unset filesize
}

import_disk() {
    unset boot_slot bootcount bootlimit upgrade_available rollback altbootcmd
    unset bootargs pf_try fdt_high initrd_high pf_emmc_boot0 filesize
    unset pf_emmc_boot0_blocks pf_emmc_boot0_mod pf_emmc_boot0_expect
    for _k in boot_slot bootcount bootlimit upgrade_available rollback \
        pf_emmc_boot0; do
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

boot_sd_once() {
    reset_logs
    set +u
    # U-Boot runs the next command when a bare mmc fails. errexit would abort
    # the script and hide a write that follows a failed mmc dev.
    set +e
    # boot.cmd uses setexpr '*'. U-Boot does not glob; the shell would.
    set -f
    # shellcheck disable=SC1090
    . "$SD"
    _boot_rc=$?
    set +f
    set -e
    set -u
    return $_boot_rc
}

prepare_sd_tree() {
    PF_TREE=$1
    mkdir -p "$PF_TREE/firstboot" "$PF_TREE/install"
    printf '%s\n' "z" > "$PF_TREE/zImage"
    printf '%s\n' "d-ro" > "$PF_TREE/sun8i-a33-pf1007-installer-ro.dtb"
    printf '%s\n' "d-am" > "$PF_TREE/sun8i-a33-pf1007-blindAM.dtb"
    printf '%s\n' "i" > "$PF_TREE/uInitrd"
    printf '1\n' > "$PF_TREE/firstboot/.present"
}

write_boot0_bytes() {
    dd if=/dev/zero of="$PF_TREE/install/boot0.bin" bs=1 count="$1" status=none
}

# Raw 32-byte SHA-256 of the boot0 image. U-Boot compares this with cmp.b.
seal_boot0_sha() {
    python3 -c 'import hashlib, sys
open(sys.argv[2], "wb").write(hashlib.sha256(open(sys.argv[1], "rb").read()).digest())
' "$PF_TREE/install/boot0.bin" "$PF_TREE/install/boot0.sha256"
}

mmc_wrote() {
    if [ -f "$PF_MMC_LOG" ] && grep -q 'write' "$PF_MMC_LOG"; then
        return 0
    fi
    return 1
}

# Print nothing and return 0 when the one-shot cap fits between the buffers.
# On failure print the reason. Cap is the largest accepted filesize (DIV-1).
# 0x42000000, 0x43000000, and 0x44000000 are 0x1000000 bytes (16 MiB) apart.
boot0_cap_fits_buffers() {
    _geom=$(awk '
        function grab(    i, f) {
            for (i = 1; i <= NF; i++) {
                f = $i
                gsub(/[^0-9A-Fa-fxX]/, "", f)
                if (f ~ /^0[xX][0-9A-Fa-f]+$/) {
                    return f
                }
            }
            return ""
        }
        {
            if ($0 ~ /setexpr[[:space:]]+pf_emmc_boot0_over/) {
                if (match($0, /\/[[:space:]]*[0-9A-Fa-f]+/)) {
                    div = substr($0, RSTART, RLENGTH)
                    gsub(/[^0-9A-Fa-f]/, "", div)
                }
            }
            if ($0 ~ /mmc[[:space:]]+write[[:space:]]/) {
                write_addr = grab()
            }
            if ($0 ~ /mmc[[:space:]]+read[[:space:]]/) {
                read_addr = grab()
            }
            if ($0 ~ /load / && $0 ~ /\/install\/boot0\.bin/) {
                nload = nload + 1
                loads[nload] = grab()
            }
        }
        END {
            if (nload < 2 || write_addr == "" || read_addr == "" || loads[2] == "" || div == "") {
                printf "%s\n", "PARSE"
                exit 0
            }
            printf "%s %s %s %s\n", write_addr, read_addr, loads[2], div
        }
    ' "$SD")
    if [ "$_geom" = PARSE ] || [ -z "$_geom" ]; then
        printf '%s\n' "boot0 buffer cap parse failed"
        return 1
    fi
    _w=${_geom%% *}
    _rest=${_geom#* }
    _r=${_rest%% *}
    _rest=${_rest#* }
    _s=${_rest%% *}
    _div=${_rest#* }
    _max=$((0x$_div - 1))
    _sp1=$((_w - _r))
    if [ "$_sp1" -lt 0 ]; then
        _sp1=$((0 - _sp1))
    fi
    _sp2=$((_w - _s))
    if [ "$_sp2" -lt 0 ]; then
        _sp2=$((0 - _sp2))
    fi
    _sp3=$((_r - _s))
    if [ "$_sp3" -lt 0 ]; then
        _sp3=$((0 - _sp3))
    fi
    _min=$_sp1
    if [ "$_sp2" -lt "$_min" ]; then
        _min=$_sp2
    fi
    if [ "$_sp3" -lt "$_min" ]; then
        _min=$_sp3
    fi
    if [ "$_min" -le 0 ] || [ "$_max" -gt "$_min" ]; then
        printf '%s\n' "cap $_max spacing $_min write $_w read $_r load $_s div $_div"
        return 1
    fi
    return 0
}

prepare_sd_boot0() {
    _case=$1
    PF_TREE=$WORK/sd-$_case
    PF_ENV_DISK=$WORK/sd-$_case-disk
    PF_LOAD_LOG=$WORK/sd-$_case.load
    PF_ENV_SAVES=$WORK/sd-$_case.saves
    PF_BOOTARGS=$WORK/sd-$_case.args
    PF_BOOT_LOG=$WORK/sd-$_case.boot
    PF_RAM=$WORK/sd-$_case-ram
    PF_MMC_LOG=$WORK/sd-$_case.mmc
    PF_GPIO_LOG=$WORK/sd-$_case.gpio
    PF_BOOT0_NODE=$WORK/sd-$_case-boot0
    PF_EMMC_BOOT0_SIM=$ROOT/tests/emmc/boot0-sim.sh
    unset PF_BOOT0_SIM_MISMATCH PF_BOOT0_SIM_READBACK
    unset PF_MMC_DEV_FAIL PF_MMC_WRITE_FAIL PF_MMC_READ_FAIL
    export PF_TREE PF_ENV_DISK PF_LOAD_LOG PF_ENV_SAVES PF_BOOTARGS PF_BOOT_LOG
    export PF_RAM PF_MMC_LOG PF_GPIO_LOG PF_BOOT0_NODE PF_EMMC_BOOT0_SIM
    mkdir -p "$PF_ENV_DISK" "$PF_RAM"
    dd if=/dev/zero of="$PF_BOOT0_NODE" bs=1024 count=4 status=none
    prepare_sd_tree "$PF_TREE"
    unset pf_emmc_boot0_blocks pf_emmc_boot0_mod pf_emmc_boot0_expect
    unset pf_emmc_boot0_over filesize
    pf_emmc_boot0=1
    export pf_emmc_boot0
}

sd_boot_continued() {
    [ -f "$PF_BOOT_LOG" ] || return 1
    [ "$(cat "$PF_BOOT_LOG")" = "0x42000000 0x43300000 0x43000000" ] || return 1
    [ -f "$PF_GPIO_LOG" ] || return 1
    grep -q 'set PH0' "$PF_GPIO_LOG" || return 1
    grep -q '0x42000000 /zImage' "$PF_LOAD_LOG" || return 1
}

boot0_flag_stays() {
    [ "${pf_emmc_boot0:-}" = 1 ] || return 1
    [ "$(saves)" = 0 ] || return 1
    [ ! -f "$PF_ENV_DISK/pf_emmc_boot0" ] || return 1
}

boot0_load_count() {
    if [ ! -f "$PF_LOAD_LOG" ]; then
        echo 0
        return 0
    fi
    grep -c '/install/boot0.bin' "$PF_LOAD_LOG" || true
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
if grep -nE 'mmc write|mmc dev' "$SCRIPT" >/dev/null; then
    say "boot-emmc.cmd writes hardware boot0"
fi
if ! grep -q 'if load .* /install/boot0.bin' "$SD"; then
    say "boot.cmd does not check boot0.bin load"
fi
if ! grep -q 'cmp.b' "$SD"; then
    say "boot.cmd has no cmp.b readback"
fi
if ! grep -q saveenv "$SD"; then
    say "boot.cmd has no saveenv"
fi
if grep -q 'setexpr pf_emmc_boot0_mod ${filesize} % 200' "$SD"; then
    say "boot.cmd still requires a 512-byte multiple"
fi
if ! grep -q 'setexpr pf_emmc_boot0_pad ${filesize} + 1ff' "$SD"; then
    say "boot.cmd does not round the boot0 size up"
fi
if ! grep -q 'setexpr pf_emmc_boot0_expect ${pf_emmc_boot0_pad} / 200' "$SD"; then
    say "boot.cmd block count is not the rounded size"
fi
if ! grep -q 'mw.b 0x42000000 0 ${pf_emmc_boot0_bytes}' "$SD"; then
    say "boot.cmd does not zero the boot0 load buffer"
fi
if ! awk '
    /mw\.b 0x42000000 0/ && !seen_mw { seen_mw = NR }
    /load .*0x42000000 \/install\/boot0\.bin/ && !seen_load { seen_load = NR }
    END {
        if (seen_mw == 0 || seen_load == 0 || seen_mw > seen_load) exit 1
    }
' "$SD"; then
    say "boot.cmd zeros the boot0 buffer after the load"
fi
if ! grep -q 'setexpr pf_emmc_boot0_over ${filesize} / 100001' "$SD"; then
    say "boot.cmd 1MiB cap is not hex setexpr / 100001"
fi
# Max accepted size is DIV-1: filesize / DIV is 0 only while filesize < DIV.
# That size must fit in the gap between the write, read, and second-load buffers.
if ! _cap_why=$(boot0_cap_fits_buffers); then
    say "boot0 size cap overlaps one-shot buffers" "$_cap_why"
fi
if grep -q 2097152 "$SD"; then
    say "boot.cmd still uses decimal 2097152"
fi
if grep -q '% 512' "$SD"; then
    say "boot.cmd still uses decimal setexpr % 512"
fi
if grep -v '^#' "$SD" | grep -q reset; then
    say "boot.cmd uses reset"
fi
if ! grep -q 'hash sha256' "$SD"; then
    say "boot.cmd does not hash boot0 before mmc"
fi
if ! grep -q '/install/boot0.sha256' "$SD"; then
    say "boot.cmd does not load boot0.sha256"
fi
# The digest check has to sit after the size checks and before mmc dev.
if ! awk '
    /^[[:space:]]*#/ { next }
    /hash sha256/ && !seen_hash { seen_hash = NR }
    /\/install\/boot0\.sha256/ && !seen_sum { seen_sum = NR }
    /mmc dev/ && !seen_mmc { seen_mmc = NR }
    END {
        if (seen_hash == 0 || seen_sum == 0 || seen_mmc == 0) exit 1
        if (seen_hash > seen_mmc || seen_sum > seen_mmc) exit 1
    }
' "$SD"; then
    say "boot.cmd hash check is not before mmc dev"
fi

WORK=$(mktemp -d "${TMPDIR:-/tmp}/boot-emmc.XXXXXX")
pf_tmp_register "$WORK"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/bin"
cat > "$WORK/bin/cmp.b" << 'EOF'
#!/bin/sh
set -eu
if [ "$#" -lt 3 ]; then
    exit 1
fi
a=$1
b=$2
n=$(printf '%d' "0x$3") || exit 1
case "$a$b$3" in
    /dev*|*mmcblk*) exit 1 ;;
esac
if [ -z "${PF_RAM:-}" ]; then
    exit 1
fi
fa=$PF_RAM/$a
fb=$PF_RAM/$b
case "$fa" in
    /dev|/dev/*|*mmcblk*) exit 1 ;;
esac
case "$fb" in
    /dev|/dev/*|*mmcblk*) exit 1 ;;
esac
if [ ! -f "$fa" ] || [ ! -f "$fb" ]; then
    exit 1
fi
ha=$(head -c "$n" "$fa" | sha256sum | awk '{print $1}')
hb=$(head -c "$n" "$fb" | sha256sum | awk '{print $1}')
[ "$ha" = "$hb" ]
EOF
chmod 755 "$WORK/bin/cmp.b"
cat > "$WORK/bin/mw.b" << 'EOF'
#!/bin/sh
# mw.b addr value count. count is hexadecimal, same as U-Boot mw.
set -eu
if [ "$#" -lt 3 ]; then
    exit 1
fi
addr=$1
val=$2
count=$(printf '%d' "0x$3") || exit 1
case "$addr$val$3" in
    /dev*|*mmcblk*) exit 1 ;;
esac
if [ -z "${PF_RAM:-}" ]; then
    exit 1
fi
mkdir -p "$PF_RAM"
python3 -c 'import sys
n = int(sys.argv[1])
v = int(sys.argv[2], 16) & 0xFF
open(sys.argv[3], "wb").write(bytes([v]) * n)
' "$count" "$val" "$PF_RAM/$addr"
if [ -n "${PF_MW_LOG:-}" ]; then
    printf '%s\n' "$*" >> "$PF_MW_LOG"
fi
EOF
chmod 755 "$WORK/bin/mw.b"
PATH="$WORK/bin:$PATH"
export PATH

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

(
    src=$WORK/sim-src
    dest=$WORK/sim-dest
    printf 'img\n' > "$src"
    cp "$src" "$dest"
    PF_BOOT0_NODE=/dev/null
    export PF_BOOT0_NODE
    if sh "$ROOT/tests/emmc/boot0-sim.sh" "$src" 2>/dev/null; then
        exit 1
    fi
    PF_BOOT0_NODE=$WORK/fake-mmcblk2
    : > "$PF_BOOT0_NODE"
    export PF_BOOT0_NODE
    if sh "$ROOT/tests/emmc/boot0-sim.sh" "$src" 2>/dev/null; then
        exit 1
    fi
    PF_BOOT0_NODE=$dest
    unset PF_BOOT0_SIM_READBACK PF_BOOT0_SIM_MISMATCH
    export PF_BOOT0_NODE
    sh "$ROOT/tests/emmc/boot0-sim.sh" "$src" || exit 1
    cmp -s "$src" "$dest" || exit 1
    PF_BOOT0_SIM_READBACK=/dev/null
    export PF_BOOT0_SIM_READBACK
    if sh "$ROOT/tests/emmc/boot0-sim.sh" "$src" 2>/dev/null; then
        exit 1
    fi
    unset PF_BOOT0_SIM_READBACK
    PF_BOOT0_NODE=$dest
    export PF_BOOT0_NODE
    _before=$(sha256sum "$dest" | awk '{print $1}')
    PF_MMC_WRITE_FAIL=1
    export PF_MMC_WRITE_FAIL
    if sh "$ROOT/tests/emmc/boot0-sim.sh" "$src" 2>/dev/null; then
        exit 1
    fi
    _after=$(sha256sum "$dest" | awk '{print $1}')
    [ "$_before" = "$_after" ] || exit 1
    unset PF_MMC_WRITE_FAIL
) || say "boot0-sim refuse"

# boot.cmd one-shot: load failure. No mmc write. Flag stays 1. SD boot continues.
(
    set +u
    PF_TREE=$WORK/sd-loadfail
    PF_ENV_DISK=$WORK/sd-loadfail-disk
    PF_LOAD_LOG=$WORK/sd-loadfail.load
    PF_ENV_SAVES=$WORK/sd-loadfail.saves
    PF_BOOTARGS=$WORK/sd-loadfail.args
    PF_BOOT_LOG=$WORK/sd-loadfail.boot
    PF_RAM=$WORK/sd-loadfail-ram
    PF_MMC_LOG=$WORK/sd-loadfail.mmc
    PF_GPIO_LOG=$WORK/sd-loadfail.gpio
    PF_BOOT0_NODE=$WORK/sd-loadfail-boot0
    PF_EMMC_BOOT0_SIM=$ROOT/tests/emmc/boot0-sim.sh
    export PF_TREE PF_ENV_DISK PF_LOAD_LOG PF_ENV_SAVES PF_BOOTARGS PF_BOOT_LOG
    export PF_RAM PF_MMC_LOG PF_GPIO_LOG PF_BOOT0_NODE PF_EMMC_BOOT0_SIM
    mkdir -p "$PF_ENV_DISK" "$PF_RAM"
    dd if=/dev/zero of="$PF_BOOT0_NODE" bs=1024 count=4 status=none
    prepare_sd_tree "$PF_TREE"
    unset pf_emmc_boot0_blocks pf_emmc_boot0_mod pf_emmc_boot0_expect filesize
    pf_emmc_boot0=1
    export pf_emmc_boot0
    boot_sd_once
    [ "${pf_emmc_boot0:-}" = 1 ] || exit 1
    [ "$(saves)" = 0 ] || exit 1
    [ ! -f "$PF_ENV_DISK/pf_emmc_boot0" ] || exit 1
    [ -f "$PF_BOOT_LOG" ] || exit 1
    [ "$(cat "$PF_BOOT_LOG")" = "0x42000000 0x43300000 0x43000000" ] || exit 1
    if mmc_wrote; then
        exit 1
    fi
) || say "boot0 load failure"

# boot.cmd one-shot: readback mismatch. Write happens. Flag stays 1. No saveenv.
(
    set +u
    PF_TREE=$WORK/sd-mismatch
    PF_ENV_DISK=$WORK/sd-mismatch-disk
    PF_LOAD_LOG=$WORK/sd-mismatch.load
    PF_ENV_SAVES=$WORK/sd-mismatch.saves
    PF_BOOTARGS=$WORK/sd-mismatch.args
    PF_BOOT_LOG=$WORK/sd-mismatch.boot
    PF_RAM=$WORK/sd-mismatch-ram
    PF_MMC_LOG=$WORK/sd-mismatch.mmc
    PF_GPIO_LOG=$WORK/sd-mismatch.gpio
    PF_BOOT0_NODE=$WORK/sd-mismatch-boot0
    PF_BOOT0_SIM_READBACK=$WORK/sd-mismatch-readback
    PF_BOOT0_SIM_MISMATCH=1
    PF_EMMC_BOOT0_SIM=$ROOT/tests/emmc/boot0-sim.sh
    export PF_TREE PF_ENV_DISK PF_LOAD_LOG PF_ENV_SAVES PF_BOOTARGS PF_BOOT_LOG
    export PF_RAM PF_MMC_LOG PF_GPIO_LOG PF_BOOT0_NODE PF_EMMC_BOOT0_SIM
    export PF_BOOT0_SIM_READBACK PF_BOOT0_SIM_MISMATCH
    mkdir -p "$PF_ENV_DISK" "$PF_RAM"
    dd if=/dev/zero of="$PF_BOOT0_NODE" bs=1024 count=4 status=none
    prepare_sd_tree "$PF_TREE"
    write_boot0_bytes 512
    seal_boot0_sha
    unset pf_emmc_boot0_blocks pf_emmc_boot0_mod pf_emmc_boot0_expect filesize
    pf_emmc_boot0=1
    export pf_emmc_boot0
    boot_sd_once
    [ "${pf_emmc_boot0:-}" = 1 ] || exit 1
    [ "$(saves)" = 0 ] || exit 1
    [ ! -f "$PF_ENV_DISK/pf_emmc_boot0" ] || exit 1
    [ -f "$PF_BOOT_LOG" ] || exit 1
    mmc_wrote || exit 1
) || say "boot0 readback mismatch"

# boot.cmd one-shot: success. Flag cleared in RAM and on disk. Second boot does not write.
(
    set +u
    PF_TREE=$WORK/sd-ok
    PF_ENV_DISK=$WORK/sd-ok-disk
    PF_LOAD_LOG=$WORK/sd-ok.load
    PF_ENV_SAVES=$WORK/sd-ok.saves
    PF_BOOTARGS=$WORK/sd-ok.args
    PF_BOOT_LOG=$WORK/sd-ok.boot
    PF_RAM=$WORK/sd-ok-ram
    PF_MMC_LOG=$WORK/sd-ok.mmc
    PF_GPIO_LOG=$WORK/sd-ok.gpio
    PF_BOOT0_NODE=$WORK/sd-ok-boot0
    PF_EMMC_BOOT0_SIM=$ROOT/tests/emmc/boot0-sim.sh
    unset PF_BOOT0_SIM_MISMATCH PF_BOOT0_SIM_READBACK
    export PF_TREE PF_ENV_DISK PF_LOAD_LOG PF_ENV_SAVES PF_BOOTARGS PF_BOOT_LOG
    export PF_RAM PF_MMC_LOG PF_GPIO_LOG PF_BOOT0_NODE PF_EMMC_BOOT0_SIM
    mkdir -p "$PF_ENV_DISK" "$PF_RAM"
    dd if=/dev/zero of="$PF_BOOT0_NODE" bs=1024 count=4 status=none
    prepare_sd_tree "$PF_TREE"
    write_boot0_bytes 512
    seal_boot0_sha
    unset pf_emmc_boot0_blocks pf_emmc_boot0_mod pf_emmc_boot0_expect filesize
    pf_emmc_boot0=1
    export pf_emmc_boot0
    boot_sd_once
    eval "_set=\${pf_emmc_boot0+x}"
    [ "$_set" != x ] || exit 1
    [ "$(saves)" = 1 ] || exit 1
    [ ! -f "$PF_ENV_DISK/pf_emmc_boot0" ] || exit 1
    [ -f "$PF_BOOT_LOG" ] || exit 1
    mmc_wrote || exit 1
    import_disk
    eval "_set=\${pf_emmc_boot0+x}"
    [ "$_set" != x ] || exit 1
    boot_sd_once
    if mmc_wrote; then
        exit 1
    fi
    [ -f "$PF_BOOT_LOG" ] || exit 1
) || say "boot0 success persistence"

# boot.cmd one-shot: insane sizes. No mmc write. Flag stays 1.
(
    set +u
    PF_TREE=$WORK/sd-insane
    PF_ENV_DISK=$WORK/sd-insane-disk
    PF_LOAD_LOG=$WORK/sd-insane.load
    PF_ENV_SAVES=$WORK/sd-insane.saves
    PF_BOOTARGS=$WORK/sd-insane.args
    PF_BOOT_LOG=$WORK/sd-insane.boot
    PF_RAM=$WORK/sd-insane-ram
    PF_MMC_LOG=$WORK/sd-insane.mmc
    PF_GPIO_LOG=$WORK/sd-insane.gpio
    PF_BOOT0_NODE=$WORK/sd-insane-boot0
    PF_EMMC_BOOT0_SIM=$ROOT/tests/emmc/boot0-sim.sh
    unset PF_BOOT0_SIM_MISMATCH PF_BOOT0_SIM_READBACK
    export PF_TREE PF_ENV_DISK PF_LOAD_LOG PF_ENV_SAVES PF_BOOTARGS PF_BOOT_LOG
    export PF_RAM PF_MMC_LOG PF_GPIO_LOG PF_BOOT0_NODE PF_EMMC_BOOT0_SIM
    mkdir -p "$PF_ENV_DISK" "$PF_RAM"
    dd if=/dev/zero of="$PF_BOOT0_NODE" bs=1024 count=4 status=none
    prepare_sd_tree "$PF_TREE"
    : > "$PF_TREE/install/boot0.bin"
    unset pf_emmc_boot0_blocks pf_emmc_boot0_mod pf_emmc_boot0_expect filesize
    pf_emmc_boot0=1
    export pf_emmc_boot0
    boot_sd_once
    [ "${pf_emmc_boot0:-}" = 1 ] || exit 1
    [ "$(saves)" = 0 ] || exit 1
    [ -f "$PF_BOOT_LOG" ] || exit 1
    if mmc_wrote; then
        exit 1
    fi
    write_boot0_bytes 100
    unset pf_emmc_boot0_blocks pf_emmc_boot0_mod pf_emmc_boot0_expect filesize
    pf_emmc_boot0=1
    export pf_emmc_boot0
    boot_sd_once
    [ "${pf_emmc_boot0:-}" = 1 ] || exit 1
    [ "$(saves)" = 0 ] || exit 1
    if mmc_wrote; then
        exit 1
    fi
    write_boot0_bytes 512
    unset pf_emmc_boot0_mod pf_emmc_boot0_expect filesize
    pf_emmc_boot0=1
    pf_emmc_boot0_blocks=99
    export pf_emmc_boot0 pf_emmc_boot0_blocks
    boot_sd_once
    [ "${pf_emmc_boot0:-}" = 1 ] || exit 1
    [ "$(saves)" = 0 ] || exit 1
    if mmc_wrote; then
        exit 1
    fi
    [ -f "$PF_BOOT_LOG" ] || exit 1
) || say "boot0 insane size"

# Failed mmc dev must not be followed by mmc write. Flag stays. SD boot continues.
(
    set +u
    prepare_sd_boot0 devfail
    printf 'B' | dd of="$PF_TREE/install/boot0.bin" bs=512 conv=sync status=none
    seal_boot0_sha
    _node=$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')
    PF_MMC_DEV_FAIL=1
    export PF_MMC_DEV_FAIL
    boot_sd_once || {
        echo "sd boot script aborted after failed mmc dev" >&2
        exit 1
    }
    if [ "$(cat "$PF_MMC_LOG")" != "dev 1 1" ]; then
        echo "failed mmc dev was followed by another mmc command" >&2
        cat "$PF_MMC_LOG" >&2
        exit 1
    fi
    if mmc_wrote; then
        echo "failed mmc dev was followed by mmc write" >&2
        exit 1
    fi
    boot0_flag_stays || exit 1
    sd_boot_continued || exit 1
    [ "$(boot0_load_count)" = 1 ] || exit 1
    if grep -q '0x44000000 /install/boot0.bin' "$PF_LOAD_LOG"; then
        echo "failed mmc dev still loaded the compare buffer" >&2
        exit 1
    fi
    [ "$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')" = "$_node" ] || exit 1
) || say "boot0 mmc dev failure"

# Failed mmc write: dev succeeded, write was attempted, no read, node unchanged.
(
    set +u
    prepare_sd_boot0 writefail
    printf 'B' | dd of="$PF_TREE/install/boot0.bin" bs=512 conv=sync status=none
    seal_boot0_sha
    _node=$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')
    PF_MMC_WRITE_FAIL=1
    export PF_MMC_WRITE_FAIL
    boot_sd_once || {
        echo "sd boot script aborted after failed mmc write" >&2
        exit 1
    }
    if [ "$(cat "$PF_MMC_LOG")" != "dev 1 1
write 0x42000000 0 1" ]; then
        echo "mmc write failure log was not dev-then-write" >&2
        cat "$PF_MMC_LOG" >&2
        exit 1
    fi
    if grep -q 'read' "$PF_MMC_LOG"; then
        echo "failed mmc write was followed by mmc read" >&2
        exit 1
    fi
    boot0_flag_stays || exit 1
    sd_boot_continued || exit 1
    [ "$(boot0_load_count)" = 1 ] || exit 1
    if grep -q '0x44000000 /install/boot0.bin' "$PF_LOAD_LOG"; then
        echo "failed mmc write still loaded the compare buffer" >&2
        exit 1
    fi
    [ "$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')" = "$_node" ] || exit 1
) || say "boot0 mmc write failure"

# Failed mmc read: write happened, no compare load, flag stays, SD boot continues.
(
    set +u
    prepare_sd_boot0 readfail
    printf 'B' | dd of="$PF_TREE/install/boot0.bin" bs=512 conv=sync status=none
    seal_boot0_sha
    _node=$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')
    PF_MMC_READ_FAIL=1
    export PF_MMC_READ_FAIL
    boot_sd_once || exit 1
    boot0_flag_stays || exit 1
    sd_boot_continued || exit 1
    if [ "$(boot0_load_count)" != 1 ]; then
        echo "failed mmc read continued to the compare load" >&2
        cat "$PF_LOAD_LOG" >&2
        exit 1
    fi
    if grep -q '0x44000000 /install/boot0.bin' "$PF_LOAD_LOG"; then
        echo "failed mmc read still loaded the compare buffer" >&2
        exit 1
    fi
    if [ "$(cat "$PF_MMC_LOG")" != "dev 1 1
write 0x42000000 0 1
read 0x43000000 0 1" ]; then
        echo "mmc read failure log was not dev-write-read" >&2
        cat "$PF_MMC_LOG" >&2
        exit 1
    fi
    [ "$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')" != "$_node" ] || exit 1
    _b0=$(dd if="$PF_BOOT0_NODE" bs=1 count=1 status=none)
    [ "$_b0" = B ] || exit 1
) || say "boot0 mmc read failure"

# Exactly 1 MiB is accepted and clears the flag. 1 MiB + 512 is the next case.
(
    set +u
    prepare_sd_boot0 onemib
    dd if=/dev/zero of="$PF_TREE/install/boot0.bin" bs=512 count=2048 status=none
    seal_boot0_sha
    boot_sd_once || exit 1
    eval "_set=\${pf_emmc_boot0+x}"
    [ "$_set" != x ] || exit 1
    [ "$(saves)" = 1 ] || exit 1
    [ ! -f "$PF_ENV_DISK/pf_emmc_boot0" ] || exit 1
    sd_boot_continued || exit 1
    [ "$(boot0_load_count)" = 2 ] || exit 1
    if [ "$(cat "$PF_MMC_LOG")" != "dev 1 1
write 0x42000000 0 800
read 0x43000000 0 800" ]; then
        echo "1MiB mmc log mismatch" >&2
        cat "$PF_MMC_LOG" >&2
        exit 1
    fi
    cmp -s "$PF_TREE/install/boot0.bin" "$PF_BOOT0_NODE" || exit 1
    import_disk
    eval "_set=\${pf_emmc_boot0+x}"
    [ "$_set" != x ] || exit 1
    boot_sd_once || exit 1
    if mmc_wrote; then
        exit 1
    fi
    sd_boot_continued || exit 1
) || say "boot0 exact 1MiB"

# 1 MiB + 512 must be rejected before any mmc write. Replaces the 2 MiB + 512 case.
(
    set +u
    prepare_sd_boot0 justover
    dd if=/dev/zero of="$PF_TREE/install/boot0.bin" bs=512 count=2049 status=none
    _node=$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')
    boot_sd_once || {
        echo "sd boot script aborted on 1MiB+512 boot0" >&2
        exit 1
    }
    if mmc_wrote; then
        echo "1MiB+512 boot0 was written" >&2
        cat "$PF_MMC_LOG" >&2
        exit 1
    fi
    boot0_flag_stays || exit 1
    sd_boot_continued || exit 1
    # The cap is applied before the load, so an over-cap file is not loaded.
    [ "$(boot0_load_count)" = 0 ] || exit 1
    [ "$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')" = "$_node" ] || exit 1
) || say "boot0 just over 1MiB"

# Hash mismatch: no mmc, flag stays, SD boot continues.
(
    set +u
    prepare_sd_boot0 hashbad
    printf 'B' | dd of="$PF_TREE/install/boot0.bin" bs=512 conv=sync status=none
    dd if=/dev/zero of="$PF_TREE/install/boot0.sha256" bs=1 count=32 status=none
    _node=$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')
    boot_sd_once || {
        echo "sd boot script aborted on boot0 hash mismatch" >&2
        exit 1
    }
    if [ -s "$PF_MMC_LOG" ]; then
        echo "hash mismatch still ran mmc" >&2
        cat "$PF_MMC_LOG" >&2
        exit 1
    fi
    boot0_flag_stays || exit 1
    sd_boot_continued || exit 1
    [ "$(boot0_load_count)" = 1 ] || exit 1
    if grep -q '0x44000000 /install/boot0.bin' "$PF_LOAD_LOG"; then
        echo "hash mismatch still loaded the compare buffer" >&2
        exit 1
    fi
    [ "$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')" = "$_node" ] || exit 1
) || say "boot0 hash mismatch"

# Good pin, then the image bytes change. The one-shot must not write.
(
    set +u
    prepare_sd_boot0 hashflip
    printf 'B' | dd of="$PF_TREE/install/boot0.bin" bs=512 conv=sync status=none
    seal_boot0_sha
    printf 'X' | dd of="$PF_TREE/install/boot0.bin" bs=1 seek=3 conv=notrunc status=none
    _node=$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')
    boot_sd_once || {
        echo "sd boot script aborted on flipped boot0.bin" >&2
        exit 1
    }
    if [ -s "$PF_MMC_LOG" ]; then
        echo "flipped boot0.bin still ran mmc" >&2
        cat "$PF_MMC_LOG" >&2
        exit 1
    fi
    boot0_flag_stays || exit 1
    sd_boot_continued || exit 1
    [ "$(boot0_load_count)" = 1 ] || exit 1
    [ "$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')" = "$_node" ] || exit 1
) || say "boot0 image flipped under pin"

# Missing checksum file: same refusal. No write, flag stays.
(
    set +u
    prepare_sd_boot0 hashmiss
    printf 'B' | dd of="$PF_TREE/install/boot0.bin" bs=512 conv=sync status=none
    rm -f "$PF_TREE/install/boot0.sha256"
    _node=$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')
    boot_sd_once || {
        echo "sd boot script aborted on missing boot0.sha256" >&2
        exit 1
    }
    if [ -s "$PF_MMC_LOG" ]; then
        echo "missing boot0.sha256 still ran mmc" >&2
        cat "$PF_MMC_LOG" >&2
        exit 1
    fi
    boot0_flag_stays || exit 1
    sd_boot_continued || exit 1
    [ "$(boot0_load_count)" = 1 ] || exit 1
    [ "$(sha256sum "$PF_BOOT0_NODE" | awk '{print $1}')" = "$_node" ] || exit 1
) || say "boot0 hash missing"

# Matching digest still writes, reads back, and clears the flag.
(
    set +u
    prepare_sd_boot0 hashok
    printf 'H' | dd of="$PF_TREE/install/boot0.bin" bs=512 conv=sync status=none
    seal_boot0_sha
    boot_sd_once || {
        echo "hash match boot aborted" >&2
        exit 1
    }
    if ! grep -q '0x41100000 /install/boot0.sha256' "$PF_LOAD_LOG"; then
        echo "hash match did not load boot0.sha256" >&2
        cat "$PF_LOAD_LOG" >&2
        exit 1
    fi
    eval "_set=\${pf_emmc_boot0+x}"
    if [ "$_set" = x ]; then
        echo "hash match flag stayed [${pf_emmc_boot0:-}]" >&2
        exit 1
    fi
    if [ "$(saves)" != 1 ]; then
        echo "hash match saves $(saves)" >&2
        exit 1
    fi
    if [ -f "$PF_ENV_DISK/pf_emmc_boot0" ]; then
        echo "hash match env flag file" >&2
        exit 1
    fi
    if ! mmc_wrote; then
        echo "hash match did not write" >&2
        cat "$PF_MMC_LOG" >&2
        exit 1
    fi
    if ! sd_boot_continued; then
        echo "hash match sd boot did not continue" >&2
        exit 1
    fi
    if [ "$(boot0_load_count)" != 2 ]; then
        echo "hash match load count $(boot0_load_count)" >&2
        cat "$PF_LOAD_LOG" >&2
        exit 1
    fi
    _len=$(stat -c %s "$PF_TREE/install/boot0.bin")
    if ! dd if="$PF_BOOT0_NODE" bs=1 count="$_len" status=none \
        | cmp -s - "$PF_TREE/install/boot0.bin"; then
        echo "hash match node mismatch" >&2
        exit 1
    fi
) || say "boot0 hash match"

# 505976 bytes is the pinned image length and is not a multiple of 512.
# Ceil is 989 blocks (0x3dd). The fixture is not the vendor image.
(
    set +u
    prepare_sd_boot0 odd
    PF_MW_LOG=$WORK/sd-odd.mw
    export PF_MW_LOG
    : > "$PF_MW_LOG"
    dd if=/dev/zero of="$PF_TREE/install/boot0.bin" bs=1 count=505976 status=none
    printf '\245' | dd of="$PF_TREE/install/boot0.bin" bs=1 conv=notrunc status=none
    printf '\132' | dd of="$PF_TREE/install/boot0.bin" bs=1 seek=505975 conv=notrunc status=none
    seal_boot0_sha
    boot_sd_once || {
        echo "odd-size boot0 script aborted" >&2
        exit 1
    }
    eval "_set=\${pf_emmc_boot0+x}"
    if [ "$_set" = x ]; then
        echo "odd-size boot0 flag stayed [${pf_emmc_boot0:-}]" >&2
        exit 1
    fi
    if ! mmc_wrote; then
        echo "odd-size boot0 was not written" >&2
        cat "$PF_MMC_LOG" >&2
        exit 1
    fi
    if [ "$(cat "$PF_MMC_LOG")" != "dev 1 1
write 0x42000000 0 3dd
read 0x43000000 0 3dd" ]; then
        echo "odd-size boot0 mmc log" >&2
        cat "$PF_MMC_LOG" >&2
        exit 1
    fi
    if [ "$(cat "$PF_MW_LOG")" != "0x42000000 0 7ba00" ]; then
        echo "odd-size boot0 buffer was not zeroed for 989 sectors" >&2
        cat "$PF_MW_LOG" >&2
        exit 1
    fi
    if [ "$(boot0_load_count)" != 2 ]; then
        echo "odd-size boot0 load count $(boot0_load_count)" >&2
        exit 1
    fi
    python3 - "$PF_TREE/install/boot0.bin" "$PF_RAM/boot0-write.bin" << 'PY'
import sys
src = open(sys.argv[1], "rb").read()
got = open(sys.argv[2], "rb").read()
if len(src) != 505976:
    sys.exit("fixture %d" % len(src))
if src[0] != 0xA5 or src[-1] != 0x5A:
    sys.exit("fixture pattern")
if len(got) != 989 * 512:
    sys.exit("write length %d" % len(got))
if got[:505976] != src:
    sys.exit("write prefix")
if got[505976:] != b"\x00" * (len(got) - 505976):
    sys.exit("write tail")
PY
) || say "boot0 odd size"

if [ "$got_sd" != "$WANT_SD" ]; then
    say "image/boot/boot.cmd changed ($got_sd)"
fi
if ! grep -F -q 'hash sha256 0x42000000 ${filesize} *0x41000000' "$SD"; then
    say "boot.cmd hash dest is not *0x41000000"
fi

if [ "$fail" != 0 ]; then
    exit 1
fi
echo "test_boot_emmc ok"
