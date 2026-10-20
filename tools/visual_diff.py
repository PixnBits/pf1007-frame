#!/usr/bin/env python3
"""Compare screenshot PNGs with the design references.

A pixel differs when any channel differs by more than 16.
Landscape files are compared with NN-name.png.
Portrait files are compared with NN-name-portrait.png.
kit.png and the other build-internal review renders are listed as
"skipped (review-only)". A design file that is missing otherwise is
"no reference".

The process exits 1 when a screenshot directory is missing, a sheet has
no reference, any compared percentage is above 0, or nothing was compared.
Review-only and removed sheets stay successes.
"""

import os
import re
import sys

from PIL import Image

THRESH = 16

# Emitted by the screenshot harness for review. The v6.6 package has no sheet for these.
REVIEW_SUFFIXES = (
    "-upper.png",
    "-caps.png",
    "-hold-bottom.png",
    "-press-pipe.png",
)


def portrait_name(name):
    base, ext = os.path.splitext(name)
    return base + "-portrait" + ext


# Google Photos was removed. The design package still has this sheet.
REMOVED = ("06g-google-link.png",)


def review_only(name):
    if name == "kit.png":
        return True
    for suf in REVIEW_SUFFIXES:
        if name.endswith(suf):
            return True
    return False


def removed_screen(name):
    return name in REMOVED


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
            if review_only(name):
                lines.append("{}/{}  skipped (review-only)".format(tag, name))
                continue
            if removed_screen(name):
                lines.append("{}/{}  skipped (removed)".format(tag, name))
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


_PCT = re.compile(r"([0-9]+(?:\.[0-9]+)?)%")


def gate(lines):
    compared = 0
    for line in lines:
        if line.startswith("missing ") or " no reference " in line:
            return 1
        if " skipped (" in line:
            continue
        match = _PCT.search(line)
        if not match:
            continue
        compared += 1
        if float(match.group(1)) > 0:
            return 1
    if compared == 0:
        return 1
    return 0


def main():
    design = os.environ.get(
        "DESIGN_DIR", os.path.expanduser("~/pf1007/design/first-boot-v6.8-full")
    )
    lines = []
    compare_tree(os.path.join("out", "screens"), design, "night", lines)
    compare_tree(os.path.join("out", "screens-day"), os.path.join(design, "day"), "day", lines)
    # Say so even when the screenshot harness no longer emits the file.
    for label, folder in (
        ("night", "1280x800"),
        ("night", "800x1280"),
        ("day", "1280x800"),
        ("day", "800x1280"),
    ):
        for name in REMOVED:
            note = "{}/{}/{}  skipped (removed)".format(label, folder, name)
            if note not in lines:
                lines.append(note)
    os.makedirs("out", exist_ok=True)
    text = "\n".join(lines) + ("\n" if lines else "")
    with open("out/diff.txt", "w", encoding="utf-8") as f:
        f.write(text)
    sys.stdout.write(text)
    return gate(lines)


if __name__ == "__main__":
    sys.exit(main())
