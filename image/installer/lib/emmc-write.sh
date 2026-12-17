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
PF_EMMC_ARM_BOOT0_SHA256=0a25f52fcf6e3a6eeab16b911525ae3d38d11c0aaf9c0b85bc32d1324c5df53d

PF_EMMC_PARTLY="The internal storage was partly changed. Your frame still starts from this card, and your original-software backup on this card is safe. Leave the card in and report the problem."

PF_EMMC_UNCHANGED="The internal storage was not changed (eMMC unchanged). Your frame still starts from this card, and your original-software backup on this card is safe. Leave the card in and report the problem."

# True when a user-area write of this install already started (step 3+)
# or finished. Preflight, clock, and stage markers do not count.
pf_emmc_user_area_touched() {
    _md=$(pf_marker_dir)
    _rn=3
    while [ "$_rn" -le 8 ]; do
        if [ -f "$_md/install.step${_rn}.started" ] \
            || [ -f "$_md/install.step${_rn}.done" ]; then
            return 0
        fi
        _rn=$((_rn + 1))
    done
    return 1
}

# mutation-anchor: emmc-fail-sentence
pf_emmc_fail() {
    if pf_emmc_user_area_touched; then
        # mutation-anchor: emmc-zero-bytes
        # Unchanged only when every observed try accepted 0 bytes, every
        # try failed before write() or at write with EPERM/EACCES/EROFS,
        # and no earlier boot had already started the user area.
        if [ "${PF_EMMC_COPY_BYTES:-}" = 0 ] \
            && [ "${PF_EMMC_COPY_SAFE:-}" = 1 ] \
            && [ "${PF_EMMC_PRIOR_WRITE:-}" != 1 ]; then
            pf_die "$1" "$PF_EMMC_UNCHANGED" "${2:-install}"
            return
        fi
        # mutation-anchor: emmc-zero-bytes-end
        pf_die "$1" "$PF_EMMC_PARTLY" "${2:-install}"
    else
        pf_die "$1" "$PF_EMMC_UNCHANGED" "${2:-install}"
    fi
}
# mutation-anchor: emmc-fail-sentence-end

pf_emmc_progress() {
    pf_log "progress install $1 $2"
    if [ -n "${PF_SCREEN:-}" ]; then
        printf '%s\n' "progress install $1 $2" >> "$PF_SCREEN"
    fi
    # mutation-anchor: emmc-progress-ui
    pf_show_progress "install:$1:$2"
    # mutation-anchor: emmc-progress-ui-end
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

# One sysfs token, or absent. Not the knob helper: that helper is the
# store path and tests replace it.
pf_emmc_ro_token() {
    _ro_tok_path=$1
    _ro_tok_val=
    if [ -z "$_ro_tok_path" ] || [ -L "$_ro_tok_path" ] || [ ! -f "$_ro_tok_path" ]; then
        printf '%s\n' absent
        return 0
    fi
    IFS= read -r _ro_tok_val < "$_ro_tok_path" || _ro_tok_val=
    case $_ro_tok_val in
        [0-9A-Za-z_-]*) ;;
        *) printf '%s\n' other; return 0 ;;
    esac
    _ro_tok_val=${_ro_tok_val%%[!0-9A-Za-z_-]*}
    if [ -z "$_ro_tok_val" ]; then
        printf '%s\n' other
        return 0
    fi
    printf '%.16s\n' "$_ro_tok_val"
}

# BLKROGET. A test never opens /dev/mmcblk*. Production may.
pf_emmc_ro_getro() {
    _ro_get_path=${PF_EMMC_DEV:-}
    _ro_get_val=
    if [ -z "$_ro_get_path" ] || [ -L "$_ro_get_path" ]; then
        printf '%s\n' absent
        return 0
    fi
    case $_ro_get_path in
        /dev/mmcblk*)
            if pf_is_test; then
                printf '%s\n' absent
                return 0
            fi
            ;;
    esac
    if ! command -v blockdev >/dev/null 2>&1; then
        printf '%s\n' absent
        return 0
    fi
    _ro_get_val=$(blockdev --getro "$_ro_get_path" 2>/dev/null) || _ro_get_val=
    case $_ro_get_val in
        [0-9]|[0-9][0-9]) printf '%s\n' "$_ro_get_val" ;;
        *) printf '%s\n' absent ;;
    esac
}

# when is before or after the release store. Values only, no paths.
pf_emmc_ro_capture() {
    _ro_when=$1
    _ro_name=${PF_EMMC_NAME:-}
    _ro_base=
    _ro_sys=absent
    _ro_frc=absent
    _ro_knb=absent
    _ro_blk=absent
    _ro_line=
    if [ -n "$_ro_name" ]; then
        _ro_base=$(pf_sys)/block/$_ro_name
        _ro_sys=$(pf_emmc_ro_token "$_ro_base/ro")
        _ro_frc=$(pf_emmc_ro_token "$_ro_base/force_ro")
        _ro_knb=$(pf_emmc_ro_token "$_ro_base/pf1007_release")
    fi
    _ro_blk=$(pf_emmc_ro_getro)
    _ro_line="dd ro when=$_ro_when sysfs=$_ro_sys getro=$_ro_blk force_ro=$_ro_frc knob=$_ro_knb"
    case $_ro_when in
        before) PF_EMMC_RO_BEFORE=$_ro_line ;;
        after) PF_EMMC_RO_AFTER=$_ro_line ;;
    esac
    export PF_EMMC_RO_BEFORE PF_EMMC_RO_AFTER
    pf_log "$_ro_line"
}

# True when this failure line cannot have called write(), or write() was
# refused with EPERM (1), EACCES (13), or EROFS (30) and accepted no bytes.
# pf-ofd-dd prints errno as a number. Stage names are the BAIL() labels
# that run before write_full. read, fsync, close, and unknown do not.
pf_emmc_try_never_wrote() {
    # mutation-anchor: emmc-stage-safe
    _tw=$1
    _tw_by=${_tw##*bytes=}
    _tw_by=${_tw_by%% *}
    if [ "$_tw_by" != 0 ]; then
        return 1
    fi
    _tw_st=${_tw##*stage=}
    _tw_st=${_tw_st%% *}
    case $_tw_st in
        args|path|open|fstat|devino|rdev|statfs|size|range|seek|input|memory)
            return 0
            ;;
    esac
    if [ "$_tw_st" != write ]; then
        return 1
    fi
    _tw_en=${_tw##*errno=}
    _tw_en=${_tw_en%% *}
    if [ "$_tw_en" = 1 ] || [ "$_tw_en" = 13 ] || [ "$_tw_en" = 30 ]; then
        return 0
    fi
    return 1
    # mutation-anchor: emmc-stage-safe-end
}

# bytes= from one pf-ofd-dd failure line. some wins over 0. unknown does
# not replace some. 0 sticks only when nothing has been accepted yet.
# SAFE stays 1 only while every observed try was one that cannot have written.
pf_emmc_copy_bytes_note() {
    _cb_line=$1
    _cb_n=
    case $_cb_line in
        *'bytes='*)
            _cb_n=${_cb_line##*bytes=}
            _cb_n=${_cb_n%%[!0-9]*}
            ;;
    esac
    case $_cb_n in
        ''|*[!0-9]*)
            if [ "${PF_EMMC_COPY_BYTES:-}" != some ]; then
                PF_EMMC_COPY_BYTES=unknown
            fi
            ;;
        0)
            if [ -z "${PF_EMMC_COPY_BYTES:-}" ] || [ "$PF_EMMC_COPY_BYTES" = 0 ]; then
                PF_EMMC_COPY_BYTES=0
            fi
            ;;
        *)
            PF_EMMC_COPY_BYTES=some
            ;;
    esac
    if pf_emmc_try_never_wrote "$_cb_line"; then
        if [ "${PF_EMMC_COPY_SAFE:-}" != 0 ]; then
            PF_EMMC_COPY_SAFE=1
        fi
    else
        PF_EMMC_COPY_SAFE=0
    fi
    export PF_EMMC_COPY_BYTES PF_EMMC_COPY_SAFE
}

# Keep stage=, reason=, errno=, bytes=, and the type-line kind=, rdev=,
# parent=, and leaf= from a writer stderr file. Other bytes are discarded,
# then the caller bounds the length. The first well-formed token of each
# kind wins. A missing token stays absent.
pf_emmc_dd_stderr_tokens() {
    _tok_in=$1
    _tok_st=
    _tok_rs=
    _tok_en=
    _tok_by=
    _tok_kd=
    _tok_rd=
    _tok_pa=
    _tok_lf=
    _tok_out=
    _tok_tmp=$(mktemp "${TMPDIR:-/tmp}/pf-dd-tok.XXXXXX") || {
        printf '\n'
        return 0
    }
    LC_ALL=C dd bs=65536 count=1 status=none < "$_tok_in" 2>/dev/null \
        | LC_ALL=C tr -c 'A-Za-z0-9_=.:/\n-' '\n' > "$_tok_tmp" || true
    while IFS= read -r _tok_w || [ -n "$_tok_w" ]; do
        case $_tok_w in
            stage=*)
                _tok_v=${_tok_w#stage=}
                case $_tok_v in
                    ''|*[!A-Za-z0-9_]*) ;;
                    *)
                        if [ -z "$_tok_st" ] && [ "${#_tok_v}" -le 32 ]; then
                            _tok_st=$_tok_v
                        fi
                        ;;
                esac
                ;;
            # mutation-anchor: emmc-dd-stderr-reason
            reason=*)
                _tok_v=${_tok_w#reason=}
                case $_tok_v in
                    ''|*[!A-Za-z0-9_]*) ;;
                    *)
                        if [ -z "$_tok_rs" ] && [ "${#_tok_v}" -le 32 ]; then
                            _tok_rs=$_tok_v
                        fi
                        ;;
                esac
                ;;
            # mutation-anchor: emmc-dd-stderr-reason-end
            errno=*)
                _tok_v=${_tok_w#errno=}
                case $_tok_v in
                    ''|*[!A-Za-z0-9_]*) ;;
                    *)
                        if [ -z "$_tok_en" ] && [ "${#_tok_v}" -le 16 ]; then
                            _tok_en=$_tok_v
                        fi
                        ;;
                esac
                ;;
            bytes=*)
                _tok_v=${_tok_w#bytes=}
                case $_tok_v in
                    ''|*[!0-9]*) ;;
                    *)
                        if [ -z "$_tok_by" ] && [ "${#_tok_v}" -le 20 ]; then
                            _tok_by=$_tok_v
                        fi
                        ;;
                esac
                ;;
            # mutation-anchor: emmc-dd-stderr-type
            kind=*)
                _tok_v=${_tok_w#kind=}
                case $_tok_v in
                    lnk|dir|chr|fifo|sock|reg|blk|other)
                        if [ -z "$_tok_kd" ]; then
                            _tok_kd=$_tok_v
                        fi
                        ;;
                esac
                ;;
            rdev=*)
                _tok_v=${_tok_w#rdev=}
                _tok_maj=${_tok_v%%:*}
                _tok_min=${_tok_v#*:}
                case $_tok_maj in
                    ''|*[!0-9]*) ;;
                    *)
                        case $_tok_min in
                            ''|*[!0-9]*) ;;
                            *)
                                if [ "$_tok_maj:$_tok_min" = "$_tok_v" ] && \
                                    [ -z "$_tok_rd" ] && \
                                    [ "${#_tok_v}" -le 21 ]; then
                                    _tok_rd=$_tok_v
                                fi
                                ;;
                        esac
                        ;;
                esac
                ;;
            parent=*)
                _tok_v=${_tok_w#parent=}
                case $_tok_v in
                    /*) ;;
                    *) continue ;;
                esac
                case $_tok_v in
                    *[!A-Za-z0-9._/-]*|*..*) ;;
                    *)
                        if [ -z "$_tok_pa" ] && [ "${#_tok_v}" -le 40 ]; then
                            _tok_pa=$_tok_v
                        fi
                        ;;
                esac
                ;;
            leaf=*)
                _tok_v=${_tok_w#leaf=}
                case $_tok_v in
                    ''|.|..|*[!A-Za-z0-9._-]*) ;;
                    *)
                        if [ -z "$_tok_lf" ] && [ "${#_tok_v}" -le 20 ]; then
                            _tok_lf=$_tok_v
                        fi
                        ;;
                esac
                ;;
            # mutation-anchor: emmc-dd-stderr-type-end
        esac
    done < "$_tok_tmp"
    rm -f "$_tok_tmp"
    if [ -n "$_tok_st" ]; then
        _tok_out="stage=$_tok_st"
    fi
    if [ -n "$_tok_rs" ]; then
        if [ -n "$_tok_out" ]; then
            _tok_out="$_tok_out reason=$_tok_rs"
        else
            _tok_out="reason=$_tok_rs"
        fi
    fi
    if [ -n "$_tok_en" ]; then
        if [ -n "$_tok_out" ]; then
            _tok_out="$_tok_out errno=$_tok_en"
        else
            _tok_out="errno=$_tok_en"
        fi
    fi
    if [ -n "$_tok_by" ]; then
        if [ -n "$_tok_out" ]; then
            _tok_out="$_tok_out bytes=$_tok_by"
        else
            _tok_out="bytes=$_tok_by"
        fi
    fi
    if [ -n "$_tok_kd" ]; then
        if [ -n "$_tok_out" ]; then
            _tok_out="$_tok_out kind=$_tok_kd"
        else
            _tok_out="kind=$_tok_kd"
        fi
    fi
    if [ -n "$_tok_rd" ]; then
        if [ -n "$_tok_out" ]; then
            _tok_out="$_tok_out rdev=$_tok_rd"
        else
            _tok_out="rdev=$_tok_rd"
        fi
    fi
    if [ -n "$_tok_pa" ]; then
        if [ -n "$_tok_out" ]; then
            _tok_out="$_tok_out parent=$_tok_pa"
        else
            _tok_out="parent=$_tok_pa"
        fi
    fi
    if [ -n "$_tok_lf" ]; then
        if [ -n "$_tok_out" ]; then
            _tok_out="$_tok_out leaf=$_tok_lf"
        else
            _tok_out="leaf=$_tok_lf"
        fi
    fi
    printf '%s\n' "$_tok_out"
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
    # mutation-anchor: emmc-dd-node-meta
    # Read-only metadata. stat is the same call the gate already uses.
    # The line has no path, so a hostile name cannot enter the report.
    _meta_b=0
    _meta_L=0
    if [ -b "$_once_path" ]; then
        _meta_b=1
    fi
    if [ -L "$_once_path" ]; then
        _meta_L=1
    fi
    _meta_f=$(stat -c %f "$_once_path" 2>/dev/null || true)
    _meta_r=$(stat -c %t:%T "$_once_path" 2>/dev/null || true)
    case $_meta_f in
        ''|*[!0-9a-fA-F]*) _meta_f=absent ;;
    esac
    case $_meta_r in
        ''|*[!0-9a-fA-F:]*) _meta_r=absent ;;
    esac
    if [ "${#_meta_f}" -gt 8 ]; then
        _meta_f=absent
    fi
    if [ "${#_meta_r}" -gt 22 ]; then
        _meta_r=absent
    fi
    pf_log "node meta dashb=$_meta_b dashL=$_meta_L modehex=$_meta_f rdev=$_meta_r"
    # mutation-anchor: emmc-dd-node-meta-end
    _dd_err=$(mktemp "${TMPDIR:-/tmp}/pf-dd-err.XXXXXX") || return 1
    _dd_rc=0
    if [ -n "$_rdev_arg" ]; then
        "$_ofd" "$@" of="$_once_path" dev="$_once_dev" ino="$_once_ino" "$_rdev_arg" conv=notrunc status=none >"$_dd_err.out" 2>"$_dd_err" || _dd_rc=$?
    else
        "$_ofd" "$@" of="$_once_path" dev="$_once_dev" ino="$_once_ino" conv=notrunc status=none >"$_dd_err.out" 2>"$_dd_err" || _dd_rc=$?
    fi
    # mutation-anchor: emmc-path-devino-pass-end
    # mutation-anchor: emmc-dd-fail-report
    if [ "$_dd_rc" -ne 0 ]; then
        # mutation-anchor: emmc-dd-stderr-tokens
        _dd_se=$(pf_emmc_dd_stderr_tokens "$_dd_err")
        _dd_se=$(printf '%s' "$_dd_se" | cut -c 1-240)
        # mutation-anchor: emmc-dd-stderr-tokens-end
        pf_log "dd rc=$_dd_rc stderr=$_dd_se"
        pf_emmc_copy_bytes_note "$_dd_se"
        rm -f "$_dd_err" "$_dd_err.out"
        return 1
    fi
    # mutation-anchor: emmc-dd-fail-report-end
    PF_EMMC_COPY_BYTES=some
    PF_EMMC_COPY_SAFE=0
    export PF_EMMC_COPY_BYTES PF_EMMC_COPY_SAFE
    rm -f "$_dd_err" "$_dd_err.out"
    return 0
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
        pf_emmc_fail E-20.09 "rw release"
    fi
    # mutation-anchor: rw-release-arming-end
    # mutation-anchor: rw-release-proof
    _mode=$(pf_emmc_mode) || pf_emmc_fail E-20.09 "rw release"
    if [ "$_mode" != skip ] && ! pf_emmc_proof; then
        pf_emmc_fail E-20.09 "rw release"
    fi
    # mutation-anchor: rw-release-proof-end
    # mutation-anchor: rw-release-node
    if ! pf_emmc_prod_node_ok; then
        pf_emmc_fail E-20.09 "rw release"
    fi
    # mutation-anchor: rw-release-node-end
    # mutation-anchor: rw-release-user-path
    if ! pf_emmc_user_path >/dev/null; then
        pf_emmc_fail E-20.09 "rw release"
    fi
    # mutation-anchor: rw-release-user-path-end
    _tok=$(pf_emmc_rw_knob_token "$_knob") || pf_emmc_fail E-20.09 "rw release"
    # mutation-anchor: rw-release-already
    if [ "$_tok" = rw ]; then
        return 0
    fi
    # mutation-anchor: rw-release-already-end
    pf_emmc_rw_knob_put "$_knob" || pf_emmc_fail E-20.09 "rw release"
    # mutation-anchor: rw-release-readback
    _tok=$(pf_emmc_rw_knob_token "$_knob") || pf_emmc_fail E-20.09 "rw release"
    if [ "$_tok" != rw ]; then
        pf_emmc_fail E-20.09 "rw release"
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
        # mutation-anchor: emmc-dd-bind-copy
        # Do not copy the bind into helper names. pf_log / pf_trace
        # mirroring used to clobber _path with the last tty mirror.
        # mutation-anchor: emmc-dd-bind-copy-end
        # mutation-anchor: emmc-dd-ro-sample
        pf_emmc_ro_capture before
        # mutation-anchor: emmc-dd-ro-sample-end
        # mutation-anchor: rw-release-call
        if ! pf_is_test; then
            pf_emmc_rw_release || return 1
        fi
        # mutation-anchor: rw-release-call-end
        # mutation-anchor: emmc-dd-ro-sample-after
        pf_emmc_ro_capture after
        # mutation-anchor: emmc-dd-ro-sample-after-end
        if pf_fault emmc ioerr; then
            pf_log "user-area copy failed"
            continue
        fi
        # mutation-anchor: emmc-dd-bind-call
        if pf_emmc_dd_once "$PF_EMMC_BIND_PATH" "$PF_EMMC_BIND_DEV" "$PF_EMMC_BIND_INO" "$@"; then
            return 0
        fi
        # mutation-anchor: emmc-dd-bind-call-end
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

# The marker write can fail while errexit is off (target_apply is under if).
# A missing or different file is E-07.01, including a full p1.
pf_emmc_step_marker_matches() {
    # mutation-anchor: emmc-step-marker
    _sm=$1
    _sw=$2
    if [ ! -f "$_sm" ] || [ -L "$_sm" ]; then
        pf_emmc_fail E-07.01 "marker"
    fi
    _sg=$(tr -d ' \n' < "$_sm") || pf_emmc_fail E-07.01 "marker"
    if [ "$_sg" != "$_sw" ]; then
        pf_emmc_fail E-07.01 "marker"
    fi
    # mutation-anchor: emmc-step-marker-end
}

pf_emmc_step_begin() {
    # mutation-anchor: emmc-prior-write
    # Look before the rewrite. step_begin always replaces the marker, so
    # afterwards an old card and a new boot look the same.
    if [ "$1" -ge 3 ] && pf_emmc_user_area_touched; then
        PF_EMMC_PRIOR_WRITE=1
        export PF_EMMC_PRIOR_WRITE
    fi
    # mutation-anchor: emmc-prior-write-end
    printf '1\n' | pf_marker_write "install.step$1.started" || pf_emmc_fail E-07.01 "marker"
    pf_emmc_step_marker_matches "$(pf_marker_dir)/install.step$1.started" 1
}

pf_emmc_step_end() {
    _tok=$(pf_emmc_step_token "$1") || pf_emmc_fail E-07.01 "marker"
    printf '%s\n' "$_tok" | pf_marker_write "install.step$1.done" || pf_emmc_fail E-07.01 "marker"
    pf_emmc_step_marker_matches "$(pf_marker_dir)/install.step$1.done" "$_tok"
    rm -f "$(pf_marker_dir)/install.step$1.started" || pf_emmc_fail E-07.01 "marker"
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

# Bytes of the live boot0 node, or empty when that sysfs size is absent.
# A present but unusable size file fails closed. Sector count times 512.
pf_emmc_boot0_live_bytes() {
    _lb_name=${PF_EMMC_NAME:-}
    if [ -z "$_lb_name" ]; then
        return 0
    fi
    _lb_sf=$(pf_sys)/block/${_lb_name}boot0/size
    if [ ! -e "$_lb_sf" ]; then
        return 0
    fi
    if [ -L "$_lb_sf" ] || [ ! -f "$_lb_sf" ]; then
        return 1
    fi
    _lb_secs=$(tr -d ' \t\r\n' < "$_lb_sf") || return 1
    case $_lb_secs in
        ''|*[!0-9]*) return 1 ;;
    esac
    awk -v s="$_lb_secs" 'BEGIN { printf "%.0f\n", (s + 0) * 512; exit 0 }'
}

# Test mode may point PF_DEBUGFS_ROOT at a fixture tree. Production always
# reads /sys/kernel/debug. PF_EXT_CSD is not a production input.
pf_emmc_debugfs_root() {
    if pf_is_test && [ -n "${PF_DEBUGFS_ROOT:-}" ]; then
        printf '%s\n' "$PF_DEBUGFS_ROOT"
        return 0
    fi
    printf '%s\n' /sys/kernel/debug
}

# Copy the live ext_csd text to $PF_WORK/ext_csd.live. Test mode uses
# PF_EXT_CSD when it is set. Otherwise resolve the card directory the same
# way image/initramfs/init does, with no fixed mmc host index.
pf_emmc_capture_ext_csd() {
    mkdir -p "${PF_WORK:?}" || return 1
    rm -f "$PF_WORK/ext_csd.live"
    if pf_is_test && [ -n "${PF_EXT_CSD:-}" ]; then
        if [ -L "$PF_EXT_CSD" ] || [ ! -f "$PF_EXT_CSD" ]; then
            return 1
        fi
        cat "$PF_EXT_CSD" > "$PF_WORK/ext_csd.live" || return 1
        [ -s "$PF_WORK/ext_csd.live" ] || return 1
        return 0
    fi
    _en=${PF_EMMC_NAME:-}
    [ -n "$_en" ] || return 1
    _edev=$(pf_sys)/block/$_en/device
    [ -e "$_edev" ] || return 1
    _ecard=$(basename "$(readlink -f "$_edev" 2>/dev/null || true)")
    case $_ecard in
        ''|*[!A-Za-z0-9:_-]*) return 1 ;;
    esac
    _eroot=$(pf_emmc_debugfs_root)
    # mutation-anchor: emmc-extcsd-live
    _epath=$(ls -d "$_eroot"/mmc*/"$_ecard" 2>/dev/null | head -1 || true)
    # mutation-anchor: emmc-extcsd-live-end
    [ -n "$_epath" ] || return 1
    if [ -L "$_epath/ext_csd" ] || [ ! -e "$_epath/ext_csd" ]; then
        return 1
    fi
    cat "$_epath/ext_csd" > "$PF_WORK/ext_csd.live" || return 1
    [ -s "$PF_WORK/ext_csd.live" ] || return 1
    return 0
}

pf_emmc_boot0_gz_ok() {
    _gz=${PF_P3:?}/boot0.bin.gz
    _man=${PF_P3:?}/MANIFEST.txt
    [ -f "$_gz" ] || return 1
    [ -L "$_gz" ] && return 1
    [ -f "$_man" ] || return 1
    mkdir -p "${PF_WORK:?}" || return 1
    _line=$(awk '$3=="boot0.bin.gz" { print $1, $2; exit }' "$_man")
    _want_sha=$(printf '%s\n' "$_line" | awk '{ print $1 }')
    _want_sz=$(printf '%s\n' "$_line" | awk '{ print $2 }')
    _got_sz=$(wc -c < "$_gz" | tr -d ' ')
    _got_sha=$(sha256sum "$_gz" | awk '{ print $1 }')
    [ "$_got_sha" = "$_want_sha" ] || return 1
    [ "$_got_sz" = "$_want_sz" ] || return 1
    _has_sha=
    _has_n=
    if grep -q '^boot0_raw_sha256=' "$_man"; then
        _has_sha=1
    fi
    if grep -q '^boot0_raw_bytes=' "$_man"; then
        _has_n=1
    fi
    _raw_sha=$(awk -F= '$1=="boot0_raw_sha256" { print $2; exit }' "$_man")
    _raw_n=$(awk -F= '$1=="boot0_raw_bytes" { print $2; exit }' "$_man")
    # mutation-anchor: emmc-boot0-raw-absent
    if [ -z "$_has_sha" ] && [ -z "$_has_n" ]; then
        gzip -t "$_gz" || return 1
        if ! gzip -dc "$_gz" > "$PF_WORK/boot0.raw"; then
            rm -f "$PF_WORK/boot0.raw"
            return 1
        fi
        _dec_n=$(wc -c < "$PF_WORK/boot0.raw" | tr -d ' ') || _dec_n=
        rm -f "$PF_WORK/boot0.raw"
        _live=$(pf_emmc_boot0_live_bytes) || return 1
        awk -v n="${_dec_n:-}" -v live="$_live" 'BEGIN {
            n += 0
            if (n <= 0) exit 1
            if ((n % 512) != 0) exit 1
            if (live != "" && (live + 0) != n) exit 1
            exit 0
        }' || return 1
        return 0
    fi
    if [ -z "$_has_sha" ] || [ -z "$_has_n" ]; then
        return 1
    fi
    # mutation-anchor: emmc-boot0-raw-absent-end
    if ! gzip -dc "$_gz" > "$PF_WORK/boot0.raw"; then
        rm -f "$PF_WORK/boot0.raw"
        return 1
    fi
    _dec_n=$(wc -c < "$PF_WORK/boot0.raw" | tr -d ' ')
    _dec_sha=$(sha256sum "$PF_WORK/boot0.raw" | awk '{ print $1 }')
    rm -f "$PF_WORK/boot0.raw"
    [ "$_dec_sha" = "$_raw_sha" ] || return 1
    [ "$_dec_n" = "$_raw_n" ] || return 1
    return 0
}

# cid is hex. serial is the kernel sysfs form: optional 0x prefix, then hex.
# Empty, a bare prefix, and any other character fail. The length cap is the
# whole token. Stored and compared serials are lower case.
pf_emmc_device_id() {
    [ -n "${PF_EMMC_NAME:-}" ] || return 1
    _id_base=$(pf_sys)/block/$PF_EMMC_NAME/device
    _id_cid=$_id_base/cid
    _id_ser=$_id_base/serial
    if [ ! -f "$_id_cid" ] || [ -L "$_id_cid" ] \
        || [ ! -f "$_id_ser" ] || [ -L "$_id_ser" ]; then
        return 1
    fi
    _id_c=$(tr -d '\n\r' < "$_id_cid") || return 1
    _id_s=$(tr -d '\n\r' < "$_id_ser") || return 1
    case "$_id_c" in
        ''|*[!0-9A-Fa-f]*) return 1 ;;
    esac
    # mutation-anchor: emmc-serial-hex
    _id_body=$_id_s
    case "$_id_s" in
        0[xX]*) _id_body=${_id_s#0[xX]} ;;
    esac
    case "$_id_body" in
        ''|*[!0-9A-Fa-f]*) return 1 ;;
    esac
    # mutation-anchor: emmc-serial-hex-end
    if [ "${#_id_c}" -gt 64 ] || [ "${#_id_s}" -gt 20 ]; then
        return 1
    fi
    PF_EMMC_DEV_CID=$_id_c
    PF_EMMC_DEV_SERIAL=$(printf '%s' "$_id_s" | tr 'ABCDEFX' 'abcdefx') || return 1
    return 0
}

# Touched path only. The ext_csd hash is the backup's expected hash.
# cid and serial are the live device, not the backup.
pf_emmc_identity_marker_ok() {
    _im_want=$1
    _im_path=$(pf_marker_dir)/install.identity
    if [ ! -f "$_im_path" ] || [ -L "$_im_path" ]; then
        return 1
    fi
    _im_ext=$(awk -F= '$1=="ext_csd_sha256" { print $2; exit }' "$_im_path") || return 1
    [ -n "$_im_ext" ] && [ "$_im_ext" = "$_im_want" ] || return 1
    _im_cid=$(awk -F= '$1=="cid" { print $2; exit }' "$_im_path") || return 1
    _im_ser=$(awk -F= '$1=="serial" { print $2; exit }' "$_im_path") || return 1
    _im_ser=$(printf '%s' "$_im_ser" | tr 'ABCDEFX' 'abcdefx') || return 1
    if ! pf_emmc_device_id; then
        return 1
    fi
    # mutation-anchor: emmc-identity-cid
    [ "$_im_cid" = "$PF_EMMC_DEV_CID" ] || return 1
    [ "$_im_ser" = "$PF_EMMC_DEV_SERIAL" ] || return 1
    # mutation-anchor: emmc-identity-cid-end
    return 0
}

# Write p1/firstboot/install.identity only after a live compare in this boot.
# Temp, verify, rename, verify. A bad write is a marker failure.
pf_emmc_identity_commit() {
    if [ "${PF_EMMC_LIVE_OK:-}" != 1 ]; then
        return 0
    fi
    _ic_ext=${PF_EMMC_LIVE_EXT:-}
    case "$_ic_ext" in
        ''|*[!0-9a-f]*) pf_emmc_fail E-20.07 "identity" ;;
    esac
    if [ "${#_ic_ext}" -ne 64 ]; then
        pf_emmc_fail E-20.07 "identity"
    fi
    if ! pf_emmc_device_id; then
        pf_emmc_fail E-20.07 "identity"
    fi
    _ic_dir=$(pf_marker_dir)
    mkdir -p "$_ic_dir" || pf_emmc_fail E-07.01 "marker"
    _ic_dest=$_ic_dir/install.identity
    _ic_tmp=$_ic_dest.tmp
    _ic_exp=${PF_WORK:?}/install.identity.expect
    if [ -L "$_ic_dest" ] || [ -L "$_ic_tmp" ] || [ -L "$_ic_exp" ]; then
        pf_emmc_fail E-07.01 "marker"
    fi
    if ! printf 'ext_csd_sha256=%s\ncid=%s\nserial=%s\n' \
        "$_ic_ext" "$PF_EMMC_DEV_CID" "$PF_EMMC_DEV_SERIAL" > "$_ic_exp"; then
        rm -f "$_ic_exp"
        pf_emmc_fail E-07.01 "marker"
    fi
    if ! cp "$_ic_exp" "$_ic_tmp"; then
        rm -f "$_ic_exp" "$_ic_tmp"
        pf_emmc_fail E-07.01 "marker"
    fi
    if ! cmp -s "$_ic_tmp" "$_ic_exp"; then
        rm -f "$_ic_exp" "$_ic_tmp"
        pf_emmc_fail E-07.01 "marker"
    fi
    if ! mv -f "$_ic_tmp" "$_ic_dest"; then
        rm -f "$_ic_exp" "$_ic_tmp"
        pf_emmc_fail E-07.01 "marker"
    fi
    if ! cmp -s "$_ic_dest" "$_ic_exp"; then
        rm -f "$_ic_exp"
        pf_emmc_fail E-07.01 "marker"
    fi
    rm -f "$_ic_exp"
}

# Bytes a running card may change. Everything else, including reserved and
# vendor bytes, is part of the identity compare.
# 15 CMDQ_MODE_EN, 26 FFU_STATUS, 31 BARRIER_CTRL, 33 CACHE_CTRL,
# 34 POWER_OFF_NOTIFICATION, 35 PACKED_FAILURE_INDEX,
# 36 PACKED_COMMAND_STATUS, 54-55 EXCEPTION_EVENTS_STATUS,
# 56-57 EXCEPTION_EVENTS_CTRL, 58 DYNCAP_NEEDED, 59 CLASS_6_CTRL,
# 110 and 111 are vendor-specific (JESD84-B51 VENDOR_SPECIFIC_FIELD 64-127)
# bytes observed to change after install on this chip.
# 161 HPI_MGMT, 174 BOOT_WP_STATUS, 175 ERASE_GROUP_DEF,
# 179 PARTITION_CONFIG, 183 BUS_WIDTH, 185 HS_TIMING, 187 POWER_CLASS,
# 191 CMD_SET, 242-245 CORRECTLY_PRG_SECTORS_NUM, 246 BKOPS_STATUS,
# 267 PRE_EOL_INFO, 268-269 DEVICE_LIFE_TIME_EST, 270-301 health report,
# 505 EXT_SECURITY_ERR.
pf_emmc_ext_csd_diff() {
    _xd_bak=$1
    _xd_live=$2
    if [ -L "$_xd_bak" ] || [ ! -f "$_xd_bak" ] \
        || [ -L "$_xd_live" ] || [ ! -f "$_xd_live" ]; then
        pf_log "identity mismatch check=ext_csd reason=unparseable"
        return 1
    fi
    _xd_rc=0
    # "-f -" consumes stdin. BusyBox awk then reads that closed descriptor
    # unless BEGIN exits and an input file is given. END still sets the status.
    _xd_out=$(awk -v bak="$_xd_bak" -v live="$_xd_live" -f - /dev/null <<'EOF'
function add_named(start, len, name,    b) {
    if (name in nstart) {
        prog = 1
        exit
    }
    nstart[name] = start
    nlen[name] = len
    if (norder == "")
        norder = name
    else
        norder = norder " " name
    for (b = start; b < start + len; b++) {
        if (b < 0 || b > 511 || (b in allow) || (b in covered)) {
            prog = 1
            exit
        }
        covered[b] = 1
    }
}

function slurp(path, which,    line, n, rc, s, i, c, hex) {
    n = 0
    s = ""
    while (1) {
        rc = (getline line < path)
        if (rc < 0) {
            close(path)
            return "unparseable"
        }
        if (rc == 0)
            break
        n++
        if (n > 1) {
            close(path)
            return "unparseable"
        }
        s = line
    }
    close(path)
    if (n == 0)
        return "short"
    if (length(s) > 0 && substr(s, length(s), 1) == "\r")
        s = substr(s, 1, length(s) - 1)
    if (length(s) < 1024)
        return "short"
    if (length(s) > 1024)
        return "long"
    s = tolower(s)
    hex = "0123456789abcdef"
    for (i = 1; i <= 1024; i++) {
        c = substr(s, i, 1)
        if (index(hex, c) == 0)
            return "unparseable"
    }
    if (which == "b")
        bak_s = s
    else
        live_s = s
    return ""
}

function diff_offs(start, len,    b, out, hb, hl) {
    out = ""
    for (b = 0; b < len; b++) {
        hb = substr(bak_s, (start + b) * 2 + 1, 2)
        hl = substr(live_s, (start + b) * 2 + 1, 2)
        if (hb != hl) {
            if (out == "")
                out = sprintf("%d", start + b)
            else
                out = out sprintf(",%d", start + b)
        }
    }
    return out
}

BEGIN {
    bad = 0
    prog = 0
    norder = ""
    na = split("15 31 33 34 56 57 59 110 111 161 175 179 183 185 187 191 26 35 36 54 55 58 174 242 243 244 245 246 267 268 269 505", alist, " ")
    for (i = 1; i <= na; i++)
        allow[alist[i] + 0] = 1
    for (i = 270; i <= 301; i++)
        allow[i] = 1
    add_named(192, 1, "EXT_CSD_REV")
    add_named(194, 1, "CSD_STRUCTURE")
    add_named(196, 1, "CARD_TYPE")
    add_named(197, 1, "DRIVER_STRENGTH")
    add_named(226, 1, "BOOT_SIZE_MULT")
    add_named(168, 1, "RPMB_SIZE_MULT")
    add_named(254, 8, "FIRMWARE_VERSION")
    add_named(262, 2, "DEVICE_VERSION")
    add_named(249, 4, "CACHE_SIZE")
    add_named(224, 1, "HC_ERASE_GRP_SIZE")
    add_named(221, 1, "HC_WP_GRP_SIZE")
    add_named(223, 1, "ERASE_TIMEOUT_MULT")
    add_named(160, 1, "PARTITIONING_SUPPORT")
    add_named(157, 3, "MAX_ENH_SIZE_MULT")
    add_named(136, 4, "ENH_START_ADDR")
    add_named(140, 3, "ENH_SIZE_MULT")
    add_named(143, 12, "GP_SIZE_MULT")
    add_named(155, 1, "PARTITION_SETTING_COMPLETED")
    add_named(156, 1, "PARTITIONS_ATTRIBUTE")
    add_named(169, 1, "FW_CONFIG")
    add_named(162, 1, "RST_N_FUNCTION")
    add_named(163, 1, "BKOPS_EN")
    add_named(167, 1, "WR_REL_SET")
    add_named(166, 1, "WR_REL_PARAM")
    add_named(177, 1, "BOOT_BUS_CONDITIONS")
    add_named(173, 1, "BOOT_WP")
    add_named(171, 1, "USER_WP")
    add_named(134, 1, "SEC_BAD_BLK_MGMNT")
    add_named(63, 1, "NATIVE_SECTOR_SIZE")
    add_named(61, 1, "DATA_SECTOR_SIZE")
    add_named(62, 1, "USE_NATIVE_SECTOR")
    add_named(181, 1, "ERASED_MEM_CONT")
    add_named(184, 1, "STROBE_SUPPORT")
    add_named(217, 1, "S_A_TIMEOUT")
    add_named(222, 1, "REL_WR_SEC_C")
    add_named(232, 1, "TRIM_MULT")
    add_named(229, 1, "SEC_TRIM_MULT")
    add_named(230, 1, "SEC_ERASE_MULT")
    add_named(231, 1, "SEC_FEATURE_SUPPORT")
    add_named(225, 1, "ACC_SIZE")
    add_named(228, 1, "BOOT_INFO")
    add_named(307, 1, "CMDQ_DEPTH")
    add_named(308, 1, "CMDQ_SUPPORT")
    add_named(493, 1, "SUPPORTED_MODES")
    add_named(502, 1, "BKOPS_SUPPORT")
    add_named(503, 1, "HPI_FEATURES")
    add_named(504, 1, "S_CMD_SET")
    add_named(212, 4, "SEC_COUNT")
    if (prog)
        exit
    rb = slurp(bak, "b")
    rl = slurp(live, "l")
    if (rb != "") {
        print "identity mismatch check=ext_csd reason=" rb
        bad = 1
    }
    if (rl != "") {
        print "identity mismatch check=ext_csd reason=" rl
        bad = 1
    }
    if (bad)
        exit
    nn = split(norder, names, " ")
    for (i = 1; i <= nn; i++) {
        name = names[i]
        start = nstart[name]
        len = nlen[name]
        hb = substr(bak_s, start * 2 + 1, len * 2)
        hl = substr(live_s, start * 2 + 1, len * 2)
        offs = diff_offs(start, len)
        if (name == "SEC_COUNT") {
            if (hb == "00000000" || hl == "00000000") {
                if (offs == "")
                    offs = "212,213,214,215"
                print "identity mismatch check=capacity reason=zero offsets=" offs
                bad = 1
            } else if (offs != "") {
                print "identity mismatch check=capacity offsets=" offs
                bad = 1
            }
        } else if (offs != "") {
            print "identity mismatch check=ext_csd field=" name " offsets=" offs
            bad = 1
        }
    }
    for (i = 0; i < 512; i++) {
        if ((i in allow) || (i in covered))
            continue
        hb = substr(bak_s, i * 2 + 1, 2)
        hl = substr(live_s, i * 2 + 1, 2)
        if (hb != hl) {
            print "identity mismatch check=ext_csd field=EXT_CSD[" i "] offsets=" i
            bad = 1
        }
    }
    exit
}

END {
    if (prog)
        exit 2
    if (bad)
        exit 1
    exit 0
}
EOF
) || _xd_rc=$?
    if [ -n "$_xd_out" ]; then
        printf '%s\n' "$_xd_out" | while IFS= read -r _xd_line; do
            [ -n "$_xd_line" ] || continue
            pf_log "$_xd_line"
        done
    fi
    if [ "$_xd_rc" -ne 0 ]; then
        if [ -z "$_xd_out" ]; then
            pf_log "identity mismatch check=ext_csd reason=unparseable"
        fi
        return 1
    fi
    return 0
}

# Hash mismatch before any user-area step. The marker must be tied to this
# backup, and the stable bytes must still be that card. Do not record the
# live hash: a later resume compares the marker to the backup hash.
pf_emmc_reinstall_identity_ok() {
    _ri_want=$1
    _ri_bad=0
    _ri_cid_ok=0
    _ri_ser_ok=0
    _ri_dev_ok=0
    _ri_path=$(pf_marker_dir)/install.identity
    if [ ! -f "$_ri_path" ] || [ -L "$_ri_path" ]; then
        pf_log "identity mismatch check=identity-file reason=missing"
        _ri_bad=1
    else
        _ri_ext=$(awk -F= '$1=="ext_csd_sha256" { print $2; exit }' "$_ri_path") || _ri_bad=1
        _ri_cid=$(awk -F= '$1=="cid" { print $2; exit }' "$_ri_path") || _ri_bad=1
        _ri_ser=$(awk -F= '$1=="serial" { print $2; exit }' "$_ri_path") || _ri_bad=1
        if [ -z "${_ri_ext:-}" ]; then
            pf_log "identity mismatch check=identity-file reason=missing"
            _ri_bad=1
        else
            case "$_ri_ext" in
                *[!0-9A-Fa-f]*)
                    pf_log "identity mismatch check=identity-file reason=unparseable"
                    _ri_bad=1
                    ;;
                *)
                    if [ "${#_ri_ext}" -ne 64 ]; then
                        pf_log "identity mismatch check=identity-file reason=unparseable"
                        _ri_bad=1
                    elif [ "$_ri_ext" != "$_ri_want" ]; then
                        pf_log "identity mismatch check=identity-file reason=untied"
                        _ri_bad=1
                    fi
                    ;;
            esac
        fi
        if [ -z "${_ri_cid:-}" ]; then
            pf_log "identity mismatch check=cid reason=missing"
            _ri_bad=1
        else
            case "$_ri_cid" in
                *[!0-9A-Fa-f]*)
                    pf_log "identity mismatch check=cid reason=unparseable"
                    _ri_bad=1
                    ;;
                *)
                    if [ "${#_ri_cid}" -gt 64 ]; then
                        pf_log "identity mismatch check=cid reason=unparseable"
                        _ri_bad=1
                    else
                        _ri_cid_ok=1
                    fi
                    ;;
            esac
        fi
        if [ -z "${_ri_ser:-}" ]; then
            pf_log "identity mismatch check=serial reason=missing"
            _ri_bad=1
        else
            _ri_body=$_ri_ser
            case "$_ri_ser" in
                0[xX]*) _ri_body=${_ri_ser#0[xX]} ;;
            esac
            case "$_ri_body" in
                ''|*[!0-9A-Fa-f]*)
                    pf_log "identity mismatch check=serial reason=unparseable"
                    _ri_bad=1
                    ;;
                *)
                    if [ "${#_ri_ser}" -gt 20 ]; then
                        pf_log "identity mismatch check=serial reason=unparseable"
                        _ri_bad=1
                    else
                        _ri_ser_ok=1
                    fi
                    ;;
            esac
        fi
        if pf_emmc_device_id; then
            _ri_dev_ok=1
        else
            pf_log "identity mismatch check=cid reason=unparseable"
            _ri_bad=1
        fi
        if [ "$_ri_cid_ok" -eq 1 ] && [ "$_ri_dev_ok" -eq 1 ]; then
            _ri_cid_l=$(printf '%s' "$_ri_cid" | tr 'A-F' 'a-f') || _ri_bad=1
            _ri_dev_l=$(printf '%s' "$PF_EMMC_DEV_CID" | tr 'A-F' 'a-f') || _ri_bad=1
            if [ "$_ri_cid_l" != "$_ri_dev_l" ]; then
                pf_log "identity mismatch check=cid"
                _ri_bad=1
            fi
        fi
        if [ "$_ri_ser_ok" -eq 1 ] && [ "$_ri_dev_ok" -eq 1 ]; then
            _ri_ser_l=$(printf '%s' "$_ri_ser" | tr 'ABCDEFX' 'abcdefx') || _ri_bad=1
            if [ "$_ri_ser_l" != "$PF_EMMC_DEV_SERIAL" ]; then
                pf_log "identity mismatch check=serial"
                _ri_bad=1
            fi
        fi
    fi
    if ! pf_emmc_ext_csd_diff "${PF_P3:?}/ext_csd.bin" "${PF_WORK:?}/ext_csd.live"; then
        _ri_bad=1
    fi
    [ "$_ri_bad" -eq 0 ]
}

pf_emmc_identity_ok() {
    # A touched resume must not keep a live-ok flag from an earlier call.
    PF_EMMC_LIVE_OK=
    PF_EMMC_LIVE_EXT=
    _p=$(pf_emmc_user_path) || return 1
    _man=${PF_P3:?}/MANIFEST.txt
    [ -f "$_man" ] || return 1
    _disk=$(pf_disk_bytes "$_p" emmc) || return 1
    if grep -q '^emmc_bytes=' "$_man"; then
        _want=$(awk -F= '$1=="emmc_bytes" { print $2; exit }' "$_man")
    else
        _want=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$_man")
    fi
    awk -v a="$_disk" -v b="$_want" 'BEGIN { exit !(a+0 == b+0 && b+0 > 0) }' || return 1
    if grep -q '^emmc_name=' "$_man"; then
        _want_name=$(awk -F= '$1=="emmc_name" { print $2; exit }' "$_man")
        [ -n "${PF_EMMC_NAME:-}" ] || return 1
        _sys=$(pf_sys)/block/$PF_EMMC_NAME/device/name
        if [ ! -f "$_sys" ] || [ -L "$_sys" ]; then
            return 1
        fi
        _name=$(tr -d '\n' < "$_sys") || return 1
        [ -n "$_name" ] && [ "$_name" = "$_want_name" ] || return 1
    fi
    # mutation-anchor: emmc-identity-extcsd
    if grep -q '^ext_csd_sha256=' "$_man"; then
        _want_ext=$(awk -F= '$1=="ext_csd_sha256" { print $2; exit }' "$_man")
    else
        _want_ext=$(awk '$3=="ext_csd.bin" { print $1; exit }' "$_man")
    fi
    [ -n "$_want_ext" ] || return 1
    if [ ! -f "$PF_P3/ext_csd.bin" ] || [ -L "$PF_P3/ext_csd.bin" ]; then
        return 1
    fi
    _file_ext=$(sha256sum "$PF_P3/ext_csd.bin" | awk '{ print $1 }') || return 1
    [ "$_file_ext" = "$_want_ext" ] || return 1
    # Before any user-area step, a byte-for-byte live match is the fresh
    # path. A mismatch is the same card only when the reinstall check
    # passes. After a user-area step, install.identity is the check.
    # mutation-anchor: emmc-extcsd-after-write
    if ! pf_emmc_user_area_touched; then
    # mutation-anchor: emmc-extcsd-after-write-end
        if ! pf_emmc_capture_ext_csd; then
            return 1
        fi
        _live_ext=$(sha256sum "$PF_WORK/ext_csd.live" | awk '{ print $1 }') || return 1
        if [ "$_live_ext" = "$_want_ext" ]; then
            PF_EMMC_LIVE_OK=1
            PF_EMMC_LIVE_EXT=$_live_ext
        elif ! pf_emmc_reinstall_identity_ok "$_want_ext"; then
            return 1
        fi
    else
        # mutation-anchor: emmc-identity-marker
        if ! pf_emmc_identity_marker_ok "$_want_ext"; then
            return 1
        fi
        # mutation-anchor: emmc-identity-marker-end
    fi
    # mutation-anchor: emmc-identity-extcsd-end
    return 0
}

# mutation-anchor: emmc-preflight-call
pf_emmc_run_preflight() {
    if ! pf_preflight_cheap; then
        pf_emmc_fail E-20.02 "preflight-cheap"
    fi
    # mutation-anchor: emmc-verify-cap-time
    _t0=$(date +%s) || pf_emmc_fail E-20.01 "clock"
    if ! pf_install_full_verify; then
        pf_emmc_fail E-20.03 "full-verify"
    fi
    _t1=$(date +%s) || pf_emmc_fail E-20.01 "clock"
    PF_EMMC_VERIFY_ELAPSED=$((_t1 - _t0))
    export PF_EMMC_VERIFY_ELAPSED
    # mutation-anchor: emmc-verify-cap-time-end
}
# mutation-anchor: emmc-preflight-call-end

# mutation-anchor: emmc-layout-call
pf_emmc_run_layout() {
    if ! pf_emmc_layout_ok; then
        pf_emmc_fail E-20.08 "layout"
    fi
}
# mutation-anchor: emmc-layout-call-end

# Seconds allowed for pf_install_full_verify only. An explicit
# PF_EMMC_VERIFY_CAP_S, including 0, wins. Unset uses the documented
# raw rate with a 1.5x margin and a 600 s floor.
# mutation-anchor: emmc-verify-cap
pf_emmc_verify_cap_s() {
    if [ "${PF_EMMC_VERIFY_CAP_S+set}" = set ]; then
        _cap=$PF_EMMC_VERIFY_CAP_S
        if [ -z "$_cap" ]; then
            _cap=600
        fi
        case "$_cap" in
            *[!0-9]*) return 1 ;;
        esac
        printf '%s\n' "$_cap"
        return 0
    fi
    _raw=0
    if [ -n "${PF_P3:-}" ] && [ -f "$PF_P3/MANIFEST.txt" ]; then
        _raw=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$PF_P3/MANIFEST.txt")
    fi
    awk -v raw="${_raw:-0}" 'BEGIN {
        bps = 22500000
        floor = 600
        cap = floor
        if ((raw + 0) > 0) {
            need = int((raw / bps) * 1.5 + 0.999)
            if (need > cap) cap = need
        }
        printf "%d\n", cap
        exit 0
    }'
}
# mutation-anchor: emmc-verify-cap-end

pf_emmc_preflight_write() {
    pf_emmc_run_preflight
    # mutation-anchor: emmc-verify-cap-check
    _cap=$(pf_emmc_verify_cap_s) || pf_emmc_fail E-20.04 "verify cap"
    case "$_cap" in
        ''|*[!0-9]*) pf_emmc_fail E-20.04 "verify cap" ;;
    esac
    if [ "${PF_EMMC_VERIFY_ELAPSED:-0}" -ge "$_cap" ]; then
        pf_emmc_fail E-20.04 "verify cap"
    fi
    # mutation-anchor: emmc-verify-cap-check-end
    if ! pf_emmc_mode >/dev/null; then
        pf_emmc_fail E-20.05 "boot0 mode"
    fi
    if ! pf_emmc_boot0_gz_ok; then
        pf_emmc_fail E-20.06 "boot0.gz"
    fi
    if ! pf_emmc_identity_ok; then
        pf_emmc_fail E-20.07 "identity"
    fi
    pf_emmc_run_layout
    # One full verify per boot. Step 3 skips the second pass.
    PF_EMMC_PREFLIGHT_AGAIN=0
    export PF_EMMC_PREFLIGHT_AGAIN
    pf_log "emmc preflight ok"
}

pf_emmc_need_release() {
    for _rel in zImage sun8i-a33-pf1007-emmc.dtb uInitrd boot.scr boot-emmc.scr VERSION u-boot-emmc.bin boot0.sha256; do
        [ -f "$PF_P1/$_rel" ] || return 1
    done
    [ -d "$PF_P1/firmware" ] || return 1
    return 0
}

# Installer helpers. Bodies are subshells so assignments do not leak.

pf_emmc_crc32_hex() (
    _crf=$1
    _crl=
    if command -v crc32 >/dev/null 2>&1; then
        _crl=$(crc32 "$_crf") || return 1
    else
        _crl=$(busybox crc32 "$_crf") || return 1
    fi
    set -- $_crl
    _crh=${1:-}
    case $_crh in
        ''|*[!0-9A-Fa-f]*) return 1 ;;
    esac
    while [ "${#_crh}" -lt 8 ]; do
        _crh=0$_crh
    done
    printf '%s\n' "$_crh" | tr 'A-F' 'a-f'
)

pf_emmc_le32() (
    _leh=$1
    while [ "${#_leh}" -lt 8 ]; do
        _leh=0$_leh
    done
    _lea=$(printf '%s' "$_leh" | cut -c1-2)
    _leb=$(printf '%s' "$_leh" | cut -c3-4)
    _lec=$(printf '%s' "$_leh" | cut -c5-6)
    _led=$(printf '%s' "$_leh" | cut -c7-8)
    # shellcheck disable=SC2059
    printf "\\$(printf '%03o' $((0x$_led)))\\$(printf '%03o' $((0x$_lec)))\\$(printf '%03o' $((0x$_leb)))\\$(printf '%03o' $((0x$_lea)))"
)

pf_emmc_xxd_r() (
    if xxd -r -p </dev/null >/dev/null 2>&1; then
        xxd -r -p
    else
        busybox xxd -r -p
    fi
)

# Print an integer from a base-0 literal, or fail. Whitespace is stripped.
# Leading zeros are accepted only when every digit is 0.
pf_emmc_int0() (
    _is=$1
    _in=$(awk -v s="$_is" '
        function fail() { exit 1 }
        function hexv(ch,    d) {
            d = index("0123456789abcdef", tolower(ch)) - 1
            if (d < 0) fail()
            return d
        }
        BEGIN {
            gsub(/^[ \t\r\n\f\v]+/, "", s)
            gsub(/[ \t\r\n\f\v]+$/, "", s)
            if (s == "") fail()
            sign = 1
            if (substr(s, 1, 1) == "+") s = substr(s, 2)
            else if (substr(s, 1, 1) == "-") { sign = -1; s = substr(s, 2) }
            if (s == "") fail()
            n = 0
            if (s ~ /^0[xX][0-9A-Fa-f]+$/) {
                hex = substr(s, 3)
                for (i = 1; i <= length(hex); i++) n = n * 16 + hexv(substr(hex, i, 1))
            } else if (s ~ /^0[oO][0-7]+$/) {
                oct = substr(s, 3)
                for (i = 1; i <= length(oct); i++) n = n * 8 + hexv(substr(oct, i, 1))
            } else if (s ~ /^0[bB][01]+$/) {
                bin = substr(s, 3)
                for (i = 1; i <= length(bin); i++) n = n * 2 + hexv(substr(bin, i, 1))
            } else if (s ~ /^0+$/) {
                n = 0
            } else if (s ~ /^[1-9][0-9]*$/) {
                n = s + 0
            } else fail()
            if (sign < 0) n = -n
            printf "%d\n", n
            exit 0
        }
    ') || return 1
    [ -n "$_in" ] || return 1
    printf '%s\n' "$_in"
)

pf_emmc_build_env() (
    _out=$1
    _d=$(mktemp -d) || return 1
    _alt='if test ${boot_slot} = b; then setenv boot_slot a; else setenv boot_slot b; fi; setenv upgrade_available 0; setenv bootcount 0; setenv rollback 1; setenv altbootcmd; saveenv'
    # shellcheck disable=SC2059
    printf 'boot_slot=a\0bootcount=0\0bootlimit=3\0upgrade_available=0\0altbootcmd=%s\0' "$_alt" > "$_d/raw"
    dd if=/dev/zero of="$_d/body" bs=32763 count=1 status=none
    _rlen=$(wc -c < "$_d/raw" | tr -d ' ')
    if [ "$_rlen" -gt 32763 ]; then
        rm -rf "$_d"
        return 1
    fi
    dd if="$_d/raw" of="$_d/body" conv=notrunc status=none
    _crc=$(pf_emmc_crc32_hex "$_d/body") || { rm -rf "$_d"; return 1; }
    pf_emmc_le32 "$_crc" > "$_d/crc"
    printf '\001' > "$_d/flag"
    cat "$_d/crc" "$_d/flag" "$_d/body" > "$_out"
    rm -rf "$_d"
)

# KEYHEX<TAB>VALHEX. High bytes become U+FFFD (ef bf bd), matching
# decode("ascii","replace").encode(). Last duplicate is not collapsed here.
pf_emmc_env_pairs() (
    _body=$1
    od -An -tx1 -v -w1 "$_body" | awk '
        function emit() {
            if (rec == "") return
            p = index(rec, "3d")
            if (p == 0 || (p % 2) == 0) return
            k = substr(rec, 1, p - 1)
            v = substr(rec, p + 2)
            if (k == "") return
            print k "\t" v
        }
        {
            b = tolower($1)
            if (length(b) == 1) b = "0" b
            if (b == "00") { emit(); rec = ""; next }
            if (b ~ /^[8-9a-f][0-9a-f]$/) rec = rec "efbfbd"
            else rec = rec b
        }
        END { emit() }
    '
)

# mode op path size. render writes the blob to stdout and does not create
# the env file. store is the only writer. check is 0 when the flag is
# absent or 0. A bad CRC is refused and is not rewritten.
pf_emmc_boot0_env_py() (
    _mode=$1
    _op=$2
    _path=$3
    _size_s=$4
    _size=$(pf_emmc_int0 "$_size_s") || return 1
    if [ "$_size" -lt 16 ] || [ "$_size" -gt 1048576 ]; then
        return 1
    fi
    _blen=$((_size - 4))
    _d=$(mktemp -d) || return 1
    : > "$_d/pairs"
    _have=0
    if [ -n "$_path" ] && [ "$_path" != "-" ] && [ -f "$_path" ] && [ ! -L "$_path" ]; then
        _sz=$(wc -c < "$_path" | tr -d ' ')
        if [ "$_sz" -eq "$_size" ]; then
            dd if="$_path" of="$_d/body" bs=1 skip=4 status=none || { rm -rf "$_d"; return 1; }
            _want=$(od -An -tx1 -N4 "$_path" | tr -d ' \n' | tr 'A-F' 'a-f')
            _got=$(pf_emmc_crc32_hex "$_d/body") || { rm -rf "$_d"; return 1; }
            _w1=$(printf '%s' "$_want" | cut -c1-2)
            _w2=$(printf '%s' "$_want" | cut -c3-4)
            _w3=$(printf '%s' "$_want" | cut -c5-6)
            _w4=$(printf '%s' "$_want" | cut -c7-8)
            _want_be=${_w4}${_w3}${_w2}${_w1}
            if [ "$_want_be" != "$_got" ]; then
                rm -rf "$_d"
                return 1
            fi
            pf_emmc_env_pairs "$_d/body" > "$_d/pairs"
            _have=1
        fi
    fi
    if [ "$_op" = check ]; then
        if [ "$_have" -ne 1 ]; then
            rm -rf "$_d"
            return 1
        fi
        _val=$(awk -F '\t' '$1=="70665f656d6d635f626f6f7430" { v=$2 } END { print v }' "$_d/pairs")
        rm -rf "$_d"
        if [ -z "$_val" ] || [ "$_val" = 30 ]; then
            return 0
        fi
        return 1
    fi
    if [ -n "$_path" ] && [ "$_path" != "-" ]; then
        if [ -L "$_path" ] || { [ -e "$_path" ] && [ ! -f "$_path" ]; }; then
            rm -rf "$_d"
            return 1
        fi
    fi
    if [ "$_op" = set ]; then
        awk -F '\t' '$1!="70665f656d6d635f626f6f7430"' "$_d/pairs" > "$_d/pairs2"
        printf '%s\t%s\n' '70665f656d6d635f626f6f7430' '31' >> "$_d/pairs2"
        mv "$_d/pairs2" "$_d/pairs"
    elif [ "$_op" = clear ]; then
        awk -F '\t' '$1!="70665f656d6d635f626f6f7430"' "$_d/pairs" > "$_d/pairs2"
        mv "$_d/pairs2" "$_d/pairs"
    else
        rm -rf "$_d"
        return 1
    fi
    awk -F '\t' '{ v[$1]=$2 } END { for (k in v) print k "\t" v[k] }' "$_d/pairs" \
        | LC_ALL=C sort -k1,1 > "$_d/sorted"
    : > "$_d/raw"
    while IFS="$(printf '\t')" read -r _k _v; do
        [ -n "$_k" ] || continue
        printf '%s' "$_k" | pf_emmc_xxd_r >> "$_d/raw"
        printf '=' >> "$_d/raw"
        if [ -n "$_v" ]; then
            printf '%s' "$_v" | pf_emmc_xxd_r >> "$_d/raw"
        fi
        printf '\0' >> "$_d/raw"
    done < "$_d/sorted"
    if [ ! -s "$_d/sorted" ]; then
        printf '\0' > "$_d/raw"
    fi
    _rlen=$(wc -c < "$_d/raw" | tr -d ' ')
    if [ "$_rlen" -gt "$_blen" ]; then
        rm -rf "$_d"
        return 1
    fi
    dd if=/dev/zero of="$_d/body" bs="$_blen" count=1 status=none
    dd if="$_d/raw" of="$_d/body" conv=notrunc status=none
    _crc=$(pf_emmc_crc32_hex "$_d/body") || { rm -rf "$_d"; return 1; }
    pf_emmc_le32 "$_crc" > "$_d/crc"
    if [ "$_mode" = render ]; then
        cat "$_d/crc" "$_d/body"
        rm -rf "$_d"
        return 0
    fi
    if [ "$_mode" != store ]; then
        rm -rf "$_d"
        return 1
    fi
    if [ -z "$_path" ] || [ "$_path" = "-" ] || [ -L "$_path" ]; then
        rm -rf "$_d"
        return 1
    fi
    _dir=$(dirname "$_path")
    mkdir -p "$_dir" || { rm -rf "$_d"; return 1; }
    _tmp=${_path}.tmp
    if [ -L "$_tmp" ]; then
        rm -rf "$_d"
        return 1
    fi
    if ! dd if="$_d/body" of="$_d/blob" conv=notrunc status=none; then
        rm -rf "$_d"
        return 1
    fi
    cat "$_d/crc" "$_d/body" > "$_d/blob"
    if [ -L "$_tmp" ]; then
        rm -rf "$_d"
        return 1
    fi
    if ! dd if="$_d/blob" of="$_tmp" conv=fsync status=none; then
        rm -rf "$_d"
        return 1
    fi
    if [ -L "$_tmp" ]; then
        rm -rf "$_d"
        return 1
    fi
    chmod 644 "$_tmp" || { rm -rf "$_d"; return 1; }
    if ! mv -f "$_tmp" "$_path"; then
        if [ ! -L "$_tmp" ]; then
            rm -f "$_tmp"
        fi
        rm -rf "$_d"
        return 1
    fi
    rm -rf "$_d"
    return 0
)

# Structural record parse. Prints labeled lines. Does not apply the
# crc, measured_by, or key-order checks; those stay in the caller so a
# mutation can delete them.
pf_emmc_sd_env_parse() (
    _rec=$1
    _cfg=$2
    # Follow a symlink. The caller rejects a symlink record or config
    # before this parse, and that check is what the symlink mutation deletes.
    if [ ! -f "$_rec" ] || [ ! -f "$_cfg" ]; then
        return 1
    fi
    if od -An -tx1 -v -w1 "$_rec" | awk '
        {
            b = tolower($1)
            if (length(b) == 1) b = "0" b
            if (b == "00") exit 0
        }
        END { exit 1 }
    '; then
        return 1
    fi
    awk -v cfg="$_cfg" -v rec="$_rec" '
        function fail() { exit 1 }
        function strip(s) {
            gsub(/^[ \t\r\f\v]+/, "", s)
            gsub(/[ \t\r\f\v]+$/, "", s)
            return s
        }
        function hexv(ch,    d) {
            d = index("0123456789abcdef", tolower(ch)) - 1
            if (d < 0) fail()
            return d
        }
        function int0(s,    sign, n, i, hex, oct, bin) {
            if (s == "") fail()
            sign = 1
            if (substr(s, 1, 1) == "+") s = substr(s, 2)
            else if (substr(s, 1, 1) == "-") { sign = -1; s = substr(s, 2) }
            if (s == "") fail()
            n = 0
            if (s ~ /^0[xX][0-9A-Fa-f]+$/) {
                hex = substr(s, 3)
                for (i = 1; i <= length(hex); i++) n = n * 16 + hexv(substr(hex, i, 1))
            } else if (s ~ /^0[oO][0-7]+$/) {
                oct = substr(s, 3)
                for (i = 1; i <= length(oct); i++) n = n * 8 + hexv(substr(oct, i, 1))
            } else if (s ~ /^0[bB][01]+$/) {
                bin = substr(s, 3)
                for (i = 1; i <= length(bin); i++) n = n * 2 + hexv(substr(bin, i, 1))
            } else if (s ~ /^0+$/) {
                n = 0
            } else if (s ~ /^[1-9][0-9]*$/) {
                n = s + 0
            } else fail()
            if (sign < 0) n = -n
            return n
        }
        BEGIN {
            got = 0
            while ((getline raw < cfg) > 0) {
                hash = index(raw, "#")
                if (hash) raw = substr(raw, 1, hash - 1)
                line = strip(raw)
                if (line == "") continue
                n = split(line, parts, /[ \t\r\f\v]+/)
                if (n < 3) fail()
                name = parts[1]
                size = int0(parts[3])
                got = 1
                break
            }
            close(cfg)
            if (!got) fail()
            cfg_name = name
            cfg_size = sprintf("%d", size + 0)
            n = 0
            while ((getline raw < rec) > 0) {
                n++
                lines[n] = raw
            }
            close(rec)
            if (n == 0) fail()
            nk = 0
            for (i = 1; i <= n; i++) {
                line = lines[i]
                if (line == "") fail()
                if (index(line, " ") || index(line, "\t")) fail()
                eq = index(line, "=")
                if (!eq) fail()
                k = substr(line, 1, eq - 1)
                v = substr(line, eq + 1)
                if (k == "" || v == "") fail()
                if (k in seen) fail()
                seen[k] = v
                nk++
                keys[nk] = k
            }
            k1 = (nk >= 1) ? keys[1] : ""
            k2 = (nk >= 2) ? keys[2] : ""
            k3 = (nk >= 3) ? keys[3] : ""
            k4 = (nk >= 4) ? keys[4] : ""
            printf "name=%s\n", seen["name"]
            printf "size=%s\n", seen["size"]
            printf "crc=%s\n", seen["crc"]
            printf "who=%s\n", seen["measured_by"]
            printf "k1=%s\n", k1
            printf "k2=%s\n", k2
            printf "k3=%s\n", k3
            printf "k4=%s\n", k4
            printf "nk=%d\n", nk
            printf "cfg_name=%s\n", cfg_name
            printf "cfg_size=%s\n", cfg_size
            exit 0
        }
    '
)

pf_emmc_build_mbr() {
    _mbr=$PF_WORK/emmc.mbr
    _secs=$1
    dd if=/dev/zero of="$_mbr" bs=512 count=1 status=none || return 1
    printf '\176\000\361\120' | dd of="$_mbr" bs=1 seek=440 conv=notrunc status=none || return 1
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
        } > "$PF_WORK/emmc.ent" || return 1
        dd if="$PF_WORK/emmc.ent" of="$_mbr" bs=1 seek=$((446 + _slot * 16)) conv=notrunc status=none || return 1
        _slot=$((_slot + 1))
    done
    printf '\125\252' | dd of="$_mbr" bs=1 seek=510 conv=notrunc status=none || return 1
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

# e2fsprogs mke2fs. BusyBox mke2fs is ext2-only and has no -d.
# The packed binary is absolute so /bin/mke2fs (the applet) is not used.
# Host tests keep the PATH mke2fs.
pf_emmc_mkfs() (
    if [ -x /usr/sbin/pf-mke2fs ] && [ ! -L /usr/sbin/pf-mke2fs ]; then
        /usr/sbin/pf-mke2fs "$@"
        return $?
    fi
    mke2fs "$@"
)

# errexit is off for the whole apply. A failed copy must not fall through.
pf_emmc_stage_need() {
    if ! "$@"; then
        pf_emmc_fail E-21.05 "staged image"
    fi
}

pf_emmc_stage_same() {
    _ss_a=$1
    _ss_b=$2
    if [ -L "$_ss_a" ] || [ ! -f "$_ss_a" ] || [ -L "$_ss_b" ] || [ ! -f "$_ss_b" ]; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    _ss_ha=$(sha256sum "$_ss_a" | awk '{ print $1 }') || pf_emmc_fail E-21.05 "staged image"
    _ss_hb=$(sha256sum "$_ss_b" | awk '{ print $1 }') || pf_emmc_fail E-21.05 "staged image"
    if [ -z "$_ss_ha" ] || [ "$_ss_ha" != "$_ss_hb" ]; then
        pf_emmc_fail E-21.05 "staged image"
    fi
}

pf_emmc_stage() {
    if ! pf_emmc_need_release; then
        pf_emmc_fail E-20.10 "release files"
    fi
    pf_emmc_stage_need mkdir -p "$PF_WORK"
    rm -f "$PF_WORK/boot0.pinned.bin" "$PF_WORK/boot0.pinned.sha256"
    if [ -L "$PF_P1/u-boot-emmc.bin" ] || [ ! -f "$PF_P1/u-boot-emmc.bin" ] \
        || [ -L "$PF_P1/boot0.sha256" ] || [ ! -f "$PF_P1/boot0.sha256" ]; then
        pf_emmc_fail E-20.11 "boot0 pin"
    fi
    pf_emmc_stage_need cp "$PF_P1/u-boot-emmc.bin" "$PF_WORK/boot0.pinned.bin"
    pf_emmc_stage_need cp "$PF_P1/boot0.sha256" "$PF_WORK/boot0.pinned.sha256"
    pf_emmc_stage_same "$PF_P1/u-boot-emmc.bin" "$PF_WORK/boot0.pinned.bin"
    pf_emmc_stage_same "$PF_P1/boot0.sha256" "$PF_WORK/boot0.pinned.sha256"
    _ub_len=$(stat -c %s "$PF_WORK/boot0.pinned.bin") || pf_emmc_fail E-21.05 "staged image"
    if [ "$_ub_len" -gt $((0xF0000 - 8192)) ]; then
        pf_emmc_fail E-20.12 "uboot size"
    fi
    if ! pf_emmc_boot0_pin_match "$PF_WORK/boot0.pinned.bin" "$PF_WORK/boot0.pinned.sha256"; then
        pf_emmc_fail E-20.11 "boot0 pin"
    fi
    # mutation-anchor: boot0-external-pin
    if ! pf_emmc_boot0_external_match "$PF_WORK/boot0.pinned.sha256"; then
        pf_emmc_fail E-20.11 "boot0 pin"
    fi
    # mutation-anchor: boot0-external-pin-end
    _tree=$PF_WORK/pfboot-tree
    rm -rf "$_tree"
    pf_emmc_stage_need mkdir -p "$_tree/firmware"
    if ! find "$PF_P1/firmware" -type f | sort > "$PF_WORK/fw.list"; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    if [ ! -s "$PF_WORK/fw.list" ]; then
        pf_emmc_fail E-20.13 "firmware"
    fi
    while IFS= read -r _src; do
        _rel=${_src#"$PF_P1/firmware/"}
        pf_emmc_stage_need mkdir -p "$_tree/firmware/$(dirname "$_rel")"
        pf_emmc_stage_need cp "$_src" "$_tree/firmware/$_rel"
        _h1=$(sha256sum "$_src" | awk '{ print $1 }') || pf_emmc_fail E-20.13 "firmware"
        _h2=$(sha256sum "$_tree/firmware/$_rel" | awk '{ print $1 }') || pf_emmc_fail E-20.13 "firmware"
        if [ "$_h1" != "$_h2" ]; then
            pf_emmc_fail E-20.13 "firmware"
        fi
    done < "$PF_WORK/fw.list"
    _slotn=a
    while [ -n "$_slotn" ]; do
        pf_emmc_stage_need mkdir -p "$_tree/slot-$_slotn"
        pf_emmc_stage_need cp "$PF_P1/zImage" "$PF_P1/sun8i-a33-pf1007-emmc.dtb" "$PF_P1/uInitrd" \
            "$_tree/slot-$_slotn/"
        if ! printf 'ok\n' > "$_tree/slot-$_slotn/COMPLETE"; then
            pf_emmc_fail E-21.05 "staged image"
        fi
        if ! (
            cd "$_tree/slot-$_slotn" \
                && sha256sum zImage sun8i-a33-pf1007-emmc.dtb uInitrd COMPLETE
        ) > "$_tree/slot-$_slotn/SHA256SUMS"; then
            pf_emmc_fail E-21.05 "staged image"
        fi
        if [ ! -s "$_tree/slot-$_slotn/SHA256SUMS" ]; then
            pf_emmc_fail E-21.05 "staged image"
        fi
        if [ "$_slotn" = a ]; then
            _slotn=b
        else
            _slotn=
        fi
    done
    pf_emmc_stage_need cp "$PF_P1/boot-emmc.scr" "$_tree/boot.scr"
    pf_emmc_stage_need cp "$PF_P1/VERSION" "$_tree/VERSION"
    pf_emmc_stage_need cp "$PF_P1/uInitrd" "$_tree/uInitrd.prev"
    pf_emmc_stage_same "$PF_P1/boot-emmc.scr" "$_tree/boot.scr"
    pf_emmc_stage_same "$PF_P1/VERSION" "$_tree/VERSION"
    pf_emmc_stage_same "$PF_P1/uInitrd" "$_tree/uInitrd.prev"
    _p1img=$PF_WORK/pfboot.ext4.img
    rm -f "$_p1img"
    if ! pf_emmc_mkfs -q -t ext4 -b 4096 -L PFBOOT -d "$_tree" "$_p1img" 65536; then
        pf_emmc_fail E-21.02 "mke2fs"
    fi
    _seed=$PF_WORK/pfdata-seed
    rm -rf "$_seed"
    pf_emmc_stage_need mkdir -p "$_seed/config" "$_seed/photos"
    if ! printf 'keep\n' > "$_seed/config/.keep"; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    if ! printf 'keep\n' > "$_seed/photos/.keep"; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    chmod 700 "$_seed/config" || true
    _pbytes=$(pf_disk_bytes "$(pf_emmc_user_path)" emmc) || pf_emmc_fail E-20.14 "size"
    _psecs=$((_pbytes / 512))
    _p2secs=$((_psecs - PF_EMMC_P2_START))
    if [ $((_p2secs % 8)) -ne 0 ]; then
        pf_emmc_fail E-20.15 "geometry"
    fi
    _p2img=$PF_WORK/pfdata.ext4.img
    rm -f "$_p2img"
    if ! pf_emmc_mkfs -q -t ext4 -b 4096 -L PFDATA -d "$_seed" "$_p2img" $((_p2secs / 8)); then
        pf_emmc_fail E-21.02 "mke2fs"
    fi
    _head=$PF_WORK/head16m.img
    rm -f "$_head"
    pf_emmc_stage_need truncate -s 16777216 "$_head"
    _mbr=$(pf_emmc_build_mbr "$_psecs") || pf_emmc_fail E-21.05 "staged image"
    if [ -z "$_mbr" ] || [ ! -f "$_mbr" ]; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    pf_emmc_stage_need dd if="$_mbr" of="$_head" bs=512 conv=notrunc status=none
    pf_emmc_stage_need dd if="$PF_WORK/boot0.pinned.bin" of="$_head" bs=1 seek=8192 conv=notrunc status=none
    if ! pf_emmc_build_env "$PF_WORK/emmc.env"; then
        pf_emmc_fail E-20.16 "env"
    fi
    pf_emmc_stage_need dd if="$PF_WORK/emmc.env" of="$_head" bs=1 seek=$((0xF0000)) conv=notrunc status=none
    pf_emmc_stage_need dd if="$PF_WORK/emmc.env" of="$_head" bs=1 seek=$((0xF8000)) conv=notrunc status=none
    # mutation-anchor: emmc-stage-publish
    # Partition images stay on tmpfs. p1 only keeps what U-Boot reads back.
    pf_emmc_stage_need mkdir -p "$PF_P1/install"
    pf_emmc_stage_need rm -f "$PF_P1/install/pfboot.ext4.img" "$PF_P1/install/pfdata.ext4.img"
    pf_emmc_stage_need cp "$_head" "$PF_P1/install/head16m.img"
    pf_emmc_stage_need cp "$PF_WORK/boot0.pinned.bin" "$PF_P1/install/boot0.bin"
    pf_emmc_stage_need cp "$PF_WORK/boot0.pinned.sha256" "$PF_P1/install/boot0.sha256"
    if ! pf_emmc_boot0_pin_match "$PF_P1/install/boot0.bin" "$PF_P1/install/boot0.sha256"; then
        pf_emmc_fail E-20.11 "boot0 pin"
    fi
    pf_emmc_stage_same "$_head" "$PF_P1/install/head16m.img"
    pf_emmc_stage_same "$PF_WORK/boot0.pinned.bin" "$PF_P1/install/boot0.bin"
    pf_emmc_stage_same "$PF_WORK/boot0.pinned.sha256" "$PF_P1/install/boot0.sha256"
    if ! (
        cd "$PF_P1/install" \
            && sha256sum head16m.img boot0.bin boot0.sha256
    ) > "$PF_P1/install/SHA256SUMS"; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    if [ ! -s "$PF_P1/install/SHA256SUMS" ]; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    while read -r _pub_h _pub_fn; do
        [ -n "$_pub_fn" ] || continue
        _pub_got=$(sha256sum "$PF_P1/install/$_pub_fn" | awk '{ print $1 }') || pf_emmc_fail E-21.05 "staged image"
        if [ "$_pub_got" != "$_pub_h" ]; then
            pf_emmc_fail E-21.05 "staged image"
        fi
    done < "$PF_P1/install/SHA256SUMS"
    # mutation-anchor: emmc-stage-publish-end
    pf_emmc_record_work_hashes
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

# Hashes of the two work images, taken when step 2 staged them.
# Not part of p1/install/SHA256SUMS: those names are the files U-Boot reads.
pf_emmc_record_work_hashes() {
    _wh1=$PF_WORK/pfboot.ext4.img
    _wh2=$PF_WORK/pfdata.ext4.img
    if [ -L "$_wh1" ] || [ ! -f "$_wh1" ] || [ -L "$_wh2" ] || [ ! -f "$_wh2" ]; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    _wh_b=$(sha256sum "$_wh1" | awk '{ print $1 }') || pf_emmc_fail E-21.05 "staged image"
    _wh_d=$(sha256sum "$_wh2" | awk '{ print $1 }') || pf_emmc_fail E-21.05 "staged image"
    case "$_wh_b" in
        ''|*[!0-9a-f]*) pf_emmc_fail E-21.05 "staged image" ;;
    esac
    case "$_wh_d" in
        ''|*[!0-9a-f]*) pf_emmc_fail E-21.05 "staged image" ;;
    esac
    mkdir -p "$PF_P1/install" || pf_emmc_fail E-21.05 "staged image"
    _wh_dest=$PF_P1/install/work-images.sha256
    _wh_tmp=$_wh_dest.tmp
    _wh_exp=${PF_WORK:?}/work-images.sha256.expect
    if [ -L "$_wh_dest" ] || [ -L "$_wh_tmp" ] || [ -L "$_wh_exp" ]; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    if ! printf '%s  pfboot.ext4.img\n%s  pfdata.ext4.img\n' "$_wh_b" "$_wh_d" > "$_wh_exp"; then
        rm -f "$_wh_exp"
        pf_emmc_fail E-21.05 "staged image"
    fi
    if ! cp "$_wh_exp" "$_wh_tmp"; then
        rm -f "$_wh_exp" "$_wh_tmp"
        pf_emmc_fail E-21.05 "staged image"
    fi
    if ! cmp -s "$_wh_tmp" "$_wh_exp"; then
        rm -f "$_wh_exp" "$_wh_tmp"
        pf_emmc_fail E-21.05 "staged image"
    fi
    if ! mv -f "$_wh_tmp" "$_wh_dest"; then
        rm -f "$_wh_exp" "$_wh_tmp"
        pf_emmc_fail E-21.05 "staged image"
    fi
    if ! cmp -s "$_wh_dest" "$_wh_exp"; then
        rm -f "$_wh_exp"
        pf_emmc_fail E-21.05 "staged image"
    fi
    rm -f "$_wh_exp"
}

# 0 when $PF_WORK/$1 still matches the hash recorded at stage time.
pf_emmc_work_image_hash_ok() {
    _wi_name=$1
    _wi_img=$PF_WORK/$_wi_name
    _wi_rec=$PF_P1/install/work-images.sha256
    if [ -L "$_wi_img" ] || [ ! -f "$_wi_img" ] || [ -L "$_wi_rec" ] || [ ! -f "$_wi_rec" ]; then
        return 1
    fi
    _wi_want=$(awk -v n="$_wi_name" '$2 == n { print $1; exit }' "$_wi_rec") || return 1
    _wi_got=$(sha256sum "$_wi_img" | awk '{ print $1 }') || return 1
    [ -n "$_wi_want" ] && [ "$_wi_want" = "$_wi_got" ]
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
    # Second preflight may be skipped. The marker still has to land before
    # step 3, and only when the live compare passed in this boot.
    pf_emmc_identity_commit
    pf_emmc_progress 3 zero
    pf_emmc_step_begin 3
    _bytes=$(pf_disk_bytes "$(pf_emmc_user_path)" emmc) || pf_emmc_fail E-21.03 "size"
    if ! pf_emmc_zero_range 0 16777216; then
        pf_emmc_fail E-21.04 "zero"
    fi
    if ! pf_emmc_zero_range 16777216 $((_bytes - 16777216)); then
        pf_emmc_fail E-21.04 "zero"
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
    # Same boot keeps the tmpfs images. A missing file is not rebuilt here.
    _p1img=$PF_WORK/pfboot.ext4.img
    _p2img=$PF_WORK/pfdata.ext4.img
    if [ -L "$_p1img" ] || [ ! -f "$_p1img" ] || [ -L "$_p2img" ] || [ ! -f "$_p2img" ]; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    if ! pf_emmc_work_image_hash_ok pfboot.ext4.img; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    if [ $((PF_EMMC_P1_START % 2048)) -eq 0 ]; then
        if ! pf_emmc_dd_user if="$_p1img" bs=1048576 seek=$((PF_EMMC_P1_START / 2048)); then
            pf_emmc_fail E-21.06 "p1"
        fi
    elif ! pf_emmc_dd_user if="$_p1img" bs=512 seek="$PF_EMMC_P1_START"; then
        pf_emmc_fail E-21.06 "p1"
    fi
    if ! pf_emmc_work_image_hash_ok pfdata.ext4.img; then
        pf_emmc_fail E-21.05 "staged image"
    fi
    if [ $((PF_EMMC_P2_START % 2048)) -eq 0 ]; then
        if ! pf_emmc_dd_user if="$_p2img" bs=1048576 seek=$((PF_EMMC_P2_START / 2048)); then
            pf_emmc_fail E-21.07 "p2"
        fi
    elif ! pf_emmc_dd_user if="$_p2img" bs=512 seek="$PF_EMMC_P2_START"; then
        pf_emmc_fail E-21.07 "p2"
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
        pf_emmc_fail E-21.08 "head"
    fi
    if ! pf_emmc_dd_user if="$PF_P1/install/head16m.img" bs=1048576 count=16; then
        pf_emmc_fail E-21.08 "head"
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
    _head=$PF_P1/install/head16m.img
    _boot=$PF_WORK/pfboot.ext4.img
    _data=$PF_WORK/pfdata.ext4.img
    if [ -L "$_head" ] || [ ! -f "$_head" ] || [ -L "$_boot" ] || [ ! -f "$_boot" ] \
        || [ -L "$_data" ] || [ ! -f "$_data" ]; then
        return 1
    fi
    _p2len=$(stat -c %s "$_data") || return 1
    _blen=$(stat -c %s "$_boot") || return 1
    if [ "$_blen" -ne 268435456 ]; then
        return 1
    fi
    if ! pf_emmc_work_image_hash_ok pfboot.ext4.img; then
        return 1
    fi
    if ! pf_emmc_work_image_hash_ok pfdata.ext4.img; then
        return 1
    fi
    {
        printf '%s %s %s\n' "$_head" 0 16777216
        printf '%s %s %s\n' "$_boot" $((PF_EMMC_P1_START * 512)) 268435456
        printf '%s %s %s\n' "$_data" $((PF_EMMC_P2_START * 512)) "$_p2len"
    } > "$PF_WORK/rb.list" || return 1
    while read -r _path _off _len; do
        [ -n "$_path" ] || continue
        _want=$(sha256sum "$_path" | awk '{ print $1 }') || return 1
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
        pf_emmc_fail E-22.02 "readback"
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
    _parsed=$(pf_emmc_sd_env_parse "$_rec" "$_cfg") || return 1
    _rec_name=$(printf '%s\n' "$_parsed" | sed -n 's/^name=//p')
    _rec_size=$(printf '%s\n' "$_parsed" | sed -n 's/^size=//p')
    _ev_crc=$(printf '%s\n' "$_parsed" | sed -n 's/^crc=//p')
    _ev_who=$(printf '%s\n' "$_parsed" | sed -n 's/^who=//p')
    _ev_k1=$(printf '%s\n' "$_parsed" | sed -n 's/^k1=//p')
    _ev_k2=$(printf '%s\n' "$_parsed" | sed -n 's/^k2=//p')
    _ev_k3=$(printf '%s\n' "$_parsed" | sed -n 's/^k3=//p')
    _ev_k4=$(printf '%s\n' "$_parsed" | sed -n 's/^k4=//p')
    _ev_nk=$(printf '%s\n' "$_parsed" | sed -n 's/^nk=//p')
    _cfg_name=$(printf '%s\n' "$_parsed" | sed -n 's/^cfg_name=//p')
    _cfg_size=$(printf '%s\n' "$_parsed" | sed -n 's/^cfg_size=//p')
    # mutation-anchor: sd-env-extra
    if [ "$_ev_nk" -ne 4 ] || [ "$_ev_k1" != name ] || [ "$_ev_k2" != size ] \
        || [ "$_ev_k3" != crc ] || [ "$_ev_k4" != measured_by ]; then
        return 1
    fi
    # mutation-anchor: sd-env-extra-end
    # mutation-anchor: sd-env-crc
    if [ "$_ev_crc" != ok ]; then
        return 1
    fi
    # mutation-anchor: sd-env-crc-end
    # mutation-anchor: sd-env-measured
    if [ "$_ev_who" != owner ]; then
        return 1
    fi
    # mutation-anchor: sd-env-measured-end
    case $_rec_size in
        ''|*[!0-9]*) return 1 ;;
    esac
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
            return 1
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
# ceil(filesize/512) blocks (image/boot/boot.cmd). Bytes past the image
# in the last sector are zeros. The rest of the hardware boot0 node is
# left as it was. Read-only. PF_BOOT0_DEV is the production node; tests
# set it equal to PF_BOOT0_NODE.
pf_emmc_boot0_readback() (
    _node=${PF_BOOT0_DEV:-${PF_BOOT0_NODE:-}}
    [ -n "$_node" ] || return 1
    _img=$PF_P1/install/boot0.bin
    if [ -L "$_img" ] || [ ! -f "$_img" ]; then
        return 1
    fi
    _len=$(wc -c < "$_img" | tr -d ' ') || return 1
    [ "$_len" -gt 0 ] || return 1
    _tmp=$(mktemp) || return 1
    if ! dd if="$_node" of="$_tmp" bs=1 count="$_len" status=none 2>/dev/null; then
        rm -f "$_tmp"
        return 1
    fi
    _got=$(wc -c < "$_tmp" | tr -d ' ')
    if [ "$_got" -ne "$_len" ]; then
        rm -f "$_tmp"
        return 1
    fi
    if cmp -s "$_img" "$_tmp"; then
        rm -f "$_tmp"
        return 0
    fi
    rm -f "$_tmp"
    return 1
)

# Step 7 calls pf_emmc_proof. Production does not treat a brom-sd-first
# file as that proof.
pf_emmc_step_boot0() {
    # mutation-anchor: boot0-setter-early
    :
    # mutation-anchor: boot0-setter-early-end
    if pf_emmc_step_complete 7; then
        return 0
    fi
    _mode=$(pf_emmc_mode) || pf_emmc_fail E-20.05 "boot0 mode"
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
        pf_emmc_fail E-23.01 "boot0 proof"
    fi
    # mutation-anchor: boot0-step-pins
    if [ -L "$PF_P1/install/boot0.bin" ] || [ ! -f "$PF_P1/install/boot0.bin" ] \
        || [ -L "$PF_P1/install/boot0.sha256" ] || [ ! -f "$PF_P1/install/boot0.sha256" ]; then
        pf_emmc_fail E-23.02 "boot0 pin"
    fi
    if ! pf_emmc_boot0_pin_match "$PF_P1/install/boot0.bin" "$PF_P1/install/boot0.sha256"; then
        pf_emmc_fail E-23.02 "boot0 pin"
    fi
    if ! pf_emmc_boot0_external_match "$PF_P1/install/boot0.sha256"; then
        pf_emmc_fail E-23.02 "boot0 pin"
    fi
    # mutation-anchor: boot0-step-pins-end
    _req=$(pf_marker_dir)/install.boot0.req
    if [ -f "$_req" ]; then
        # mutation-anchor: boot0-flag-cleared
        if ! pf_emmc_boot0_flag_cleared; then
            pf_emmc_fail E-23.03 "boot0 flag"
        fi
        # mutation-anchor: boot0-flag-cleared-end
        if ! pf_emmc_boot0_readback; then
            pf_emmc_fail E-23.04 "boot0 readback"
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
        pf_emmc_fail E-23.05 "sd env unverified"
    fi
    # mutation-anchor: sd-env-gate-end
    if ! pf_emmc_boot0_request; then
        pf_emmc_fail E-23.06 "boot0 request"
    fi
    sha256sum "$PF_P1/install/boot0.bin" | awk '{ print $1 }' \
        | pf_marker_write install.boot0.req
    if pf_is_test && [ -n "${PF_EMMC_BOOT0_SIM:-}" ]; then
        if [ ! -f "$PF_EMMC_BOOT0_SIM" ]; then
            pf_emmc_fail E-23.07 "boot0 step"
        fi
        PF_EMMC_BOOT0_IMAGE=$PF_P1/install/boot0.bin
        export PF_EMMC_BOOT0_IMAGE
        if ! sh "$PF_EMMC_BOOT0_SIM" "$PF_EMMC_BOOT0_IMAGE"; then
            pf_emmc_fail E-23.07 "boot0 step"
        fi
        if ! pf_emmc_boot0_clear_flag; then
            pf_emmc_fail E-23.03 "boot0 flag"
        fi
        if ! pf_emmc_boot0_readback; then
            pf_emmc_fail E-23.04 "boot0 readback"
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
    # mutation-anchor: emmc-copy-reset
    # clear copy state from an earlier call
    PF_EMMC_COPY_BYTES=
    PF_EMMC_PRIOR_WRITE=
    PF_EMMC_COPY_SAFE=
    export PF_EMMC_COPY_BYTES PF_EMMC_PRIOR_WRITE PF_EMMC_COPY_SAFE
    # mutation-anchor: emmc-copy-reset-end
    pf_emmc_linux_boot0_never
    PF_EMMC_PREFLIGHT_AGAIN=1
    export PF_EMMC_PREFLIGHT_AGAIN
    pf_emmc_note_resume
    # mutation-anchor: emmc-work-restage
    # Work images die with tmpfs. Step 3 stays so a partial write stays partial.
    if ! pf_emmc_step_complete 6; then
        if [ ! -f "$PF_WORK/pfboot.ext4.img" ] || [ -L "$PF_WORK/pfboot.ext4.img" ] \
            || [ ! -f "$PF_WORK/pfdata.ext4.img" ] || [ -L "$PF_WORK/pfdata.ext4.img" ]; then
            _md=$(pf_marker_dir)
            _rn=2
            while [ "$_rn" -le 6 ]; do
                if [ "$_rn" -ne 3 ]; then
                    rm -f "$_md/install.step${_rn}.started" "$_md/install.step${_rn}.done" \
                        || pf_emmc_fail E-21.05 "staged image"
                fi
                _rn=$((_rn + 1))
            done
        fi
    fi
    # mutation-anchor: emmc-work-restage-end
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
