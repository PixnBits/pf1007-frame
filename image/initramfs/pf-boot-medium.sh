# shellcheck shell=sh
# Choose the boot disk from pf_boot= and mount its p2.
# pf_boot=mmc2 selects the MMC disk under 1c11000.mmc. Anything else
# selects the SD disk under 1c0f000.mmc. Tests override mount.

pf_boot_cmdline() {
    if [ -n "${PF_CMDLINE+x}" ]; then
        printf '%s\n' "$PF_CMDLINE"
        return 0
    fi
    if [ -r /proc/cmdline ]; then
        cat /proc/cmdline
        return 0
    fi
    printf '\n'
}

pf_boot_sys() {
    if [ -n "${PF_SYSFS:-}" ]; then
        printf '%s\n' "$PF_SYSFS"
        return 0
    fi
    printf '%s\n' /sys
}

pf_select_boot_disk() {
    _cl=$(pf_boot_cmdline)
    _want=SD
    _ctl=1c0f000.mmc
    for _w in $_cl; do
        case $_w in
            pf_boot=mmc2)
                _want=MMC
                _ctl=1c11000.mmc
                ;;
            pf_boot=mmc0)
                _want=SD
                _ctl=1c0f000.mmc
                ;;
        esac
    done
    _sys=$(pf_boot_sys)
    _wait=${PF_BOOT_MEDIUM_WAIT:-15}
    _i=0
    _disk=
    while [ -z "$_disk" ]; do
        for _b in "$_sys"/block/mmcblk*; do
            [ -e "$_b/device/type" ] || continue
            # The kernel stores a relative target (../.. or ../../../mmcN:0001).
            # The controller name is only on the resolved path.
            _link=$(readlink -f "$_b/device" 2>/dev/null || true)
            case $_link in
                *"$_ctl"*)
                    _ty=$(tr -d '\n' < "$_b/device/type")
                    if [ "$_ty" = "$_want" ]; then
                        _disk=${_b##*/}
                    fi
                    ;;
            esac
        done
        if [ -n "$_disk" ]; then
            break
        fi
        if [ "$_i" -ge "$_wait" ]; then
            break
        fi
        _i=$((_i + 1))
        sleep 1
    done
    if [ -z "$_disk" ]; then
        return 1
    fi
    printf '%s\n' "$_disk"
}

pf_mount_boot_p2() {
    _d=$(pf_select_boot_disk) || return 1
    mount -t ext4 -o nosuid,nodev,noexec,noatime "/dev/${_d}p2" /data
}
