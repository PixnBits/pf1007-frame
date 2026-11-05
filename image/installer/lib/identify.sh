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
        _link=$(readlink "$_d/device" 2>/dev/null || true)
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

# mmc2 (eMMC) probes asynchronously; init hwboot waits ~15s. Tests set 0.
pf_resolve_mmc_wait() {
    _ctl=$1
    _typ=$2
    _limit=${PF_MMC_WAIT_S:-15}
    _name=$(pf_resolve_mmc "$_ctl" "$_typ") || _name=
    _i=0
    while [ -z "$_name" ] && [ "$_i" -lt "$_limit" ]; do
        sleep 1
        _name=$(pf_resolve_mmc "$_ctl" "$_typ") || _name=
        _i=$((_i + 1))
    done
    if [ -z "$_name" ]; then
        return 1
    fi
    printf '%s\n' "$_name"
}

# Bind PFREPORT before eMMC resolve so E-01 still lands on SD p4.
pf_bind_report() {
    if pf_is_test; then
        if [ -z "${PF_REPORT:-}" ]; then
            PF_REPORT="${PF_P4}/pf1007-report.txt"
            export PF_REPORT
        fi
        return 0
    fi
    mkdir -p /report
    PF_P4=/report
    PF_REPORT=/report/pf1007-report.txt
    export PF_P4 PF_REPORT
    if grep -q ' /report ' /proc/mounts 2>/dev/null; then
        return 0
    fi
    if ! mount -o rw "${PF_SD_DEV}p4" /report; then
        pf_die E-07 "SD write error or card full" \
            "the report partition could not be mounted"
    fi
}

# mutation-anchor: sysfs-path
pf_identify() {
    if ! pf_require_real_host; then
        pf_die E-01 "no eMMC found" "this is not a PF1007 frame, or the device tree is missing"
    fi
    PF_SD_NAME=$(pf_resolve_mmc_wait 1c0f000.mmc SD) || PF_SD_NAME=
    if [ -z "$PF_SD_NAME" ]; then
        pf_die E-04 "card is not a fresh release card (layout differs)" \
            "the SD host 1c0f000.mmc did not appear"
    fi
    if pf_is_test; then
        PF_SD_DEV=${PF_SD_NODE:?}
    else
        PF_SD_DEV=/dev/$PF_SD_NAME
    fi
    export PF_SD_NAME PF_SD_DEV
    pf_bind_report
    PF_EMMC_NAME=$(pf_resolve_mmc_wait 1c11000.mmc MMC) || PF_EMMC_NAME=
    if [ -z "$PF_EMMC_NAME" ]; then
        pf_die E-01 "no eMMC found" "the eMMC host 1c11000.mmc did not appear"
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
    pf_refuse_node "$PF_SD_DEV" || pf_die E-04 "card is not a fresh release card (layout differs)" "refused device path"
    pf_refuse_node "$PF_EMMC_DEV" || pf_die E-01 "no eMMC found" "refused device path"
    pf_refuse_node "$PF_BOOT0_DEV" || true
    pf_refuse_node "$PF_BOOT1_DEV" || true
    export PF_EMMC_NAME PF_EMMC_DEV PF_BOOT0_DEV PF_BOOT1_DEV
    if ! pf_is_test; then
        mkdir -p /boot /data
        if ! grep -q ' /boot ' /proc/mounts 2>/dev/null; then
            mount -o rw "${PF_SD_DEV}p1" /boot
        fi
        if ! grep -q ' /data ' /proc/mounts 2>/dev/null; then
            mount -o rw "${PF_SD_DEV}p2" /data
        fi
        PF_P1=/boot
        PF_P2=/data
        PF_FIRMWARE_DEST=/boot/firmware
        PF_LOG=/data/log/firstboot.log
        PF_SCREEN=/tmp/pf-screen.txt
        mkdir -p /data/log /boot/firstboot
        export PF_P1 PF_P2 PF_FIRMWARE_DEST PF_LOG PF_SCREEN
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
        pf_die E-10 "eMMC not read-only" "the kernel did not mark the eMMC read-only, so the installer stopped before reading it"
    fi
    pf_log "eMMC ro=1"
}
# mutation-anchor: emmc-ro-gate-end

pf_emmc_has_egon() {
    _img=$1
    if [ ! -f "$_img" ]; then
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

pf_emmc_stock_layout() {
    _mbr=$(dd if="$PF_EMMC_DEV" bs=1 skip=510 count=2 2>/dev/null | od -An -tx1)
    case "$_mbr" in
        *55*aa* | *55*AA*) ;;
        *) return 1 ;;
    esac
    if pf_emmc_has_egon "$PF_EMMC_DEV"; then
        return 0
    fi
    if pf_emmc_has_egon "$PF_BOOT0_DEV"; then
        return 0
    fi
    return 1
}
