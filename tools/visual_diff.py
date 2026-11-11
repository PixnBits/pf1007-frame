#!/usr/bin/env python3
"""Compare screenshot PNGs with the design references.

A pixel differs when any channel differs by more than 16.
Landscape files are compared with NN-name.png.
Portrait files are compared with NN-name-portrait.png.
kit.png and the other build-internal review renders are listed as
"skipped (review-only)". A design file that is missing otherwise is
"no reference".

Each compared line carries the raw differing-pixel count and the
percentage. The gate uses the raw count. A positive count, or a sheet
with no reference, fails unless that sheet is listed in
tests/visual-diff-allow.txt. The list may only shrink. A missing
screenshot directory fails. Review-only and removed sheets stay
successes. Nothing compared fails.

The process exits 1 on a gate failure.
"""

import os
import re
import sys

from PIL import Image

THRESH = 16

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ALLOW_PATH = os.path.join(ROOT, "tests", "visual-diff-allow.txt")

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


def diff_stats(a, b):
    if a.size != b.size:
        pixels = a.size[0] * a.size[1]
        other = b.size[0] * b.size[1]
        bad = pixels if pixels >= other else other
        if bad < 1:
            bad = 1
        return bad, bad, "size {} vs {}".format(a.size, b.size)
    pa = list(a.convert("RGB").getdata())
    pb = list(b.convert("RGB").getdata())
    bad = 0
    for ca, cb in zip(pa, pb):
        if abs(ca[0] - cb[0]) > THRESH or abs(ca[1] - cb[1]) > THRESH or abs(ca[2] - cb[2]) > THRESH:
            bad += 1
    return bad, len(pa), ""


def diff_line(tag, name, bad, total, note):
    pct = (100.0 * bad / total) if total else 100.0
    extra = (" " + note) if note else ""
    return "{}/{}  {} px  {:.2f}%{}".format(tag, name, bad, pct, extra)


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
            bad, total, note = diff_stats(Image.open(got), Image.open(ref))
            lines.append(diff_line(tag, name, bad, total, note))


def load_allow(path):
    keys = set()
    if not os.path.isfile(path):
        return keys
    with open(path, "r", encoding="utf-8") as f:
        for raw in f:
            line = raw.strip()
            if not line or line.startswith("#") or line.startswith("pin "):
                continue
            keys.add(line.split()[0])
    return keys


_PX = re.compile(r"(?:^|\s)([0-9]+) px(?:\s|$)")


def gate(lines, allow=None):
    if allow is None:
        allow = load_allow(ALLOW_PATH)
    compared = 0
    for line in lines:
        if line.startswith("missing "):
            return 1
        if " skipped (" in line:
            continue
        parts = line.split()
        key = parts[0] if parts else ""
        if " no reference " in line:
            if key not in allow:
                return 1
            continue
        match = _PX.search(line)
        if not match:
            continue
        compared += 1
        bad = int(match.group(1))
        if bad > 0 and key not in allow:
            return 1
    if compared == 0:
        return 1
    return 0


def _synth_pair(npx):
    base = Image.new("RGB", (1280, 800), (20, 30, 40))
    got = base.copy()
    if npx:
        px = got.load()
        for i in range(npx):
            x = 100 + i
            y = 100
            r, g, b = px[x, y]
            px[x, y] = (255 - r, 255 - g, 255 - b)
    bad, total, note = diff_stats(base, got)
    line = diff_line("night/1280x800", "qa-pixels.png", bad, total, note)
    return line, bad


def self_test():
    fails = []

    def check(name, cond):
        if not cond:
            fails.append(name)

    zero, bad0 = _synth_pair(0)
    check("zero-count", bad0 == 0)
    check("zero-gate", gate([zero], allow=set()) == 0)
    for npx in (10, 50):
        line, bad = _synth_pair(npx)
        check("count-{}".format(npx), bad == npx)
        check("rounded-{}".format(npx), " {} px ".format(npx) in " " + line and " 0.00%" in line)
        check("gate-{}".format(npx), gate([line], allow=set()) == 1)
    noref = "night/1280x800/qa-missing.png  no reference (qa-missing.png)"
    check("noref", gate([noref, zero], allow=set()) == 1)
    check(
        "noref-listed",
        gate([noref, zero], allow={"night/1280x800/qa-missing.png"}) == 0,
    )
    ten, _ = _synth_pair(10)
    check("listed-diff", gate([ten], allow={"night/1280x800/qa-pixels.png"}) == 0)
    check("missing-dir", gate(["missing out/screens/1280x800", zero], allow=set()) == 1)
    if fails:
        sys.stderr.write("visual_diff self-test failed: {}\n".format(", ".join(fails)))
        return 1
    sys.stdout.write("visual_diff self-test ok\n")
    return 0


def main(argv=None):
    if argv is None:
        argv = sys.argv[1:]
    if argv == ["--self-test"]:
        return self_test()
    if argv:
        sys.stderr.write("usage: visual_diff.py [--self-test]\n")
        return 2
    # DESIGN_DIR: design assets directory (env override)
    design = os.environ.get(
        "DESIGN_DIR", os.path.join(os.environ.get("HOME", os.path.expanduser("~")), "pf1007", "design", "first-boot-v6.8-full")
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
