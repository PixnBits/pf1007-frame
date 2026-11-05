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
        printf 'error=%s\n' "$_code"
        printf 'step=%s\n' "${PF_STEP:-}"
        _md=$(pf_marker_dir)
        printf 'markers='
        ls "$_md" 2>/dev/null | tr '\n' ' '
        printf '\n'
        printf 'emmc_size=%s\n' "${PF_EMMC_BYTES:-}"
        printf 'emmc_name=%s\n' "${PF_EMMC_MANUF:-unknown}"
        printf 'sd_size=%s\n' "${PF_SD_BYTES:-}"
        if [ -f "$PF_WORK/fw-check.out" ]; then
            printf 'firmware:\n'
            cat "$PF_WORK/fw-check.out"
        fi
        printf 'firmware_status=%s\n' "${PF_FW_STATUS:-}"
        if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then
            printf 'log:\n'
            cat "$PF_LOG"
        fi
        if [ -n "${PF_DMESG:-}" ] && [ -f "$PF_DMESG" ]; then
            printf 'dmesg:\n'
            cat "$PF_DMESG"
        elif ! pf_is_test; then
            printf 'dmesg:\n'
            dmesg 2>/dev/null | grep -iE 'mmc|silead|installer|pf1007' || true
        fi
    } > "$_raw"
    pf_sanitize_file "$_raw" "$_out"
    pf_log "report $_out"
}
