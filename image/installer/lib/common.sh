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

# Test-mode seam. Newline-separated paths are treated as block devices
# so a regular-file check is not how they are accepted. Ignored when
# PF_INSTALLER_TEST is not 1. The list does not open the path.
pf_test_block_listed() {
    _tb=$1
    if ! pf_is_test; then
        return 1
    fi
    [ -n "${PF_TEST_BLOCK_NODES:-}" ] || return 1
    [ -n "$_tb" ] || return 1
    printf '%s\n' "$PF_TEST_BLOCK_NODES" | grep -F -x -q -- "$_tb"
}

# Seam hits count before [ -f ] and [ -b ], so a listed name is not a file.
pf_path_is_block() {
    if pf_test_block_listed "$1"; then
        return 0
    fi
    [ -b "$1" ]
}

# mutation-anchor: test-refuse-block
pf_refuse_node() {
    _rn=$1
    if pf_is_test; then
        if pf_test_block_listed "$_rn"; then
            case "$_rn" in
                /dev | /dev/*)
                    # mutation-anchor: refuse-block-seam
                    if ! pf_refuse_prod "$_rn"; then
                        return 1
                    fi
                    return 0
                    # mutation-anchor: refuse-block-seam-end
                    ;;
            esac
        fi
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
    PF_STEP=$1
    PF_FN=$1
    export PF_STEP PF_FN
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
    pf_show_progress "$1"
}

pf_ui() {
    _ui=${PF_UI:-/usr/bin/pf1007-installer}
    _uipaint=0
    _uiconsent=0
    _uichecklive=0
    _uiprev=
    _uirc=0
    for _uia in "$@"; do
        case $_uiprev in
            --checking)
                case $_uia in
                    1|2) _uichecklive=1 ;;
                    done) _uipaint=1 ;;
                esac
                ;;
        esac
        case $_uia in
            --consent)
                _uipaint=1
                _uiconsent=1
                ;;
            --progress|--error|--notnow|--unavailable|--done)
                _uipaint=1
                ;;
        esac
        _uiprev=$_uia
    done
    if [ "$_uichecklive" = 1 ]; then
        # mutation-anchor: check-no-persist
        unset PF_UI_LOG_PERSIST
        env -u PF_TRACE_SPOOL -u PF_UI_LOG_PERSIST "$_ui" "$@" || _uirc=$?
        return $_uirc
        # mutation-anchor: check-no-persist-end
    fi
    if [ "$_uipaint" = 1 ]; then
        if [ "$_uiconsent" = 1 ] && command -v pf_ui_events_prepare >/dev/null 2>&1; then
            pf_ui_events_prepare
        elif command -v pf_card_dir_ok >/dev/null 2>&1 && pf_card_dir_ok "${PF_P4:-}"; then
            PF_UI_LOG_PERSIST=$PF_P4/pf-ui-events.log
            export PF_UI_LOG_PERSIST
        else
            unset PF_UI_LOG_PERSIST
        fi
    fi
    if [ -z "${PF_TRACE_SPOOL:-}" ]; then
        PF_TRACE_SPOOL=/tmp/pf-boot.log "$_ui" "$@" || _uirc=$?
    else
        "$_ui" "$@" || _uirc=$?
    fi
    if [ "$_uipaint" = 1 ] && command -v pf_trace_persist >/dev/null 2>&1; then
        pf_trace_persist || true
    fi
    return $_uirc
}

# Paint one progress view and return. The framebuffer keeps the image.
# Unknown names are ignored so a log-only step cannot fail the install.
pf_show_progress() {
    case "$1" in
        ready|pass1|pass2|verify|extract|install|install:*)
            pf_ui --progress "$1" || true
            ;;
    esac
}

# Set by pf_die so the EXIT trap does not show a second error screen.
PF_DIED=${PF_DIED:-0}

pf_die() {
    # mutation-anchor: check-die-stop
    if command -v pf_check_stop >/dev/null 2>&1; then
        pf_check_stop || true
    fi
    # mutation-anchor: check-die-stop-end
    if command -v pf_extract_remove_work_img >/dev/null 2>&1; then
        pf_extract_remove_work_img || true
    fi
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
    if [ -n "${PF_ERR_WHY:-}" ]; then
        pf_log "FAIL why=$PF_ERR_WHY"
    fi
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

# Canonical positive integer: digits only, no leading zero, not zero.
pf_canon_positive() {
    case "$1" in
        ''|*[!0-9]*|0|0*) return 1 ;;
    esac
    return 0
}

# mutation-anchor: block-bytes-meta
# Bytes from class/block size (sectors) or blockdev --getsize64.
# $1 is the device basename. $2 is passed to blockdev and is not opened here.
# A bad sysfs value falls through. Nothing is logged; the caller decides.
pf_block_bytes_meta() {
    _bb_name=$1
    _bb_path=$2
    _bb_secs=
    _bb_sf=$(pf_sys)/class/block/$_bb_name/size
    if [ -f "$_bb_sf" ] && [ ! -L "$_bb_sf" ]; then
        IFS= read -r _bb_secs < "$_bb_sf" || true
    fi
    if pf_canon_positive "$_bb_secs"; then
        _bb_bytes=$(awk -v s="$_bb_secs" 'BEGIN { printf "%.0f\n", (s + 0) * 512 }')
        _bb_back=$(awk -v b="$_bb_bytes" 'BEGIN { printf "%.0f\n", (b + 0) / 512 }')
        if [ "$_bb_back" = "$_bb_secs" ] && pf_canon_positive "$_bb_bytes"; then
            printf '%s\n' "$_bb_bytes"
            return 0
        fi
    fi
    _bb_bin=$(command -v blockdev 2>/dev/null || true)
    if [ -n "$_bb_bin" ]; then
        _bb_bytes=$(blockdev --getsize64 "$_bb_path" 2>/dev/null) || _bb_bytes=
        if pf_canon_positive "$_bb_bytes"; then
            _bb_rem=$(awk -v b="$_bb_bytes" 'BEGIN { printf "%.0f\n", (b + 0) % 512 }')
            if [ "$_bb_rem" = 0 ]; then
                printf '%s\n' "$_bb_bytes"
                return 0
            fi
        fi
    fi
    return 1
}
# mutation-anchor: block-bytes-meta-end

# Size of an installer disk. Prints bytes on stdout and returns 0, or
# returns 1 after a sanitized log. Does not read device contents.
# Test mode sizes a regular file with stat. Production requires a block
# device that pf_refuse_node already allows.
pf_disk_bytes() {
    _db_path=$1
    _db_role=$2
    case "$_db_role" in
        emmc|sd) ;;
        *)
            pf_log "size: role is not emmc or sd"
            return 1
            ;;
    esac
    if [ -L "$_db_path" ]; then
        pf_log "size: $_db_role is a symlink"
        return 1
    fi
    if [ -b "$_db_path" ]; then
        if ! pf_refuse_node "$_db_path"; then
            return 1
        fi
        _db_name=${_db_path##*/}
        if _db_out=$(pf_block_bytes_meta "$_db_name" "$_db_path"); then
            printf '%s\n' "$_db_out"
            return 0
        fi
        pf_log "size: $_db_role sysfs and blockdev unavailable"
        return 1
    fi
    if [ -f "$_db_path" ] && pf_is_test; then
        _db_out=$(stat -c %s "$_db_path" 2>/dev/null) || _db_out=
        if pf_canon_positive "$_db_out"; then
            printf '%s\n' "$_db_out"
            return 0
        fi
        pf_log "size: $_db_role file size is not usable"
        return 1
    fi
    if [ -f "$_db_path" ]; then
        pf_log "size: $_db_role is not a block device"
        return 1
    fi
    pf_log "size: $_db_role sysfs and blockdev unavailable"
    return 1
}

# Never called. The mutation inserts an eMMC write so the tripwire can
# fail closed if a write path appears before #64.
# mutation-anchor: emmc-write-tripwire
pf_emmc_write_tripwire_never() {
    :
}
# mutation-anchor: emmc-write-tripwire-end
