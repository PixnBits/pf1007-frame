# shellcheck shell=sh
# Phase 1 stub. The eMMC install is issue 64.

target_describe() {
    if [ -n "${PF_P1:-}" ] && [ -f "$PF_P1/firstboot/install.done" ]; then
        printf '%s\n' "question=Remove the card to start from internal storage."
        printf '%s\n' "risk=Keep the card in the frame. Hold for three seconds to reinstall."
        return 0
    fi
    printf '%s\n' "question=This replaces the frame’s original software with PF1007. The original can only come back from the backup on this card. Afterwards the frame starts without the card."
    printf '%s\n' "risk=Keep the card: it’s your backup. If anything goes wrong, it can bring the frame back."
}

# No eMMC write. Refuse unless MANIFEST.txt has one valid raw pair, then
# force a full gzip read and decompress. The later-boot size and mtime
# skip is a different check and is not used here.
# A background result is not this check. Call this function again before
# any write.
pf_preflight_refuse() {
    PF_VERIFY_CODE=$1
    export PF_VERIFY_CODE
    pf_log "$2"
    return 0
}

pf_preflight_cheap() {
    _pf_man=$PF_P3/MANIFEST.txt
    if [ ! -f "$_pf_man" ]; then
        pf_preflight_refuse E-22 "install preflight refused: MANIFEST.txt missing"
        return 1
    fi
    # mutation-anchor: preflight-nul
    _pf_nbytes=$(wc -c < "$_pf_man" | tr -d ' ')
    _pf_ntext=$(tr -d '\000' < "$_pf_man" | wc -c | tr -d ' ')
    if [ "$_pf_nbytes" != "$_pf_ntext" ]; then
        pf_preflight_refuse E-22 "install preflight refused: raw pair"
        return 1
    fi
    # mutation-anchor: preflight-nul-end
    _pf_sha_n=$(awk -F= '$1=="raw_sha256" { n++ } END { print n+0 }' "$_pf_man")
    _pf_raw_n=$(awk -F= '$1=="raw_bytes" { n++ } END { print n+0 }' "$_pf_man")
    _pf_nf=$(awk -F= '
        $1=="raw_sha256" || $1=="raw_bytes" { if (NF != 2) b=1 }
        END { print b+0 }
    ' "$_pf_man")
    if [ "$_pf_sha_n" != 1 ] || [ "$_pf_raw_n" != 1 ] || [ "$_pf_nf" != 0 ]; then
        pf_preflight_refuse E-22 "install preflight refused: raw pair"
        return 1
    fi
    _pf_sha=$(awk -F= '$1=="raw_sha256" { print $2; exit }' "$_pf_man")
    _pf_raw=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$_pf_man")
    # mutation-anchor: preflight-sha
    if ! pf_manifest_sha_ok "$_pf_sha"; then
        pf_preflight_refuse E-22 "install preflight refused: raw_sha256"
        return 1
    fi
    # mutation-anchor: preflight-sha-end
    # mutation-anchor: preflight-bytes
    if ! pf_manifest_bytes_ok "$_pf_raw"; then
        pf_preflight_refuse E-22 "install preflight refused: raw_bytes"
        return 1
    fi
    # mutation-anchor: preflight-bytes-end
    _pf_gz=$(awk 'NR==1 { print $1; exit }' "$_pf_man")
    if [ "$_pf_sha" = "$_pf_gz" ]; then
        pf_preflight_refuse E-22 "install preflight refused: raw hash matches gzip hash"
        return 1
    fi
    return 0
}

target_preflight() {
    if ! pf_preflight_cheap; then
        return 1
    fi
    if ! pf_install_full_verify; then
        return 1
    fi
    return 0
}

# mutation-anchor: install-stub-write
target_apply() {
    if pf_emmc_file_ok && pf_emmc_geometry_ok; then
        pf_emmc_install_apply
        return 0
    fi
    pf_log "install target is not available in this build"
    _dump=${PF_SCREEN:-}
    set -- --unavailable
    if [ -n "$_dump" ]; then
        set -- "$@" --dump "$_dump"
    fi
    pf_ui "$@" || true
    return 1
}
# mutation-anchor: install-stub-write-end

target_verify() {
    return 1
}

target_resume() {
    return 1
}

target_error_screen() {
    printf 'Install is not available in this build.\n'
}

if [ -n "${PF_LIB:-}" ] && [ -f "$PF_LIB/emmc-write.sh" ]; then
    # shellcheck disable=SC1091
    . "$PF_LIB/emmc-write.sh"
fi
if [ -n "${PF_LIB:-}" ] && [ -f "$(dirname "$PF_LIB")/recovery.sh" ]; then
    # shellcheck disable=SC1091
    . "$(dirname "$PF_LIB")/recovery.sh"
fi
