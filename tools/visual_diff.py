#!/usr/bin/env python3
"""Compare screenshot PNGs with the design references.

A pixel differs when any channel differs by more than 16.
Landscape files are compared with NN-name.png.
Portrait files are compared with NN-name-portrait.png.
Missing references are skipped (kit.png has none).
"""

import os
import sys

from PIL import Image

THRESH = 16


def portrait_name(name):
    base, ext = os.path.splitext(name)
    return base + "-portrait" + ext


def diff_ratio(a, b):
    if a.size != b.size:
        return 1.0, "size {} vs {}".format(a.size, b.size)
    pa = list(a.convert("RGB").getdata())
    pb = list(b.convert("RGB").getdata())
    bad = 0
    for ca, cb in zip(pa, pb):
        if abs(ca[0] - cb[0]) > THRESH or abs(ca[1] - cb[1]) > THRESH or abs(ca[2] - cb[2]) > THRESH:
            bad += 1
    return bad / float(len(pa)), ""


def compare_tree(out_root, design, label, lines):
    pairs = [
        ("1280x800", False),
        ("800x1280", True),
    ]
    for folder, portrait in pairs:
        src = os.path.join(out_root, folder)
        tag = "{}/{}".format(label, folder) if label else folder
        if not os.path.isdir(src):
            lines.append("missing {}".format(src))
            continue
        for name in sorted(os.listdir(src)):
            if not name.endswith(".png"):
                continue
            if (name.endswith("-upper.png") or name.endswith("-caps.png") or
                    name.endswith("-hold-bottom.png") or name.endswith("-press-pipe.png")):
                continue
            ref_name = portrait_name(name) if portrait else name
            ref = os.path.join(design, ref_name)
            got = os.path.join(src, name)
            if not os.path.isfile(ref):
                lines.append("{}/{}  no reference ({})".format(tag, name, ref_name))
                continue
            ratio, note = diff_ratio(Image.open(got), Image.open(ref))
            extra = " " + note if note else ""
            lines.append("{}/{}  {:.2f}%{}".format(tag, name, ratio * 100.0, extra))


def main():
    design = os.environ.get(
        "DESIGN_DIR", os.path.expanduser("~/pf1007/design/first-boot-v6.6")
    )
    lines = []
    compare_tree(os.path.join("out", "screens"), design, "night", lines)
    compare_tree(os.path.join("out", "screens-day"), os.path.join(design, "day"), "day", lines)
    os.makedirs("out", exist_ok=True)
    text = "\n".join(lines) + ("\n" if lines else "")
    with open("out/diff.txt", "w", encoding="utf-8") as f:
        f.write(text)
    sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
