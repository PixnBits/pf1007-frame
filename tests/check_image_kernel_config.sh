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

# Light sensor fragment. Exactly one =y. =m is a failure. Sound symbols
# are not part of this tree.
FRAG_Y = (
    "CONFIG_PF1007_LRADC_LIGHT",
)
for key in FRAG_Y:
    hits = [ln for ln in text if key in ln]
    if hits != [key + "=y"]:
        sys.exit("fragment %s lines: %r" % (key, hits))
snd = [ln for ln in text if "CONFIG_SND_" in ln]
if snd:
    sys.exit("fragment must not set sound symbols: %r" % (snd,))

def parse(path):
    d = {}
    for line in Path(path).read_text().splitlines():
        if line.startswith("CONFIG_") and "=" in line:
            d[line.split("=", 1)[0]] = line
        elif line.startswith("# CONFIG_") and line.endswith(" is not set"):
            d[line.split()[1]] = line
    return d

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
# The light symbol is out of tree, so the reference does not set it.
# An absent built line is still a failure.
EXPECTED_DELTA = {
    "CONFIG_PF1007_LRADC_LIGHT": "CONFIG_PF1007_LRADC_LIGHT=y",
}

def ref_unset(k, refmap):
    gotv = refmap.get(k)
    return gotv is None or gotv == "# %s is not set" % k

silead_mode = os.environ.get("PF_SILEAD", "m")
bad = []
tool = []
for key, line in EXPECTED_DELTA.items():
    if got.get(key) != line or not ref_unset(key, ref):
        bad.append((key, ref.get(key), got.get(key)))
for k in sorted(set(ref) | set(got)):
    if k in EXPECTED_DELTA:
        continue
    if k == "CONFIG_TOUCHSCREEN_SILEAD" and silead_mode == "m":
        if got.get(k) != "CONFIG_TOUCHSCREEN_SILEAD=m":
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
