#!/bin/sh
# Static checks for the light sensor and speaker import. No Docker, no build.
# Patch dry-run runs only when a pristine 6.12.113 tree or the pinned tarball
# is already on disk. It never fetches.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"

fail() {
    echo "sensors-audio: $*" >&2
    exit 1
}

count_exact() {
    grep -c -x -F "$1" "$2" || true
}

frag=$ROOT/image/kernel/pf1007.config
for key in CONFIG_PF1007_LRADC_LIGHT CONFIG_SND_SIMPLE_CARD CONFIG_SND_SOC_SIMPLE_AMPLIFIER; do
    n=$(count_exact "$key=y" "$frag")
    [ "$n" = 1 ] || fail "fragment $key count $n"
done

series=$ROOT/image/kernel/patches/series
for name in pf1007-lradc-light.patch pf1007-sun8i-codec-analog-hp-diff.patch \
    pf1007-simple-amplifier-order.patch pf1007-speaker-defaults.patch; do
    n=$(count_exact "$name" "$series")
    [ "$n" = 1 ] || fail "series $name count $n"
    [ -s "$ROOT/image/kernel/patches/$name" ] || fail "missing patch $name"
done
awk '
    $0 == "pf1007-lradc-light.patch" { a = NR }
    $0 == "pf1007-sun8i-codec-analog-hp-diff.patch" { b = NR }
    $0 == "pf1007-simple-amplifier-order.patch" { c = NR }
    $0 == "pf1007-speaker-defaults.patch" { d = NR }
    END {
        if (!(a && b == a + 1 && c == b + 1 && d == c + 1 && d == NR))
            exit 1
    }
' "$series" || fail "series order"

hp=$ROOT/image/kernel/patches/pf1007-sun8i-codec-analog-hp-diff.patch
grep -F -q 'Headphone L-to-R Negative Playback Switch' "$hp" \
    || fail "missing left-to-right switch"
grep -F -q 'Headphone R-to-L Negative Playback Switch' "$hp" \
    || fail "missing right-to-left switch"
# ALSA snd_ctl_elem_id.name is 44 bytes (43 usable + NUL).
python3 - "$ROOT/tools/dev/pf1007-snd.c" "$hp" << 'PY' || fail "ALSA control name length"
import re, sys
snd = open(sys.argv[1]).read()
hp = open(sys.argv[2]).read()
MAXN = 43
names = re.findall(r'set_named\s*\(\s*[^,]+,\s*"([^"]*)"', snd)
if not names:
    raise SystemExit("no set_named string literals")
for n in names:
    if len(n) > MAXN:
        raise SystemExit("set_named name too long (%d): %s" % (len(n), n))
want = [
    "Headphone L-to-R Negative Playback Switch",
    "Headphone R-to-L Negative Playback Switch",
]
knames = re.findall(r'SOC_SINGLE\("([^"]*)"', hp)
if knames != want:
    raise SystemExit("kernel switch names: %r" % (knames,))
for n in want:
    if len(n) > MAXN:
        raise SystemExit("kernel name too long (%d): %s" % (len(n), n))
    if n not in snd:
        raise SystemExit("userspace missing %s" % n)
PY
amp=$ROOT/image/kernel/patches/pf1007-simple-amplifier-order.patch
grep -F -q '.subseq = 1,' "$amp" || fail "missing .subseq = 1"
defs=$ROOT/image/kernel/patches/pf1007-speaker-defaults.patch
n=$(grep -c -F 'hp_vol > 44' "$defs" || true)
[ "$n" = 1 ] || fail "speaker volume bound count $n"

dtsi=$ROOT/image/kernel/dts/pf1007-sensors-audio.dtsi
grep -F -q 'compatible = "pf1007,a33-lradc-light"' "$dtsi" || fail "lradc compatible"
grep -F -q 'enable-gpios = <&pio 7 9 GPIO_ACTIVE_HIGH>' "$dtsi" || fail "PH9 enable"
n=$(grep -c -F 'status = "okay"' "$dtsi" || true)
[ "$n" = 4 ] || fail "status okay count $n"
for node in '&codec' '&dai' '&sound' '&lradc'; do
    grep -F -q "$node" "$dtsi" || fail "missing $node"
done
# printf, not $'...', so dash (this script's /bin/sh) keeps the tab.
n=$(count_exact "$(printf '\tpf1007,speaker-btl;')" "$dtsi")
[ "$n" = 1 ] || fail "speaker-btl property count $n"
n=$(count_exact "$(printf '\tpf1007,speaker-btl-hp-volume = <32>;')" "$dtsi")
[ "$n" = 1 ] || fail "speaker volume property count $n"

blind=$ROOT/image/kernel/dts/sun8i-a33-pf1007-blindAM.dts
n=$(count_exact '#include "pf1007-sensors-audio.dtsi"' "$blind")
[ "$n" = 1 ] || fail "blindAM include count $n"

grep -F -q 'cp -a /src/image/kernel/dts/.' "$ROOT/image/kbuild-patch.sh" \
    || fail "kbuild-patch does not copy the dts directory"
grep -F -q 'image/kernel/dts/*' "$ROOT/image/kbuild.sh" \
    || fail "kbuild stamp misses image/kernel/dts/*"

list_in=$ROOT/image/initramfs/list.txt.in
if grep -F -e 'pf1007-snd' -e 'pf-hw-test' "$list_in" >/dev/null; then
    fail "list.txt.in names a dev-console tool"
fi

python3 - "$ROOT/image/initramfs/gen.sh" << 'PY'
import sys
text = open(sys.argv[1]).read().splitlines()
snd = "file /usr/bin/pf1007-snd ${PF_FRAME_DIR:-out/frame}/pf1007-snd 755 0 0"
hw = "file /usr/bin/pf-hw-test tools/dev/pf-hw-test.sh 755 0 0"
getty = "# dev console ttyGS0 getty"
gi = [i for i, line in enumerate(text) if getty in line]
if len(gi) != 1:
    raise SystemExit("getty comment count %d" % len(gi))
start = None
for i in range(gi[0], -1, -1):
    if text[i].startswith('if [ "$PF_DEV_CONSOLE" = 1 ]; then'):
        start = i
        break
if start is None:
    raise SystemExit("dev file lines are not inside PF_DEV_CONSOLE")
end = None
for i in range(start + 1, len(text)):
    if text[i] == "fi":
        end = i
        break
if end is None or not (start < gi[0] < end):
    raise SystemExit("dev console block is not closed")
for needle in (snd, hw):
    hits = [i for i, line in enumerate(text) if needle in line]
    if hits != [i for i in hits if start < i < end] or len(hits) != 1:
        raise SystemExit("dev line not gated: %s" % needle)
PY

ksrc_ok() {
    [ -f "$1/drivers/iio/adc/Kconfig" ] \
        && [ -f "$1/drivers/iio/adc/Makefile" ] \
        && [ -f "$1/sound/soc/sunxi/sun8i-codec.c" ] \
        && [ -f "$1/sound/soc/sunxi/sun8i-codec-analog.c" ] \
        && [ -f "$1/sound/soc/codecs/simple-amplifier.c" ]
}

ksrc=
if [ -n "${PF_KSRC:-}" ] && ksrc_ok "$PF_KSRC"; then
    ksrc=$PF_KSRC
elif ksrc_ok /tmp/pf81-ksrc/linux-6.12.113; then
    ksrc=/tmp/pf81-ksrc/linux-6.12.113
else
    tb=
    for cand in "$ROOT/out/src-cache/linux" \
        /home/pixnbits/projects/lgb-reviews/pf81/src-cache/linux; do
        if [ -f "$cand" ]; then
            tb=$cand
            break
        fi
    done
    if [ -n "$tb" ]; then
        mkdir -p /tmp/pf81-ksrc
        tar -xJf "$tb" -C /tmp/pf81-ksrc \
            linux-6.12.113/drivers/iio/adc/Kconfig \
            linux-6.12.113/drivers/iio/adc/Makefile \
            linux-6.12.113/sound/soc/sunxi/sun8i-codec.c \
            linux-6.12.113/sound/soc/sunxi/sun8i-codec-analog.c \
            linux-6.12.113/sound/soc/codecs/simple-amplifier.c
        ksrc=/tmp/pf81-ksrc/linux-6.12.113
    elif ksrc_ok /home/pixnbits/projects/lgb-reviews/pf81/ksrc/linux-6.12.113; then
        ksrc=/home/pixnbits/projects/lgb-reviews/pf81/ksrc/linux-6.12.113
    fi
fi

if [ -z "$ksrc" ]; then
    echo "patch dry-run skipped: no pristine kernel tree or tarball"
else
    stage=$(mktemp -d)
    mkdir -p "$stage/drivers/iio/adc" "$stage/sound/soc/sunxi" "$stage/sound/soc/codecs"
    cp "$ksrc/drivers/iio/adc/Kconfig" "$ksrc/drivers/iio/adc/Makefile" \
        "$stage/drivers/iio/adc/"
    cp "$ksrc/sound/soc/sunxi/sun8i-codec.c" \
        "$ksrc/sound/soc/sunxi/sun8i-codec-analog.c" \
        "$stage/sound/soc/sunxi/"
    cp "$ksrc/sound/soc/codecs/simple-amplifier.c" "$stage/sound/soc/codecs/"
    # Apply in series order. Each dry-run must be clean, then the real apply
    # leaves the tree ready for the next patch. The speaker preset is last
    # and its line numbers follow the headphone-switch patch.
    for name in pf1007-lradc-light.patch pf1007-sun8i-codec-analog-hp-diff.patch \
        pf1007-simple-amplifier-order.patch pf1007-speaker-defaults.patch; do
        log=$(mktemp)
        if ! patch -p1 -F0 --forward --dry-run -d "$stage" \
            -i "$ROOT/image/kernel/patches/$name" >"$log" 2>&1; then
            echo "patch dry-run failed: $name" >&2
            cat "$log" >&2
            exit 1
        fi
        if grep -E 'fuzz|offset|[Rr]ejected' "$log" >/dev/null; then
            echo "patch dry-run not clean: $name" >&2
            cat "$log" >&2
            exit 1
        fi
        if ! patch -p1 -F0 --forward -d "$stage" \
            -i "$ROOT/image/kernel/patches/$name" >"$log" 2>&1; then
            echo "patch apply failed: $name" >&2
            cat "$log" >&2
            exit 1
        fi
        if grep -E 'fuzz|offset|[Rr]ejected' "$log" >/dev/null; then
            echo "patch apply not clean: $name" >&2
            cat "$log" >&2
            exit 1
        fi
        rm -f "$log"
    done
    rm -rf "$stage"
fi

run_gen() {
    flag=$1
    dest=$2
    log=$(mktemp)
    stub_list_sources "$ROOT" "$dest"
    if [ "$flag" = 1 ]; then
        env PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 PF_NO_FIRMWARE=1 \
            PF_GEN_OUT="$dest" \
            "$ROOT/image/initramfs/gen.sh" >"$log" 2>&1 || {
            cat "$log" >&2
            rm -f "$log"
            exit 1
        }
    else
        env -u PF_DEV_CONSOLE -u PF_DEV_CONSOLE_CONFIRM PF_NO_FIRMWARE=1 \
            PF_GEN_OUT="$dest" \
            "$ROOT/image/initramfs/gen.sh" >"$log" 2>&1 || {
            cat "$log" >&2
            rm -f "$log"
            exit 1
        }
    fi
    rm -f "$log"
}

rel=$(mktemp -d)
dev=$(mktemp -d)
trap 'rm -rf "$rel" "$dev"' EXIT
run_gen 0 "$rel"
run_gen 1 "$dev"

if grep -F -e 'pf1007-snd' -e 'pf-hw-test' "$rel/initramfs/list.txt" >/dev/null; then
    fail "release cpio list names a dev-console tool"
fi
snd_n=$(grep -c -F '/usr/bin/pf1007-snd ' "$dev/initramfs/list.txt" || true)
hw_n=$(grep -c -F '/usr/bin/pf-hw-test ' "$dev/initramfs/list.txt" || true)
[ "$snd_n" = 1 ] || fail "dev list pf1007-snd count $snd_n"
[ "$hw_n" = 1 ] || fail "dev list pf-hw-test count $hw_n"
grep -F -q "file /usr/bin/pf-hw-test tools/dev/pf-hw-test.sh 755 0 0" \
    "$dev/initramfs/list.txt" || fail "dev list hw line"
grep -F -q "/pf1007-snd 755 0 0" "$dev/initramfs/list.txt" || fail "dev list snd mode"

marker='#@@PF_DEV_CONSOLE@@'
grep -x -F -q "$marker" "$ROOT/image/initramfs/init" || fail "init template lost its marker"
grep -v -x -F "$marker" "$ROOT/image/initramfs/init" > "$rel/expect-init"
cmp -s "$rel/expect-init" "$rel/initramfs/init" \
    || fail "release init is not the template with the marker removed"

echo "sensors-audio checks ok"
