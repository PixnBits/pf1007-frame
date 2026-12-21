#!/bin/sh
# Fragment file checks always. The built .config check runs when image-kernel
# sets PF_CHECK_BUILT_CONFIG=1 (after olddefconfig, and again after the build).
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
export PF_ROOT=$ROOT
python3 - << 'PY'
import os, re, sys
from pathlib import Path

root = Path(os.environ["PF_ROOT"])
frag_path = root / "image/kernel/pf1007.config"
ref_path = root / "image/kernel/linux-AM.config"
built_path = root / "out/build/linux/.config"
text = frag_path.read_text().splitlines()
silead = [ln for ln in text if ln.startswith("CONFIG_TOUCHSCREEN_SILEAD=") or ln.startswith("# CONFIG_TOUCHSCREEN_SILEAD ")]
if silead != ["CONFIG_TOUCHSCREEN_SILEAD=m"]:
    sys.exit("fragment SILEAD lines: %r" % (silead,))
rewritten = []
for ln in text:
    if ln == "CONFIG_TOUCHSCREEN_SILEAD=m":
        rewritten.append("CONFIG_TOUCHSCREEN_SILEAD=y")
    else:
        rewritten.append(ln)
if "CONFIG_TOUCHSCREEN_SILEAD=m" in rewritten or rewritten.count("CONFIG_TOUCHSCREEN_SILEAD=y") != 1:
    sys.exit("PF_SILEAD=y rewrite did not yield a single =y line")

# Sensors and speaker fragment. Each line is exactly one =y, never =m.
# SIMPLE_CARD selects SIMPLE_CARD_UTILS at olddefconfig; that fourth symbol
# is not in the fragment. linux-AM.config stays the old reference, so a
# built .config may differ from it only by the four symbols below.
FRAG_Y = (
    "CONFIG_PF1007_LRADC_LIGHT",
    "CONFIG_SND_SIMPLE_CARD",
    "CONFIG_SND_SOC_SIMPLE_AMPLIFIER",
)
for key in FRAG_Y:
    hits = [ln for ln in text if key in ln]
    if hits != [key + "=y"]:
        sys.exit("fragment %s lines: %r" % (key, hits))

# Built .config must be =y. The reference must not set them (absent or
# "is not set"). Any other non-toolchain difference is still a failure.
EXPECTED_DELTA = {
    "CONFIG_PF1007_LRADC_LIGHT": "CONFIG_PF1007_LRADC_LIGHT=y",
    "CONFIG_SND_SIMPLE_CARD": "CONFIG_SND_SIMPLE_CARD=y",
    "CONFIG_SND_SIMPLE_CARD_UTILS": "CONFIG_SND_SIMPLE_CARD_UTILS=y",
    "CONFIG_SND_SOC_SIMPLE_AMPLIFIER": "CONFIG_SND_SOC_SIMPLE_AMPLIFIER=y",
}

def ref_unset(k, refmap):
    got = refmap.get(k)
    return got is None or got == "# %s is not set" % k

def parse(path):
    d = {}
    for line in Path(path).read_text().splitlines():
        if line.startswith("CONFIG_") and "=" in line:
            d[line.split("=", 1)[0]] = line
        elif line.startswith("# CONFIG_") and line.endswith(" is not set"):
            d[line.split()[1]] = line
    return d

# Built .config must compile the playback chain and the light driver in.
# =m is a failure even when the reference matches, because the PCM node and
# the sensor have to exist with no module load. OSS is not part of the chain.
BUILTIN_Y = (
    "CONFIG_SND",
    "CONFIG_SND_SOC",
    "CONFIG_SND_SUN8I_CODEC",
    "CONFIG_SND_SUN8I_CODEC_ANALOG",
    "CONFIG_SND_SUN4I_I2S",
    "CONFIG_SND_SUN8I_ADDA_PR_REGMAP",
    "CONFIG_SND_DMAENGINE_PCM",
    "CONFIG_SND_SOC_GENERIC_DMAENGINE_PCM",
    "CONFIG_DMA_SUN6I",
    "CONFIG_PF1007_LRADC_LIGHT",
    "CONFIG_SND_SIMPLE_CARD",
    "CONFIG_SND_SIMPLE_CARD_UTILS",
    "CONFIG_SND_SOC_SIMPLE_AMPLIFIER",
)

def ignored(k):
    if "LOCALVERSION" in k:
        return False
    if k in {
        "CONFIG_CC_VERSION_TEXT", "CONFIG_GCC_VERSION", "CONFIG_CLANG_VERSION",
        "CONFIG_AS_VERSION", "CONFIG_LD_VERSION", "CONFIG_LLD_VERSION",
        "CONFIG_PAHOLE_VERSION", "CONFIG_TOOLS_SUPPORT_RELR",
    }:
        return True
    if k.startswith("CONFIG_RUST"):
        return True
    if re.match(r"CONFIG_(CC|AS|LD|LLD|GCC|CLANG)_(IS|HAS|CAN|NO|ASM)_", k):
        return True
    if "_VERSION" in k:
        return True
    return False

if os.environ.get("PF_CHECK_BUILT_CONFIG") != "1":
    print("fragment ok")
    sys.exit(0)
if not built_path.is_file():
    sys.exit("built config missing: %s" % built_path)
ref = parse(ref_path)
got = parse(built_path)
silead_mode = os.environ.get("PF_SILEAD", "m")
bad = []
tool = []
for k in sorted(set(ref) | set(got)):
    if k == "CONFIG_TOUCHSCREEN_SILEAD" and silead_mode == "m":
        if got.get(k) != "CONFIG_TOUCHSCREEN_SILEAD=m":
            bad.append((k, ref.get(k), got.get(k)))
        continue
    if k in BUILTIN_Y and got.get(k) != k + "=y":
        bad.append((k, ref.get(k), got.get(k)))
        continue
    if k in EXPECTED_DELTA:
        if got.get(k) != EXPECTED_DELTA[k] or not ref_unset(k, ref):
            bad.append((k, ref.get(k), got.get(k)))
        continue
    if ignored(k):
        if ref.get(k) != got.get(k):
            tool.append((k, ref.get(k), got.get(k)))
        continue
    if ref.get(k) != got.get(k):
        bad.append((k, ref.get(k), got.get(k)))
diff_path = root / "out/build/linux.config-toolchain.diff"
diff_path.parent.mkdir(parents=True, exist_ok=True)
lines = []
for k, rv, gv in tool:
    lines.append("REF %s" % rv)
    lines.append("GOT %s" % gv)
diff_path.write_text(("\n".join(lines) + "\n") if lines else "no toolchain diff\n")
print("toolchain diff lines %d" % len(tool))
if bad:
    print("non-toolchain config diff:", file=sys.stderr)
    for k, rv, gv in bad:
        print(" REF %s" % rv, file=sys.stderr)
        print(" GOT %s" % gv, file=sys.stderr)
    sys.exit(1)
print("built config ok")
PY
