#!/bin/sh
# Each mutation must make a light-only check fail. No Docker.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

total=0
caught=0
survived=0
work=

cleanup() {
    if [ -n "${work}" ] && [ -d "${work}" ]; then
        rm -rf "$work"
    fi
}

prepare() {
    cleanup
    work=$(mktemp -d)
    pf_tmp_register "$work"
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

if kind == "lradc-typo":
    rewrite("image/kernel/dts/pf1007-lradc-light.dtsi",
            lambda t: once(t, "pf1007,a33-lradc-light", "pf1007,a33-lradc-lite"))
elif kind == "drop-patch":
    rewrite("image/kernel/patches/series",
            lambda t: once(t, "pf1007-lradc-light.patch\n", ""))
elif kind == "drop-config":
    rewrite("image/kernel/pf1007.config",
            lambda t: once(t, "CONFIG_PF1007_LRADC_LIGHT=y\n", ""))
elif kind == "frag-m":
    rewrite("image/kernel/pf1007.config",
            lambda t: once(t, "CONFIG_PF1007_LRADC_LIGHT=y\n",
                           "CONFIG_PF1007_LRADC_LIGHT=m\n"))
elif kind == "light-range":
    rewrite("tools/dev/pf-hw-test.sh",
            lambda t: once(t, 'if [ "$_n" -gt 63 ]; then', "if false; then"))
elif kind == "ungated":
    def move(text):
        lines = text.splitlines(keepends=True)
        hw_i = next(i for i, line in enumerate(lines) if "file /usr/bin/pf-hw-test" in line)
        if lines[hw_i + 1].strip() != "fi":
            raise SystemExit("dev block shape")
        hw = lines[hw_i]
        del lines[hw_i]
        if lines[hw_i].strip() != "fi":
            raise SystemExit("fi not where expected")
        lines.insert(hw_i + 1, hw)
        return "".join(lines)
    rewrite("image/initramfs/gen.sh", move)
elif kind == "list-hw":
    def add(text):
        if not text.endswith("\n"):
            text += "\n"
        return text + "file /usr/bin/pf-hw-test tools/dev/pf-hw-test.sh 755 0 0\n"
    rewrite("image/initramfs/list.txt.in", add)
elif kind == "list-snd":
    def add(text):
        if not text.endswith("\n"):
            text += "\n"
        return text + "file /usr/bin/pf1007-snd out/frame/pf1007-snd 755 0 0\n"
    rewrite("image/initramfs/list.txt.in", add)
elif kind == "drop-include":
    rewrite("image/kernel/dts/sun8i-a33-pf1007-blindAM.dts",
            lambda t: once(t, '#include "pf1007-lradc-light.dtsi"\n', ""))
elif kind == "drop-okay":
    rewrite("image/kernel/dts/pf1007-lradc-light.dtsi",
            lambda t: once(t, "\tstatus = \"okay\";\n", ""))
elif kind == "drop-hw":
    rewrite("image/initramfs/gen.sh",
            lambda t: once(t,
                           '    echo "file /usr/bin/pf-hw-test tools/dev/pf-hw-test.sh 755 0 0" >> "$list_work"\n',
                           ""))
elif kind == "add-simple-card":
    rewrite("image/kernel/pf1007.config",
            lambda t: once(t, "CONFIG_PF1007_LRADC_LIGHT=y\n",
                           "CONFIG_PF1007_LRADC_LIGHT=y\nCONFIG_SND_SIMPLE_CARD=y\n"))
elif kind == "add-audio-patch":
    rewrite("image/kernel/patches/series",
            lambda t: once(t, "pf1007-lradc-light.patch\n",
                           "pf1007-lradc-light.patch\npf1007-sun8i-codec-analog-hp-diff.patch\n"))
elif kind == "add-amp-node":
    def add(text):
        node = (
            "\tspeaker_amp: audio-amplifier {\n"
            "\t\tcompatible = \"simple-audio-amplifier\";\n"
            "\t};\n"
        )
        return text + node
    rewrite("image/kernel/dts/pf1007-lradc-light.dtsi", add)
elif kind == "add-tone":
    rewrite("tools/dev/pf-hw-test.sh",
            lambda t: once(t, "    light)\n",
                       "    tone)\n        echo tone\n        ;;\n    light)\n"))
elif kind == "add-diag":
    rewrite("tools/dev/pf-hw-test.sh",
            lambda t: once(t, "    light)\n",
                       "    diag)\n        echo diag\n        ;;\n    light)\n"))
elif kind == "add-amp-cmd":
    rewrite("tools/dev/pf-hw-test.sh",
            lambda t: once(t, "    light)\n",
                       "    amp)\n        echo amp\n        ;;\n    light)\n"))
elif kind == "pack-snd":
    rewrite("image/initramfs/gen.sh",
            lambda t: once(t,
                           '    echo "file /usr/bin/pf-hw-test tools/dev/pf-hw-test.sh 755 0 0" >> "$list_work"\n',
                           '    echo "file /usr/bin/pf-hw-test tools/dev/pf-hw-test.sh 755 0 0" >> "$list_work"\n'
                           '    echo "file /usr/bin/pf1007-snd ${PF_FRAME_DIR:-out/frame}/pf1007-snd 755 0 0" >> "$list_work"\n'))
elif kind == "add-snd-src":
    path = work / "tools/dev/pf1007-snd.c"
    if path.exists():
        raise SystemExit("pf1007-snd.c already present")
    path.write_text("int main(void) { return 0; }\n")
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
    pf_tmp_register "$log"
    set +e
    "$work/$test_rel" >"$log" 2>&1
    rc=$?
    set -e
    if [ "$rc" -eq 0 ]; then
        survived=$((survived + 1))
        printf '%s | survived\n' "$name"
        tail -n 40 "$log" >&2 || true
    else
        caught=$((caught + 1))
        printf '%s | caught\n' "$name"
    fi
    rm -f "$log"
    cleanup
    work=
}

expect_fail "lradc compatible typo" lradc-typo tests/check_image_light.sh
expect_fail "drop light patch" drop-patch tests/check_image_light.sh
expect_fail "drop light config" drop-config tests/check_image_light.sh
expect_fail "light config =m" frag-m tests/check_image_kernel_config.sh
expect_fail "light config =m (light check)" frag-m tests/check_image_light.sh
expect_fail "light range check removed" light-range tests/dev/test_pf_hw_test.sh
expect_fail "hw-test line not gated" ungated tests/check_image_light.sh
expect_fail "pf-hw-test in list.txt.in" list-hw tests/check_image_light.sh
expect_fail "pf1007-snd in list.txt.in" list-snd tests/check_image_light.sh
expect_fail "drop blindAM include" drop-include tests/check_image_light.sh
expect_fail "drop lradc status" drop-okay tests/check_image_light.sh
expect_fail "drop pf-hw-test pack line" drop-hw tests/check_image_light.sh
expect_fail "add CONFIG_SND_SIMPLE_CARD" add-simple-card tests/check_image_light.sh
expect_fail "add CONFIG_SND_SIMPLE_CARD (kernel config)" add-simple-card tests/check_image_kernel_config.sh
expect_fail "add audio patch to series" add-audio-patch tests/check_image_light.sh
expect_fail "add amplifier dts node" add-amp-node tests/check_image_light.sh
expect_fail "add tone command" add-tone tests/dev/test_pf_hw_test.sh
expect_fail "add diag command" add-diag tests/dev/test_pf_hw_test.sh
expect_fail "add amp command" add-amp-cmd tests/check_image_light.sh
expect_fail "pack pf1007-snd" pack-snd tests/check_image_light.sh
expect_fail "add pf1007-snd.c" add-snd-src tests/check_image_light.sh

printf '%s/%s caught\n' "$caught" "$total"
[ "$survived" -eq 0 ]
[ "$caught" -eq "$total" ]
