# shellcheck shell=sh
# Breadcrumbs. RAM spool first, then PFREPORT (p4) and p2 /log.
# Every line is timestamped and sanitized. fsync is per file.
# busybox 1.37 `sync -f FILE` is syncfs(2). Do not use it.
# `fsync FILE` and `busybox sync FILE` (no -f) are fsync(2).
# GNU sync FILE on the host is sync(2). Do not call that.

if ! command -v pf_sanitize_line >/dev/null 2>&1; then
    if [ -n "${PF_INSTALLER_ROOT:-}" ] && [ -f "$PF_INSTALLER_ROOT/lib/sanitize.sh" ]; then
        # shellcheck disable=SC1091
        . "$PF_INSTALLER_ROOT/lib/sanitize.sh"
    elif [ -f /usr/lib/pf1007/installer/lib/sanitize.sh ]; then
        # shellcheck disable=SC1091
        . /usr/lib/pf1007/installer/lib/sanitize.sh
    fi
fi

pf_fsync_file() {
    _ff=$1
    if [ -z "$_ff" ] || [ ! -e "$_ff" ]; then
        return 1
    fi
    if command -v fsync >/dev/null 2>&1; then
        fsync "$_ff"
        return $?
    fi
    if command -v busybox >/dev/null 2>&1; then
        busybox sync "$_ff"
        return $?
    fi
    return 1
}

pf_trace_stamp() {
    _tu=0
    if [ -r /proc/uptime ]; then
        _tu=$(cut -d' ' -f1 /proc/uptime 2>/dev/null || echo 0)
    elif [ -n "${PF_PROC:-}" ] && [ -r "$PF_PROC/uptime" ]; then
        _tu=$(cut -d' ' -f1 "$PF_PROC/uptime" 2>/dev/null || echo 0)
    fi
    _tts=$(date -u +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || printf 'notime')
    printf '%s up=%s step=%s result=%s\n' "$_tts" "$_tu" "$1" "$2"
}

pf_trace_mirror_one() {
    _nb=$1
    _path=$2
    if [ -z "$_path" ] || [ -z "$_nb" ] || [ ! -x "$_nb" ]; then
        return 0
    fi
    printf '%s\n' "$_tm" | "$_nb" --nbwrite "$_path" >/dev/null 2>&1 || true
}

pf_trace_mirror() {
    _tm=$1
    if command -v pf_is_test >/dev/null 2>&1 && pf_is_test; then
        _nb=${PF_UI:-}
        # Files stand in for the gadget. The host binary must not open /dev.
        pf_trace_mirror_one "$_nb" "${PF_MIRROR:-}"
        pf_trace_mirror_one "$_nb" "${PF_MIRROR_KMSG:-}"
        pf_trace_mirror_one "$_nb" "${PF_MIRROR_TTY:-}"
        return 0
    fi
    _nb=/usr/bin/pf1007-installer
    if [ ! -x "$_nb" ]; then
        return 0
    fi
    # Nonblocking. A missing gadget or a full buffer is a drop, not a wait.
    printf '%s\n' "$_tm" | "$_nb" --nbwrite /dev/kmsg >/dev/null 2>&1 || true
    printf '%s\n' "$_tm" | "$_nb" --nbwrite /dev/ttyGS0 >/dev/null 2>&1 || true
}

pf_trace() {
    _tstep=$1
    _tres=$2
    _tline=$(pf_trace_stamp "$_tstep" "$_tres")
    if command -v pf_sanitize_line >/dev/null 2>&1; then
        _tline=$(pf_sanitize_line "$_tline")
    fi
    _spool=${PF_TRACE_SPOOL:-/tmp/pf-boot.log}
    mkdir -p "$(dirname "$_spool")" 2>/dev/null || true
    printf '%s\n' "$_tline" >> "$_spool" || true
    pf_fsync_file "$_spool" || true
    printf '%s\n' "$_tline" >&2
    pf_trace_mirror "$_tline"
    pf_trace_persist >/dev/null 2>&1 || true
}

# Test mode keeps the file-only seam: a regular directory is enough.
# Production accepts a destination only when it is a listed mountpoint.
pf_card_dir_ok() {
    _dir=$1
    [ -n "$_dir" ] && [ -d "$_dir" ] || return 1
    if command -v pf_is_test >/dev/null 2>&1 && pf_is_test; then
        return 0
    fi
    if ! command -v pf_mount_listed >/dev/null 2>&1; then
        return 1
    fi
    pf_mount_listed "$_dir"
}

pf_card_log_ok() {
    [ -n "${PF_LOG:-}" ] || return 1
    if command -v pf_is_test >/dev/null 2>&1 && pf_is_test; then
        return 0
    fi
    [ -n "${PF_P2:-}" ] || return 1
    case "$PF_LOG" in
        "$PF_P2"/*) ;;
        *) return 1 ;;
    esac
    if ! command -v pf_mount_listed >/dev/null 2>&1; then
        return 1
    fi
    pf_mount_listed "$PF_P2"
}

# Copy the spool onto the SD card. Does not mount anything.
# Returns 0 only when p4 received the full spool.
pf_trace_persist() {
    _spool=${PF_TRACE_SPOOL:-/tmp/pf-boot.log}
    if [ ! -f "$_spool" ]; then
        return 1
    fi
    _ok=0
    if pf_card_dir_ok "${PF_P4:-}"; then
        _dest=$PF_P4/pf-boot.log
        if cp "$_spool" "$_dest.tmp" 2>/dev/null; then
            if pf_fsync_file "$_dest.tmp"; then
                if mv -f "$_dest.tmp" "$_dest"; then
                    pf_fsync_file "$_dest" || true
                    _ok=1
                fi
            fi
        fi
    fi
    if pf_card_log_ok; then
        mkdir -p "$(dirname "$PF_LOG")" 2>/dev/null || true
        if cp "$_spool" "$PF_LOG.tmp" 2>/dev/null && pf_fsync_file "$PF_LOG.tmp"; then
            mv -f "$PF_LOG.tmp" "$PF_LOG" || true
            pf_fsync_file "$PF_LOG" || true
        fi
    fi
    [ "$_ok" = 1 ]
}

# Success is claimed only after the line is on p4.
pf_trace_claim_success() {
    pf_trace firstboot-complete ok
    if ! pf_trace_persist; then
        return 1
    fi
    if [ -z "${PF_P4:-}" ] || [ ! -f "$PF_P4/pf-boot.log" ]; then
        return 1
    fi
    grep -q 'step=firstboot-complete result=ok' "$PF_P4/pf-boot.log"
}

pf_fail_context() {
    _sys=/sys
    if command -v pf_sys >/dev/null 2>&1; then
        _sys=$(pf_sys)
    elif [ -n "${PF_SYSFS:-}" ]; then
        _sys=$PF_SYSFS
    fi
    _blocks=$(ls "$_sys/block" 2>/dev/null || true)
    _blocks=$(printf '%s\n' "$_blocks" | tr '\n' ' ')
    pf_trace blocks "${_blocks:-none}"
    _proc=/proc
    if command -v pf_proc >/dev/null 2>&1; then
        _proc=$(pf_proc)
    elif [ -n "${PF_PROC:-}" ]; then
        _proc=$PF_PROC
    fi
    if [ -e "$_proc/device-tree/compatible" ]; then
        _comp=$(tr '\0' ',' < "$_proc/device-tree/compatible" 2>/dev/null || true)
        pf_trace compatible "$_comp"
    else
        pf_trace compatible missing
    fi
    if ! command -v pf_dmesg_emit >/dev/null 2>&1; then
        return 0
    fi
    pf_dmesg_emit | while IFS= read -r _line || [ -n "$_line" ]; do
        [ -n "$_line" ] || continue
        pf_trace mmc-dmesg "$_line"
    done || true
}
