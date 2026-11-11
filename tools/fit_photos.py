#!/usr/bin/env python3
"""Write lossless XRGB copies of DESIGN_DIR/placeholders/fit/*.png.

The screenshot harness pastes out/fit-photos/{A,B,C}.{land,port}.rgb.
There is no JPEG encode. A missing or wrong-sized PNG exits 1.
"""

import os
import struct
import sys

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# DESIGN_DIR: design assets directory (env override)
DESIGN = os.environ.get(
    "DESIGN_DIR", os.path.join(os.environ.get("HOME", os.path.expanduser("~")), "pf1007", "design", "first-boot-v6.8-full")
)

# letter, kind, filename, width, height. Sizes are placeholders/fit/README.md.
SLOTS = (
    ("A", "land", "photo-A-land.png", 1200, 800),
    ("A", "port", "photo-A-port.png", 800, 533),
    ("B", "land", "photo-B-land.png", 1200, 800),
    ("B", "port", "photo-B-port.png", 800, 533),
    ("C", "land", "photo-C-land.png", 533, 800),
    ("C", "port", "photo-C-port.png", 800, 1200),
)


def fail(msg):
    sys.stderr.write("pf1007-screens: %s\n" % msg)
    return 1


def main():
    dst_dir = os.path.join(ROOT, "out", "fit-photos")
    os.makedirs(dst_dir, exist_ok=True)
    for letter, kind, name, want_w, want_h in SLOTS:
        src = os.path.join(DESIGN, "placeholders", "fit", name)
        if not os.path.isfile(src):
            return fail("missing placeholder PNG: %s" % src)
        im = Image.open(src)
        if im.size != (want_w, want_h):
            return fail(
                "placeholder PNG %s is %dx%d, want %dx%d"
                % (src, im.size[0], im.size[1], want_w, want_h)
            )
        if im.mode not in ("RGB", "RGBA"):
            return fail("placeholder PNG %s is %s, want RGB" % (src, im.mode))
        rgb = im.convert("RGB")
        if rgb.size != (want_w, want_h):
            return fail("placeholder PNG %s changed size" % src)
        # XRGB8888 memory order is B, G, R, 0xFF (pngwrite reads R from byte 2).
        r, g, b = rgb.split()
        xrgb = Image.merge("RGBA", (b, g, r, Image.new("L", rgb.size, 255)))
        raw = xrgb.tobytes()
        if len(raw) != want_w * want_h * 4:
            return fail("placeholder PNG %s has a short pixel buffer" % src)
        out = os.path.join(dst_dir, "%s.%s.rgb" % (letter, kind))
        tmp = out + ".tmp"
        with open(tmp, "wb") as f:
            f.write(struct.pack("<II", want_w, want_h))
            f.write(raw)
        os.replace(tmp, out)
        print("fit", name, "->", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
