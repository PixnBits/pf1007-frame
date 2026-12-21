#!/bin/sh
# installer-rw and emmc enable mmc2 without DDR. blindAM leaves mmc2 disabled.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
DTS=$ROOT/image/kernel/dts
fail() {
    printf '%s\n' "test_dts: $*" >&2
    exit 1
}

for f in \
    sun8i-a33-pf1007-installer-rw.dts \
    sun8i-a33-pf1007-emmc.dts \
    sun8i-a33-pf1007-blindAM.dts
do
    if [ ! -f "$DTS/$f" ]; then
        fail "missing $f"
    fi
done

python3 - "$DTS" << 'PY'
import os, re, sys
dts = sys.argv[1]

def read_node(path, seen):
    props = []
    if path in seen:
        return props
    seen.add(path)
    text = open(path, encoding="utf-8", errors="replace").read()
    for inc in re.findall(r'#include\s+"([^"]+)"', text):
        child = os.path.join(os.path.dirname(path), inc)
        if os.path.isfile(child):
            props.extend(read_node(child, seen))
    # Last &mmc2 block in this file wins over includes, property by property.
    blocks = re.findall(r'&mmc2\s*\{([^}]*)\}', text, re.S)
    if blocks:
        body = blocks[-1]
        for line in body.splitlines():
            line = line.split("/*", 1)[0].strip().rstrip(";")
            if not line or line.startswith("//") or line.startswith("*"):
                continue
            props.append(line)
    return props

def merged(name):
    return read_node(os.path.join(dts, name), set())

def has(props, needle):
    return any(needle in p for p in props)

def status(props):
    got = None
    for p in props:
        if p.startswith("status"):
            got = p
    return got

for name in ("sun8i-a33-pf1007-installer-rw.dts", "sun8i-a33-pf1007-emmc.dts"):
    props = merged(name)
    if status(props) != 'status = "okay"':
        sys.exit("%s status %s" % (name, status(props)))
    if not has(props, "pf1007,no-ddr"):
        sys.exit("%s missing no-ddr" % name)
    if not has(props, "bus-width = <4>"):
        sys.exit("%s bus-width" % name)
    if not has(props, "non-removable"):
        sys.exit("%s non-removable" % name)
    if has(props, "force-ro") or has(props, "mmc-ddr") or has(props, "mmc-hs200"):
        sys.exit("%s has ddr or force-ro" % name)
    raw = open(os.path.join(dts, name), encoding="utf-8").read()
    if "&mmc0" in raw and "force-ro" in raw:
        sys.exit("%s touches mmc0" % name)

blind = merged("sun8i-a33-pf1007-blindAM.dts")
if status(blind) != 'status = "disabled"':
    sys.exit("blindAM mmc2 %s" % status(blind))
print("dts-ok")
PY

echo "test_dts ok"
