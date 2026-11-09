# shellcheck shell=sh
# Phase 1 stub. The eMMC install is issue 64.

target_describe() {
    printf '%s\n' "question=This replaces the frame’s original software with PF1007. The original can only come back from the backup on this card. Afterwards the frame starts without the card."
    printf '%s\n' "risk=Keep the card: it’s your backup. If anything goes wrong, it can bring the frame back."
}

target_preflight() {
    return 0
}

# mutation-anchor: install-stub-write
target_apply() {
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
