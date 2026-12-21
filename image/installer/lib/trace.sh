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
    _pftm_ff=$1
    if [ -z "$_pftm_ff" ] || [ ! -e "$_pftm_ff" ]; then
        return 1
    fi
    if command -v fsync >/dev/null 2>&1; then
        fsync "$_pftm_ff"
        return $?
    fi
    if command -v busybox >/dev/null 2>&1; then
        busybox sync "$_pftm_ff"
        return $?
    fi
    return 1
}

pf_trace_stamp() {
    _pftm_tu=0
    if [ -r /proc/uptime ]; then
        _pftm_tu=$(cut -d' ' -f1 /proc/uptime 2>/dev/null || echo 0)
    elif [ -n "${PF_PROC:-}" ] && [ -r "$PF_PROC/uptime" ]; then
        _pftm_tu=$(cut -d' ' -f1 "$PF_PROC/uptime" 2>/dev/null || echo 0)
    fi
    _pftm_tts=$(date -u +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || printf 'notime')
    printf '%s up=%s step=%s result=%s\n' "$_pftm_tts" "$_pftm_tu" "$1" "$2"
}

# One mirror write. A stuck close (gadget tty drain) must not hold pf_trace.
# mutation-anchor: trace-mirror-bound
pf_trace_mirror_one() {
    _pftm_nb=$1
    # mutation-anchor: trace-mirror-path-name
    _pftm_path=$2
    # mutation-anchor: trace-mirror-path-name-end
    if [ -z "$_pftm_path" ]; then
        return 0
    fi
    if command -v pf_is_test >/dev/null 2>&1 && pf_is_test \
        && [ -n "${PF_TRACE_MIRROR_HOOK:-}" ] && [ -x "$PF_TRACE_MIRROR_HOOK" ]; then
        (
            printf '%s\n' "$_pftm_tm" | "$PF_TRACE_MIRROR_HOOK" "$_pftm_path" >/dev/null 2>&1 || true
        ) &
    else
        if [ -z "$_pftm_nb" ] || [ ! -x "$_pftm_nb" ]; then
            return 0
        fi
        (
            printf '%s\n' "$_pftm_tm" | "$_pftm_nb" --nbwrite "$_pftm_path" >/dev/null 2>&1 || true
        ) &
    fi
    _pftm_mpid=$!
    _pftm_wi=0
    while [ "$_pftm_wi" -lt 5 ]; do
        if ! kill -0 "$_pftm_mpid" 2>/dev/null; then
            wait "$_pftm_mpid" 2>/dev/null || true
            return 0
        fi
        sleep 0.05 2>/dev/null || sleep 1
        _pftm_wi=$((_pftm_wi + 1))
    done
    # Child is our descendant. Do not wait: process-exit close of ttyGS0
    # still drains for GS_CLOSE_TIMEOUT.
    kill "$_pftm_mpid" 2>/dev/null || true
    return 0
}
# mutation-anchor: trace-mirror-bound-end

pf_trace_mirror() {
    _pftm_tm=$1
    if command -v pf_is_test >/dev/null 2>&1 && pf_is_test; then
        _pftm_nb=${PF_UI:-}
        # Files stand in for the gadget. The host binary must not open /dev.
        pf_trace_mirror_one "$_pftm_nb" "${PF_MIRROR:-}"
        pf_trace_mirror_one "$_pftm_nb" "${PF_MIRROR_KMSG:-}"
        pf_trace_mirror_one "$_pftm_nb" "${PF_MIRROR_TTY:-}"
        return 0
    fi
    _pftm_nb=/usr/bin/pf1007-installer
    # Same bound as the test hook. DTR skip in --nbwrite makes a closed
    # gadget fast; the wait still kills a stuck close of kmsg or ttyGS0.
    pf_trace_mirror_one "$_pftm_nb" /dev/kmsg
    pf_trace_mirror_one "$_pftm_nb" /dev/ttyGS0
}

pf_trace() {
    _pftm_tstep=$1
    _pftm_tres=$2
    _pftm_tline=$(pf_trace_stamp "$_pftm_tstep" "$_pftm_tres")
    if command -v pf_sanitize_line >/dev/null 2>&1; then
        _pftm_tline=$(pf_sanitize_line "$_pftm_tline")
    fi
    _pftm_spool=${PF_TRACE_SPOOL:-/tmp/pf-boot.log}
    mkdir -p "$(dirname "$_pftm_spool")" 2>/dev/null || true
    printf '%s\n' "$_pftm_tline" >> "$_pftm_spool" || true
    pf_fsync_file "$_pftm_spool" || true
    printf '%s\n' "$_pftm_tline" >&2
    pf_trace_mirror "$_pftm_tline"
    pf_trace_persist >/dev/null 2>&1 || true
}

# Test mode keeps the file-only seam: a regular directory is enough.
# Production accepts a destination only when it is a listed mountpoint.
pf_card_dir_ok() {
    _pftm_dir=$1
    [ -n "$_pftm_dir" ] && [ -d "$_pftm_dir" ] || return 1
    if command -v pf_is_test >/dev/null 2>&1 && pf_is_test; then
        return 0
    fi
    if ! command -v pf_mount_listed >/dev/null 2>&1; then
        return 1
    fi
    pf_mount_listed "$_pftm_dir"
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

pf_trace_bytes() {
    if [ ! -f "$1" ]; then
        printf '0\n'
        return 0
    fi
    wc -c < "$1" | tr -d ' \t\r'
}

pf_trace_state_dir() {
    if [ -n "${PF_TRACE_STATE:-}" ]; then
        printf '%s\n' "$PF_TRACE_STATE"
        return 0
    fi
    _std_spool=${PF_TRACE_SPOOL:-/tmp/pf-boot.log}
    printf '%s\n' "$(dirname "$_std_spool")/pf-trace-state"
}

pf_trace_boot_id() {
    _bid=none
    if [ -r /proc/sys/kernel/random/boot_id ]; then
        _bid=$(tr -cd 'A-Za-z0-9-' < /proc/sys/kernel/random/boot_id 2>/dev/null || true)
    fi
    if [ -z "$_bid" ]; then
        _bid=none
    fi
    _bid=$(printf '%s\n' "$_bid" | cut -c1-64)
    printf '%s\n' "$_bid"
}

pf_trace_up_s() {
    _tup=0
    if [ -r /proc/uptime ]; then
        _tup=$(cut -d' ' -f1 /proc/uptime 2>/dev/null || echo 0)
    elif [ -n "${PF_PROC:-}" ] && [ -r "$PF_PROC/uptime" ]; then
        _tup=$(cut -d' ' -f1 "$PF_PROC/uptime" 2>/dev/null || echo 0)
    fi
    case $_tup in
        ''|*[!0-9.]*) _tup=0 ;;
    esac
    printf '%s\n' "$_tup"
}

pf_trace_sep_count() {
    _scf=$1
    if [ ! -f "$_scf" ] || [ ! -s "$_scf" ]; then
        printf '0\n'
        return 0
    fi
    _scn=$(grep -c '^=== boot ' "$_scf" 2>/dev/null || true)
    case $_scn in
        ''|*[!0-9]*) _scn=0 ;;
    esac
    printf '%s\n' "$_scn"
}

# mutation-anchor: boot-log-cap
pf_trace_over_cap() {
    _oc_b=$(pf_trace_bytes "$1")
    _oc_s=$(pf_trace_bytes "$2")
    _oc_p=$(pf_trace_bytes "$3")
    _oc_cap=$4
    _oc_n=$((_oc_b + _oc_s + _oc_p))
    [ "$_oc_n" -gt "$_oc_cap" ]
}
# mutation-anchor: boot-log-cap-end

pf_trace_rotate_dest() {
    _rdest=$1
    _rbase=$2
    _rflag=$3
    if [ -f "$_rflag" ]; then
        return 0
    fi
    if [ -f "$_rdest" ]; then
        # mutation-anchor: boot-log-rotate
        mv -f "$_rdest" "$_rdest.1"
        pf_fsync_file "$(dirname "$_rdest")" || true
        # mutation-anchor: boot-log-rotate-end
        # mutation-anchor: boot-log-rotate-two
        :
        # mutation-anchor: boot-log-rotate-two-end
        # mutation-anchor: boot-log-rotate-none
        :
        # mutation-anchor: boot-log-rotate-none-end
    fi
    : > "$_rbase"
    : > "$_rflag"
}

# Keep a head and a tail. $1 is the output, $2 is the byte budget, $3 is the spool.
pf_trace_bound_spool() {
    _bout=$1
    _blim=$2
    _bsp=$3
    _bcap=${PF_BOOT_LOG_CAP:-262144}
    _bss=$(pf_trace_bytes "$_bsp")
    if [ "$_blim" -lt 1 ]; then
        : > "$_bout"
        return 0
    fi
    if [ "$_bss" -le "$_blim" ]; then
        cp "$_bsp" "$_bout"
        return 0
    fi
    _bpay=$((_blim - 40))
    if [ "$_bpay" -lt 2 ]; then
        _bpay=2
        if [ "$_blim" -lt 2 ]; then
            head -c "$_blim" "$_bsp" > "$_bout"
            return 0
        fi
    fi
    _bhead=32768
    _btail=$((_bcap - 65536))
    if [ "$_btail" -lt 1 ] || [ $((_bhead + _btail)) -gt "$_bpay" ]; then
        _bhead=$((_bpay / 2))
        _btail=$((_bpay - _bhead))
    fi
    if [ "$_bhead" -lt 1 ]; then
        _bhead=1
    fi
    if [ "$_btail" -lt 1 ]; then
        _btail=1
    fi
    _bguard=0
    while [ "$_bguard" -lt 40 ]; do
        _bguard=$((_bguard + 1))
        if [ $((_bhead + _btail)) -ge "$_bss" ]; then
            cp "$_bsp" "$_bout"
            return 0
        fi
        _bomit=$((_bss - _bhead - _btail))
        _bmark="... truncated ${_bomit} bytes ..."
        # A raw head may not end on a newline. The extra leading newline
        # makes the marker its own line. It is counted in the budget.
        _bml=$(printf '\n%s\n' "$_bmark" | wc -c | tr -d ' \t\r')
        if [ $((_bhead + _btail + _bml)) -le "$_blim" ]; then
            head -c "$_bhead" "$_bsp" > "$_bout"
            printf '\n%s\n' "$_bmark" >> "$_bout"
            tail -c "$_btail" "$_bsp" >> "$_bout"
            return 0
        fi
        if [ "$_bhead" -ge "$_btail" ] && [ "$_bhead" -gt 1 ]; then
            _bhead=$((_bhead / 2))
            if [ "$_bhead" -lt 1 ]; then
                _bhead=1
            fi
        elif [ "$_btail" -gt 1 ]; then
            _btail=$((_btail / 2))
            if [ "$_btail" -lt 1 ]; then
                _btail=1
            fi
        else
            break
        fi
    done
    _bomit=$((_bss - _bhead - _btail))
    if [ "$_bomit" -lt 1 ]; then
        cp "$_bsp" "$_bout"
        return 0
    fi
    _bmark="... truncated ${_bomit} bytes ..."
    _bml=$(printf '\n%s\n' "$_bmark" | wc -c | tr -d ' \t\r')
    if [ $((_bhead + _btail + _bml)) -gt "$_blim" ]; then
        head -c "$_blim" "$_bsp" > "$_bout"
        return 0
    fi
    head -c "$_bhead" "$_bsp" > "$_bout"
    printf '\n%s\n' "$_bmark" >> "$_bout"
    tail -c "$_btail" "$_bsp" >> "$_bout"
}

# Snapshot the previous boots once, and rotate once if this boot will not fit.
pf_trace_base_prepare() {
    _bp_dest=$1
    _bp_key=$2
    _bp_state=$(pf_trace_state_dir)
    _bp_spool=${PF_TRACE_SPOOL:-/tmp/pf-boot.log}
    _bp_cap=${PF_BOOT_LOG_CAP:-262144}
    case $_bp_cap in
        ''|*[!0-9]*) _bp_cap=262144 ;;
    esac
    mkdir -p "$_bp_state" || return 1
    _bp_base=$_bp_state/$_bp_key.base
    _bp_sep=$_bp_state/$_bp_key.sep
    _bp_rot=$_bp_state/$_bp_key.rotated
    if [ ! -f "$_bp_sep" ]; then
        if [ -f "$_bp_dest" ]; then
            cp "$_bp_dest" "$_bp_base" || return 1
        else
            : > "$_bp_base"
        fi
        _bp_cnt=$(pf_trace_sep_count "$_bp_base")
        # mutation-anchor: boot-log-counter
        _bp_n=$((_bp_cnt + 1))
        if [ "$_bp_n" -gt 9999 ]; then
            _bp_n=9999
        fi
        # mutation-anchor: boot-log-counter-end
        _bp_id=$(pf_trace_boot_id)
        _bp_up=$(pf_trace_up_s)
        # mutation-anchor: boot-log-sep
        printf '=== boot id=%s up=%s n=%s ===\n' "$_bp_id" "$_bp_up" "$_bp_n" > "$_bp_sep"
        # mutation-anchor: boot-log-sep-end
    fi
    if [ ! -f "$_bp_rot" ] && pf_trace_over_cap "$_bp_base" "$_bp_sep" "$_bp_spool" "$_bp_cap"; then
        pf_trace_rotate_dest "$_bp_dest" "$_bp_base" "$_bp_rot"
    fi
    return 0
}

# base + this boot's separator + the spool, truncated when it still exceeds the cap.
pf_trace_assemble() {
    _as_key=$1
    _as_state=$(pf_trace_state_dir)
    _as_spool=${PF_TRACE_SPOOL:-/tmp/pf-boot.log}
    _as_cap=${PF_BOOT_LOG_CAP:-262144}
    case $_as_cap in
        ''|*[!0-9]*) _as_cap=262144 ;;
    esac
    _as_base=$_as_state/$_as_key.base
    _as_sep=$_as_state/$_as_key.sep
    _as_piece=$_as_state/$_as_key.piece
    _as_out=$_as_state/$_as_key.out
    if pf_trace_over_cap "$_as_base" "$_as_sep" "$_as_spool" "$_as_cap"; then
        _as_b=$(pf_trace_bytes "$_as_base")
        _as_s=$(pf_trace_bytes "$_as_sep")
        _as_room=$((_as_cap - _as_b - _as_s))
        if [ "$_as_room" -lt 1 ]; then
            _as_room=$((_as_cap + 1024 - _as_b - _as_s))
        fi
        if [ "$_as_room" -lt 1 ]; then
            _as_room=1
        fi
        pf_trace_bound_spool "$_as_piece" "$_as_room" "$_as_spool" || return 1
    else
        cp "$_as_spool" "$_as_piece" || return 1
    fi
    cat "$_as_base" "$_as_sep" "$_as_piece" > "$_as_out" || return 1
    return 0
}

# 256 KiB append-only UI event log. One previous copy. Consent calls this.
pf_ui_events_prepare() {
    unset PF_UI_LOG_PERSIST
    if ! pf_card_dir_ok "${PF_P4:-}"; then
        return 0
    fi
    _ue=$PF_P4/pf-ui-events.log
    if [ -f "$_ue" ]; then
        _usz=$(pf_trace_bytes "$_ue")
        if [ "$_usz" -ge 262144 ]; then
            mv -f "$_ue" "$_ue.1"
            pf_fsync_file "$(dirname "$_ue")" || true
        fi
    fi
    PF_UI_LOG_PERSIST=$_ue
    export PF_UI_LOG_PERSIST
}

# Copy this boot onto the card. Does not mount anything.
# Returns 0 only when p4 received the assembled log.
pf_trace_store() {
    _st_dest=$1
    _st_key=$2
    _st_spool=${PF_TRACE_SPOOL:-/tmp/pf-boot.log}
    _st_out=
    # mutation-anchor: boot-log-append
    if ! pf_trace_base_prepare "$_st_dest" "$_st_key"; then
        return 1
    fi
    if ! pf_trace_assemble "$_st_key"; then
        return 1
    fi
    _st_out=$(pf_trace_state_dir)/$_st_key.out
    if ! cp "$_st_out" "$_st_dest.tmp" 2>/dev/null; then
        return 1
    fi
    # mutation-anchor: boot-log-append-end
    if ! pf_fsync_file "$_st_dest.tmp"; then
        return 1
    fi
    if ! mv -f "$_st_dest.tmp" "$_st_dest"; then
        return 1
    fi
    pf_fsync_file "$_st_dest" || true
    return 0
}

pf_trace_persist() {
    _pftm_spool=${PF_TRACE_SPOOL:-/tmp/pf-boot.log}
    if [ ! -f "$_pftm_spool" ]; then
        return 1
    fi
    _pftm_ok=0
    if pf_card_dir_ok "${PF_P4:-}"; then
        if pf_trace_store "$PF_P4/pf-boot.log" p4; then
            _pftm_ok=1
        fi
    fi
    if pf_card_log_ok; then
        mkdir -p "$(dirname "$PF_LOG")" 2>/dev/null || true
        pf_trace_store "$PF_LOG" p2 || true
    fi
    [ "$_pftm_ok" = 1 ]
}

# Success is claimed only from this boot's section on p4.
pf_trace_claim_success() {
    pf_trace firstboot-complete ok
    if ! pf_trace_persist; then
        return 1
    fi
    if [ -z "${PF_P4:-}" ] || [ ! -f "$PF_P4/pf-boot.log" ]; then
        return 1
    fi
    # mutation-anchor: claim-this-boot
    awk '
        BEGIN { seen = 0 }
        /^=== boot / { buf = ""; seen = 1; next }
        { buf = buf $0 ORS }
        END {
            if (!seen) exit 1
            if (index(buf, "step=firstboot-complete result=ok") > 0) exit 0
            exit 1
        }
    ' "$PF_P4/pf-boot.log"
    # mutation-anchor: claim-this-boot-end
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
