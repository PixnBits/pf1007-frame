# shellcheck shell=sh

pf_dt_compatible() {
    _c=$(pf_proc)/device-tree/compatible
    if [ ! -e "$_c" ]; then
        return 1
    fi
    tr '\0' '\n' < "$_c" 2>/dev/null | grep -qx 'pixnbits,pf1007'
}

# mutation-anchor: real-compatible
pf_require_real_host() {
    if pf_is_test; then
        return 0
    fi
    if ! pf_dt_compatible; then
        pf_log "missing pixnbits,pf1007 compatible"
        return 1
    fi
    return 0
}
# mutation-anchor: real-compatible-end

pf_resolve_mmc() {
    _want_ctl=$1
    _want_type=$2
    _sys=$(pf_sys)
    _found=
    for _d in "$_sys"/block/mmcblk*; do
        [ -e "$_d/device/type" ] || continue
        case "$_d" in
            *boot*) continue ;;
        esac
        _base=${_d##*/}
        case "$_base" in
            mmcblk[0-9]) ;;
            mmcblk[0-9][0-9]) ;;
            *) continue ;;
        esac
        _typ=$(cat "$_d/device/type")
        [ "$_typ" = "$_want_type" ] || continue
        _link=$(pf_sysfs_target "$_d/device")
        if [ -z "$_link" ]; then
            _link=$(cat "$_d/uevent" 2>/dev/null || true)
        fi
        case "$_link" in
            *"$_want_ctl"*)
                _found=$_base
                break
                ;;
        esac
    done
    if [ -z "$_found" ]; then
        return 1
    fi
    printf '%s\n' "$_found"
}

pf_id_log() {
    if command -v pf_trace >/dev/null 2>&1; then
        pf_trace "$1" "$2"
        return 0
    fi
    if command -v pf_log >/dev/null 2>&1; then
        pf_log "$1 $2"
    fi
}

pf_log_ro_flags() {
    _sys=$(pf_sys)
    for _b in "$_sys"/block/*/ro "$_sys"/block/*/*/ro; do
        [ -f "$_b" ] || continue
        _name=${_b%/ro}
        _name=${_name##*/}
        _r=$(cat "$_b" 2>/dev/null || echo '?')
        pf_id_log ro "$_name=$_r"
    done
}

# Write, fsync, read back on the already-mounted PFREPORT directory.
# Does not mount the eMMC.
pf_p4_probe() {
    _dir=${PF_P4:-}
    if [ -z "$_dir" ] || [ ! -d "$_dir" ]; then
        pf_id_log p4-probe missing
        return 1
    fi
    _f=$_dir/pf-probe.txt
    if ! printf 'probe-ok\n' > "$_f"; then
        pf_id_log p4-probe write-fail
        return 1
    fi
    if command -v pf_fsync_file >/dev/null 2>&1; then
        if ! pf_fsync_file "$_f"; then
            pf_id_log p4-probe fsync-fail
            return 1
        fi
    fi
    _got=$(cat "$_f" 2>/dev/null || true)
    if [ "$_got" != "probe-ok" ]; then
        pf_id_log p4-probe readback-fail
        return 1
    fi
    pf_id_log p4-probe readback-ok
    return 0
}

# Monotonic seconds for elapsed breadcrumbs. A test proc root wins when it
# has an uptime file; otherwise the live /proc clock is used.
# Host awk is an alternatives symlink through /etc, which the mount sandbox
# does not have. A missing awk must not abort identify before mount. busybox
# awk is a real binary and is what the initramfs provides.
pf_time_awk() {
    if command -v busybox >/dev/null 2>&1 && busybox awk "$@"; then
        return 0
    fi
    awk "$@"
}

pf_mono_up() {
    _upf=
    if [ -n "${PF_PROC:-}" ] && [ -r "$PF_PROC/uptime" ]; then
        _upf=$PF_PROC/uptime
    elif [ -r /proc/uptime ]; then
        _upf=/proc/uptime
    fi
    if [ -n "$_upf" ]; then
        pf_time_awk '{ printf "%s\n", $1; exit }' "$_upf" || printf '0\n'
        return 0
    fi
    printf '0\n'
}

pf_elapsed_s() {
    pf_time_awk -v a="$1" -v b="$2" 'BEGIN {
        d = (b + 0) - (a + 0)
        if (d < 0) d = 0
        printf "%.2f\n", d
    }' || printf '0.00\n'
}

# mutation-anchor: resolve-elapsed
pf_resolve_elapsed_note() {
    _el=$(pf_elapsed_s "$_pf_up0" "$(pf_mono_up)")
    _elog=" elapsed=$_el"
}
# mutation-anchor: resolve-elapsed-end

# mmc2 (eMMC) probes asynchronously. Each miss waits through pf_sleep so the
# held watchdog is fed. Tests set PF_MMC_WAIT_S=0. A long unfed wait is a
# reset hazard; pf_sleep refuses that on the fake clock.
pf_resolve_mmc_wait() {
    _ctl=$1
    _typ=$2
    _pf_up0=$(pf_mono_up)
    # Fault hits only this wait. An earlier proof of SD p4 must still succeed.
    if pf_fault resolve fail; then
        pf_resolve_elapsed_note
        pf_id_log resolve "ctl=$_ctl type=$_typ try=0 found=none$_elog"
        return 1
    fi
    _limit=${PF_MMC_WAIT_S:-15}
    _name=$(pf_resolve_mmc "$_ctl" "$_typ") || _name=
    pf_resolve_elapsed_note
    pf_id_log resolve "ctl=$_ctl type=$_typ try=0 found=${_name:-none}$_elog"
    _i=0
    while [ -z "$_name" ] && [ "$_i" -lt "$_limit" ]; do
        if command -v pf_sleep >/dev/null 2>&1; then
            pf_sleep 1 || return 1
        else
            sleep 1
        fi
        _name=$(pf_resolve_mmc "$_ctl" "$_typ") || _name=
        _i=$((_i + 1))
        pf_resolve_elapsed_note
        pf_id_log resolve "ctl=$_ctl type=$_typ try=$_i found=${_name:-none}$_elog"
    done
    if [ -z "$_name" ]; then
        return 1
    fi
    printf '%s\n' "$_name"
}

# Log a mount and bound it. A stuck block read must not sit there with no
# line in the spool. timeout cannot pull a task out of uninterruptible
# sleep; the held watchdog fd is what stops a reset loop in that case.
# vfat and ext4 are built into linux-AM.config. p4 is FAT16, so the type
# is vfat (MSDOS_FS is off). Callers pass the mount flags.
pf_mount_logged() {
    _tag=$1
    _spec=$2
    _ml_mp=$3
    shift 3
    if pf_mount_listed "$_ml_mp"; then
        pf_id_log "$_tag" already
        return 0
    fi
    # mutation-anchor: mount-timing
    if [ -e "$_spec" ]; then
        pf_id_log "$_tag" "node=present poll=0"
    else
        pf_id_log "$_tag" "node=missing poll=0"
    fi
    _rc=0
    _pf_up0=$(pf_mono_up)
    pf_id_log "$_tag" "cmd=start"
    _err=$(timeout 20 mount "$@" "$_spec" "$_ml_mp" 2>&1) || _rc=$?
    pf_id_log "$_tag" "cmd=return rc=$_rc elapsed=$(pf_elapsed_s "$_pf_up0" "$(pf_mono_up)")"
    # mutation-anchor: mount-timing-end
    _err=$(printf '%s' "$_err" | tr '\n' ' ')
    if [ "$_rc" -ne 0 ]; then
        pf_id_log "$_tag" "fail rc=$_rc ${_err:-none}"
        return 1
    fi
    pf_id_log "$_tag" ok
    return 0
}

# Exactly one SD disk on 1c0f000.mmc with a p4 node. eMMC, wifi, boot
# parts, and a second match are not a safe report target.
pf_prove_one_sd() {
    _psys=$(pf_sys)
    _pcount=0
    _pname=
    for _psd in "$_psys"/block/mmcblk*; do
        [ -e "$_psd/device/type" ] || continue
        case "$_psd" in
            *boot*) continue ;;
        esac
        _pbase=${_psd##*/}
        case "$_pbase" in
            mmcblk[0-9] | mmcblk[0-9][0-9]) ;;
            *) continue ;;
        esac
        _ptyp=$(cat "$_psd/device/type" 2>/dev/null || true)
        [ "$_ptyp" = SD ] || continue
        _plink=$(pf_sysfs_target "$_psd/device")
        case "$_plink" in
            *1c0f000.mmc*) ;;
            *) continue ;;
        esac
        case "$_plink" in
            *1c11000.mmc* | *1c10000.mmc*) continue ;;
        esac
        if [ ! -e "$_psd/${_pbase}p4" ] && [ ! -e "$_psys/block/${_pbase}p4" ]; then
            continue
        fi
        _pcount=$((_pcount + 1))
        _pname=$_pbase
    done
    if [ "$_pcount" -ne 1 ]; then
        return 1
    fi
    printf '%s\n' "$_pname"
}

# Best-effort SD p4 mount before identify can die. Failure leaves the
# report on RAM and says persistence is unavailable. Never mounts eMMC.
pf_prepare_report() {
    if pf_is_test; then
        if [ -z "${PF_REPORT_PERSIST:-}" ] && [ -n "${PF_P4:-}" ]; then
            PF_REPORT_PERSIST=sd-p4
            export PF_REPORT_PERSIST
        fi
        return 0
    fi
    mkdir -p /report
    PF_P4=/report
    PF_REPORT=/report/pf1007-report.txt
    PF_REPORT_PERSIST=unavailable
    export PF_P4 PF_REPORT PF_REPORT_PERSIST
    # mutation-anchor: report-prep-crumb
    pf_id_log report-prep start
    # mutation-anchor: report-prep-crumb-end
    _pname=$(pf_prove_one_sd) || _pname=
    pf_id_log report-prep "sd=${_pname:-none}"
    if [ -z "$_pname" ]; then
        pf_log "report persist=unavailable"
        return 1
    fi
    if ! pf_mount_logged p4-mount "/dev/${_pname}p4" /report -t vfat -o rw; then
        pf_log "report persist=unavailable"
        return 1
    fi
    PF_REPORT_PERSIST=sd-p4
    export PF_REPORT_PERSIST
    pf_log "report persist=sd-p4 dev=$_pname"
    return 0
}

# Bind PFREPORT before eMMC resolve so a later E-01 still lands on SD p4.
pf_bind_report() {
    if pf_is_test; then
        if [ -z "${PF_REPORT:-}" ]; then
            PF_REPORT="${PF_P4}/pf1007-report.txt"
            export PF_REPORT
        fi
        if [ -n "${PF_P4:-}" ] && [ -z "${PF_REPORT_PERSIST:-}" ]; then
            PF_REPORT_PERSIST=sd-p4
            export PF_REPORT_PERSIST
        fi
        return 0
    fi
    mkdir -p /report
    PF_P4=/report
    PF_REPORT=/report/pf1007-report.txt
    export PF_P4 PF_REPORT
    if ! pf_mount_logged p4-mount "${PF_SD_DEV}p4" /report -t vfat -o rw; then
        PF_REPORT_PERSIST=unavailable
        export PF_REPORT_PERSIST
        pf_die E-07.03 "SD write error or card full" \
            "the report partition could not be mounted"
    fi
    PF_REPORT_PERSIST=sd-p4
    export PF_REPORT_PERSIST
}

# Manufacturer string from sysfs. Used by the report emmc_name field.
# mutation-anchor: emmc-manuf
pf_emmc_manuf_read() {
    [ -n "${PF_EMMC_NAME:-}" ] || return 1
    _mf=$(pf_sys)/block/$PF_EMMC_NAME/device/name
    [ -f "$_mf" ] || return 1
    _mn=$(tr -d '\n\r' < "$_mf")
    [ -n "$_mn" ] || return 1
    printf '%s\n' "$_mn"
}
# mutation-anchor: emmc-manuf-end

# mutation-anchor: sysfs-path
pf_identify() {
    _blocks=$(ls "$(pf_sys)/block" 2>/dev/null || true)
    _blocks=$(printf '%s\n' "$_blocks" | tr '\n' ' ')
    pf_id_log blocks "${_blocks:-none}"
    _comp_path=$(pf_proc)/device-tree/compatible
    if [ -e "$_comp_path" ]; then
        _comp=$(tr '\0' ',' < "$_comp_path" 2>/dev/null || true)
        pf_id_log compatible "$_comp"
    else
        pf_id_log compatible missing
    fi
    pf_log_ro_flags
    # mutation-anchor: report-first
    pf_prepare_report || true
    # mutation-anchor: report-first-end
    if ! pf_require_real_host; then
        pf_die E-01.01 "no eMMC found" "this is not a PF1007 frame, or the device tree is missing"
    fi
    PF_SD_NAME=$(pf_resolve_mmc_wait 1c0f000.mmc SD) || PF_SD_NAME=
    if [ -z "$PF_SD_NAME" ]; then
        pf_die E-04.01 "card is not a fresh release card (layout differs)" \
            "the SD host 1c0f000.mmc did not appear"
    fi
    if pf_is_test; then
        PF_SD_DEV=${PF_SD_NODE:?}
    else
        PF_SD_DEV=/dev/$PF_SD_NAME
    fi
    export PF_SD_NAME PF_SD_DEV
    pf_bind_report
    if ! pf_p4_probe; then
        pf_die E-07.01 "SD write error or card full" \
            "the report partition did not accept a test write"
    fi
    PF_EMMC_NAME=$(pf_resolve_mmc_wait 1c11000.mmc MMC) || PF_EMMC_NAME=
    if [ -z "$PF_EMMC_NAME" ]; then
        pf_die E-01.01 "no eMMC found" "the eMMC host 1c11000.mmc did not appear"
    fi
    if pf_is_test; then
        PF_EMMC_DEV=${PF_EMMC_NODE:?}
        PF_BOOT0_DEV=${PF_BOOT0_NODE:?}
        PF_BOOT1_DEV=${PF_BOOT1_NODE:?}
    else
        PF_EMMC_DEV=/dev/$PF_EMMC_NAME
        PF_BOOT0_DEV=/dev/${PF_EMMC_NAME}boot0
        PF_BOOT1_DEV=/dev/${PF_EMMC_NAME}boot1
    fi
    pf_refuse_node "$PF_SD_DEV" || pf_die E-04.01 "card is not a fresh release card (layout differs)" "refused device path"
    pf_refuse_node "$PF_EMMC_DEV" || pf_die E-01.01 "no eMMC found" "refused device path"
    PF_EMMC_MANUF=$(pf_emmc_manuf_read) || PF_EMMC_MANUF=
    export PF_EMMC_MANUF
    pf_refuse_node "$PF_BOOT0_DEV" || true
    pf_refuse_node "$PF_BOOT1_DEV" || true
    export PF_EMMC_NAME PF_EMMC_DEV PF_BOOT0_DEV PF_BOOT1_DEV
    # mutation-anchor: required-mount
    if ! pf_is_test; then
        # Screen dump is RAM, not card state. Card paths are published only
        # after both required mounts succeed.
        PF_SCREEN=${PF_SCREEN:-/tmp/pf-screen.txt}
        export PF_SCREEN
        mkdir -p /boot /data
        if ! pf_mount_logged p1-mount "${PF_SD_DEV}p1" /boot -o rw; then
            pf_die E-07.03 "SD write error or card full" \
                "the boot partition could not be mounted"
        fi
        if ! pf_mount_logged p2-mount "${PF_SD_DEV}p2" /data -o rw; then
            pf_die E-07.03 "SD write error or card full" \
                "the data partition could not be mounted"
        fi
        PF_P1=/boot
        PF_P2=/data
        PF_FIRMWARE_DEST=/boot/firmware
        PF_LOG=/data/log/firstboot.log
        mkdir -p /data/log /boot/firstboot
        export PF_P1 PF_P2 PF_FIRMWARE_DEST PF_LOG PF_SCREEN
    fi
    # mutation-anchor: required-mount-end
    if command -v pf_trace_persist >/dev/null 2>&1; then
        pf_trace_persist || pf_id_log persist deferred
    fi
    pf_log "identify sd=$PF_SD_NAME emmc=$PF_EMMC_NAME"
}
# mutation-anchor: sysfs-path-end

# mutation-anchor: emmc-ro-gate
pf_gate_ro() {
    _sys=$(pf_sys)
    _ok=1
    for _b in "$_sys/block/$PF_EMMC_NAME" \
        "$_sys/block/${PF_EMMC_NAME}boot0" \
        "$_sys/block/${PF_EMMC_NAME}boot1"; do
        [ -e "$_b/ro" ] || continue
        _r=$(cat "$_b/ro")
        if [ "$_r" != 1 ]; then
            _ok=0
        fi
    done
    for _p in "$_sys/block/$PF_EMMC_NAME/$PF_EMMC_NAME"p*; do
        [ -e "$_p/ro" ] || continue
        _r=$(cat "$_p/ro")
        if [ "$_r" != 1 ]; then
            _ok=0
        fi
    done
    if [ "$_ok" != 1 ]; then
        pf_die E-10.01 "eMMC not read-only" "the kernel did not mark the eMMC read-only, so the installer stopped before reading it"
    fi
    pf_log "eMMC ro=1"
}
# mutation-anchor: emmc-ro-gate-end

# True when $1 is one of the identified eMMC paths. Empty names do not match.
pf_emmc_named_dev() {
    _nd=$1
    [ -n "$_nd" ] || return 1
    if [ "$_nd" = "${PF_EMMC_DEV-}" ]; then
        return 0
    fi
    if [ "$_nd" = "${PF_BOOT0_DEV-}" ]; then
        return 0
    fi
    if [ "$_nd" = "${PF_BOOT1_DEV-}" ]; then
        return 0
    fi
    return 1
}

# Read-only. A block node must be PF_EMMC_DEV, PF_BOOT0_DEV, or PF_BOOT1_DEV
# and pass pf_refuse_node before any dd. Test mode lists fake block paths in
# PF_TEST_BLOCK_NODES so [ -f ] is not the accept path.
# mutation-anchor: emmc-egon-block
pf_emmc_has_egon() {
    _img=$1
    if pf_path_is_block "$_img"; then
        if ! pf_emmc_named_dev "$_img"; then
            return 1
        fi
        if ! pf_refuse_node "$_img"; then
            return 1
        fi
    elif [ -f "$_img" ]; then
        :
    else
        return 1
    fi
    _magic=$(dd if="$_img" bs=1 skip=4 count=8 2>/dev/null || true)
    if [ "$_magic" = "eGON.BT0" ]; then
        return 0
    fi
    _magic=$(dd if="$_img" bs=1 skip=8196 count=8 2>/dev/null || true)
    if [ "$_magic" = "eGON.BT0" ]; then
        return 0
    fi
    return 1
}
# mutation-anchor: emmc-egon-block-end

pf_emmc_stock_layout() {
    # The signature read is the same rule as eGON: a block node is read
    # only after it is the identified eMMC and pf_refuse_node allows it.
    if pf_path_is_block "$PF_EMMC_DEV"; then
        if ! pf_emmc_named_dev "$PF_EMMC_DEV"; then
            return 1
        fi
        if ! pf_refuse_node "$PF_EMMC_DEV"; then
            return 1
        fi
    fi
    # mutation-anchor: emmc-mbr-exact
    _hex=$(dd if="$PF_EMMC_DEV" bs=1 skip=510 count=2 2>/dev/null | LC_ALL=C od -An -tx1 | tr -d ' \t\n' | tr 'A-F' 'a-f')
    [ "$_hex" = "55aa" ] || return 1
    # mutation-anchor: emmc-mbr-exact-end
    if pf_emmc_has_egon "$PF_EMMC_DEV"; then
        return 0
    fi
    if pf_emmc_has_egon "$PF_BOOT0_DEV"; then
        return 0
    fi
    return 1
}
