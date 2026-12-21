#!/bin/sh
# USB dev-console checks for the LRADC light sensor and the speaker.
# BusyBox ash. Test-only overrides:
#   PF_SYSFS          default /sys
#   PF_BACKLIGHT_DIR  default: first directory under $PF_SYSFS/class/backlight
#   PF_SND_BIN        default /usr/bin/pf1007-snd
# tone always asks pf1007-snd to mute on the way out, including after a failure.
set -eu

PF_SYSFS=${PF_SYSFS:-/sys}
PF_SND_BIN=${PF_SND_BIN:-/usr/bin/pf1007-snd}
need_mute=0

cleanup() {
    status=$?
    trap - EXIT INT TERM
    if [ "$need_mute" = 1 ]; then
        need_mute=0
        "$PF_SND_BIN" mute || true
    fi
    exit "$status"
}
trap cleanup EXIT INT TERM

usage() {
    cat << 'EOF'
pf-hw-test — light sensor and speaker checks on the USB dev console

  pf-hw-test light
  pf-hw-test light-watch [SECONDS] [INTERVAL]
  pf-hw-test tone [HZ MS PCT]
  pf-hw-test diag [N]
  pf-hw-test amp
  pf-hw-test mute
  pf-hw-test status
  pf-hw-test help

light prints "light raw=N" for the iio device named pf1007-lradc-light.
N is an integer 0..63. Exit 2: no device. Exit 3: unreadable. Exit 4: out of range.
light-watch defaults to 30 seconds and a 1 second interval (bounds 1..600 and 1..10).
Each line is "t=<s> raw=N backlight=B/MAX". A missing reading or backlight is "?".

Frame test, on a PF_DEV_CONSOLE=1 image, from the USB serial shell:

  1. Dark room:          pf-hw-test light
     Expect a raw reading around 5..7.
  2. Flashlight on the sensor: pf-hw-test light
     Expect a raw reading around 51, still inside 0..63.
  3. Set brightness to Auto, then:
     pf-hw-test light-watch 30 1
     The backlight value should follow the light reading.
  4. Confirm silence at idle. Run:
     pf-hw-test amp
     pf-hw-test tone
     pf-hw-test amp
     The speaker is quiet before the tone and quiet again after it.
     tone always mutes when it finishes, including when the tone command fails.
  5. Crackle check (Frame listens; this tool does not decide):
     pf-hw-test diag
     N clean 1 kHz tones (default 10, bounds 1..20) with 1 second gaps,
     then one hard-stop control, then 3 seconds of silence. Mid-diag plays
     keep the analog route up; silence mutes before drain. Mute always runs
     at the end. Pass condition, for Nick: 0 of N with a crackle at the end;
     the control must crackle at least once; the silence pop is Nick's judgement.
     Frame reports that. This tool does not decide. Those two lines print
     only when the full sequence finishes.

The clean tone is 1000 Hz, 100 ms of leading zeros, a 10 ms linear attack,
a 60 ms linear release that ends on zero, and 100 ms of trailing zeros.
The hard-stop control is the same sine cut on a non-zero sample.

Safety: tone peak is clamped at 30% of full scale. speaker volume defaults to
32 and is refused above 44. The amplifier enable stays off until playback,
and mute runs again after the tone and after diag.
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

cmd_amp() {
    _g=$PF_SYSFS/kernel/debug/gpio
    if [ ! -r "$_g" ]; then
        echo "amp state unknown (debugfs not mounted)"
        return 0
    fi
    _line=$(grep -F -e "Speaker Amp" -e "PH9" -e "audio-amplifier" "$_g" 2>/dev/null | head -n 1 || true)
    if [ -z "$_line" ]; then
        echo "amp state unknown (Speaker Amp gpio not listed)"
        return 0
    fi
    _line=$(printf '%s' "$_line" | sed 's/^[[:space:]]*//; s/[[:space:]]*$//')
    echo "amp $_line"
}

cmd_status() {
    _rc=0
    cmd_light || _rc=$?
    cmd_amp || true
    echo "backlight=$(backlight_field)"
    return "$_rc"
}

cmd_tone() {
    need_mute=1
    _rc=0
    _trc=0
    "$PF_SND_BIN" speaker || _rc=$?
    "$PF_SND_BIN" tone "$@" || _trc=$?
    if [ "$_rc" -eq 0 ]; then
        _rc=$_trc
    fi
    return "$_rc"
}

cmd_diag() {
    _n=${1:-10}
    _rc=0
    _i=1
    _done=0
    _play_seen=0
    if [ $# -gt 1 ]; then
        usage >&2
        return 1
    fi
    if ! is_uint "$_n"; then
        echo "diag: bad count" >&2
        return 1
    fi
    _n=$(strip_zeros "$_n")
    if [ "${#_n}" -gt 2 ] || [ "$_n" -lt 1 ] || [ "$_n" -gt 20 ]; then
        echo "diag: count must be 1..20" >&2
        return 1
    fi
    need_mute=1
    "$PF_SND_BIN" speaker || _rc=$?
    while [ "$_rc" -eq 0 ] && [ "$_i" -le "$_n" ]; do
        echo "PLAY $_i/$_n"
        _play_seen=1
        "$PF_SND_BIN" tone 1000 1000 10 --keep-route || _rc=$?
        if [ "$_rc" -eq 0 ]; then
            _done=$((_done + 1))
            if [ "$_i" -lt "$_n" ]; then
                sleep 1
            fi
        fi
        _i=$((_i + 1))
    done
    if [ "$_rc" -eq 0 ]; then
        "$PF_SND_BIN" tone 1000 1000 10 --hardstop --keep-route || _rc=$?
    fi
    if [ "$_rc" -eq 0 ]; then
        "$PF_SND_BIN" silence 3000 || _rc=$?
    fi
    if [ "$_rc" -eq 0 ]; then
        echo "pass condition: 0 of $_n with a crackle at the end; control must crackle at least once; silence pop judged by Nick"
        echo "Frame reports to Nick. This tool does not decide."
    elif [ "$_play_seen" -eq 0 ]; then
        echo "diag: playback never started" >&2
    else
        echo "diag: aborted after $_done of $_n tones" >&2
    fi
    return "$_rc"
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
    tone)
        cmd_tone "$@" || rc=$?
        ;;
    diag)
        cmd_diag "$@" || rc=$?
        ;;
    amp)
        cmd_amp || rc=$?
        ;;
    mute)
        "$PF_SND_BIN" mute || rc=$?
        ;;
    status)
        cmd_status || rc=$?
        ;;
    *)
        usage >&2
        rc=1
        ;;
esac
exit "$rc"
