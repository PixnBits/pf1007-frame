# shellcheck shell=sh

pf_report_path() {
    if [ -n "${PF_REPORT:-}" ]; then
        printf '%s\n' "$PF_REPORT"
    else
        printf '%s\n' "${PF_P4:-/report}/pf1007-report.txt"
    fi
}

pf_report_write() {
    _code=$1
    _raw=$PF_WORK/report.raw
    _out=$(pf_report_path)
    mkdir -p "$(dirname "$_out")" "$PF_WORK"
    {
        printf 'PF1007 installer report\n'
        # mutation-anchor: backup-never-upload
        printf '%s\n' 'The p3 backup is a full eMMC dump that stays on the SD card and must never be uploaded.'
        printf '%s\n' 'This file is pf1007-report.txt only. Do not include the backup.'
        # mutation-anchor: backup-never-upload-end
        if [ -f "${PF_BUILDINFO:-}" ]; then
            cat "$PF_BUILDINFO"
        elif [ -f /etc/pf1007-build ]; then
            cat /etc/pf1007-build
        fi
        # mutation-anchor: err-report-subcode
        printf 'error=%s\n' "$_code"
        # mutation-anchor: err-report-subcode-end
        # mutation-anchor: report-why
        printf 'why=%s\n' "${PF_ERR_WHY:-}"
        # mutation-anchor: report-why-end
        printf 'step=%s\n' "${PF_STEP:-}"
        printf 'trap_rc=%s\n' "${PF_TRAP_RC:-}"
        printf 'trap_fn=%s\n' "${PF_TRAP_FN:-}"
        _md=$(pf_marker_dir)
        printf 'markers='
        ls "$_md" 2>/dev/null | tr '\n' ' '
        printf '\n'
        # mutation-anchor: report-fields
        printf 'emmc_size=%s\n' "${PF_EMMC_BYTES:-unknown}"
        _rn=${PF_EMMC_MANUF:-}
        if [ -z "$_rn" ] && [ -n "${PF_EMMC_NAME:-}" ]; then
            _rf=$(pf_sys)/block/$PF_EMMC_NAME/device/name
            if [ -f "$_rf" ]; then
                _rn=$(tr -d '\n\r' < "$_rf")
            fi
        fi
        printf 'emmc_name=%s\n' "${_rn:-unknown}"
        printf 'sd_size=%s\n' "${PF_SD_BYTES:-unknown}"
        if [ -f "$PF_WORK/fw-check.out" ]; then
            printf 'firmware:\n'
            cat "$PF_WORK/fw-check.out"
        fi
        printf 'firmware_status=%s\n' "${PF_FW_STATUS:-unavailable}"
        printf 'report_persist=%s\n' "${PF_REPORT_PERSIST:-unavailable}"
        if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then
            printf 'log:\n'
            cat "$PF_LOG"
        fi
        printf 'dmesg:\n'
        _dmout=$PF_WORK/dmesg.sel
        : > "$_dmout"
        if command -v pf_dmesg_emit >/dev/null 2>&1; then
            pf_dmesg_emit > "$_dmout" || true
        fi
        if [ -s "$_dmout" ]; then
            cat "$_dmout"
        else
            printf '%s\n' unavailable
        fi
        # mutation-anchor: report-fields-end
    } > "$_raw"
    pf_sanitize_file "$_raw" "$_out"
    pf_log "report persist=${PF_REPORT_PERSIST:-unavailable} $_out"
}
