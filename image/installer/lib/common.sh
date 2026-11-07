# shellcheck shell=sh
# Shared installer helpers. Sourced by pf-firstboot.sh.

pf_is_test() {
    [ "${PF_INSTALLER_TEST:-}" = 1 ]
}

pf_sys() {
    if [ -n "${PF_SYSFS:-}" ]; then
        printf '%s\n' "$PF_SYSFS"
        return 0
    fi
    if pf_is_test; then
        printf '%s\n' "${PF_SYSFS:?}"
        return 0
    fi
    printf '%s\n' /sys
}

pf_proc() {
    if [ -n "${PF_PROC:-}" ]; then
        printf '%s\n' "$PF_PROC"
        return 0
    fi
    if pf_is_test; then
        printf '%s\n' "${PF_PROC:?}"
        return 0
    fi
    printf '%s\n' /proc
}

# True when path is a mountpoint in the proc mounts table. Spaces in the
# mountpoint are stored as \040. A plain directory is not a mount.
# sed/grep, not awk: awk on this host is an alternatives symlink that is
# absent in the production-path sandbox, and a miss must fail closed.
# Do not assign _mp; callers keep the mountpoint in their own name.
pf_mount_listed() {
    _listed_mp=$1
    _listed_mf=$(pf_proc)/mounts
    [ -n "$_listed_mp" ] && [ -f "$_listed_mf" ] || return 1
    sed -n 's/^[^ ][^ ]* \([^ ][^ ]*\).*/\1/p' "$_listed_mf" \
        | sed 's/\\040/ /g' \
        | grep -F -x -q -- "$_listed_mp"
}

pf_log() {
    _pl_msg=$1
    if command -v pf_trace >/dev/null 2>&1; then
        pf_trace log "$_pl_msg"
        return 0
    fi
    if [ -n "${PF_LOG:-}" ]; then
        mkdir -p "$(dirname "$PF_LOG")"
        printf '%s\n' "$_pl_msg" >> "$PF_LOG"
    fi
    printf '%s\n' "$_pl_msg" >&2
}

# Kernel class "device" links are relative (../..). The controller is on
# the canonical target, not in that raw text. An empty -f result falls
# back to the raw link so a fixture whose text already names the host
# still resolves.
# mutation-anchor: sysfs-canon
pf_sysfs_target() {
    _st=$1
    _got=$(readlink -f "$_st" 2>/dev/null || true)
    if [ -n "$_got" ]; then
        printf '%s\n' "$_got"
        return 0
    fi
    readlink "$_st" 2>/dev/null || true
}
# mutation-anchor: sysfs-canon-end

# Production allow-list: whole disks and boot parts on the PF MMC hosts.
# Test mode stays stricter (any /dev path or block device is refused) so
# file-backed fakes keep working. The sysfs device symlink is read from
# PF_SYSFS when that variable is set.
pf_refuse_prod() {
    _rp=$1
    _disk=
    case "$_rp" in
        /dev/mmcblk[0-9] | /dev/mmcblk[0-9][0-9])
            _disk=${_rp#/dev/}
            ;;
        /dev/mmcblk[0-9]boot[01] | /dev/mmcblk[0-9][0-9]boot[01])
            _disk=${_rp#/dev/}
            ;;
        *)
            pf_log "refuse device path $_rp"
            return 1
            ;;
    esac
    _link=$(pf_sysfs_target "$(pf_sys)/block/$_disk/device")
    case "$_link" in
        *1c0f000.mmc* | *1c11000.mmc*)
            return 0
            ;;
    esac
    pf_log "refuse device path $_rp"
    return 1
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
        return 0
    fi
    # mutation-anchor: refuse-prod-whitelist
    if ! pf_refuse_prod "$_rn"; then
        return 1
    fi
    # mutation-anchor: refuse-prod-whitelist-end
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
        if command -v pf_fsync_file >/dev/null 2>&1; then
            pf_fsync_file "$_pg" 2>/dev/null || true
        elif command -v fsync >/dev/null 2>&1; then
            fsync "$_pg" 2>/dev/null || true
        fi
    fi
    pf_log "step $1"
}

pf_ui() {
    _ui=${PF_UI:-/usr/bin/pf1007-installer}
    "$_ui" "$@"
}

# Set by pf_die so the EXIT trap does not show a second error screen.
PF_DIED=${PF_DIED:-0}

pf_die() {
    if [ "${PF_FAIL_CONTEXT:-0}" != 1 ]; then
        PF_FAIL_CONTEXT=1
        export PF_FAIL_CONTEXT
        if command -v pf_fail_context >/dev/null 2>&1; then
            pf_fail_context || true
        fi
        if command -v pf_trace_persist >/dev/null 2>&1; then
            pf_trace_persist || true
        fi
    fi
    PF_DIED=1
    export PF_DIED
    PF_ERR_CODE=$1
    PF_ERR_WHAT=$2
    PF_ERR_WHY=$3
    PF_ERR_NEED=${4:-}
    pf_log "FAIL $PF_ERR_CODE $PF_ERR_WHAT"
    if command -v pf_trace_persist >/dev/null 2>&1; then
        pf_trace_persist || true
    fi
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
    if pf_is_test; then
        exit 1
    fi
    # The screen stays up. Do not reboot. The held watchdog fd keeps being fed.
    if command -v pf_trace >/dev/null 2>&1; then
        pf_trace hold "no-automatic-reboot"
    fi
    while true; do
        sleep 60
    done
}
