#!/usr/bin/env python3
"""Turn the design placeholders into pre-scaled JPEG renditions.

The frame and the simulator decode out/screen-photos/{A,B,C}.{land,port}.jpg
for --screen. make screenshots does not use this script: it pastes
placeholders/fit/*.png. If the design PNGs are missing, solid stand-ins of
the same sizes are used.
"""

import os
import subprocess
import sys

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# DESIGN_DIR: design assets directory (env override)
DESIGN = os.environ.get(
    "DESIGN_DIR", os.path.join(os.environ.get("HOME", os.path.expanduser("~")), "pf1007", "design", "first-boot-v6.8-full")
)

LETTERS = {
    "A": ("photo-A.png", (1800, 1200), (180, 70, 40)),
    "B": ("photo-B.png", (1800, 1200), (40, 80, 150)),
    "C": ("photo-C.png", (1200, 1800), (30, 120, 80)),
}


def main():
    src = os.path.join(ROOT, "out", "screen-src")
    dst = os.path.join(ROOT, "out", "screen-photos")
    os.makedirs(src, exist_ok=True)
    os.makedirs(dst, exist_ok=True)
    for letter, (png, size, color) in LETTERS.items():
        path = os.path.join(DESIGN, "placeholders", png)
        out = os.path.join(src, letter + ".jpg")
        if os.path.isfile(path):
            im = Image.open(path).convert("RGB")
        else:
            im = Image.new("RGB", size, color)
        im.save(out, "JPEG", quality=100)
    exe = os.path.join(ROOT, "out", "bin", "pf1007-prescale")
    subprocess.check_call([exe, src, dst])


if __name__ == "__main__":
    sys.exit(main())
