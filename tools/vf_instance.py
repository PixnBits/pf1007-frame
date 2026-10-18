#!/usr/bin/env python3
"""Cut one static instance from a variable font.

fontTools.varLib.instancer pins every axis. Hint tables are removed so the
instance file stays unhinted: no ttfautohint and no hint bytecode. fonts.sh
passes that file to lv_font_conv with --autohint-strong. The source file
is not modified.
"""
import sys

from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

HINT_TABLES = ("fpgm", "prep", "cvt ", "gasp", "hdmx", "LTSH", "VDMX")


def main():
    if len(sys.argv) < 4:
        sys.stderr.write("usage: vf_instance.py SRC DST axis=value...\n")
        return 1
    src, dst = sys.argv[1], sys.argv[2]
    axes = {}
    for arg in sys.argv[3:]:
        key, value = arg.split("=", 1)
        axes[key] = float(value)
    font = TTFont(src)
    inst = instantiateVariableFont(font, axes, inplace=False, static=True)
    if "fvar" in inst or "gvar" in inst:
        sys.stderr.write("instance is still variable: %s\n" % dst)
        return 1
    for tag in HINT_TABLES:
        if tag in inst:
            del inst[tag]
    if "glyf" in inst:
        for glyph in inst["glyf"].glyphs.values():
            program = getattr(glyph, "program", None)
            if program is not None and getattr(program, "bytecode", None):
                program.bytecode = b""
    if "maxp" in inst and hasattr(inst["maxp"], "maxSizeOfInstructions"):
        inst["maxp"].maxSizeOfInstructions = 0
    inst.save(dst)
    desc = " ".join("%s=%s" % (key, axes[key]) for key in sorted(axes))
    sys.stdout.write("instance %s %s\n" % (dst, desc))
    return 0


if __name__ == "__main__":
    sys.exit(main())
