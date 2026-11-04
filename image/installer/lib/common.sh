# shellcheck shell=sh
# Shared installer helpers. Sourced by pf-firstboot.sh.

pf_is_test() {
    [ "${PF_INSTALLER_TEST:-}" = 1 ]
}

pf_sys() {
    if pf_is_test; then
        printf '%s\n' "${PF_SYSFS:?}"
    else
        printf '%s\n' /sys
    fi
}

pf_proc() {
    if pf_is_test; then
        printf '%s\n' "${PF_PROC:?}"
    else
        printf '%s\n' /proc
    fi
}

pf_log() {
    _pl_msg=$1
    if [ -n "${PF_LOG:-}" ]; then
        mkdir -p "$(dirname "$PF_LOG")"
        printf '%s\n' "$_pl_msg" >> "$PF_LOG"
    fi
    printf '%s\n' "$_pl_msg" >&2
}

# mutation-anchor: test-refuse-block
pf_refuse_node() {
    _rn=$1
    if pf_is_test; then
        case "$_rn" in
            /dev | /dev/*)
                pf_log "refuse device path $_rn"
                return 1
                ;;
        esac
        if [ -b "$_rn" ]; then
            pf_log "refuse block device $_rn"
            return 1
        fi
    fi
    return 0
}
# mutation-anchor: test-refuse-block-end

pf_fault() {
    _fs=$1
    _fk=$2
    case "${PF_FAULT:-}" in
        "$_fs:$_fk") return 0 ;;
        *) return 1 ;;
    esac
}

pf_progress() {
    _pg=${PF_PROGRESS:-}
    if [ -n "$_pg" ]; then
        printf '%s\n' "$1" > "$_pg"
        if command -v fsync >/dev/null 2>&1; then
            fsync "$_pg" 2>/dev/null || true
        fi
    fi
    pf_log "step $1"
}

pf_ui() {
    _ui=${PF_UI:-/usr/bin/pf1007-installer}
    "$_ui" "$@"
}

pf_die() {
    PF_ERR_CODE=$1
    PF_ERR_WHAT=$2
    PF_ERR_WHY=$3
    PF_ERR_NEED=${4:-}
    pf_log "FAIL $PF_ERR_CODE $PF_ERR_WHAT"
    pf_report_write "$PF_ERR_CODE" || true
    _dump=${PF_SCREEN:-}
    set -- --error "$PF_ERR_CODE" --what "$PF_ERR_WHAT" --why "$PF_ERR_WHY"
    if [ -n "$PF_ERR_NEED" ]; then
        set -- "$@" --need "$PF_ERR_NEED"
    fi
    if [ -n "$_dump" ]; then
        set -- "$@" --dump "$_dump"
    fi
    pf_ui "$@" || true
    exit 1
}
