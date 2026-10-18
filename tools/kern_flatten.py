#!/usr/bin/env python3
"""Flatten GPOS 'kern' pair adjustments into a legacy kern table.

lv_font_conv 1.5.3 (opentype.js) ignores GPOS, and if GPOS is still present it
prefers that empty result over a legacy kern table. PairPos format 1 and 2,
including Extension (lookup type 9), become one format-0 kern subtable limited
to the glyphs of the character subset. The pinned source TTF is never written.

Ligatures come from GSUB feature 'liga', not from glyph-name literals. A
sequence is published at a Private Use codepoint only when that codepoint is
in CHARS and the liga table has that exact input:

    T+h -> U+E000    f+f -> U+E001    f+t -> U+E002

fi, fl, ffi, and fft are left as separate glyphs. An optional fourth argument
of 0 maps those codepoints and writes no kern table (code and preview).
"""
import sys

from fontTools.ttLib import TTFont, newTable
from fontTools.ttLib.tables._k_e_r_n import KernTable_format_0

# Codepoint is requested by fonts.sh. The output glyph name is read from GSUB.
LIGA_PUA = {"Th": 0xE000, "ff": 0xE001, "ft": 0xE002}


def liga_sequences(font):
    """First GSUB 'liga' output glyph for each unicode input sequence."""
    if "GSUB" not in font:
        return {}
    gsub = font["GSUB"].table
    rev = {}
    for cp, name in (font.getBestCmap() or {}).items():
        rev.setdefault(name, cp)
    found = {}
    seen = set()
    for record in gsub.FeatureList.FeatureRecord:
        if record.FeatureTag != "liga":
            continue
        for index in record.Feature.LookupListIndex:
            if index in seen:
                continue
            seen.add(index)
            lookup = gsub.LookupList.Lookup[index]
            tables = []
            if lookup.LookupType == 4:
                tables = list(lookup.SubTable)
            elif lookup.LookupType == 7:
                for sub in lookup.SubTable:
                    ext = sub.ExtSubTable
                    if hasattr(ext, "ligatures"):
                        tables.append(ext)
            for sub in tables:
                ligatures = getattr(sub, "ligatures", None)
                if not ligatures:
                    continue
                for first, group in ligatures.items():
                    for lig in group:
                        cps = [rev.get(first)]
                        for name in lig.Component:
                            cps.append(rev.get(name))
                        if any(cp is None for cp in cps):
                            continue
                        seq = "".join(chr(cp) for cp in cps)
                        if seq not in found:
                            found[seq] = lig.LigGlyph
    return found


def map_ligatures(font, chars):
    """Point requested PUA slots at the liga glyphs. Returns the sequences mapped."""
    found = liga_sequences(font)
    mapped = []
    for seq, cp in LIGA_PUA.items():
        if chr(cp) not in chars or seq not in found:
            continue
        glyph = found[seq]
        for table in font["cmap"].tables:
            if table.isUnicode():
                table.cmap[cp] = glyph
        mapped.append("%s=%s" % (seq, glyph))
    return mapped


def main():
    if len(sys.argv) not in (4, 5):
        sys.stderr.write("usage: kern_flatten.py SRC DST CHARS [kern]\n")
        return 1
    src, dst, chars = sys.argv[1], sys.argv[2], sys.argv[3]
    kern_on = len(sys.argv) == 4 or sys.argv[4] != "0"
    font = TTFont(src)
    mapped = map_ligatures(font, chars)
    cmap = font.getBestCmap() or {}
    glyphs = {cmap[ord(c)] for c in chars if ord(c) in cmap}
    pairs = {}
    if kern_on and "GPOS" in font:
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
    sys.stdout.write("%s pairs %d liga %s\n" % (src, len(pairs), ",".join(mapped) or "-"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
