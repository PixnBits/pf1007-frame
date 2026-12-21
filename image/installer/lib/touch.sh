# shellcheck shell=sh

pf_touch_present() {
    _sys=$(pf_sys)
    if [ -n "${PF_TOUCH_NODE:-}" ]; then
        [ -e "$PF_TOUCH_NODE" ]
        return $?
    fi
    for _d in "$_sys"/class/input/event*; do
        [ -e "$_d/device/name" ] || continue
        _n=$(cat "$_d/device/name" 2>/dev/null || true)
        case "$_n" in
            *silead* | *gsl* | *GSL*) return 0 ;;
        esac
    done
    return 1
}

pf_touch_load() {
    _fw=${PF_FIRMWARE_DEST:?}
    if ! pf_is_test; then
        mkdir -p /lib/firmware/silead
        if [ -d "$_fw/silead" ]; then
            cp "$_fw/silead/"* /lib/firmware/silead/ 2>/dev/null || true
        fi
    fi
    if pf_is_test; then
        if [ "${PF_TOUCH_FAIL:-}" = 1 ]; then
            return 1
        fi
        if [ -n "${PF_TOUCH_NODE:-}" ]; then
            mkdir -p "$(dirname "$PF_TOUCH_NODE")"
            : > "$PF_TOUCH_NODE"
        fi
        return 0
    fi
    if [ -f /lib/modules/silead.ko ]; then
        insmod /lib/modules/silead.ko 2>/dev/null || true
    elif [ -e /sys/bus/i2c/drivers/silead_ts/bind ]; then
        echo 0-0040 > /sys/bus/i2c/drivers/silead_ts/bind 2>/dev/null || true
    fi
    _i=0
    while [ "$_i" -lt 15 ]; do
        if pf_touch_present; then
            printf '%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || date)" \
                | pf_marker_write touch.ok
            return 0
        fi
        if command -v pf_sleep >/dev/null 2>&1; then
            pf_sleep 1 || return 1
        else
            sleep 1
        fi
        _i=$((_i + 1))
    done
    return 1
}

pf_touch_or_reboot() {
    _md=$(pf_marker_dir)
    if pf_touch_load; then
        return 0
    fi
    if [ ! -f "$_md/touch.reboot" ]; then
        printf '1\n' | pf_marker_write touch.reboot
        pf_log "touch missing; reboot once"
        # Magic-close before reboot so the held fd is not dropped armed.
        if command -v pf_wdt_disarm >/dev/null 2>&1; then
            pf_wdt_disarm || true
        fi
        # mutation-anchor: check-reboot-stop
        if command -v pf_check_stop >/dev/null 2>&1; then
            pf_check_stop || true
        fi
        # mutation-anchor: check-reboot-stop-end
        if pf_is_test; then
            printf 'reboot\n' > "$PF_WORK/reboot"
            exit 75
        fi
        reboot -f
        exit 75
    fi
    pf_die E-31.01 "touch did not start after load and reboot" \
        "the touch controller did not appear after firmware was installed"
}
