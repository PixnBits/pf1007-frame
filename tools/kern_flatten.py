#!/usr/bin/env python3
"""Flatten GPOS 'kern' pair adjustments into a legacy kern table.

lv_font_conv 1.5.3 (opentype.js) ignores GPOS, and if GPOS is still present it
prefers that empty result over a legacy kern table. PairPos format 1 and 2,
including Extension (lookup type 9), become one format-0 kern subtable limited
to the glyphs of the character subset. The pinned source TTF is never written.
"""
import sys

from fontTools.ttLib import TTFont, newTable
from fontTools.ttLib.tables._k_e_r_n import KernTable_format_0


def main():
    if len(sys.argv) != 4:
        sys.stderr.write("usage: kern_flatten.py SRC DST CHARS\n")
        return 1
    src, dst, chars = sys.argv[1], sys.argv[2], sys.argv[3]
    font = TTFont(src)
    # Literata's Th ligature. U+E000 is not a letter the UI types; walk()
    # substitutes it for T+h. Source Sans passes no U+E000, so it is unchanged.
    if "\ue000" in chars and "T_h.liga" in font.getGlyphOrder():
        for table in font["cmap"].tables:
            if table.isUnicode():
                table.cmap[0xE000] = "T_h.liga"
    cmap = font.getBestCmap() or {}
    glyphs = {cmap[ord(c)] for c in chars if ord(c) in cmap}
    pairs = {}
    if "GPOS" in font:
        gpos = font["GPOS"].table
        idx = set()
        for fr in gpos.FeatureList.FeatureRecord:
            if fr.FeatureTag == "kern":
                idx |= set(fr.Feature.LookupListIndex)

        def sub_tables(lk):
            for st in lk.SubTable:
                yield st.ExtSubTable if lk.LookupType == 9 else st

        for i in sorted(idx):
            lk = gpos.LookupList.Lookup[i]
            for st in sub_tables(lk):
                if not hasattr(st, "Coverage"):
                    continue
                if st.Format not in (1, 2):
                    continue
                cov = st.Coverage.glyphs
                if st.Format == 1 and hasattr(st, "PairSet"):
                    for g1, ps in zip(cov, st.PairSet):
                        if g1 not in glyphs:
                            continue
                        for pv in ps.PairValueRecord:
                            v = getattr(pv.Value1, "XAdvance", 0) or 0
                            if pv.SecondGlyph in glyphs and v and (g1, pv.SecondGlyph) not in pairs:
                                pairs[(g1, pv.SecondGlyph)] = v
                elif st.Format == 2 and hasattr(st, "Class1Record"):
                    c1 = st.ClassDef1.classDefs
                    c2 = st.ClassDef2.classDefs
                    for g1 in cov:
                        if g1 not in glyphs:
                            continue
                        rec = st.Class1Record[c1.get(g1, 0)]
                        for g2 in glyphs:
                            v = getattr(rec.Class2Record[c2.get(g2, 0)].Value1, "XAdvance", 0) or 0
                            if v and (g1, g2) not in pairs:
                                pairs[(g1, g2)] = v
        # opentype.js returns no kerning when GPOS exists, even if kern does too.
        del font["GPOS"]
    if pairs:
        table = newTable("kern")
        table.version = 0
        sub = KernTable_format_0()
        sub.coverage = 1
        sub.format = 0
        sub.tupleIndex = None
        sub.kernTable = pairs
        table.kernTables = [sub]
        font["kern"] = table
    font.save(dst)
    sys.stdout.write("%s pairs %d\n" % (src, len(pairs)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
