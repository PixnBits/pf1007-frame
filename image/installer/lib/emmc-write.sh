# shellcheck shell=sh
# File-backed eMMC user-area install. Hardware boot0 is not written here.
# Option A can request the SD U-Boot one-shot via a regular FAT env file.
# That store stays unreachable until pf_emmc_arming_allowed is true.
# Production user-area writes require pf_emmc_arming_allowed, the
# runtime SD-boot proof (or skip mode), and the identified user-area
# node. The SD env verification record is committed. Arming is true
# when that record verifies and the boot0 pin matches. pf_emmc_proof
# derives the proof from this boot. A brom-sd-first file is not proof.
# The installer boot still loads the read-only DTB. Before the first
# user-area write of a boot, pf_emmc_rw_release stores "release" on the
# main-area knob. The kernel opens that area for the rest of the boot
# only when its own checks pass. Boot areas stay closed.

PF_EMMC_HEAD_SECTORS=32768
PF_EMMC_P1_SECTORS=524288
PF_EMMC_P2_START=557056
# mutation-anchor: emmc-p1-start
PF_EMMC_P1_START=32768
# mutation-anchor: emmc-p1-start-end

# Committed boot0 pin. Same value as image/uboot/boot0.sha256.
PF_EMMC_ARM_BOOT0_SHA256=5ec2cdd96ca54378f55a161a6a59626de926ee8dcec18c565162c4b8490a3f6b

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

# Walks the parent of a path and refuses a symlink in that walk.
# Used by both the test-mode file gate and the production node gate.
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

# String identity of the production user-area node. Does not stat.
pf_emmc_prod_node_ok() {
    _n=${PF_EMMC_NAME:-}
    _d=${PF_EMMC_DEV:-}
    [ -n "$_n" ] && [ -n "$_d" ] || return 1
    [ "$_d" = "/dev/$_n" ] || return 1
    case $_n in
        *boot*|*rpmb*) return 1 ;;
    esac
    case $_n in
        mmcblk[0-9]|mmcblk[0-9][0-9]) ;;
        *) return 1 ;;
    esac
    if [ -n "${PF_SD_NAME:-}" ] && [ "$_n" = "$PF_SD_NAME" ]; then
        return 1
    fi
    return 0
}

# mutation-anchor: sd-env-user-comment
# Production allow calls pf_emmc_arming_allowed and fails closed when
# that function returns false. It also requires the runtime SD-boot
# proof (or skip mode) and the identified user-area node. A
# brom-sd-first file is not that proof.
# mutation-anchor: sd-env-user-comment-end
pf_emmc_user_path() {
    # mutation-anchor: emmc-path-u1
    if ! pf_is_test; then
        # mutation-anchor: emmc-prod-arm
        if ! pf_emmc_arming_allowed; then
            pf_log "refuse eMMC write: not armed"
            return 1
        fi
        # mutation-anchor: emmc-prod-arm-end
        # mutation-anchor: emmc-prod-proof
        _mode=$(pf_emmc_mode) || {
            pf_log "refuse eMMC write: boot0 mode"
            return 1
        }
        if [ "$_mode" != skip ] && ! pf_emmc_proof; then
            pf_log "refuse eMMC write: no proof"
            return 1
        fi
        # mutation-anchor: emmc-prod-proof-end
        _p=${PF_EMMC_DEV:-}
        if [ -z "$_p" ]; then
            pf_log "refuse eMMC write: node unset"
            return 1
        fi
        # mutation-anchor: emmc-prod-name
        if ! pf_emmc_prod_node_ok; then
            pf_log "refuse eMMC write: node mismatch"
            return 1
        fi
        # mutation-anchor: emmc-prod-name-end
        if [ -L "$_p" ]; then
            pf_log "refuse eMMC write: symlink"
            return 1
        fi
        # mutation-anchor: emmc-prod-block
        if ! pf_path_is_block "$_p"; then
            pf_log "refuse eMMC write: not a block device"
            return 1
        fi
        # mutation-anchor: emmc-prod-block-end
        _rdev=$(pf_emmc_user_rdev "$_p") || {
            pf_log "refuse eMMC write: rdev"
            return 1
        }
        if ! pf_emmc_path_nosym "$_p"; then
            pf_log "refuse eMMC write: path identity"
            return 1
        fi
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
        PF_EMMC_BIND_RDEV=$_rdev
        export PF_EMMC_BIND_PATH PF_EMMC_BIND_DEV PF_EMMC_BIND_INO PF_EMMC_BIND_RDEV
        printf '%s\n' "$_p"
        return 0
    fi
    # mutation-anchor: emmc-path-u1-end
    unset PF_EMMC_BIND_RDEV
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
    _rdev_arg=
    # mutation-anchor: emmc-dd-rdev
    if [ -n "${PF_EMMC_BIND_RDEV:-}" ]; then
        _rdev_arg=rdev=$PF_EMMC_BIND_RDEV
    fi
    # mutation-anchor: emmc-dd-rdev-end
    if [ -n "$_rdev_arg" ]; then
        "$_ofd" "$@" of="$_once_path" dev="$_once_dev" ino="$_once_ino" "$_rdev_arg" conv=notrunc status=none
    else
        "$_ofd" "$@" of="$_once_path" dev="$_once_dev" ino="$_once_ino" conv=notrunc status=none
    fi
    # mutation-anchor: emmc-path-devino-pass-end
}
# mutation-anchor: emmc-dd-once-end

# Whole-file token of the one-way knob. "rw" is the kernel show value.
pf_emmc_rw_knob_token() {
    _kt=$1
    if [ -z "$_kt" ] || [ -L "$_kt" ] || [ ! -f "$_kt" ]; then
        return 1
    fi
    _khex=$(od -An -tx1 "$_kt" | tr -d ' \n\t' | tr 'A-F' 'a-f')
    case $_khex in
        72770a|7277) printf '%s\n' rw ;;
        *) printf '%s\n' other ;;
    esac
}

pf_emmc_rw_knob_put() {
    # mutation-anchor: rw-release-write
    if [ -L "$1" ] || [ ! -f "$1" ]; then
        return 1
    fi
    printf '%s\n' release > "$1"
    # mutation-anchor: rw-release-write-end
}

# Re-check arming, proof, and the node, then ask the kernel to open the
# main user area for the rest of this boot. A second call in the same
# boot sees "rw" and does not store again. Any failure leaves the knob.
pf_emmc_rw_release() {
    _knob=$(pf_sys)/block/${PF_EMMC_NAME}/pf1007_release
    # mutation-anchor: rw-release-arming
    if ! pf_emmc_arming_allowed; then
        pf_emmc_fail E-20 "rw release"
    fi
    # mutation-anchor: rw-release-arming-end
    # mutation-anchor: rw-release-proof
    _mode=$(pf_emmc_mode) || pf_emmc_fail E-20 "rw release"
    if [ "$_mode" != skip ] && ! pf_emmc_proof; then
        pf_emmc_fail E-20 "rw release"
    fi
    # mutation-anchor: rw-release-proof-end
    # mutation-anchor: rw-release-node
    if ! pf_emmc_prod_node_ok; then
        pf_emmc_fail E-20 "rw release"
    fi
    # mutation-anchor: rw-release-node-end
    # mutation-anchor: rw-release-user-path
    if ! pf_emmc_user_path >/dev/null; then
        pf_emmc_fail E-20 "rw release"
    fi
    # mutation-anchor: rw-release-user-path-end
    _tok=$(pf_emmc_rw_knob_token "$_knob") || pf_emmc_fail E-20 "rw release"
    # mutation-anchor: rw-release-already
    if [ "$_tok" = rw ]; then
        return 0
    fi
    # mutation-anchor: rw-release-already-end
    pf_emmc_rw_knob_put "$_knob" || pf_emmc_fail E-20 "rw release"
    # mutation-anchor: rw-release-readback
    _tok=$(pf_emmc_rw_knob_token "$_knob") || pf_emmc_fail E-20 "rw release"
    if [ "$_tok" != rw ]; then
        pf_emmc_fail E-20 "rw release"
    fi
    # mutation-anchor: rw-release-readback-end
}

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
        # mutation-anchor: rw-release-call
        if ! pf_is_test; then
            pf_emmc_rw_release || return 1
        fi
        # mutation-anchor: rw-release-call-end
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
    # mutation-anchor: emmc-mode-env-prod
    if pf_is_test; then
        if [ -z "${PF_EMMC_BOOT0:-}" ] && [ -n "${PF_BUILDINFO:-}" ] && [ -f "$PF_BUILDINFO" ]; then
            PF_EMMC_BOOT0=$(awk -F= '$1=="PF_EMMC_BOOT0" { print $2; exit }' "$PF_BUILDINFO")
            export PF_EMMC_BOOT0
        fi
        case ${PF_EMMC_BOOT0:-uboot} in
            uboot|skip) printf '%s\n' "${PF_EMMC_BOOT0:-uboot}" ;;
            *) return 1 ;;
        esac
        return 0
    fi
    # Production reads only the copy packed in the initramfs,
    # /etc/pf1007-build, found from the fixed installer path. The boot
    # partition BUILDINFO and the environment are ignored. No packed file
    # means uboot, which requires the proof.
    _em_info=
    # mutation-anchor: emmc-mode-packed-path
    case ${PF_LIB:-} in
        # mutation-anchor: emmc-mode-packed-case
        */usr/lib/pf1007/installer/lib)
        # mutation-anchor: emmc-mode-packed-case-end
            _em_info=${PF_LIB%/usr/lib/pf1007/installer/lib}/etc/pf1007-build
            ;;
    esac
    # mutation-anchor: emmc-mode-packed-path-end
    _em_packed=
    if [ -n "$_em_info" ] && [ ! -L "$_em_info" ] && [ -f "$_em_info" ]; then
        _em_packed=$(awk -F= '$1=="PF_EMMC_BOOT0" { print $2; exit }' "$_em_info")
    fi
    case ${_em_packed:-uboot} in
        uboot|skip) printf '%s\n' "${_em_packed:-uboot}" ;;
        *) return 1 ;;
    esac
    # mutation-anchor: emmc-mode-env-prod-end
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
# boot1, or rpmb. Does not open the node for write.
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

# Runtime SD-boot proof. Production reads the kernel command line, the
# identified SD sysfs node, and the p1 mount. It does not read or write
# a brom-sd-first file. Test mode still accepts PF_BROM_SD_FIRST=1 and
# that marker, and otherwise uses the same derivation.
pf_emmc_proof() {
    # mutation-anchor: brom-sd-first-env
    if pf_is_test && [ "${PF_BROM_SD_FIRST:-}" = 1 ]; then
        return 0
    fi
    if pf_is_test; then
        _proof=$(pf_marker_dir)/brom-sd-first
        if [ -f "$_proof" ]; then
            _txt=$(tr -d '\n' < "$_proof")
            if [ "$_txt" = "sd-before-emmc" ]; then
                return 0
            fi
        fi
    fi
    # mutation-anchor: brom-sd-first-env-end
    # mutation-anchor: boot-proof-marker
    :
    # mutation-anchor: boot-proof-marker-end
    _bp_line=
    if [ -n "${PF_PROC:-}" ] || ! pf_is_test; then
        _bp_cmd=$(pf_proc)/cmdline
        if [ -f "$_bp_cmd" ]; then
            _bp_line=$(tr '\t' ' ' < "$_bp_cmd")
        fi
    fi
    # mutation-anchor: boot-proof-bootdev
    _bp_vals=$(printf '%s\n' "$_bp_line" | tr ' \t' '\n' | sed -n 's/^pf_uboot_bootdev=//p')
    if [ "$_bp_vals" != 0 ]; then
        pf_log "boot proof: fail bootdev"
        return 1
    fi
    # mutation-anchor: boot-proof-bootdev-end
    # mutation-anchor: boot-proof-script
    _bp_vals=$(printf '%s\n' "$_bp_line" | tr ' \t' '\n' | sed -n 's/^pf_uboot_script=//p')
    if [ "$_bp_vals" != "mmc:0" ]; then
        pf_log "boot proof: fail script"
        return 1
    fi
    # mutation-anchor: boot-proof-script-end
    # mutation-anchor: boot-proof-sysfs
    if pf_is_test && [ -z "${PF_SYSFS:-}" ]; then
        pf_log "boot proof: fail sysfs"
        return 1
    fi
    _bp_name=${PF_SD_NAME:-}
    case $_bp_name in
        mmcblk[0-9]|mmcblk[0-9][0-9]) ;;
        *)
            pf_log "boot proof: fail sysfs"
            return 1
            ;;
    esac
    if [ -n "${PF_EMMC_NAME:-}" ] && [ "$PF_EMMC_NAME" = "$_bp_name" ]; then
        pf_log "boot proof: fail sysfs"
        return 1
    fi
    _bp_type_path=$(pf_sys)/block/$_bp_name/device/type
    if [ ! -f "$_bp_type_path" ]; then
        pf_log "boot proof: fail sysfs"
        return 1
    fi
    _bp_type=$(tr -d '\r' < "$_bp_type_path")
    if [ "$_bp_type" != SD ]; then
        pf_log "boot proof: fail sysfs"
        return 1
    fi
    _bp_host=$(pf_sysfs_target "$(pf_sys)/block/$_bp_name/device")
    case $_bp_host in
        *1c11000.mmc*|*1c10000.mmc*)
            pf_log "boot proof: fail sysfs"
            return 1
            ;;
        *1c0f000.mmc*) ;;
        # mutation-anchor: boot-proof-host-default
        *)
            pf_log "boot proof: fail sysfs"
            return 1
            ;;
        # mutation-anchor: boot-proof-host-default-end
    esac
    # mutation-anchor: boot-proof-sysfs-end
    # mutation-anchor: boot-proof-mount
    if pf_is_test && [ -z "${PF_PROC:-}" ]; then
        pf_log "boot proof: fail mount"
        return 1
    fi
    _bp_mf=$(pf_proc)/mounts
    _bp_src=${PF_SD_DEV:-}p1
    _bp_mp=${PF_P1:-}
    _bp_want=$(printf '%s %s\n' "$_bp_src" "$_bp_mp")
    if [ -z "${PF_SD_DEV:-}" ] || [ -z "$_bp_mp" ] || [ ! -f "$_bp_mf" ] \
        || ! sed -n 's/^\([^ ][^ ]*\) \([^ ][^ ]*\).*/\1 \2/p' "$_bp_mf" \
            | sed 's/\\040/ /g' \
            | grep -F -x -q -- "$_bp_want"
    then
        pf_log "boot proof: fail mount"
        return 1
    fi
    # mutation-anchor: boot-proof-mount-end
    pf_log "boot proof: ok"
    return 0
}

# SD env location record. Production reads $PF_LIB/sd-env.verified, or the
# parent of $PF_LIB when that path ends in /installer/lib (the packed pin
# uses the same parent). PF_SD_ENV_VERIFIED is a fixture path and is
# ignored unless pf_is_test. The committed record is
# image/installer/lib/sd-env.verified.
pf_emmc_sd_env_record_path() {
    # mutation-anchor: sd-env-override
    if pf_is_test && [ -n "${PF_SD_ENV_VERIFIED:-}" ]; then
        printf '%s\n' "$PF_SD_ENV_VERIFIED"
        return 0
    fi
    # mutation-anchor: sd-env-override-end
    if [ -z "${PF_LIB:-}" ]; then
        return 1
    fi
    case $PF_LIB in
        */installer/lib)
            printf '%s\n' "${PF_LIB%/installer/lib}/sd-env.verified"
            ;;
        *)
            printf '%s\n' "$PF_LIB/sd-env.verified"
            ;;
    esac
}

# True only when the record is a regular file in the exact four-line form
# and its name and decimal size match the SD env config the request uses.
pf_emmc_sd_env_verified() {
    _rec=$(pf_emmc_sd_env_record_path) || return 1
    # mutation-anchor: sd-env-symlink
    if [ -L "$_rec" ]; then
        return 1
    fi
    # mutation-anchor: sd-env-symlink-end
    # mutation-anchor: sd-env-file
    if [ ! -f "$_rec" ]; then
        return 1
    fi
    # mutation-anchor: sd-env-file-end
    # mutation-anchor: sd-env-empty
    if [ ! -s "$_rec" ]; then
        return 1
    fi
    # mutation-anchor: sd-env-empty-end
    _cfg=$(pf_emmc_boot0_env_cfg) || return 1
    if [ -L "$_cfg" ] || [ ! -f "$_cfg" ]; then
        return 1
    fi
    _parsed=$(python3 - "$_rec" "$_cfg" << 'PY'
import sys
rec_path, cfg_path = sys.argv[1], sys.argv[2]

def config_expect(path):
    for line in open(path):
        s = line.split("#", 1)[0].strip()
        if not s:
            continue
        parts = s.split()
        if len(parts) < 3:
            sys.exit(1)
        return parts[0], str(int(parts[2], 0))
    sys.exit(1)

cfg_name, cfg_size = config_expect(cfg_path)
raw = open(rec_path).read()
if "\x00" in raw:
    sys.exit(1)
text = raw
if text.endswith("\n"):
    text = text[:-1]
if text == "" or text.endswith("\n") or "\n\n" in text:
    sys.exit(1)
keys = []
vals = {}
for line in text.split("\n"):
    if (not line) or (" " in line) or ("\t" in line) or ("=" not in line):
        sys.exit(1)
    k, v = line.split("=", 1)
    if (not k) or (not v) or (k in vals):
        sys.exit(1)
    keys.append(k)
    vals[k] = v
# mutation-anchor: sd-env-extra
if keys != ["name", "size", "crc", "measured_by"]:
    sys.exit(1)
# mutation-anchor: sd-env-extra-end
# mutation-anchor: sd-env-crc
if vals.get("crc") != "ok":
    sys.exit(1)
# mutation-anchor: sd-env-crc-end
# mutation-anchor: sd-env-measured
if vals.get("measured_by") != "owner":
    sys.exit(1)
# mutation-anchor: sd-env-measured-end
if not vals.get("size", "").isdigit():
    sys.exit(1)
sys.stdout.write("%s %s %s %s\n" % (vals["name"], vals["size"], cfg_name, cfg_size))
PY
    ) || return 1
    _rec_name=${_parsed%% *}
    _parsed_rest=${_parsed#* }
    _rec_size=${_parsed_rest%% *}
    _parsed_rest=${_parsed_rest#* }
    _cfg_name=${_parsed_rest%% *}
    _cfg_size=${_parsed_rest#* }
    # mutation-anchor: sd-env-name
    [ "$_rec_name" = "$_cfg_name" ] || return 1
    # mutation-anchor: sd-env-name-end
    # mutation-anchor: sd-env-size
    [ "$_rec_size" = "$_cfg_size" ] || return 1
    # mutation-anchor: sd-env-size-end
    return 0
}

# Hex of an external boot0 pin file. Refuse a symlink or non-regular
# file. Accept 64 hex digits plus optional trailing whitespace, or raw
# 32 bytes. Normalise to lowercase hex.
pf_emmc_boot0_pin_file_hex() {
    _pf=$1
    _psz=
    _hex=
    if [ -z "$_pf" ]; then
        return 1
    fi
    if [ -L "$_pf" ] || [ ! -f "$_pf" ]; then
        return 1
    fi
    _psz=$(wc -c < "$_pf" 2>/dev/null) || return 1
    if [ "$_psz" -eq 32 ]; then
        _hex=$(od -An -tx1 "$_pf" | tr -d ' \n\t' | tr 'A-F' 'a-f') || return 1
        [ "${#_hex}" -eq 64 ] || return 1
        printf '%s\n' "$_hex"
        return 0
    fi
    _hex=$(tr -d ' \n\r\t' < "$_pf") || return 1
    [ "${#_hex}" -eq 64 ] || return 1
    case $_hex in
        *[!0-9A-Fa-f]*) return 1 ;;
    esac
    printf '%s\n' "$_hex" | tr 'A-F' 'a-f'
}

# Expected pin for pf_emmc_boot0_pin_armed. PF_BOOT0_ARM_PIN is a
# test-only 64-hex override. An invalid override fails closed.
pf_emmc_boot0_arm_expect() {
    _e=
    # mutation-anchor: boot0-arm-pin-override
    if pf_is_test && [ -n "${PF_BOOT0_ARM_PIN:-}" ]; then
        _e=$PF_BOOT0_ARM_PIN
        case $_e in
            *[!0-9A-Fa-f]*) return 1 ;;
        esac
        [ "${#_e}" -eq 64 ] || return 1
        printf '%s\n' "$_e" | tr 'A-F' 'a-f'
        return 0
    fi
    # mutation-anchor: boot0-arm-pin-override-end
    printf '%s\n' "$PF_EMMC_ARM_BOOT0_SHA256"
}

# True when the external pin file matches the expected pin. Locates the
# file the same way pf_emmc_boot0_external_match does.
pf_emmc_boot0_pin_armed() {
    _pin_ext=
    _pin_have=
    _pin_want=
    if pf_is_test && [ -n "${PF_BOOT0_PIN:-}" ]; then
        _pin_ext=$PF_BOOT0_PIN
    else
        if [ -z "${PF_LIB:-}" ]; then
            return 1
        fi
        case $PF_LIB in
            */installer/lib)
                _pin_ext=${PF_LIB%/installer/lib}/boot0.sha256
                ;;
            *)
                _pin_ext=$PF_LIB/boot0.sha256
                ;;
        esac
    fi
    _pin_have=$(pf_emmc_boot0_pin_file_hex "$_pin_ext") || return 1
    _pin_want=$(pf_emmc_boot0_arm_expect) || return 1
    [ "$_pin_have" = "$_pin_want" ]
}

# The only predicate a production user-area allow may call.
# True only when the SD env record verifies AND the boot0 pin matches.
# True in this tree when the committed record and the boot0 pin match.
pf_emmc_arming_allowed() {
    # mutation-anchor: sd-env-arming
    if pf_emmc_sd_env_verified && pf_emmc_boot0_pin_armed; then
        return 0
    fi
    return 1
    # mutation-anchor: sd-env-arming-end
}

# SD FAT env config path. The frame p4 file was observed through a
# stand-in copy. A U-Boot log of the FAT load was not captured.
# Never a device node.
pf_emmc_boot0_env_cfg() {
    # mutation-anchor: sd-fw-env-cfg-prod
    _cfg=
    if pf_is_test; then
        _cfg=${PF_SD_FW_ENV_CONFIG:-}
    fi
    # mutation-anchor: sd-fw-env-cfg-prod-end
    if [ -z "$_cfg" ]; then
        if [ -n "${PF_LIB:-}" ] && [ -f "$PF_LIB/sd-fw_env.config" ]; then
            _cfg=$PF_LIB/sd-fw_env.config
        else
            _cfg=$ROOT/image/installer/lib/sd-fw_env.config
        fi
    fi
    printf '%s\n' "$_cfg"
}

pf_emmc_boot0_env_size() {
    _cfg=$(pf_emmc_boot0_env_cfg)
    if [ -L "$_cfg" ] || [ ! -f "$_cfg" ]; then
        return 1
    fi
    _line=$(grep -v '^[[:space:]]*#' "$_cfg" | grep -v '^[[:space:]]*$' | head -n 1) || return 1
    # name offset size
    set -- $_line
    [ $# -ge 3 ] || return 1
    printf '%s\n' "$3"
}

pf_emmc_boot0_env_path() {
    _p=${PF_SD_ENV_FILE:-}
    if [ -z "$_p" ]; then
        [ -n "${PF_P4:-}" ] || return 1
        _p=$PF_P4/uboot.env
    fi
    case $_p in
        /*) ;;
        *) return 1 ;;
    esac
    # mutation-anchor: boot0-env-node
    case $_p in
        *mmcblk*|/dev|/dev/*|/proc|/proc/*|/sys|/sys/*)
            return 1
            ;;
    esac
    # mutation-anchor: boot0-env-node-end
    if [ -L "$_p" ] || [ -b "$_p" ]; then
        return 1
    fi
    if [ -e "$_p" ] && [ ! -f "$_p" ]; then
        return 1
    fi
    printf '%s\n' "$_p"
}

# mode render prints the env blob and does not create the env file.
# mode store is the only writer. op set is the only place the one-shot
# flag is assigned, and store of that op requires pf_emmc_arming_allowed.
# op clear deletes the name. op check is 0 when the name is absent or 0.
# A present file with a bad CRC is refused. store does not replace it.
pf_emmc_boot0_env_py() {
    python3 - "$1" "$2" "$3" "$4" << 'PY'
import os, sys, zlib
mode, op, path, size_s = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
size = int(size_s, 0)
if size < 16 or size > 0x100000:
    sys.exit(1)
body_len = size - 4
def load_pairs(require_crc):
    out = {}
    if (not path) or path == "-" or (not os.path.isfile(path)) or os.path.getsize(path) != size:
        if require_crc:
            sys.exit(1)
        return out
    if os.path.islink(path):
        sys.exit(1)
    blob = open(path, "rb").read()
    crc = int.from_bytes(blob[:4], "little")
    data = blob[4:]
    if (zlib.crc32(data) & 0xFFFFFFFF) != crc:
        sys.exit(1)
    for item in data.split(b"\0"):
        if not item or b"=" not in item:
            continue
        k, v = item.split(b"=", 1)
        if k:
            out[k.decode("ascii", "replace")] = v.decode("ascii", "replace")
    return out
if op == "check":
    val = load_pairs(True).get("pf_emmc_boot0", "")
    sys.exit(0 if val in ("", "0") else 1)
if path and path != "-" and (os.path.islink(path) or (os.path.exists(path) and not os.path.isfile(path))):
    sys.exit(1)
pairs = load_pairs(False)
if op == "set":
    pairs["pf_emmc_boot0"] = "1"
elif op == "clear":
    pairs.pop("pf_emmc_boot0", None)
else:
    sys.exit(1)
raw = b"\0".join(("%s=%s" % (k, pairs[k])).encode() for k in sorted(pairs)) + b"\0"
if len(raw) > body_len:
    sys.exit(1)
body = bytearray(body_len)
body[:len(raw)] = raw
crc = zlib.crc32(body) & 0xFFFFFFFF
blob = crc.to_bytes(4, "little") + bytes(body)
if mode == "render":
    sys.stdout.buffer.write(blob)
    sys.exit(0)
if mode != "store":
    sys.exit(1)
if (not path) or path == "-" or os.path.islink(path):
    sys.exit(1)
d = os.path.dirname(path) or "."
os.makedirs(d, exist_ok=True)
tmp = path + ".tmp"
fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_NOFOLLOW, 0o644)
try:
    os.write(fd, blob)
    os.fsync(fd)
finally:
    os.close(fd)
os.replace(tmp, path)
PY
}

# Print the env blob for op. Does not create or replace the env file.
pf_emmc_boot0_env_render() {
    pf_emmc_boot0_env_py render "$1" "$2" "$3"
}

pf_emmc_boot0_env_op() {
    _op=$1
    _path=$(pf_emmc_boot0_env_path) || return 1
    _sz=$(pf_emmc_boot0_env_size) || return 1
    if [ "$_op" = set ]; then
        # mutation-anchor: boot0-set-armed
        if ! pf_emmc_arming_allowed; then
            return 1
        fi
        # mutation-anchor: boot0-set-armed-end
        pf_emmc_boot0_env_py store set "$_path" "$_sz"
        return $?
    fi
    if [ "$_op" = clear ]; then
        pf_emmc_boot0_env_py store clear "$_path" "$_sz"
        return $?
    fi
    if [ "$_op" = check ]; then
        pf_emmc_boot0_env_py render check "$_path" "$_sz"
        return $?
    fi
    return 1
}

# mutation-anchor: boot0-request
pf_emmc_boot0_request() {
    # mutation-anchor: boot0-flag-literal
    :
    # mutation-anchor: boot0-flag-literal-end
    pf_emmc_boot0_env_op set
}
# mutation-anchor: boot0-request-end

pf_emmc_boot0_clear_flag() {
    pf_emmc_boot0_env_op clear
}

pf_emmc_boot0_flag_cleared() {
    pf_emmc_boot0_env_op check
}

# Compare only the pinned image length. The SD one-shot mmc-writes
# filesize/512 blocks (image/boot/boot.cmd) and does not zero the rest
# of the hardware boot0 node. Read-only. PF_BOOT0_DEV is the production
# node; tests set it equal to PF_BOOT0_NODE.
pf_emmc_boot0_readback() {
    _node=${PF_BOOT0_DEV:-${PF_BOOT0_NODE:-}}
    [ -n "$_node" ] || return 1
    python3 - "$PF_P1/install/boot0.bin" "$_node" << 'PY'
import os, sys
img_path, node_path = sys.argv[1], sys.argv[2]
if os.path.islink(img_path) or not os.path.isfile(img_path):
    sys.exit(1)
img = open(img_path, "rb").read()
if not img:
    sys.exit(1)
with open(node_path, "rb") as fh:
    got = fh.read(len(img))
sys.exit(0 if got == img else 1)
PY
}

# Step 7 calls pf_emmc_proof. Production does not treat a brom-sd-first
# file as that proof.
pf_emmc_step_boot0() {
    # mutation-anchor: boot0-setter-early
    :
    # mutation-anchor: boot0-setter-early-end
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
    # mutation-anchor: boot0-step-pins
    if [ -L "$PF_P1/install/boot0.bin" ] || [ ! -f "$PF_P1/install/boot0.bin" ] \
        || [ -L "$PF_P1/install/boot0.sha256" ] || [ ! -f "$PF_P1/install/boot0.sha256" ]; then
        pf_emmc_fail E-23 "boot0 pin"
    fi
    if ! pf_emmc_boot0_pin_match "$PF_P1/install/boot0.bin" "$PF_P1/install/boot0.sha256"; then
        pf_emmc_fail E-23 "boot0 pin"
    fi
    if ! pf_emmc_boot0_external_match "$PF_P1/install/boot0.sha256"; then
        pf_emmc_fail E-23 "boot0 pin"
    fi
    # mutation-anchor: boot0-step-pins-end
    _req=$(pf_marker_dir)/install.boot0.req
    if [ -f "$_req" ]; then
        # mutation-anchor: boot0-flag-cleared
        if ! pf_emmc_boot0_flag_cleared; then
            pf_emmc_fail E-23 "boot0 flag"
        fi
        # mutation-anchor: boot0-flag-cleared-end
        if ! pf_emmc_boot0_readback; then
            pf_emmc_fail E-23 "boot0 readback"
        fi
        if pf_fault install kill7; then
            exit 137
        fi
        pf_emmc_step_end 7
        return 0
    fi
    # mutation-anchor: sd-env-gate
    if ! pf_emmc_sd_env_verified; then
        pf_log "E-23 sd env unverified"
        pf_emmc_fail E-23 "sd env unverified"
    fi
    # mutation-anchor: sd-env-gate-end
    if ! pf_emmc_boot0_request; then
        pf_emmc_fail E-23 "boot0 request"
    fi
    sha256sum "$PF_P1/install/boot0.bin" | awk '{ print $1 }' \
        | pf_marker_write install.boot0.req
    if pf_is_test && [ -n "${PF_EMMC_BOOT0_SIM:-}" ]; then
        if [ ! -f "$PF_EMMC_BOOT0_SIM" ]; then
            pf_emmc_fail E-23 "boot0 step"
        fi
        PF_EMMC_BOOT0_IMAGE=$PF_P1/install/boot0.bin
        export PF_EMMC_BOOT0_IMAGE
        if ! sh "$PF_EMMC_BOOT0_SIM" "$PF_EMMC_BOOT0_IMAGE"; then
            pf_emmc_fail E-23 "boot0 step"
        fi
        if ! pf_emmc_boot0_clear_flag; then
            pf_emmc_fail E-23 "boot0 flag"
        fi
        if ! pf_emmc_boot0_readback; then
            pf_emmc_fail E-23 "boot0 readback"
        fi
        if pf_fault install kill7; then
            exit 137
        fi
        pf_emmc_step_end 7
        return 0
    fi
    # mutation-anchor: boot0-reboot
    if pf_is_test; then
        mkdir -p "${PF_WORK:-/tmp}"
        printf 'reboot\n' > "$PF_WORK/reboot"
        exit 75
    fi
    reboot -f
    exit 75
    # mutation-anchor: boot0-reboot-end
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
