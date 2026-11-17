#!/bin/sh
# Each mutation must make a cheap sensors/audio check fail. No Docker.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
if [ -z "${PF_KSRC:-}" ] && [ -d /tmp/pf81-ksrc/linux-6.12.113 ]; then
    PF_KSRC=/tmp/pf81-ksrc/linux-6.12.113
    export PF_KSRC
fi

total=0
caught=0
survived=0
work=

cleanup() {
    if [ -n "${work}" ] && [ -d "${work}" ]; then
        rm -rf "$work"
    fi
}
trap cleanup EXIT

prepare() {
    cleanup
    work=$(mktemp -d)
    cp -a "$ROOT/image" "$ROOT/tools" "$ROOT/tests" "$work/"
}

apply_mut() {
    python3 - "$work" "$1" << 'PY'
import pathlib, sys
work = pathlib.Path(sys.argv[1])
kind = sys.argv[2]

def rewrite(rel, fn):
    path = work / rel
    text = path.read_text()
    new = fn(text)
    if new == text:
        raise SystemExit("mutation %s did not change %s" % (kind, rel))
    path.write_text(new)

def once(text, old, new):
    n = text.count(old)
    if n != 1:
        raise SystemExit("anchor %r count %d" % (old, n))
    return text.replace(old, new, 1)

if kind == "ph8":
    rewrite("image/kernel/dts/pf1007-sensors-audio.dtsi",
            lambda t: once(t, "<&pio 7 9 GPIO_ACTIVE_HIGH>",
                           "<&pio 7 8 GPIO_ACTIVE_HIGH>"))
elif kind == "gpio-low":
    rewrite("image/kernel/dts/pf1007-sensors-audio.dtsi",
            lambda t: once(t, "GPIO_ACTIVE_HIGH", "GPIO_ACTIVE_LOW"))
elif kind == "drop-simple-card":
    rewrite("image/kernel/pf1007.config",
            lambda t: once(t, "CONFIG_SND_SIMPLE_CARD=y\n", ""))
elif kind == "drop-patch":
    rewrite("image/kernel/patches/series",
            lambda t: once(t, "pf1007-sun8i-codec-analog-hp-diff.patch\n", ""))
elif kind == "swap-series":
    def swap(text):
        a = "pf1007-lradc-light.patch\n"
        c = "pf1007-simple-amplifier-order.patch\n"
        if text.count(a) != 1 or text.count(c) != 1:
            raise SystemExit("series anchors")
        return text.replace(a, "TMP.patch\n").replace(c, a).replace("TMP.patch\n", c)
    rewrite("image/kernel/patches/series", swap)
elif kind == "drop-subseq":
    rewrite("image/kernel/patches/pf1007-simple-amplifier-order.patch",
            lambda t: once(t, ".subseq = 1,", ".on_val = 1,"))
elif kind == "drop-negative":
    rewrite("image/kernel/patches/pf1007-sun8i-codec-analog-hp-diff.patch",
            lambda t: once(t, "Headphone R-to-L Negative Playback Switch",
                           "Headphone R-to-L Playback Switch"))
elif kind == "long-name":
    rewrite("tools/dev/pf1007-snd.c",
            lambda t: once(t,
                           'set_named(f, "Headphone L-to-R Negative Playback Switch", 1, 1);',
                           'set_named(f, "Headphone Left-to-Right Negative Playback Switch", 1, 1);'))
elif kind == "no-keep-route":
    rewrite("tools/dev/pf-hw-test.sh",
            lambda t: once(t, '"$PF_SND_BIN" tone 1000 1000 10 --keep-route || _rc=$?\n',
                           '"$PF_SND_BIN" tone 1000 1000 10 || _rc=$?\n'))
elif kind == "no-mute-drain":
    rewrite("tools/dev/pf1007-snd.c",
            lambda t: once(t, "mute_rc = cmd_mute(); /* mute while zeros play */",
                           "mute_rc = 0;"))
elif kind == "drop-amp-consumer":
    rewrite("tools/dev/pf-hw-test.sh",
            lambda t: once(t, ' -e "audio-amplifier"', ""))
elif kind == "lradc-typo":
    rewrite("image/kernel/dts/pf1007-sensors-audio.dtsi",
            lambda t: once(t, "pf1007,a33-lradc-light", "pf1007,a33-lradc-lite"))
elif kind == "list-in":
    def add(text):
        if not text.endswith("\n"):
            text += "\n"
        return text + "file /usr/bin/pf1007-snd out/frame/pf1007-snd 755 0 0\n"
    rewrite("image/initramfs/list.txt.in", add)
elif kind == "ungated":
    def move(text):
        lines = text.splitlines(keepends=True)
        snd_i = next(i for i, line in enumerate(lines) if "file /usr/bin/pf1007-snd" in line)
        hw_i = next(i for i, line in enumerate(lines) if "file /usr/bin/pf-hw-test" in line)
        if hw_i != snd_i + 1 or lines[hw_i + 1].strip() != "fi":
            raise SystemExit("dev block shape")
        snd, hw = lines[snd_i], lines[hw_i]
        del lines[snd_i:hw_i + 1]
        if lines[snd_i].strip() != "fi":
            raise SystemExit("fi not where expected")
        lines.insert(snd_i + 1, snd)
        lines.insert(snd_i + 2, hw)
        return "".join(lines)
    rewrite("image/initramfs/gen.sh", move)
elif kind == "clamp-31":
    rewrite("tools/dev/pf1007-snd.c", lambda t: once(t, "pct > 30", "pct > 31"))
elif kind == "no-mute":
    rewrite("tools/dev/pf-hw-test.sh",
            lambda t: once(t, '"$PF_SND_BIN" mute || true\n', ""))
elif kind == "light-range":
    rewrite("tools/dev/pf-hw-test.sh",
            lambda t: once(t, 'if [ "$_n" -gt 63 ]; then', "if false; then"))
elif kind == "drop-defaults":
    rewrite("image/kernel/patches/series",
            lambda t: once(t, "pf1007-speaker-defaults.patch\n", ""))
elif kind == "drop-btl":
    rewrite("image/kernel/dts/pf1007-sensors-audio.dtsi",
            lambda t: once(t, "\tpf1007,speaker-btl;\n", ""))
elif kind == "drop-vol":
    rewrite("image/kernel/dts/pf1007-sensors-audio.dtsi",
            lambda t: once(t, "\tpf1007,speaker-btl-hp-volume = <32>;\n", ""))
elif kind == "bound-45":
    rewrite("image/kernel/patches/pf1007-speaker-defaults.patch",
            lambda t: once(t, "hp_vol > 44", "hp_vol > 45"))
elif kind == "vol-99":
    rewrite("image/kernel/dts/pf1007-sensors-audio.dtsi",
            lambda t: once(t, "pf1007,speaker-btl-hp-volume = <32>;",
                           "pf1007,speaker-btl-hp-volume = <99>;"))
elif kind == "frag-m":
    rewrite("image/kernel/pf1007.config",
            lambda t: once(t, "CONFIG_SND_SOC_SIMPLE_AMPLIFIER=y\n",
                           "CONFIG_SND_SOC_SIMPLE_AMPLIFIER=m\n"))
else:
    raise SystemExit("unknown mutation " + kind)
PY
}

expect_fail() {
    name=$1
    kind=$2
    test_rel=$3
    total=$((total + 1))
    prepare
    apply_mut "$kind"
    log=$(mktemp)
    set +e
    "$work/$test_rel" >"$log" 2>&1
    rc=$?
    set -e
    if [ "$rc" -eq 0 ]; then
        survived=$((survived + 1))
        printf '%s | survived\n' "$name"
        tail -n 30 "$log" >&2 || true
    else
        caught=$((caught + 1))
        printf '%s | caught\n' "$name"
    fi
    rm -f "$log"
    cleanup
    work=
}

expect_fail "PH9 to PH8" ph8 tests/check_image_sensors_audio.sh
expect_fail "GPIO active low" gpio-low tests/check_image_sensors_audio.sh
expect_fail "drop CONFIG_SND_SIMPLE_CARD" drop-simple-card tests/check_image_sensors_audio.sh
expect_fail "drop one patch" drop-patch tests/check_image_sensors_audio.sh
expect_fail "swap series order" swap-series tests/check_image_sensors_audio.sh
expect_fail "remove .subseq" drop-subseq tests/check_image_sensors_audio.sh
expect_fail "remove negative switch" drop-negative tests/check_image_sensors_audio.sh
expect_fail "ALSA control name too long" long-name tests/check_image_sensors_audio.sh
expect_fail "diag tones mute the route" no-keep-route tests/dev/test_pf_hw_test.sh
expect_fail "mute-before-drain skipped" no-mute-drain tests/dev/test_pf1007_snd.sh
expect_fail "amp grep drops audio-amplifier" drop-amp-consumer tests/dev/test_pf_hw_test.sh
expect_fail "lradc compatible typo" lradc-typo tests/check_image_sensors_audio.sh
expect_fail "dev lines in list.txt.in" list-in tests/check_image_sensors_audio.sh
expect_fail "dev lines not gated" ungated tests/check_image_sensors_audio.sh
expect_fail "tone clamp raised" clamp-31 tests/dev/test_pf1007_snd.sh
expect_fail "mute skipped on tone failure" no-mute tests/dev/test_pf_hw_test.sh
expect_fail "light range check removed" light-range tests/dev/test_pf_hw_test.sh
expect_fail "drop speaker defaults patch" drop-defaults tests/check_image_sensors_audio.sh
expect_fail "drop speaker-btl property" drop-btl tests/check_image_sensors_audio.sh
expect_fail "drop headphone volume property" drop-vol tests/check_image_sensors_audio.sh
expect_fail "volume bound raised" bound-45 tests/check_image_sensors_audio.sh
expect_fail "DT volume 99" vol-99 tests/check_image_sensors_audio.sh
expect_fail "fragment line =m" frag-m tests/check_image_kernel_config.sh

printf '%s/%s caught\n' "$caught" "$total"
[ "$survived" -eq 0 ]
[ "$caught" -eq "$total" ]
