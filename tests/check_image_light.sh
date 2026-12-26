#!/bin/sh
# Static checks for the LRADC light sensor. No Docker, no kernel build.
# Fails if speaker, amplifier, codec, or sound-tool pieces are present.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

fail() {
    echo "light: $*" >&2
    exit 1
}

count_exact() {
    grep -c -x -F "$1" "$2" || true
}

frag=$ROOT/image/kernel/pf1007.config
n=$(count_exact "CONFIG_PF1007_LRADC_LIGHT=y" "$frag")
[ "$n" = 1 ] || fail "fragment CONFIG_PF1007_LRADC_LIGHT count $n"
n=$(grep -c -F "CONFIG_PF1007_LRADC_LIGHT" "$frag" || true)
[ "$n" = 1 ] || fail "fragment CONFIG_PF1007_LRADC_LIGHT mentions $n"
if grep -F -q "CONFIG_SND_" "$frag"; then
    fail "fragment sets a CONFIG_SND_ symbol"
fi

series=$ROOT/image/kernel/patches/series
python3 - "$series" << 'PY' || fail "series order"
import sys
allowed = [
    "jadard-jd9365da-h3.patch",
    "dts-makefile.patch",
    "pf1007-mmc-rw-release.patch",
    "pf1007-lradc-light.patch",
]
got = []
for line in open(sys.argv[1]):
    line = line.strip()
    if not line or line.startswith("#"):
        continue
    got.append(line)
if got != allowed:
    raise SystemExit("series lines: %r" % (got,))
PY
lightp=$ROOT/image/kernel/patches/pf1007-lradc-light.patch
[ -s "$lightp" ] || fail "missing light patch"
grep -F -q "CONFIG_PF1007_LRADC_LIGHT" "$lightp" || fail "patch missing config symbol"
grep -F -q "pf1007,a33-lradc-light" "$lightp" || fail "patch missing compatible"
grep -F -q "pf1007-lradc-light" "$lightp" || fail "patch missing driver name"
for name in pf1007-simple-amplifier-order.patch pf1007-speaker-defaults.patch \
    pf1007-sun8i-codec-analog-hp-diff.patch; do
    if [ -e "$ROOT/image/kernel/patches/$name" ]; then
        fail "audio patch present: $name"
    fi
    if grep -F -q "$name" "$series"; then
        fail "series names $name"
    fi
done

dtsi=$ROOT/image/kernel/dts/pf1007-lradc-light.dtsi
[ -s "$dtsi" ] || fail "missing light dtsi"
n=$(count_exact "$(printf '\tcompatible = "pf1007,a33-lradc-light";')" "$dtsi")
[ "$n" = 1 ] || fail "lradc compatible count $n"
n=$(count_exact "$(printf '\tstatus = "okay";')" "$dtsi")
[ "$n" = 1 ] || fail "lradc status okay count $n"
grep -F -q '&lradc' "$dtsi" || fail "dtsi missing &lradc"
if [ -e "$ROOT/image/kernel/dts/pf1007-sensors-audio.dtsi" ]; then
    fail "combined sensors-audio dtsi present"
fi
blind=$ROOT/image/kernel/dts/sun8i-a33-pf1007-blindAM.dts
n=$(count_exact '#include "pf1007-lradc-light.dtsi"' "$blind")
[ "$n" = 1 ] || fail "blindAM include count $n"
python3 - "$ROOT" << 'PY' || fail "audio dts text"
import pathlib, sys
root = pathlib.Path(sys.argv[1])
forbidden = [
    "simple-audio-amplifier",
    "audio-amplifier",
    "speaker_amp",
    "pf1007,speaker",
    "Speaker Amp",
    "&codec",
    "&codec_analog",
    "&dai",
    "&sound",
    "pf1007-sensors-audio.dtsi",
]
bad = []
for path in sorted((root / "image/kernel/dts").rglob("*")):
    if not path.is_file():
        continue
    text = path.read_text(errors="replace")
    for item in forbidden:
        if item in text:
            bad.append("%s: %s" % (path.relative_to(root), item))
if bad:
    raise SystemExit("\n".join(bad))
PY

grep -F -q 'cp -a /src/image/kernel/dts/.' "$ROOT/image/kbuild-patch.sh" \
    || fail "kbuild-patch does not copy the dts directory"
grep -F -q 'image/kernel/dts/*' "$ROOT/image/kbuild.sh" \
    || fail "kbuild stamp misses image/kernel/dts/*"

[ -s "$ROOT/docs/LIGHT-SENSOR.md" ] || fail "missing docs/LIGHT-SENSOR.md"
grep -F -q 'pf1007-lradc-light' "$ROOT/docs/LIGHT-SENSOR.md" \
    || fail "light doc missing sensor name"
grep -F -q 'docs/LIGHT-SENSOR.md' "$ROOT/CONTRIBUTING.md" \
    || fail "CONTRIBUTING does not point at the light doc"
grep -F -q '/usr/bin/pf-hw-test' "$ROOT/docs/BUILD-IMAGE.md" \
    || fail "BUILD-IMAGE misses pf-hw-test"
if [ -e "$ROOT/docs/SENSORS-AUDIO.md" ] || [ -e "$ROOT/docs/plans/81-speaker-defaults.md" ]; then
    fail "sound doc present"
fi

if [ -e "$ROOT/tools/dev/pf1007-snd.c" ]; then
    fail "pf1007-snd.c present"
fi
if [ -e "$ROOT/tests/dev/test_pf1007_snd.sh" ]; then
    fail "test_pf1007_snd.sh present"
fi
if grep -F -q 'pf1007-snd' "$ROOT/Makefile"; then
    fail "Makefile names pf1007-snd"
fi
if grep -F -q 'pf1007-snd' "$ROOT/tests/fw/lib.sh"; then
    fail "fw lib stubs pf1007-snd"
fi
if grep -F -q 'pf1007-snd' "$ROOT/image/initramfs/gen.sh"; then
    fail "gen.sh names pf1007-snd"
fi
for needle in './tests/check_image_light.sh' './tests/dev/test_pf_hw_test.sh' \
    './tools/check_light_mutations.sh'; do
    grep -F -q "$needle" "$ROOT/Makefile" || fail "Makefile misses $needle"
done

hw=$ROOT/tools/dev/pf-hw-test.sh
[ -s "$hw" ] || fail "missing pf-hw-test"
n=$(grep -c -F 'if [ "$_n" -gt 63 ]; then' "$hw" || true)
[ "$n" = 1 ] || fail "light range check count $n"
for cmd in light light-watch; do
    grep -E -q "^[[:space:]]*${cmd}\\)" "$hw" || fail "missing command $cmd"
done
for cmd in tone diag amp mute; do
    if grep -E -q "^[[:space:]]*${cmd}\\)" "$hw"; then
        fail "sound command present: $cmd"
    fi
done
if grep -F -e 'pf1007-snd' -e 'PF_SND_BIN' "$hw" >/dev/null; then
    fail "pf-hw-test references a sound helper"
fi

list_in=$ROOT/image/initramfs/list.txt.in
if grep -F -e 'pf1007-snd' -e 'pf-hw-test' "$list_in" >/dev/null; then
    fail "list.txt.in names a dev-console tool"
fi
n=$(grep -c -F 'file /usr/bin/pf-hw-test tools/dev/pf-hw-test.sh 755 0 0' \
    "$ROOT/image/initramfs/gen.sh" || true)
[ "$n" = 1 ] || fail "gen.sh pf-hw-test count $n"
python3 - "$ROOT/image/initramfs/gen.sh" << 'PY' || fail "dev console gate"
import sys
text = open(sys.argv[1]).read().splitlines()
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
    raise SystemExit("dev file line is not inside PF_DEV_CONSOLE")
end = None
for i in range(start + 1, len(text)):
    if text[i] == "fi":
        end = i
        break
if end is None or not (start < gi[0] < end):
    raise SystemExit("dev console block is not closed")
hits = [i for i, line in enumerate(text) if hw in line]
inside = [i for i in hits if start < i < end]
if hits != inside or len(hits) != 1:
    raise SystemExit("pf-hw-test line is not gated")
PY

run_gen() {
    flag=$1
    dest=$2
    log=$(mktemp)
    pf_tmp_register "$log"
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
pf_tmp_register "$rel"
dev=$(mktemp -d)
pf_tmp_register "$dev"
run_gen 0 "$rel"
run_gen 1 "$dev"

if grep -F -e 'pf1007-snd' -e 'pf-hw-test' "$rel/initramfs/list.txt" >/dev/null; then
    fail "release cpio list names a dev-console tool"
fi
if grep -F -q 'pf1007-snd' "$dev/initramfs/list.txt"; then
    fail "dev cpio list names pf1007-snd"
fi
hw_n=$(grep -c -F '/usr/bin/pf-hw-test ' "$dev/initramfs/list.txt" || true)
[ "$hw_n" = 1 ] || fail "dev list pf-hw-test count $hw_n"
grep -F -q "file /usr/bin/pf-hw-test tools/dev/pf-hw-test.sh 755 0 0" \
    "$dev/initramfs/list.txt" || fail "dev list hw line"

marker='#@@PF_DEV_CONSOLE@@'
grep -x -F -q "$marker" "$ROOT/image/initramfs/init" || fail "init template lost its marker"
grep -v -x -F "$marker" "$ROOT/image/initramfs/init" > "$rel/expect-init"
cmp -s "$rel/expect-init" "$rel/initramfs/init" \
    || fail "release init is not the template with the marker removed"

echo "light checks ok"
