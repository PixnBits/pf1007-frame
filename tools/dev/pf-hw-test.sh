#!/bin/sh
# USB dev-console checks for the LRADC light sensor.
# BusyBox ash. Test-only overrides:
#   PF_SYSFS          default /sys
#   PF_BACKLIGHT_DIR  default: first directory under $PF_SYSFS/class/backlight
set -eu

PF_SYSFS=${PF_SYSFS:-/sys}

usage() {
    cat << 'EOF'
pf-hw-test — LRADC light sensor checks on the USB dev console

  pf-hw-test light
  pf-hw-test light-watch [SECONDS] [INTERVAL]
  pf-hw-test help

light prints "light raw=N" for the iio device named pf1007-lradc-light.
N is an integer 0..63. Exit 2: no device. Exit 3: unreadable. Exit 4: out of range.
light-watch defaults to 30 seconds and a 1 second interval (bounds 1..600 and 1..10).
Each line is "t=<s> raw=N backlight=B/MAX". A missing reading or backlight is "?".

On a PF_DEV_CONSOLE=1 image, from the USB serial shell:

  1. Dark room:          pf-hw-test light
     Expect a raw reading around 5..7.
  2. Flashlight on the sensor: pf-hw-test light
     Expect a raw reading around 51, still inside 0..63.
  3. Set brightness to Auto, then:
     pf-hw-test light-watch 30 1
     The backlight value should follow the light reading.
EOF
}

strip_zeros() {
    _sz=$1
    while [ "${_sz#0}" != "$_sz" ]; do
        _sz=${_sz#0}
    done
    if [ -z "$_sz" ]; then
        _sz=0
    fi
    printf '%s\n' "$_sz"
}

is_uint() {
    case $1 in
        ''|*[!0-9]*) return 1 ;;
    esac
    return 0
}

find_light() {
    _dir=$PF_SYSFS/bus/iio/devices
    _best=
    _best_idx=
    if [ ! -d "$_dir" ]; then
        return 2
    fi
    for _d in "$_dir"/iio:device*; do
        [ -d "$_d" ] || continue
        _base=${_d##*/}
        _idx=${_base#iio:device}
        case $_idx in
            [0-9]|[0-9][0-9]|[0-9][0-9][0-9]|[0-9][0-9][0-9][0-9]) ;;
            *) continue ;;
        esac
        [ -r "$_d/name" ] || continue
        _nm=$(cat "$_d/name" 2>/dev/null || true)
        [ "$_nm" = "pf1007-lradc-light" ] || continue
        _idxn=$(strip_zeros "$_idx")
        if [ -z "$_best" ] || [ "$_idxn" -lt "$_best_idx" ]; then
            _best=$_d
            _best_idx=$_idxn
        fi
    done
    if [ -z "$_best" ]; then
        return 2
    fi
    printf '%s\n' "$_best"
}

read_raw() {
    _f=$1/in_voltage0_raw
    if [ ! -r "$_f" ]; then
        echo "light: unreadable $_f" >&2
        return 3
    fi
    _raw=$(cat "$_f" 2>/dev/null || true)
    case $_raw in
        ''|*[!0-9]*)
            echo "light: unreadable value" >&2
            return 3
            ;;
    esac
    _n=$(strip_zeros "$_raw")
    # pf-light-max: reject anything above the 6-bit LRADC channel.
    if [ "$_n" -gt 63 ]; then
        echo "light: out of range $_n" >&2
        return 4
    fi
    printf '%s\n' "$_n"
}

cmd_light() {
    _dev=$(find_light) || {
        echo "light: no pf1007-lradc-light device" >&2
        return 2
    }
    _n=$(read_raw "$_dev") || return $?
    echo "light raw=$_n"
}

backlight_field() {
    _bdir=${PF_BACKLIGHT_DIR:-}
    if [ -z "$_bdir" ]; then
        for _d in "$PF_SYSFS"/class/backlight/*; do
            if [ -d "$_d" ]; then
                _bdir=$_d
                break
            fi
        done
    fi
    if [ -z "${_bdir}" ] || [ ! -r "$_bdir/brightness" ] || [ ! -r "$_bdir/max_brightness" ]; then
        printf '%s\n' '?'
        return 0
    fi
    _b=$(cat "$_bdir/brightness" 2>/dev/null || true)
    _m=$(cat "$_bdir/max_brightness" 2>/dev/null || true)
    printf '%s/%s\n' "$_b" "$_m"
}

cmd_light_watch() {
    _sec=${1:-30}
    _int=${2:-1}
    if [ $# -gt 2 ]; then
        usage >&2
        return 1
    fi
    if ! is_uint "$_sec"; then
        echo "light-watch: bad seconds" >&2
        return 1
    fi
    if ! is_uint "$_int"; then
        echo "light-watch: bad interval" >&2
        return 1
    fi
    _sec=$(strip_zeros "$_sec")
    _int=$(strip_zeros "$_int")
    if [ "${#_sec}" -gt 4 ] || [ "$_sec" -lt 1 ] || [ "$_sec" -gt 600 ]; then
        echo "light-watch: seconds must be 1..600" >&2
        return 1
    fi
    if [ "${#_int}" -gt 2 ] || [ "$_int" -lt 1 ] || [ "$_int" -gt 10 ]; then
        echo "light-watch: interval must be 1..10" >&2
        return 1
    fi
    _t=0
    while [ "$_t" -lt "$_sec" ]; do
        _dev=$(find_light 2>/dev/null) || _dev=
        if [ -n "$_dev" ]; then
            _n=$(read_raw "$_dev" 2>/dev/null) || _n='?'
        else
            _n='?'
        fi
        _bl=$(backlight_field)
        echo "t=${_t} raw=${_n} backlight=${_bl}"
        _next=$((_t + _int))
        if [ "$_next" -ge "$_sec" ]; then
            break
        fi
        sleep "$_int"
        _t=$_next
    done
}

if [ $# -eq 0 ]; then
    usage
    exit 0
fi
cmd=$1
shift
rc=0
case $cmd in
    help|-h|--help)
        usage
        ;;
    light)
        cmd_light || rc=$?
        ;;
    light-watch)
        cmd_light_watch "$@" || rc=$?
        ;;
    *)
        usage >&2
        rc=1
        ;;
esac
exit "$rc"
