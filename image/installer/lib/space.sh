# shellcheck shell=sh

pf_bytes_of() {
    if [ -f "$1" ]; then
        wc -c < "$1" | tr -d ' '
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

# mutation-anchor: space-check
pf_space_check() {
    _need=$1
    _have=${PF_BACKUP_FREE:-}
    if [ -z "$_have" ]; then
        if pf_is_test; then
            _have=${PF_SD_FREE_BYTES:?}
        else
            _have=$(df -B1 "$PF_P3" 2>/dev/null | awk 'NR==2 { print $4 }')
        fi
    fi
    if [ -z "$_have" ]; then
        pf_die E-03 "SD card too small" "could not measure free space on the backup partition"
    fi
    if [ "$_have" -lt "$_need" ]; then
        pf_die E-03 "SD card too small" \
            "the backup needs more free space than this card has" \
            "need $_need bytes"
    fi
}
# mutation-anchor: space-check-end

pf_space_before() {
    _emmc_bytes=${PF_EMMC_BYTES:?}
    _need=$((_emmc_bytes / 2 + 256 * 1024 * 1024))
    pf_space_check "$_need"
}

pf_space_after_pass1() {
    _nz=${PF_NONZERO:?}
    _b0=$(pf_bytes_of "$PF_BOOT0_DEV")
    _b1=$(pf_bytes_of "$PF_BOOT1_DEV")
    _need=$((_nz * 102 / 100 + 256 * 1024 * 1024 + _b0 + _b1))
    PF_BACKUP_FREE=${PF_SD_FREE_BYTES:-$PF_BACKUP_FREE}
    pf_space_check "$_need"
}
