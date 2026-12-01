#!/bin/sh
# Optional: when DESIGN_DIR exists and Pillow is importable, regenerate
# placeholder JPEGs and compare them to assets/screen-photos.
# Default builds and make test do not run this.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
DESIGN=${DESIGN_DIR:-}
if [ -z "$DESIGN" ] || [ ! -d "$DESIGN/placeholders" ]; then
    echo "skip check_placeholders: DESIGN_DIR missing"
    exit 0
fi
if ! python3 -c 'from PIL import Image' 2>/dev/null; then
    echo "skip check_placeholders: Pillow missing"
    exit 0
fi
if [ ! -x "$ROOT/out/bin/pf1007-prescale" ]; then
    echo "skip check_placeholders: pf1007-prescale missing"
    exit 0
fi
work=${TMPDIR:-/tmp}/pf-ph-check.$$
mkdir -p "$work"
trap 'rm -rf "$work"' EXIT
trap 'rm -rf "$work"; exit 130' INT
trap 'rm -rf "$work"; exit 143' TERM
trap 'rm -rf "$work"; exit 129' HUP
DESIGN_DIR=$DESIGN python3 - "$ROOT" "$DESIGN" "$work" << 'PY'
import os, subprocess, sys
from PIL import Image

root, design, work = sys.argv[1], sys.argv[2], sys.argv[3]
src = os.path.join(work, "src")
dst = os.path.join(work, "jpg")
os.makedirs(src)
os.makedirs(dst)
letters = {
    "A": ("photo-A.png", (1800, 1200), (180, 70, 40)),
    "B": ("photo-B.png", (1800, 1200), (40, 80, 150)),
    "C": ("photo-C.png", (1200, 1800), (30, 120, 80)),
}
for letter, (png, size, color) in letters.items():
    path = os.path.join(design, "placeholders", png)
    out = os.path.join(src, letter + ".jpg")
    if os.path.isfile(path):
        im = Image.open(path).convert("RGB")
    else:
        im = Image.new("RGB", size, color)
    im.save(out, "JPEG", quality=100)
subprocess.check_call([os.path.join(root, "out", "bin", "pf1007-prescale"), src, dst])
PY
fail=0
for f in A.land.jpg A.port.jpg B.land.jpg B.port.jpg C.land.jpg C.port.jpg; do
    if ! cmp -s "$work/jpg/$f" "$ROOT/assets/screen-photos/$f"; then
        echo "mismatch $f" >&2
        fail=1
    fi
done
if [ "$fail" -ne 0 ]; then
    echo "assets/screen-photos differ from DESIGN_DIR regen" >&2
    exit 1
fi
echo "check_placeholders ok"
