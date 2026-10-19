#!/usr/bin/env python3
"""A8 icon masks. Geometry is the design kit's E.icon() (src/ed.py), drawn at 4x
and box-reduced. Strokes are the kit defaults, not the layout's recorded stroke,
except where the kit passes an override (room glyphs, stroke 8)."""
import os
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_C = os.path.join(ROOT, "ui", "icons_gen.c")
OUT_H = os.path.join(ROOT, "ui", "icons_gen.h")

# id must match pf_icon_id_t. nas (14) and album (15) stay in the enum and are
# not drawn. level -1 means the lookup ignores level. wifi level is 0..3.
# A size is (px, stroke or None, level).
ICONS = [
    (1, "back", [(32, None, -1)]),
    (2, "chev", [(32, None, -1)]),
    (3, "wifi", [(40, None, lv) for lv in (0, 1, 2, 3)]),
    (4, "wifi-off", [(40, None, lv) for lv in (0, 1, 2, 3)] + [(44, None, 0)]),
    (6, "check", [(28, None, -1), (32, None, -1), (44, None, -1)]),
    # level -1 is the static all-three mask (screenshots). 0/1/2 are one lit dot.
    (7, "dots", [(28, None, -1), (32, None, -1),
                 (28, None, 0), (28, None, 1), (28, None, 2),
                 (32, None, 0), (32, None, 1), (32, None, 2)]),
    (8, "alert", [(28, None, -1), (44, None, -1), (64, 8, -1), (96, 8, -1)]),
    (9, "plus", [(32, None, -1), (40, None, -1)]),
    (10, "minus", [(40, None, -1)]),
    (11, "ring", [(32, None, -1), (64, None, -1), (80, None, -1)]),
    (12, "shift", [(40, None, 0), (40, None, 1)]),
    (13, "bksp", [(40, None, -1)]),
    (16, "pause", [(40, None, -1), (64, 8, -1), (96, 8, -1)]),
    (17, "play", [(40, None, -1)]),
    (18, "next", [(40, None, -1)]),
    (19, "prev", [(40, None, -1)]),
    (20, "wifi-x", [(64, 8, -1), (96, 8, -1)]),
    (21, "space", [(40, None, -1)]),
]


def draw_mask(kind, z, level, stroke):
    """Port of E.icon. stroke None uses each glyph's own default."""
    S = 4
    Z = z * S
    im = Image.new("L", (Z, Z), 0)
    d = ImageDraw.Draw(im)

    def SW(w):
        return int((stroke if stroke is not None else w) * S)

    def L(pts, w=3):
        d.line([(px * Z, py * Z) for px, py in pts], fill=255, width=SW(w), joint="curve")

    if kind == "chev":
        L([(.38, .2), (.68, .5), (.38, .8)], 2.5)
    elif kind == "back":
        L([(.62, .2), (.32, .5), (.62, .8)], 2.5)
    elif kind == "check":
        L([(.18, .52), (.42, .76), (.84, .26)], 3)
    elif kind == "dots":
        cxs = (.2, .5, .8)
        if level in (0, 1, 2):
            cxs = (cxs[level],)
        for cx in cxs:
            d.ellipse(((cx - .09) * Z, .41 * Z, (cx + .09) * Z, .59 * Z), fill=255)
    elif kind == "space":
        L([(.16, .46), (.16, .66), (.84, .66), (.84, .46)], 2.5)
    elif kind == "alert":
        d.ellipse((.08 * Z, .08 * Z, .92 * Z, .92 * Z), outline=255, width=SW(2.5))
        L([(.5, .27), (.5, .58)], 3)
        d.ellipse((.44 * Z, .67 * Z, .56 * Z, .79 * Z), fill=255)
    elif kind in ("wifi", "wifi-off"):
        for i, rr in enumerate((.12, .27, .42)):
            if (i < level) != (kind == "wifi"):
                continue
            d.arc(((.5 - rr * 1.6) * Z, (.86 - rr * 1.6) * Z,
                   (.5 + rr * 1.6) * Z, (.86 + rr * 1.6) * Z),
                  225, 315, fill=255, width=SW(2.5))
        if kind == "wifi":
            d.ellipse((.43 * Z, .79 * Z, .57 * Z, .93 * Z), fill=255)
    elif kind == "plus":
        L([(.5, .2), (.5, .8)], 2.5)
        L([(.2, .5), (.8, .5)], 2.5)
    elif kind == "minus":
        L([(.2, .5), (.8, .5)], 2.5)
    elif kind == "shift" and level == 1:
        d.polygon([(.5 * Z, .2 * Z), (.18 * Z, .55 * Z), (.36 * Z, .55 * Z),
                   (.36 * Z, .82 * Z), (.64 * Z, .82 * Z), (.64 * Z, .55 * Z),
                   (.82 * Z, .55 * Z)], fill=255)
    elif kind == "shift":
        L([(.5, .2), (.18, .55), (.36, .55), (.36, .82), (.64, .82), (.64, .55), (.82, .55), (.5, .2)], 2.5)
    elif kind == "bksp":
        L([(.32, .25), (.88, .25), (.88, .75), (.32, .75), (.1, .5), (.32, .25)], 2.5)
        L([(.48, .38), (.7, .62)], 2.5)
        L([(.7, .38), (.48, .62)], 2.5)
    elif kind == "ring":
        d.ellipse((.04 * Z, .04 * Z, .96 * Z, .96 * Z), outline=255, width=SW(2))
    elif kind == "pause":
        d.rounded_rectangle((.24 * Z, .18 * Z, .42 * Z, .82 * Z), int(.04 * Z), fill=255)
        d.rounded_rectangle((.58 * Z, .18 * Z, .76 * Z, .82 * Z), int(.04 * Z), fill=255)
    elif kind == "play":
        d.polygon([(.3 * Z, .17 * Z), (.82 * Z, .5 * Z), (.3 * Z, .83 * Z)], fill=255)
    elif kind == "next":
        L([(.3, .2), (.6, .5), (.3, .8)], 2.5)
        L([(.74, .2), (.74, .8)], 2.5)
    elif kind == "prev":
        L([(.7, .2), (.4, .5), (.7, .8)], 2.5)
        L([(.26, .2), (.26, .8)], 2.5)
    elif kind == "wifi-x":
        for rr in (.12, .27, .42):
            d.arc(((.5 - rr * 1.6) * Z, (.86 - rr * 1.6) * Z,
                   (.5 + rr * 1.6) * Z, (.86 + rr * 1.6) * Z),
                  225, 315, fill=255, width=SW(2.5))
        d.ellipse((.43 * Z, .79 * Z, .57 * Z, .93 * Z), fill=255)
        L([(.14, .1), (.86, .9)], 2.5)
    else:
        raise SystemExit("no geometry for %s" % kind)
    return im.reduce(S)


def sym_name(kind, size, level):
    base = "pf_icon_%s_%d" % (kind.replace("-", "_"), size)
    if level >= 0:
        return "%s_l%d" % (base, level)
    return base


def main():
    blobs = []
    rows = []
    for icon_id, kind, sizes in ICONS:
        for size, stroke, level in sizes:
            data = draw_mask(kind, size, level if level >= 0 else 4, stroke)
            if data.size != (size, size):
                raise SystemExit("size %s" % (data.size,))
            sym = sym_name(kind, size, level)
            blobs.append((sym, size, data.tobytes()))
            rows.append((icon_id, size, level, sym))

    with open(OUT_H, "w", encoding="utf-8") as h:
        h.write("""#ifndef PF_ICONS_GEN_H
#define PF_ICONS_GEN_H
#include "lvgl.h"
/* level is the wifi arc count (0-3). Other glyphs ignore it, except shift
   level 1 which is the filled caps-lock arrow. Absent layout level is 255
   and is treated as 3. nas and album return NULL. */
const lv_image_dsc_t *pf_icon_dsc(int icon_id, int size, int level);
#endif
""")
    with open(OUT_C, "w", encoding="utf-8") as c:
        c.write("/* Generated by tools/gen_icons.py from the design kit icon geometry. */\n")
        c.write('#include "icons_gen.h"\n')
        c.write("#include <stdlib.h>\n\n")
        for sym, size, data in blobs:
            c.write("static const uint8_t %s_px[] = {\n" % sym)
            for i in range(0, len(data), 16):
                chunk = data[i:i + 16]
                c.write("    " + ",".join(str(b) for b in chunk) + ",\n")
            c.write("};\n")
            c.write("static const lv_image_dsc_t %s = {\n" % sym)
            c.write("    .header.magic = LV_IMAGE_HEADER_MAGIC,\n")
            c.write("    .header.cf = LV_COLOR_FORMAT_A8,\n")
            c.write("    .header.flags = 0,\n")
            c.write("    .header.w = %d,\n" % size)
            c.write("    .header.h = %d,\n" % size)
            c.write("    .header.stride = %d,\n" % size)
            c.write("    .data_size = %d,\n" % (size * size))
            c.write("    .data = %s_px,\n" % sym)
            c.write("};\n\n")
        c.write("const lv_image_dsc_t *pf_icon_dsc(int icon_id, int size, int level) {\n")
        c.write("    int i, best = -1, best_d = 100000, want;\n")
        c.write("    static const struct { int id; int size; int level; const lv_image_dsc_t *dsc; } t[] = {\n")
        for icon_id, size, level, sym in rows:
            c.write("        {%d, %d, %d, &%s},\n" % (icon_id, size, level, sym))
        c.write("    };\n")
        c.write("    if (icon_id == 14 || icon_id == 15) return 0;\n")
        c.write("    if (icon_id == 3 || icon_id == 4) {\n")
        c.write("        if (level < 0 || level > 3) level = 3;\n")
        c.write("        want = level;\n")
        c.write("    } else if (icon_id == 12) {\n")
        c.write("        want = level == 1 ? 1 : 0;\n")
        c.write("    } else if (icon_id == 7) {\n")
        c.write("        want = (level >= 0 && level <= 2) ? level : -1;\n")
        c.write("    } else {\n")
        c.write("        want = -1;\n")
        c.write("    }\n")
        c.write("    for (i = 0; i < (int)(sizeof t / sizeof t[0]); i++) {\n")
        c.write("        int d;\n")
        c.write("        if (t[i].id != icon_id) continue;\n")
        c.write("        if (want >= 0 && t[i].level != want) continue;\n")
        c.write("        if (t[i].size == size) return t[i].dsc;\n")
        c.write("        d = abs(t[i].size - size);\n")
        c.write("        if (d < best_d) { best_d = d; best = i; }\n")
        c.write("    }\n")
        c.write("    return best >= 0 ? t[best].dsc : 0;\n")
        c.write("}\n")
    print("icons", len(rows), "->", OUT_C)


if __name__ == "__main__":
    main()
