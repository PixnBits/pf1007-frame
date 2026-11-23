# shellcheck shell=sh
# Recovery card after install.done. No write.

pf_emmc_recovery_screen() {
    _sentence="Remove the card to start from internal storage."
    pf_log "$_sentence"
    if [ -n "${PF_SCREEN:-}" ]; then
        printf '%s\n' "$_sentence" >> "$PF_SCREEN"
    fi
    pf_ui --done || true
}

# 0 when install.done is present and the screen was shown.
# 1 when this boot is not a finished install.
pf_emmc_recovery_boot() {
    if [ -z "${PF_P1:-}" ]; then
        return 1
    fi
    if [ ! -f "$PF_P1/firstboot/install.done" ]; then
        return 1
    fi
    pf_emmc_recovery_screen
    return 0
}
