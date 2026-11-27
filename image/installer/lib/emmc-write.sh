# shellcheck shell=sh
# File-backed eMMC user-area install. A block device, /dev path, /proc
# path, /sys path, or mmcblk name is refused. Hardware boot0 is not written here.

PF_EMMC_HEAD_SECTORS=32768
PF_EMMC_P1_SECTORS=524288
PF_EMMC_P2_START=557056
# mutation-anchor: emmc-p1-start
PF_EMMC_P1_START=32768
# mutation-anchor: emmc-p1-start-end

PF_EMMC_PARTLY="The internal storage was partly changed. Your frame still starts from this card, and your original-software backup on this card is safe. Leave the card in and report the problem."

pf_emmc_fail() {
    pf_die "$1" "$PF_EMMC_PARTLY" "${2:-install}"
}

pf_emmc_progress() {
    pf_log "progress install $1 $2"
    if [ -n "${PF_SCREEN:-}" ]; then
        printf '%s\n' "progress install $1 $2" >> "$PF_SCREEN"
    fi
}

# Prints the only path this script may write. Anything else returns 1
# and does not open it. pf-ofd-dd can open a block device; that is not
# arming. This gate still refuses one. A user-area write still requires
# PF_INSTALLER_TEST=1, which /init leaves unset.
pf_emmc_path_nosym() {
    _np=$1
    case $_np in
        /*) ;;
        *) return 1 ;;
    esac
    case $_np in
        /proc|/proc/*|/sys|/sys/*) return 1 ;;
    esac
    _parent=${_np%/*}
    if [ -z "$_parent" ]; then
        _parent=/
    fi
    _rest=${_parent#/}
    _pre=
    while [ -n "$_rest" ]; do
        _comp=${_rest%%/*}
        case $_comp in
            ''|.) ;;
            ..) return 1 ;;
            *)
                _pre="${_pre}/${_comp}"
                if [ -L "$_pre" ]; then
                    return 1
                fi
                if [ ! -d "$_pre" ]; then
                    return 1
                fi
                ;;
        esac
        case $_rest in
            */*) _rest=${_rest#*/} ;;
            *) _rest= ;;
        esac
    done
    _real=$(realpath "$_parent" 2>/dev/null) || return 1
    if [ "$_real" != "$_parent" ]; then
        return 1
    fi
    case $_real in
        /proc|/proc/*|/sys|/sys/*) return 1 ;;
    esac
    return 0
}

pf_emmc_user_path() {
    # mutation-anchor: emmc-path-u1
    if ! pf_is_test; then
        pf_log "refuse eMMC write: not a test file"
        return 1
    fi
    # mutation-anchor: emmc-path-u1-end
    _p=${PF_EMMC_NODE:-}
    if [ -z "$_p" ]; then
        pf_log "refuse eMMC write: node unset"
        return 1
    fi
    # One pattern, mmcblk first, then /proc, /sys, and /dev.
    case "$_p" in
        *mmcblk*|/proc|/proc/*|/sys|/sys/*|/dev|/dev/*)
            pf_log "refuse eMMC write: device path"
            return 1
            ;;
    esac
    # mutation-anchor: emmc-path-u4
    if pf_path_is_block "$_p"; then
        pf_log "refuse eMMC write: block device"
        return 1
    fi
    # mutation-anchor: emmc-path-u4-end
    # mutation-anchor: emmc-path-u5
    if [ -L "$_p" ]; then
        pf_log "refuse eMMC write: not a regular file"
        return 1
    fi
    # mutation-anchor: emmc-path-u5-end
    # mutation-anchor: emmc-path-u6
    if [ ! -f "$_p" ]; then
        pf_log "refuse eMMC write: not a regular file"
        return 1
    fi
    # mutation-anchor: emmc-path-u6-end
    # mutation-anchor: emmc-path-u7
    if [ -n "${PF_EMMC_DEV:-}" ] && [ "$_p" != "$PF_EMMC_DEV" ]; then
        pf_log "refuse eMMC write: node mismatch"
        return 1
    fi
    # mutation-anchor: emmc-path-u7-end
    # mutation-anchor: emmc-path-parent
    if ! pf_emmc_path_nosym "$_p"; then
        pf_log "refuse eMMC write: path identity"
        return 1
    fi
    # mutation-anchor: emmc-path-parent-end
    # mutation-anchor: emmc-path-devino
    _bind_dev=$(stat -c %d "$_p" 2>/dev/null) || {
        pf_log "refuse eMMC write: path identity"
        return 1
    }
    _bind_ino=$(stat -c %i "$_p" 2>/dev/null) || {
        pf_log "refuse eMMC write: path identity"
        return 1
    }
    case $_bind_dev in
        ''|*[!0-9]*)
            pf_log "refuse eMMC write: path identity"
            return 1
            ;;
    esac
    case $_bind_ino in
        ''|*[!0-9]*)
            pf_log "refuse eMMC write: path identity"
            return 1
            ;;
    esac
    PF_EMMC_BIND_PATH=$_p
    PF_EMMC_BIND_DEV=$_bind_dev
    PF_EMMC_BIND_INO=$_bind_ino
    export PF_EMMC_BIND_PATH PF_EMMC_BIND_DEV PF_EMMC_BIND_INO
    # mutation-anchor: emmc-path-devino-end
    printf '%s\n' "$_p"
}

pf_emmc_file_ok() {
    pf_emmc_user_path >/dev/null
}

pf_emmc_geometry_ok() {
    _p=$(pf_emmc_user_path) || return 1
    _b=$(pf_disk_bytes "$_p" emmc) || return 1
    if ! awk -v b="$_b" -v need="$((PF_EMMC_P2_START * 512 + 512))" 'BEGIN { exit !(b+0 > need+0) }'; then
        return 1
    fi
    return 0
}

# BusyBox 1.37 dd rejects oflag=nofollow. Host dd accepts it and will not
# follow a symlink swapped in after the path check. Probe a private file,
# never the install node.
pf_emmc_dd_nofollow_ok() {
    if [ -n "${PF_DD_NOFOLLOW:-}" ]; then
        [ "$PF_DD_NOFOLLOW" = 1 ]
        return
    fi
    _probe=$(mktemp "${TMPDIR:-/tmp}/pf-dd-probe.XXXXXX" 2>/dev/null) || {
        PF_DD_NOFOLLOW=0
        export PF_DD_NOFOLLOW
        return 1
    }
    if dd if=/dev/null of="$_probe" bs=1 count=0 conv=notrunc oflag=nofollow status=none 2>/dev/null; then
        PF_DD_NOFOLLOW=1
    else
        PF_DD_NOFOLLOW=0
    fi
    export PF_DD_NOFOLLOW
    rm -f "$_probe"
    [ "$PF_DD_NOFOLLOW" = 1 ]
}

# One opened fd. BusyBox dd has no oflag=nofollow, and a following fallback
# can be redirected by a path swap. The helper opens of= with O_NOFOLLOW.
pf_emmc_ofd_bin() {
    if pf_is_test && [ -n "${PF_OFD_DD:-}" ]; then
        if [ -x "$PF_OFD_DD" ] && [ ! -L "$PF_OFD_DD" ]; then
            printf '%s\n' "$PF_OFD_DD"
            return 0
        fi
        return 1
    fi
    for _b in /usr/bin/pf-ofd-dd /usr/lib/pf1007/pf-ofd-dd; do
        if [ -x "$_b" ] && [ ! -L "$_b" ]; then
            printf '%s\n' "$_b"
            return 0
        fi
    done
    return 1
}

# mutation-anchor: emmc-dd-once
pf_emmc_dd_once() {
    _once_path=$1
    _once_dev=$2
    _once_ino=$3
    shift 3
    _ofd=$(pf_emmc_ofd_bin) || return 1
    # mutation-anchor: emmc-dd-once-ident
    # Use the identity the gate already validated. Do not re-stat the path:
    # a swapped parent would bind the wrong inode.
    # mutation-anchor: emmc-dd-once-ident-end
    case $_once_dev in
        ''|*[!0-9]*) return 1 ;;
    esac
    case $_once_ino in
        ''|*[!0-9]*) return 1 ;;
    esac
    # mutation-anchor: emmc-path-devino-pass
    "$_ofd" "$@" of="$_once_path" dev="$_once_dev" ino="$_once_ino" conv=notrunc status=none
    # mutation-anchor: emmc-path-devino-pass-end
}
# mutation-anchor: emmc-dd-once-end

# mutation-anchor: emmc-dd-user
pf_emmc_dd_user() {
    _try=0
    while [ "$_try" -lt 2 ]; do
        _try=$((_try + 1))
        # Run the gate in this shell. Command substitution drops the bind
        # exports, which is why dd_once must not re-stat the path.
        if ! pf_emmc_user_path >/dev/null; then
            return 1
        fi
        _path=$PF_EMMC_BIND_PATH
        _dev=$PF_EMMC_BIND_DEV
        _ino=$PF_EMMC_BIND_INO
        if pf_fault emmc ioerr; then
            pf_log "user-area copy failed"
            continue
        fi
        if pf_emmc_dd_once "$_path" "$_dev" "$_ino" "$@"; then
            return 0
        fi
        pf_log "user-area copy failed"
    done
    return 1
}
# mutation-anchor: emmc-dd-user-end

# mutation-anchor: emmc-linux-boot0
pf_emmc_linux_boot0_never() {
    :
}
# mutation-anchor: emmc-linux-boot0-end

pf_emmc_step_token() {
    printf 'step%s\n' "$1" | sha256sum | awk '{ print $1 }'
}

pf_emmc_step_complete() {
    _sc=$1
    _sf=$(pf_marker_dir)/install.step${_sc}.done
    [ -f "$_sf" ] || return 1
    _want=$(pf_emmc_step_token "$_sc")
    _got=$(tr -d ' \n' < "$_sf")
    [ "$_want" = "$_got" ]
}

pf_emmc_step_begin() {
    printf '1\n' | pf_marker_write "install.step$1.started"
}

pf_emmc_step_end() {
    pf_emmc_step_token "$1" | pf_marker_write "install.step$1.done"
    rm -f "$(pf_marker_dir)/install.step$1.started"
}

pf_emmc_note_resume() {
    _rn=2
    while [ "$_rn" -le 8 ]; do
        if [ -f "$(pf_marker_dir)/install.step${_rn}.started" ] \
            && ! pf_emmc_step_complete "$_rn"; then
            pf_log "E-24 resume"
            return 0
        fi
        _rn=$((_rn + 1))
    done
    return 0
}

pf_emmc_mode() {
    if [ -z "${PF_EMMC_BOOT0:-}" ] && [ -n "${PF_BUILDINFO:-}" ] && [ -f "$PF_BUILDINFO" ]; then
        PF_EMMC_BOOT0=$(awk -F= '$1=="PF_EMMC_BOOT0" { print $2; exit }' "$PF_BUILDINFO")
        export PF_EMMC_BOOT0
    fi
    case ${PF_EMMC_BOOT0:-uboot} in
        uboot|skip) printf '%s\n' "${PF_EMMC_BOOT0:-uboot}" ;;
        *) return 1 ;;
    esac
}

pf_emmc_layout_ok() {
    _p=$(pf_emmc_user_path) || return 1
    _hex=$(dd if="$_p" bs=1 skip=510 count=2 2>/dev/null | LC_ALL=C od -An -tx1 | tr -d ' \t\n' | tr 'A-F' 'a-f')
    _id=$(pf_mbr_id "$_p")
    _egon=0
    if pf_emmc_has_egon "$_p"; then
        _egon=1
    elif [ -n "${PF_BOOT0_DEV:-}" ] && [ ! -L "$PF_BOOT0_DEV" ]; then
        if pf_emmc_has_egon "$PF_BOOT0_DEV"; then
            _egon=1
        fi
    fi
    if [ "$_hex" = "55aa" ] && [ "$_egon" = 1 ]; then
        return 0
    fi
    if [ "$_id" = "7e00f150" ]; then
        return 0
    fi
    _md=$(pf_marker_dir)
    _partial=0
    if [ "$_hex" != "55aa" ]; then
        if [ -f "$_md/install.done" ]; then
            _partial=1
        fi
        _rn=2
        while [ "$_rn" -le 8 ]; do
            if [ -f "$_md/install.step${_rn}.started" ] || [ -f "$_md/install.step${_rn}.done" ]; then
                _partial=1
            fi
            _rn=$((_rn + 1))
        done
    fi
    [ "$_partial" = 1 ]
}

pf_emmc_boot0_gz_ok() {
    _gz=${PF_P3:?}/boot0.bin.gz
    _man=${PF_P3:?}/MANIFEST.txt
    [ -f "$_gz" ] || return 1
    [ -f "$_man" ] || return 1
    _line=$(awk '$3=="boot0.bin.gz" { print $1, $2; exit }' "$_man")
    _want_sha=$(printf '%s\n' "$_line" | awk '{ print $1 }')
    _want_sz=$(printf '%s\n' "$_line" | awk '{ print $2 }')
    _got_sz=$(wc -c < "$_gz" | tr -d ' ')
    _got_sha=$(sha256sum "$_gz" | awk '{ print $1 }')
    [ "$_got_sha" = "$_want_sha" ] || return 1
    [ "$_got_sz" = "$_want_sz" ] || return 1
    _raw_sha=$(awk -F= '$1=="boot0_raw_sha256" { print $2; exit }' "$_man")
    _raw_n=$(awk -F= '$1=="boot0_raw_bytes" { print $2; exit }' "$_man")
    gzip -dc "$_gz" > "$PF_WORK/boot0.raw" || return 1
    _dec_n=$(wc -c < "$PF_WORK/boot0.raw" | tr -d ' ')
    _dec_sha=$(sha256sum "$PF_WORK/boot0.raw" | awk '{ print $1 }')
    rm -f "$PF_WORK/boot0.raw"
    [ "$_dec_sha" = "$_raw_sha" ] || return 1
    [ "$_dec_n" = "$_raw_n" ] || return 1
    return 0
}

pf_emmc_identity_ok() {
    _p=$(pf_emmc_user_path) || return 1
    _man=${PF_P3:?}/MANIFEST.txt
    _disk=$(pf_disk_bytes "$_p" emmc) || return 1
    _want=$(awk -F= '$1=="emmc_bytes" { print $2; exit }' "$_man")
    awk -v a="$_disk" -v b="$_want" 'BEGIN { exit !(a+0 == b+0 && b+0 > 0) }' || return 1
    _raw=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$_man")
    awk -v a="$_raw" -v b="$_disk" 'BEGIN { exit !(a+0 > 0 && a+0 <= b+0) }' || return 1
    _sys=$(pf_sys)/block/${PF_EMMC_NAME:-mmcblk2}/device/name
    [ -f "$_sys" ] || return 1
    _name=$(tr -d '\n' < "$_sys")
    _want_name=$(awk -F= '$1=="emmc_name" { print $2; exit }' "$_man")
    [ -n "$_name" ] && [ "$_name" = "$_want_name" ] || return 1
    [ -n "${PF_EXT_CSD:-}" ] && [ -f "$PF_EXT_CSD" ] || return 1
    _ext=$(sha256sum "$PF_EXT_CSD" | awk '{ print $1 }')
    _want_ext=$(awk -F= '$1=="ext_csd_sha256" { print $2; exit }' "$_man")
    [ "$_ext" = "$_want_ext" ]
}

# mutation-anchor: emmc-preflight-call
pf_emmc_run_preflight() {
    if ! target_preflight; then
        pf_emmc_fail E-20 "preflight"
    fi
}
# mutation-anchor: emmc-preflight-call-end

# mutation-anchor: emmc-layout-call
pf_emmc_run_layout() {
    if ! pf_emmc_layout_ok; then
        pf_emmc_fail E-20 "layout"
    fi
}
# mutation-anchor: emmc-layout-call-end

pf_emmc_preflight_write() {
    _t0=$(date +%s) || pf_emmc_fail E-20 "clock"
    pf_emmc_run_preflight
    _t1=$(date +%s) || pf_emmc_fail E-20 "clock"
    _cap=${PF_EMMC_VERIFY_CAP_S:-600}
    case "$_cap" in
        ''|*[!0-9]*) pf_emmc_fail E-20 "verify cap" ;;
    esac
    if [ $((_t1 - _t0)) -ge "$_cap" ]; then
        pf_emmc_fail E-20 "verify cap"
    fi
    if ! pf_emmc_mode >/dev/null; then
        pf_emmc_fail E-20 "boot0 mode"
    fi
    if ! pf_emmc_boot0_gz_ok; then
        pf_emmc_fail E-20 "boot0.gz"
    fi
    if ! pf_emmc_identity_ok; then
        pf_emmc_fail E-20 "identity"
    fi
    pf_emmc_run_layout
    pf_log "emmc preflight ok"
}

pf_emmc_need_release() {
    for _rel in zImage sun8i-a33-pf1007-emmc.dtb uInitrd boot.scr boot-emmc.scr VERSION u-boot-emmc.bin; do
        [ -f "$PF_P1/$_rel" ] || return 1
    done
    [ -d "$PF_P1/firmware" ] || return 1
    return 0
}

pf_emmc_build_env() {
    python3 - "$1" << 'PY'
import sys, zlib
path = sys.argv[1]
alt = (
    "if test ${boot_slot} = b; then setenv boot_slot a; else setenv boot_slot b; fi; "
    "setenv upgrade_available 0; setenv bootcount 0; setenv rollback 1; "
    "setenv altbootcmd; saveenv"
)
pairs = [
    "boot_slot=a",
    "bootcount=0",
    "bootlimit=3",
    "upgrade_available=0",
    "altbootcmd=" + alt,
]
body = bytearray(0x8000 - 5)
raw = b"\0".join(p.encode() for p in pairs) + b"\0"
if len(raw) > len(body):
    sys.exit(1)
body[:len(raw)] = raw
crc = zlib.crc32(body) & 0xFFFFFFFF
open(path, "wb").write(crc.to_bytes(4, "little") + bytes([1]) + bytes(body))
PY
}

pf_emmc_build_mbr() {
    _mbr=$PF_WORK/emmc.mbr
    _secs=$1
    dd if=/dev/zero of="$_mbr" bs=512 count=1 status=none
    printf '\176\000\361\120' | dd of="$_mbr" bs=1 seek=440 conv=notrunc status=none
    _slot=0
    _start=$PF_EMMC_P1_START
    _size=$PF_EMMC_P1_SECTORS
    while [ "$_slot" -le 1 ]; do
        if [ "$_slot" -eq 1 ]; then
            _start=$PF_EMMC_P2_START
            _size=$((_secs - PF_EMMC_P2_START))
        fi
        {
            printf '\000\000\000\000\203\000\000\000'
            pf_le32_bytes "$_start"
            pf_le32_bytes "$_size"
        } > "$PF_WORK/emmc.ent"
        dd if="$PF_WORK/emmc.ent" of="$_mbr" bs=1 seek=$((446 + _slot * 16)) conv=notrunc status=none
        _slot=$((_slot + 1))
    done
    printf '\125\252' | dd of="$_mbr" bs=1 seek=510 conv=notrunc status=none
    printf '%s\n' "$_mbr"
}

# rdev of the identified eMMC user-area node only. Never boot, boot0,
# boot1, or rpmb. Does not open the node. The shell path gate still
# refuses a block device; this helper does not arm a write.
pf_emmc_user_rdev() {
    _rn=$1
    _rb=
    _rt=
    _rT=
    if [ -z "$_rn" ]; then
        return 1
    fi
    _rb=${_rn##*/}
    case $_rb in
        *boot*|*rpmb*) return 1 ;;
    esac
    case $_rb in
        mmcblk[0-9]|mmcblk[0-9][0-9]) ;;
        *) return 1 ;;
    esac
    if [ -L "$_rn" ]; then
        return 1
    fi
    if [ ! -b "$_rn" ]; then
        return 1
    fi
    _rt=$(stat -c %t "$_rn" 2>/dev/null) || return 1
    _rT=$(stat -c %T "$_rn" 2>/dev/null) || return 1
    case $_rt in
        ''|*[!0-9a-fA-F]*) return 1 ;;
    esac
    case $_rT in
        ''|*[!0-9a-fA-F]*) return 1 ;;
    esac
    printf '%d:%d\n' "0x$_rt" "0x$_rT"
}

# Raw 32-byte release pin. A self-hash of the local binary is not a pin.
# PF_BOOT0_PIN is a test-only override. Production uses $PF_LIB/boot0.sha256
# (on device PF_LIB is .../installer/lib, so the packed pin is one directory
# up at /usr/lib/pf1007/boot0.sha256).
# Raw 32 bytes, or 64 hex digits with optional trailing whitespace.
pf_emmc_boot0_external_match() {
    _got=$1
    _ext=
    _hex=
    _want=
    _have=
    _esz=
    if pf_is_test && [ -n "${PF_BOOT0_PIN:-}" ]; then
        _ext=$PF_BOOT0_PIN
    else
        # mutation-anchor: boot0-no-pflib
        if [ -z "${PF_LIB:-}" ]; then
            return 1
        fi
        # mutation-anchor: boot0-no-pflib-end
        case $PF_LIB in
            */installer/lib)
                _ext=${PF_LIB%/installer/lib}/boot0.sha256
                ;;
            *)
                _ext=$PF_LIB/boot0.sha256
                ;;
        esac
    fi
    # mutation-anchor: boot0-pin-symlink
    if [ -L "$_ext" ] || [ ! -f "$_ext" ]; then
        return 1
    fi
    # mutation-anchor: boot0-pin-symlink-end
    if [ -L "$_got" ] || [ ! -f "$_got" ]; then
        return 1
    fi
    # After the symlink refuse, read the file (follows). A mutant that
    # drops -L must not be saved by lstat of the link name.
    _esz=$(wc -c < "$_ext" 2>/dev/null) || return 1
    if [ "$_esz" -eq 32 ]; then
        if cmp -s "$_got" "$_ext"; then
            return 0
        fi
        return 1
    fi
    _hex=$(tr -d ' \n\r\t' < "$_ext") || return 1
    if [ "${#_hex}" -ne 64 ]; then
        return 1
    fi
    case $_hex in
        *[!0-9A-Fa-f]*) return 1 ;;
    esac
    _want=$(printf '%s' "$_hex" | tr 'A-F' 'a-f')
    _have=$(od -An -tx1 "$_got" | tr -d ' \n\t' | tr 'A-F' 'a-f') || return 1
    # mutation-anchor: boot0-pin-true
    [ "$_have" = "$_want" ]
    # mutation-anchor: boot0-pin-true-end
}

pf_emmc_boot0_pin_match() {
    _bin=$1
    _pin=$2
    if [ -L "$_bin" ] || [ ! -f "$_bin" ]; then
        return 1
    fi
    if [ -L "$_pin" ] || [ ! -f "$_pin" ]; then
        return 1
    fi
    _pin_len=$(stat -c %s "$_pin" 2>/dev/null) || return 1
    if [ "$_pin_len" -ne 32 ]; then
        return 1
    fi
    _got=$(sha256sum "$_bin" | awk '{ print $1 }') || return 1
    _want=$(od -An -tx1 "$_pin" | tr -d ' \n\t' | tr 'A-F' 'a-f') || return 1
    [ "${#_want}" -eq 64 ] || return 1
    [ "$_got" = "$_want" ]
}

pf_emmc_stage() {
    if ! pf_emmc_need_release; then
        pf_emmc_fail E-20 "release files"
    fi
    mkdir -p "$PF_WORK"
    rm -f "$PF_WORK/boot0.pinned.bin" "$PF_WORK/boot0.pinned.sha256"
    if [ -L "$PF_P1/u-boot-emmc.bin" ] || [ ! -f "$PF_P1/u-boot-emmc.bin" ] \
        || [ -L "$PF_P1/boot0.sha256" ] || [ ! -f "$PF_P1/boot0.sha256" ]; then
        pf_emmc_fail E-20 "boot0 pin"
    fi
    cp "$PF_P1/u-boot-emmc.bin" "$PF_WORK/boot0.pinned.bin"
    cp "$PF_P1/boot0.sha256" "$PF_WORK/boot0.pinned.sha256"
    _ub_len=$(stat -c %s "$PF_WORK/boot0.pinned.bin")
    if [ "$_ub_len" -gt $((0xF0000 - 8192)) ]; then
        pf_emmc_fail E-20 "uboot size"
    fi
    if ! pf_emmc_boot0_pin_match "$PF_WORK/boot0.pinned.bin" "$PF_WORK/boot0.pinned.sha256"; then
        pf_emmc_fail E-20 "boot0 pin"
    fi
    # mutation-anchor: boot0-external-pin
    if ! pf_emmc_boot0_external_match "$PF_WORK/boot0.pinned.sha256"; then
        pf_emmc_fail E-20 "boot0 pin"
    fi
    # mutation-anchor: boot0-external-pin-end
    _tree=$PF_WORK/pfboot-tree
    rm -rf "$_tree"
    mkdir -p "$_tree/firmware"
    find "$PF_P1/firmware" -type f | sort > "$PF_WORK/fw.list"
    if [ ! -s "$PF_WORK/fw.list" ]; then
        pf_emmc_fail E-20 "firmware"
    fi
    while IFS= read -r _src; do
        _rel=${_src#"$PF_P1/firmware/"}
        mkdir -p "$_tree/firmware/$(dirname "$_rel")"
        cp "$_src" "$_tree/firmware/$_rel"
        _h1=$(sha256sum "$_src" | awk '{ print $1 }')
        _h2=$(sha256sum "$_tree/firmware/$_rel" | awk '{ print $1 }')
        if [ "$_h1" != "$_h2" ]; then
            pf_emmc_fail E-20 "firmware"
        fi
    done < "$PF_WORK/fw.list"
    _slotn=a
    while [ -n "$_slotn" ]; do
        mkdir -p "$_tree/slot-$_slotn"
        cp "$PF_P1/zImage" "$PF_P1/sun8i-a33-pf1007-emmc.dtb" "$PF_P1/uInitrd" \
            "$_tree/slot-$_slotn/"
        printf 'ok\n' > "$_tree/slot-$_slotn/COMPLETE"
        (
            cd "$_tree/slot-$_slotn" \
                && sha256sum zImage sun8i-a33-pf1007-emmc.dtb uInitrd COMPLETE
        ) > "$_tree/slot-$_slotn/SHA256SUMS"
        if [ "$_slotn" = a ]; then
            _slotn=b
        else
            _slotn=
        fi
    done
    cp "$PF_P1/boot-emmc.scr" "$_tree/boot.scr"
    cp "$PF_P1/VERSION" "$_tree/VERSION"
    cp "$PF_P1/uInitrd" "$_tree/uInitrd.prev"
    _p1img=$PF_WORK/pfboot.ext4.img
    rm -f "$_p1img"
    if ! mke2fs -q -t ext4 -b 4096 -L PFBOOT -d "$_tree" "$_p1img" 65536; then
        pf_emmc_fail E-21 "mke2fs"
    fi
    _seed=$PF_WORK/pfdata-seed
    rm -rf "$_seed"
    mkdir -p "$_seed/config" "$_seed/photos"
    printf 'keep\n' > "$_seed/config/.keep"
    printf 'keep\n' > "$_seed/photos/.keep"
    chmod 700 "$_seed/config" || true
    _pbytes=$(pf_disk_bytes "$(pf_emmc_user_path)" emmc) || pf_emmc_fail E-20 "size"
    _psecs=$((_pbytes / 512))
    _p2secs=$((_psecs - PF_EMMC_P2_START))
    if [ $((_p2secs % 8)) -ne 0 ]; then
        pf_emmc_fail E-20 "geometry"
    fi
    _p2img=$PF_WORK/pfdata.ext4.img
    rm -f "$_p2img"
    if ! mke2fs -q -t ext4 -b 4096 -L PFDATA -d "$_seed" "$_p2img" $((_p2secs / 8)); then
        pf_emmc_fail E-21 "mke2fs"
    fi
    _head=$PF_WORK/head16m.img
    rm -f "$_head"
    truncate -s 16777216 "$_head"
    _mbr=$(pf_emmc_build_mbr "$_psecs")
    dd if="$_mbr" of="$_head" bs=512 conv=notrunc status=none
    dd if="$PF_WORK/boot0.pinned.bin" of="$_head" bs=1 seek=8192 conv=notrunc status=none
    if ! pf_emmc_build_env "$PF_WORK/emmc.env"; then
        pf_emmc_fail E-20 "env"
    fi
    dd if="$PF_WORK/emmc.env" of="$_head" bs=1 seek=$((0xF0000)) conv=notrunc status=none
    dd if="$PF_WORK/emmc.env" of="$_head" bs=1 seek=$((0xF8000)) conv=notrunc status=none
    mkdir -p "$PF_P1/install"
    cp "$_head" "$PF_P1/install/head16m.img"
    cp "$PF_WORK/boot0.pinned.bin" "$PF_P1/install/boot0.bin"
    cp "$PF_WORK/boot0.pinned.sha256" "$PF_P1/install/boot0.sha256"
    if ! pf_emmc_boot0_pin_match "$PF_P1/install/boot0.bin" "$PF_P1/install/boot0.sha256"; then
        pf_emmc_fail E-20 "boot0 pin"
    fi
    cp "$_p1img" "$PF_P1/install/pfboot.ext4.img"
    cp "$_p2img" "$PF_P1/install/pfdata.ext4.img"
    (
        cd "$PF_P1/install" \
            && sha256sum head16m.img boot0.bin boot0.sha256 pfboot.ext4.img pfdata.ext4.img
    ) > "$PF_P1/install/SHA256SUMS"
}

pf_emmc_zero_range() {
    _off=$1
    _len=$2
    # blkdiscard follows symlinks and has no nofollow flag. Skip it and
    # zero through pf_emmc_dd_user, which re-checks the path on each try.
    if [ $((_off % 1048576)) -eq 0 ] && [ $((_len % 1048576)) -eq 0 ]; then
        if pf_emmc_dd_user if=/dev/zero bs=1048576 seek=$((_off / 1048576)) count=$((_len / 1048576)); then
            return 0
        fi
        return 1
    fi
    if pf_emmc_dd_user if=/dev/zero bs=512 seek=$((_off / 512)) count=$((_len / 512)); then
        return 0
    fi
    return 1
}

pf_emmc_step_stage() {
    if pf_emmc_step_complete 2; then
        return 0
    fi
    pf_emmc_progress 2 stage
    pf_emmc_step_begin 2
    if pf_fault install kill2; then
        exit 137
    fi
    pf_emmc_stage
    pf_emmc_step_end 2
}

pf_emmc_before_write() {
    if [ "${PF_EMMC_PREFLIGHT_AGAIN:-1}" = 1 ]; then
        pf_emmc_preflight_write
        PF_EMMC_PREFLIGHT_AGAIN=0
        export PF_EMMC_PREFLIGHT_AGAIN
    fi
}

pf_emmc_step_zero() {
    if pf_emmc_step_complete 3; then
        return 0
    fi
    pf_emmc_before_write
    pf_emmc_progress 3 zero
    pf_emmc_step_begin 3
    _bytes=$(pf_disk_bytes "$(pf_emmc_user_path)" emmc) || pf_emmc_fail E-21 "size"
    if ! pf_emmc_zero_range 0 16777216; then
        pf_emmc_fail E-21 "zero"
    fi
    if ! pf_emmc_zero_range 16777216 $((_bytes - 16777216)); then
        pf_emmc_fail E-21 "zero"
    fi
    if pf_fault install kill3; then
        exit 137
    fi
    pf_emmc_step_end 3
}

pf_emmc_step_parts() {
    if pf_emmc_step_complete 4; then
        return 0
    fi
    pf_emmc_before_write
    pf_emmc_progress 4 parts
    pf_emmc_step_begin 4
    if [ ! -f "$PF_P1/install/pfboot.ext4.img" ] || [ ! -f "$PF_P1/install/pfdata.ext4.img" ]; then
        pf_emmc_fail E-21 "staged image"
    fi
    if [ $((PF_EMMC_P1_START % 2048)) -eq 0 ]; then
        if ! pf_emmc_dd_user if="$PF_P1/install/pfboot.ext4.img" bs=1048576 seek=$((PF_EMMC_P1_START / 2048)); then
            pf_emmc_fail E-21 "p1"
        fi
    elif ! pf_emmc_dd_user if="$PF_P1/install/pfboot.ext4.img" bs=512 seek="$PF_EMMC_P1_START"; then
        pf_emmc_fail E-21 "p1"
    fi
    if [ $((PF_EMMC_P2_START % 2048)) -eq 0 ]; then
        if ! pf_emmc_dd_user if="$PF_P1/install/pfdata.ext4.img" bs=1048576 seek=$((PF_EMMC_P2_START / 2048)); then
            pf_emmc_fail E-21 "p2"
        fi
    elif ! pf_emmc_dd_user if="$PF_P1/install/pfdata.ext4.img" bs=512 seek="$PF_EMMC_P2_START"; then
        pf_emmc_fail E-21 "p2"
    fi
    if pf_fault install kill4; then
        exit 137
    fi
    pf_emmc_step_end 4
}

pf_emmc_step_head() {
    if pf_emmc_step_complete 5; then
        return 0
    fi
    pf_emmc_before_write
    pf_emmc_progress 5 head
    pf_emmc_step_begin 5
    if pf_fault install kill5; then
        exit 137
    fi
    if [ ! -f "$PF_P1/install/head16m.img" ]; then
        pf_emmc_fail E-21 "head"
    fi
    if ! pf_emmc_dd_user if="$PF_P1/install/head16m.img" bs=1048576 count=16; then
        pf_emmc_fail E-21 "head"
    fi
    pf_emmc_step_end 5
}

pf_emmc_range_sha() {
    _off=$1
    _len=$2
    _path=$(pf_emmc_user_path) || return 1
    if [ $((_off % 1048576)) -eq 0 ] && [ $((_len % 1048576)) -eq 0 ]; then
        dd if="$_path" bs=1048576 skip=$((_off / 1048576)) count=$((_len / 1048576)) status=none \
            | sha256sum | awk '{ print $1 }'
        return 0
    fi
    dd if="$_path" bs=512 skip=$((_off / 512)) count=$((_len / 512)) status=none \
        | sha256sum | awk '{ print $1 }'
}

# mutation-anchor: emmc-readback
pf_emmc_readback() {
    if pf_fault readback corrupt; then
        return 1
    fi
    _p2len=$(stat -c %s "$PF_P1/install/pfdata.ext4.img")
    {
        printf '%s %s %s\n' head16m.img 0 16777216
        printf '%s %s %s\n' pfboot.ext4.img $((PF_EMMC_P1_START * 512)) 268435456
        printf '%s %s %s\n' pfdata.ext4.img $((PF_EMMC_P2_START * 512)) "$_p2len"
    } > "$PF_WORK/rb.list"
    while read -r _name _off _len; do
        [ -n "$_name" ] || continue
        _want=$(sha256sum "$PF_P1/install/$_name" | awk '{ print $1 }')
        _got=$(pf_emmc_range_sha "$_off" "$_len") || return 1
        if [ "$_want" != "$_got" ]; then
            return 1
        fi
    done < "$PF_WORK/rb.list"
    return 0
}
# mutation-anchor: emmc-readback-end

pf_emmc_step_readback() {
    if pf_emmc_step_complete 6; then
        return 0
    fi
    pf_emmc_progress 6 readback
    pf_emmc_step_begin 6
    if ! pf_emmc_readback; then
        pf_emmc_fail E-22 "readback"
    fi
    if pf_fault install kill6; then
        exit 137
    fi
    pf_emmc_step_end 6
}

pf_emmc_proof() {
    if [ "${PF_BROM_SD_FIRST:-}" = 1 ]; then
        return 0
    fi
    _proof=$(pf_marker_dir)/brom-sd-first
    [ -f "$_proof" ] || return 1
    _txt=$(tr -d '\n' < "$_proof")
    [ "$_txt" = "sd-before-emmc" ]
}

pf_emmc_step_boot0() {
    if pf_emmc_step_complete 7; then
        return 0
    fi
    _mode=$(pf_emmc_mode) || pf_emmc_fail E-20 "boot0 mode"
    pf_emmc_progress 7 boot0
    pf_emmc_step_begin 7
    if [ "$_mode" = skip ]; then
        if pf_fault install kill7; then
            exit 137
        fi
        pf_emmc_step_end 7
        return 0
    fi
    if ! pf_emmc_proof; then
        pf_emmc_fail E-23 "boot0 proof"
    fi
    sha256sum "$PF_P1/install/boot0.bin" | awk '{ print $1 }' \
        | pf_marker_write install.boot0.req
    # mutation-anchor: emmc-path-u9
    if ! pf_is_test || [ -z "${PF_EMMC_BOOT0_SIM:-}" ]; then
        pf_emmc_fail E-23 "boot0 step"
    fi
    # mutation-anchor: emmc-path-u9-end
    if [ ! -f "$PF_EMMC_BOOT0_SIM" ]; then
        pf_emmc_fail E-23 "boot0 step"
    fi
    PF_EMMC_BOOT0_IMAGE=$PF_P1/install/boot0.bin
    export PF_EMMC_BOOT0_IMAGE
    if ! sh "$PF_EMMC_BOOT0_SIM" "$PF_EMMC_BOOT0_IMAGE"; then
        pf_emmc_fail E-23 "boot0 step"
    fi
    _img_len=$(stat -c %s "$PF_P1/install/boot0.bin")
    _node_len=$(stat -c %s "$PF_BOOT0_NODE")
    _got=$(dd if="$PF_BOOT0_NODE" bs=1 count="$_img_len" status=none | sha256sum | awk '{ print $1 }')
    _want=$(sha256sum "$PF_P1/install/boot0.bin" | awk '{ print $1 }')
    if [ "$_got" != "$_want" ]; then
        pf_emmc_fail E-23 "boot0 readback"
    fi
    if [ "$_node_len" -gt "$_img_len" ]; then
        _tail=$(dd if="$PF_BOOT0_NODE" bs=1 skip="$_img_len" status=none | tr -d '\000' | wc -c | tr -d ' ')
        if [ "$_tail" != 0 ]; then
            pf_emmc_fail E-23 "boot0 tail"
        fi
    fi
    if pf_fault install kill7; then
        exit 137
    fi
    pf_emmc_step_end 7
}

pf_emmc_step_done() {
    if pf_emmc_step_complete 8; then
        return 0
    fi
    pf_emmc_progress 8 done
    pf_emmc_step_begin 8
    if pf_fault install kill8; then
        exit 137
    fi
    printf 'done\n' | sha256sum | awk '{ print $1 }' | pf_marker_write install.done
    if command -v pf_emmc_recovery_screen >/dev/null 2>&1; then
        pf_emmc_recovery_screen
    else
        pf_log "Remove the card to start from internal storage."
        if [ -n "${PF_SCREEN:-}" ]; then
            printf '%s\n' "Remove the card to start from internal storage." >> "$PF_SCREEN"
        fi
        pf_ui --done || true
    fi
    pf_emmc_step_end 8
}

pf_emmc_install_apply() {
    pf_emmc_linux_boot0_never
    PF_EMMC_PREFLIGHT_AGAIN=1
    export PF_EMMC_PREFLIGHT_AGAIN
    pf_emmc_note_resume
    pf_emmc_progress 1 preflight
    pf_emmc_preflight_write
    pf_emmc_step_stage
    pf_emmc_step_zero
    pf_emmc_step_parts
    pf_emmc_step_head
    pf_emmc_step_readback
    pf_emmc_step_boot0
    pf_emmc_step_done
    return 0
}
