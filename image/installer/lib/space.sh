# shellcheck shell=sh

pf_bytes_of() {
    if [ -f "$1" ]; then
        stat -c %s "$1"
        return 0
    fi
    if [ -b "$1" ]; then
        _bn=${1##*/}
        _secs=$(cat "$(pf_sys)/block/$_bn/size" 2>/dev/null || true)
        if [ -n "$_secs" ]; then
            awk -v s="$_secs" 'BEGIN { printf "%.0f\n", (s + 0) * 512 }'
            return 0
        fi
    fi
    printf '0\n'
}

# awk so 32-bit ash $(( )) cannot wrap need or the compare.
pf_space_lt() {
    awk -v h="$1" -v n="$2" 'BEGIN { exit ((h + 0) < (n + 0)) ? 0 : 1 }'
}

# mutation-anchor: space-check
pf_space_check() {
    PF_FN=pf_space_check
    export PF_FN
    _need=$1
    _have=${PF_BACKUP_FREE:-}
    if [ -z "$_have" ]; then
        if pf_is_test; then
            _have=${PF_SD_FREE_BYTES:-}
        else
            _have=$(df -B1 "$PF_P3" 2>/dev/null | awk 'NR==2 { print $4 }')
        fi
    fi
    case "$_have" in
        ''|*[!0-9]*)
            pf_die E-03.01 "SD card too small" \
                "could not measure free space on the backup partition"
            ;;
    esac
    if pf_space_lt "$_have" "$_need"; then
        pf_die E-03.01 "SD card too small" \
            "the backup needs more free space than this card has" \
            "need $_need bytes"
    fi
}
# mutation-anchor: space-check-end

pf_space_before() {
    PF_FN=pf_space_before
    export PF_FN
    _emmc_bytes=${PF_EMMC_BYTES:?}
    _need=$(awk -v e="$_emmc_bytes" 'BEGIN {
        printf "%.0f\n", (e + 0) / 2 + 256 * 1024 * 1024
    }')
    pf_space_check "$_need"
}

pf_space_after_pass1() {
    PF_FN=pf_space_after_pass1
    export PF_FN
    _nz=${PF_NONZERO:?}
    _b0=$(pf_bytes_of "$PF_BOOT0_DEV")
    _b1=$(pf_bytes_of "$PF_BOOT1_DEV")
    _need=$(awk -v nz="$_nz" -v b0="$_b0" -v b1="$_b1" 'BEGIN {
        printf "%.0f\n", (nz + 0) * 102 / 100 + 256 * 1024 * 1024 + (b0 + 0) + (b1 + 0)
    }')
    # mutation-anchor: space-free-fallback
    # Hardware leaves PF_SD_FREE_BYTES and PF_BACKUP_FREE unset. pf_space_check
    # then uses df. Do not expand an unset free-space fallback under set -u.
    # mutation-anchor: space-free-fallback-end
    pf_space_check "$_need"
}
