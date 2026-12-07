#!/bin/sh
# Stage boot-disk p1/firmware into /lib/firmware and load silead.
# POSIX busybox sh. Does not load aic8800. Failure is E-32 and exit 1.
# Test seams: PF_FIRMWARE_LOAD_TEST, PF_FIRMWARE_SRC, PF_FIRMWARE_DEST_LIB,
# PF_FIRMWARE_MOUNTPOINT, PF_CHECK_FIRMWARE, PF_TOUCH_NODE, PF_TOUCH_FAIL,
# PF_SILEAD_KO, PF_UI, plus PF_SYSFS, PF_CMDLINE, PF_BOOT_MEDIUM_WAIT.
set -eu

_mounted=0
_mnt=${PF_FIRMWARE_MOUNTPOINT:-/run/pf-firmware}
_list=
_src=
_stage=

pf_fw_cleanup() {
    if [ -n "${_stage:-}" ]; then
        rm -rf "$_stage"
        _stage=
    fi
    if [ "${_mounted:-0}" != 1 ]; then
        return 0
    fi
    _mounted=0
    # mutation-anchor: fw-load-umount
    umount "$_mnt" 2>/dev/null || true
    # mutation-anchor: fw-load-umount-end
}

trap pf_fw_cleanup EXIT

if [ "${PF_FIRMWARE_LOAD_TEST:-}" = 1 ]; then
    if [ -z "${PF_WORK:-}" ] || [ ! -d "$PF_WORK" ]; then
        printf '%s\n' "pf-firmware-load: PF_WORK required" >&2
        exit 1
    fi
    case $PF_WORK in
        /dev | /dev/* | *mmcblk*)
            printf '%s\n' "pf-firmware-load: bad PF_WORK" >&2
            exit 1
            ;;
    esac
    # shellcheck disable=SC1090
    . "${0%/*}/pf-boot-medium.sh"
    if [ -z "${PF_BOOT_MEDIUM_WAIT:-}" ]; then
        PF_BOOT_MEDIUM_WAIT=0
        export PF_BOOT_MEDIUM_WAIT
    fi
else
    # shellcheck disable=SC1091
    . /usr/lib/pf1007/pf-boot-medium.sh
fi

pf_fw_bad_path() {
    case $1 in
        /dev | /dev/* | *mmcblk*) return 0 ;;
    esac
    return 1
}

pf_fw_log() {
    if [ "${PF_FIRMWARE_LOAD_TEST:-}" = 1 ]; then
        printf '%s\n' "$1" >> "$PF_WORK/firmware-load.log" || true
        return 0
    fi
    printf '%s\n' "$1" >> /tmp/firmware-load.log 2>/dev/null || true
    printf '%s\n' "$1" > /dev/kmsg 2>/dev/null || true
}

pf_fw_backlight_on() {
    _bl=
    _b=
    _sys=
    _max=
    if [ "${PF_FIRMWARE_LOAD_TEST:-}" = 1 ]; then
        printf '%s\n' "backlight on" >> "$PF_WORK/actions.log"
        if [ -z "${PF_SYSFS:-}" ]; then
            return 0
        fi
    fi
    _sys=$(pf_boot_sys)
    for _b in "$_sys"/class/backlight/*; do
        if [ -d "$_b" ] && [ ! -L "$_b" ]; then
            _bl=$_b
            break
        fi
    done
    if [ -z "$_bl" ]; then
        return 0
    fi
    if [ -L "$_bl/brightness" ] || [ -L "$_bl/max_brightness" ]; then
        return 0
    fi
    if [ ! -f "$_bl/max_brightness" ] || [ ! -f "$_bl/brightness" ]; then
        return 0
    fi
    _max=$(cat "$_bl/max_brightness" 2>/dev/null || true)
    case $_max in
        '' | *[!0-9]*) return 0 ;;
    esac
    printf '%s\n' "$_max" > "$_bl/brightness" 2>/dev/null || true
}

pf_fw_wait_fb0() {
    _i=0
    if [ "${PF_FIRMWARE_LOAD_TEST:-}" = 1 ]; then
        printf '%s\n' "wait-fb0" >> "$PF_WORK/actions.log"
        return 0
    fi
    while [ ! -e /dev/fb0 ] && [ "$_i" -lt 20 ]; do
        sleep 1
        _i=$((_i + 1))
    done
}

# On-screen sentences match k_err E-32. The hash, when there is one, stays in the log.
pf_fw_show_error() {
    _code=$1
    _why=$2
    _detail=${3:-}
    _what="The touch or Wi-Fi files on the frame’s internal storage could not be loaded."
    _need="Leave the frame as it is and report this. The installer card can start it."
    _ui=${PF_UI:-/usr/bin/pf1007-installer}
    pf_fw_backlight_on
    pf_fw_wait_fb0
    # The error screen is backgrounded so pid1 can stay up. Ignore HUP so
    # this script's exit does not stop that screen.
    trap '' HUP
    "$_ui" --error "$_code" --what "$_what" --why "$_why" --need "$_need" &
    pf_fw_log "pf-firmware-load: ${_code} ${_why}"
    if [ -n "$_detail" ]; then
        pf_fw_log "pf-firmware-load: ${_detail}"
    fi
    # mutation-anchor: fw-load-error-return
    exit 1
    # mutation-anchor: fw-load-error-return-end
}

pf_fw_mount_p1() {
    _disk=$1
    # mutation-anchor: fw-load-disk-name
    case $_disk in
        mmcblk[0-9] | mmcblk[0-9][0-9]) ;;
        *) return 1 ;;
    esac
    # mutation-anchor: fw-load-disk-name-end
    if pf_fw_bad_path "$_mnt"; then
        return 1
    fi
    mkdir -p "$_mnt" || return 1
    # mutation-anchor: fw-load-mount-p2
    # mutation-anchor: fw-load-mount-flags
    if mount -t ext4 -o ro,nosuid,nodev,noexec,noatime "/dev/${_disk}p1" "$_mnt"; then
        _mounted=1
        return 0
    fi
    return 1
    # mutation-anchor: fw-load-mount-flags-end
    # mutation-anchor: fw-load-mount-p2-end
}

pf_fw_resolve_src() {
    _disk=
    if [ -n "${PF_FIRMWARE_SRC+x}" ]; then
        if [ -z "$PF_FIRMWARE_SRC" ] || pf_fw_bad_path "$PF_FIRMWARE_SRC"; then
            pf_fw_show_error E-32.01 "The firmware directory on the frame’s internal storage is missing."
        fi
        _src=$PF_FIRMWARE_SRC
        return 0
    fi
    _disk=$(pf_select_boot_disk) || _disk=
    if [ -z "$_disk" ]; then
        pf_fw_show_error E-32.02 "The frame’s internal storage could not be opened."
    fi
    if ! pf_fw_mount_p1 "$_disk"; then
        pf_fw_show_error E-32.02 "The frame’s internal storage could not be opened."
    fi
    _src=$_mnt/firmware
}

# Names match image/installer/check-firmware.sh. Touch is required here.
pf_fw_require_files() {
    _n=
    for _n in \
        aic_userconfig_8800dc.txt \
        fmacfw_calib_8800dc_h_u02.bin \
        fmacfw_patch_8800dc_h_u02.bin \
        fmacfw_patch_tbl_8800dc_h_u02.bin \
        fw_adid_8800dc_u02h.bin \
        fw_patch_8800dc_u02h.bin \
        fw_patch_table_8800dc_u02h.bin
    do
        if [ -L "$_src/$_n" ] || [ ! -f "$_src/$_n" ]; then
            pf_fw_show_error E-32.03 "A required Wi-Fi file is missing from the frame’s internal storage." "$_n"
        fi
    done
    if [ -L "$_src/silead/gsl_m86_hd.fw" ] || [ ! -f "$_src/silead/gsl_m86_hd.fw" ]; then
        pf_fw_show_error E-32.04 "The touch screen file is missing from the frame’s internal storage."
    fi
}

pf_fw_note_name() {
    _name=$1
    case $_name in
        *[!A-Za-z0-9._-]*)
            pf_fw_show_error E-32.05 "A firmware path on the frame’s internal storage is not a normal file."
            ;;
    esac
}

pf_fw_scan_dir() {
    _base=$1
    _prefix=$2
    _p=
    _name=
    _rel=
    for _p in "$_base"/* "$_base"/.[!.]* "$_base"/..?*; do
        if [ ! -e "$_p" ] && [ ! -L "$_p" ]; then
            continue
        fi
        _name=${_p##*/}
        case $_name in
            . | ..) continue ;;
        esac
        pf_fw_note_name "$_name"
        if [ -n "$_prefix" ]; then
            _rel=${_prefix}/${_name}
        else
            _rel=$_name
        fi
        if [ -L "$_p" ]; then
            pf_fw_show_error E-32.05 "A firmware path on the frame’s internal storage is not a normal file."
        fi
        if [ -d "$_p" ]; then
            if [ -n "$_prefix" ] || [ "$_name" != silead ]; then
                pf_fw_show_error E-32.05 "A firmware path on the frame’s internal storage is not a normal file."
            fi
            pf_fw_scan_dir "$_p" silead
            continue
        fi
        if [ ! -f "$_p" ]; then
            pf_fw_show_error E-32.05 "A firmware path on the frame’s internal storage is not a normal file."
        fi
        case $_rel in
            regulatory.db | regulatory.db.p7s) continue ;;
            aic_userconfig_8800dc.txt | \
                fmacfw_calib_8800dc_h_u02.bin | \
                fmacfw_patch_8800dc_h_u02.bin | \
                fmacfw_patch_tbl_8800dc_h_u02.bin | \
                fw_adid_8800dc_u02h.bin | \
                fw_patch_8800dc_u02h.bin | \
                fw_patch_table_8800dc_u02h.bin | \
                silead/gsl_m86_hd.fw)
                printf '%s\n' "$_rel" >> "$_list"
                ;;
            *)
                pf_fw_show_error E-32.06 "A firmware file on the frame’s internal storage is not one of the expected files." "$_rel"
                ;;
        esac
    done
}

pf_fw_check_dests() {
    _rel=
    _dst=
    _parent=
    if [ -L "$_dest" ] || { [ -e "$_dest" ] && [ ! -d "$_dest" ]; }; then
        pf_fw_show_error E-32.05 "A firmware path on the frame’s internal storage is not a normal file."
    fi
    while IFS= read -r _rel; do
        [ -n "$_rel" ] || continue
        _dst=$_dest/$_rel
        _parent=${_dst%/*}
        if [ -L "$_parent" ] || [ -L "$_dst" ]; then
            pf_fw_show_error E-32.05 "A firmware path on the frame’s internal storage is not a normal file."
        fi
        if [ -e "$_dst" ] && [ ! -f "$_dst" ]; then
            pf_fw_show_error E-32.05 "A firmware path on the frame’s internal storage is not a normal file."
        fi
    done < "$_list"
}

pf_fw_stage_begin() {
    _stage=$(mktemp -d "${TMPDIR:-/tmp}/pf-fw-stage.XXXXXX") || \
        pf_fw_show_error E-32.07 "The firmware files could not be copied into place."
    chmod 0700 "$_stage" || \
        pf_fw_show_error E-32.07 "The firmware files could not be copied into place."
}

pf_fw_copy_list() {
    _rel=
    _dst=
    _parent=
    while IFS= read -r _rel; do
        [ -n "$_rel" ] || continue
        _dst=$_stage/$_rel
        _parent=${_dst%/*}
        if [ "$_parent" != "$_dst" ]; then
            mkdir -p "$_parent" || pf_fw_show_error E-32.07 "The firmware files could not be copied into place."
        fi
        cp "$_src/$_rel" "$_dst" || pf_fw_show_error E-32.07 "The firmware files could not be copied into place."
    done < "$_list"
}

pf_fw_move_list() {
    _rel=
    _dst=
    _parent=
    while IFS= read -r _rel; do
        [ -n "$_rel" ] || continue
        _dst=$_dest/$_rel
        _parent=${_dst%/*}
        if [ "$_parent" != "$_dst" ]; then
            mkdir -p "$_parent" || pf_fw_show_error E-32.07 "The firmware files could not be copied into place."
        fi
        mv "$_stage/$_rel" "$_dst" || pf_fw_show_error E-32.07 "The firmware files could not be copied into place."
    done < "$_list"
}

pf_fw_check_hashes() {
    _checker=${PF_CHECK_FIRMWARE:-/usr/lib/pf1007/check-firmware.sh}
    _rc=0
    _msg=
    PF_FIRMWARE_MANIFEST=${PF_FIRMWARE_MANIFEST:-/usr/share/pf1007/firmware.sha256}
    export PF_FIRMWARE_MANIFEST
    _msg=$("$_checker" "$_stage" 2>&1) || _rc=$?
    case "$_msg" in
        *"unknown firmware hash"*)
            pf_fw_show_error E-32.08 "A firmware file on the frame’s internal storage does not match the expected copy." "$_msg"
            ;;
    esac
    if [ "$_rc" -ne 0 ]; then
        pf_fw_show_error E-32.09 "The firmware files could not be checked." "$_msg"
    fi
}

pf_fw_touch_present() {
    _d=
    _n=
    _sys=
    if [ "${PF_TOUCH_FAIL:-}" = 1 ]; then
        return 1
    fi
    if [ -n "${PF_TOUCH_NODE:-}" ]; then
        if [ -L "$PF_TOUCH_NODE" ]; then
            return 1
        fi
        if [ -e "$PF_TOUCH_NODE" ]; then
            return 0
        fi
        return 1
    fi
    _sys=$(pf_boot_sys)
    for _d in "$_sys"/class/input/event*; do
        if [ ! -e "$_d/device/name" ] || [ -L "$_d/device/name" ]; then
            continue
        fi
        _n=$(cat "$_d/device/name" 2>/dev/null || true)
        case $_n in
            *silead* | *gsl* | *GSL*) return 0 ;;
        esac
    done
    return 1
}

pf_fw_touch_load() {
    _ko=${PF_SILEAD_KO:-/lib/modules/silead.ko}
    _sys=
    _bind=
    _wait=
    _i=0
    if [ "${PF_FIRMWARE_LOAD_TEST:-}" = 1 ] && pf_fw_bad_path "$_ko"; then
        pf_fw_show_error E-32.10 "The touch screen did not start."
    fi
    if [ -n "${PF_TOUCH_NODE:-}" ] && pf_fw_bad_path "$PF_TOUCH_NODE"; then
        pf_fw_show_error E-32.10 "The touch screen did not start."
    fi
    if [ -f "$_ko" ] && [ ! -L "$_ko" ]; then
        if [ "${PF_FIRMWARE_LOAD_TEST:-}" = 1 ]; then
            printf '%s\n' "insmod $_ko" >> "$PF_WORK/touch.log"
        else
            insmod "$_ko" 2>/dev/null || true
        fi
    else
        _sys=$(pf_boot_sys)
        _bind=$_sys/bus/i2c/drivers/silead_ts/bind
        if [ "${PF_FIRMWARE_LOAD_TEST:-}" = 1 ]; then
            printf '%s\n' "bind 0-0040" >> "$PF_WORK/touch.log"
        elif [ -e "$_bind" ] && [ ! -L "$_bind" ]; then
            printf '%s\n' "0-0040" > "$_bind" 2>/dev/null || true
        fi
    fi
    if [ "${PF_FIRMWARE_LOAD_TEST:-}" = 1 ] && [ "${PF_TOUCH_FAIL:-}" != 1 ] \
        && [ -n "${PF_TOUCH_NODE:-}" ] && [ ! -e "$PF_TOUCH_NODE" ] \
        && [ ! -L "$PF_TOUCH_NODE" ]; then
        mkdir -p "${PF_TOUCH_NODE%/*}"
        : > "$PF_TOUCH_NODE"
    fi
    _wait=${PF_TOUCH_WAIT:-15}
    if [ "${PF_FIRMWARE_LOAD_TEST:-}" = 1 ]; then
        _wait=${PF_TOUCH_WAIT:-0}
    fi
    while :; do
        if pf_fw_touch_present; then
            return 0
        fi
        if [ "$_i" -ge "$_wait" ]; then
            return 1
        fi
        _i=$((_i + 1))
        sleep 1
    done
}

# --- main ---
if [ "${PF_FIRMWARE_LOAD_TEST:-}" = 1 ]; then
    if [ -z "${PF_FIRMWARE_DEST_LIB:-}" ]; then
        printf '%s\n' "pf-firmware-load: PF_FIRMWARE_DEST_LIB required" >&2
        exit 1
    fi
    _dest=$PF_FIRMWARE_DEST_LIB
    _list=$PF_WORK/copy.list
    if [ -z "${PF_FIRMWARE_SRC+x}" ] && [ -z "${PF_FIRMWARE_MOUNTPOINT:-}" ]; then
        printf '%s\n' "pf-firmware-load: PF_FIRMWARE_MOUNTPOINT required" >&2
        exit 1
    fi
    if pf_fw_bad_path "$_dest" || pf_fw_bad_path "$_mnt"; then
        pf_fw_show_error E-32.02 "The frame’s internal storage could not be opened."
    fi
else
    _list=/tmp/firmware-load.list
    _dest=${PF_FIRMWARE_DEST_LIB:-/lib/firmware}
fi
: > "$_list"

pf_fw_resolve_src

if [ -L "$_src" ]; then
    pf_fw_show_error E-32.05 "A firmware path on the frame’s internal storage is not a normal file."
fi
if [ ! -d "$_src" ]; then
    pf_fw_show_error E-32.01 "The firmware directory on the frame’s internal storage is missing."
fi

pf_fw_scan_dir "$_src" ""
pf_fw_require_files
pf_fw_stage_begin
pf_fw_copy_list
pf_fw_check_hashes

if [ ! -d "$_dest" ]; then
    mkdir -p "$_dest" || pf_fw_show_error E-32.07 "The firmware files could not be copied into place."
fi
pf_fw_check_dests
pf_fw_move_list

if ! pf_fw_touch_load; then
    pf_fw_show_error E-32.10 "The touch screen did not start."
fi

pf_fw_log "pf-firmware-load: ok"
exit 0
