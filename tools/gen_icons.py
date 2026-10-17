#!/usr/bin/env python3
"""Geometric AA icon masks (our own drawing, box-reduced 4x). Not the designer's bitmaps."""
import os
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_C = os.path.join(ROOT, "ui", "icons_gen.c")
OUT_H = os.path.join(ROOT, "ui", "icons_gen.h")

# id must match pf_icon_id_t in layout_gen.h (0 is none).
# A size entry is an int (formula stroke, unchanged for existing glyphs) or
# (size, stroke_px). Room-tier glyphs use the layout's absolute stroke.
ICONS = [
    (1, "back", [32]),
    (2, "chev", [32]),
    (3, "wifi", [40]),
    (4, "wifi-off", [40, 44]),
    (6, "check", [28, 32, 44]),
    (7, "dots", [28, 32]),
    (8, "alert", [28, 44, (96, 8)]),
    (9, "plus", [32, 40]),
    (10, "minus", [40]),
    (11, "ring", [32, 64, (80, 2.5)]),
    (12, "shift", [40]),
    (13, "bksp", [40]),
    (14, "nas", [44]),
    (15, "album", [44]),
    (16, "pause", [(40, 2.5), (96, 8)]),
    (17, "play", [(40, 2.5), (96, 8)]),
    (18, "next", [(40, 2.5), (96, 8)]),
    (19, "prev", [(40, 2.5), (96, 8)]),
    (20, "wifi-x", [(96, 8)]),
]


def stroke(size):
    return max(2.0, round(size * 0.075 * 2) / 2)  # ~2.5–3 px at 32–44


def draw_at(name, size, stroke_px=None):
    scale = 4
    S = size * scale
    im = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(im)
    sw = (stroke(size) if stroke_px is None else float(stroke_px)) * scale
    m = S * 0.18

    def line(a, b):
        d.line([a, b], fill=255, width=int(round(sw)))

    if name in ("back", "chev"):
        cx, cy = S / 2, S / 2
        arm = S * 0.22
        if name == "back":
            line((cx + arm * 0.35, cy - arm), (cx - arm * 0.55, cy))
            line((cx - arm * 0.55, cy), (cx + arm * 0.35, cy + arm))
        else:
            line((cx - arm * 0.35, cy - arm), (cx + arm * 0.55, cy))
            line((cx + arm * 0.55, cy), (cx - arm * 0.35, cy + arm))
    elif name in ("wifi", "wifi-off"):
        # Arcs opening upward, dot at the bottom. wifi-off is the full set of
        # arcs (the dim layer). wifi omits the outer arc so the two masks stack.
        cx, by = S * 0.50, S * 0.78
        widths = [0.22, 0.40, 0.58]
        if name == "wifi":
            widths = widths[:2]
        for i, w in enumerate(widths):
            r = S * w
            box = [cx - r, by - r * 1.15, cx + r, by + r * 0.15]
            d.arc(box, 200, 340, fill=255, width=int(round(sw * 0.85)))
        if name == "wifi":
            rad = sw * 0.7
            d.ellipse([cx - rad, by - rad, cx + rad, by + rad], fill=255)
    elif name == "check":
        line((S * 0.22, S * 0.52), (S * 0.42, S * 0.72))
        line((S * 0.42, S * 0.72), (S * 0.78, S * 0.30))
    elif name == "dots":
        r = sw * 0.55
        for i, fx in enumerate((0.28, 0.50, 0.72)):
            cx, cy = S * fx, S * 0.5
            d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=255)
    elif name == "alert":
        r = S * 0.36
        d.ellipse([S / 2 - r, S / 2 - r, S / 2 + r, S / 2 + r], outline=255, width=int(round(sw)))
        line((S / 2, S * 0.32), (S / 2, S * 0.58))
        rad = sw * 0.45
        d.ellipse([S / 2 - rad, S * 0.66 - rad, S / 2 + rad, S * 0.66 + rad], fill=255)
    elif name == "plus":
        line((S * 0.28, S / 2), (S * 0.72, S / 2))
        line((S / 2, S * 0.28), (S / 2, S * 0.72))
    elif name == "minus":
        line((S * 0.28, S / 2), (S * 0.72, S / 2))
    elif name == "ring":
        inset = sw * 0.6 + S * 0.08
        d.ellipse([inset, inset, S - inset, S - inset], outline=255, width=int(round(sw)))
    elif name == "shift":
        line((S / 2, S * 0.22), (S * 0.28, S * 0.52))
        line((S / 2, S * 0.22), (S * 0.72, S * 0.52))
        line((S * 0.40, S * 0.50), (S * 0.40, S * 0.76))
        line((S * 0.60, S * 0.50), (S * 0.60, S * 0.76))
        line((S * 0.40, S * 0.76), (S * 0.60, S * 0.76))
    elif name == "bksp":
        d.polygon([
            (S * 0.38, S * 0.28), (S * 0.78, S * 0.28),
            (S * 0.78, S * 0.72), (S * 0.38, S * 0.72), (S * 0.18, S * 0.50),
        ], outline=255)
        # thicken the outline by drawing again inset
        line((S * 0.42, S * 0.40), (S * 0.66, S * 0.62))
        line((S * 0.66, S * 0.40), (S * 0.42, S * 0.62))
    elif name == "nas":
        d.rounded_rectangle([S * 0.22, S * 0.22, S * 0.78, S * 0.78], radius=S * 0.08, outline=255, width=int(round(sw)))
        line((S * 0.32, S * 0.40), (S * 0.68, S * 0.40))
        line((S * 0.32, S * 0.55), (S * 0.68, S * 0.55))
    elif name == "album":
        d.rounded_rectangle([S * 0.20, S * 0.24, S * 0.80, S * 0.76], radius=S * 0.06, outline=255, width=int(round(sw)))
        line((S * 0.30, S * 0.62), (S * 0.46, S * 0.46))
        line((S * 0.46, S * 0.46), (S * 0.70, S * 0.64))
    elif name == "pause":
        bw = max(sw, S * 0.12)
        gap = S * 0.14
        top, bot = S * 0.26, S * 0.74
        x1 = S * 0.5 - gap * 0.5 - bw
        x2 = S * 0.5 + gap * 0.5
        d.rectangle([x1, top, x1 + bw, bot], fill=255)
        d.rectangle([x2, top, x2 + bw, bot], fill=255)
    elif name == "play":
        d.polygon([(S * 0.34, S * 0.24), (S * 0.34, S * 0.76), (S * 0.76, S * 0.50)], fill=255)
    elif name in ("next", "prev"):
        # Chevron plus a bar, matching the 40 px controls. prev is the mirror.
        bar_x = S * (0.74 if name == "next" else 0.26)
        line((bar_x, S * 0.28), (bar_x, S * 0.72))
        arm = S * 0.20
        cx = S * (0.40 if name == "next" else 0.60)
        cy = S * 0.50
        if name == "next":
            line((cx - arm * 0.15, cy - arm), (cx + arm * 0.55, cy))
            line((cx + arm * 0.55, cy), (cx - arm * 0.15, cy + arm))
        else:
            line((cx + arm * 0.15, cy - arm), (cx - arm * 0.55, cy))
            line((cx - arm * 0.55, cy), (cx + arm * 0.15, cy + arm))
    elif name == "wifi-x":
        cx, by = S * 0.50, S * 0.46
        for w in (0.20, 0.36, 0.52):
            r = S * w
            box = [cx - r, by - r * 1.05, cx + r, by + r * 0.05]
            d.arc(box, 200, 340, fill=255, width=max(1, int(round(sw * 0.85))))
        rad = sw * 0.55
        d.ellipse([cx - rad, by - rad * 0.2, cx + rad, by + rad * 1.2], fill=255)
        line((S * 0.30, S * 0.62), (S * 0.70, S * 0.90))
        line((S * 0.70, S * 0.62), (S * 0.30, S * 0.90))
    else:
        d.rectangle([m, m, S - m, S - m], outline=255, width=int(round(sw)))

    im = im.resize((size, size), Image.Resampling.BOX)
    return im.tobytes()


def main():
    rows = []
    blobs = []
    for icon_id, name, sizes in ICONS:
        for spec in sizes:
            if isinstance(spec, tuple):
                size, stroke_px = spec
            else:
                size, stroke_px = spec, None
            data = draw_at(name, size, stroke_px)
            sym = "pf_icon_%s_%d" % (name.replace("-", "_"), size)
            blobs.append((sym, size, data))
            rows.append((icon_id, size, sym))

    with open(OUT_H, "w", encoding="utf-8") as h:
        h.write("""#ifndef PF_ICONS_GEN_H
#define PF_ICONS_GEN_H
#include "lvgl.h"
const lv_image_dsc_t *pf_icon_dsc(int icon_id, int size);
#endif
""")
    with open(OUT_C, "w", encoding="utf-8") as c:
        c.write("/* Generated by tools/gen_icons.py. Geometric masks, not design bitmaps. */\n")
        c.write('#include "icons_gen.h"\n\n')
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
        c.write("const lv_image_dsc_t *pf_icon_dsc(int icon_id, int size) {\n")
        c.write("    int best = -1;\n")
        c.write("    int best_d = 10000;\n")
        c.write("    const lv_image_dsc_t *best_p = 0;\n")
        c.write("    const lv_image_dsc_t *exact = 0;\n")
        # linear search is fine
        c.write("    struct { int id; int size; const lv_image_dsc_t *dsc; } t[] = {\n")
        for icon_id, size, sym in rows:
            c.write("        {%d, %d, &%s},\n" % (icon_id, size, sym))
        c.write("    };\n")
        c.write("    unsigned i;\n")
        c.write("    for (i = 0; i < sizeof t / sizeof t[0]; i++) {\n")
        c.write("        if (t[i].id != icon_id) continue;\n")
        c.write("        if (t[i].size == size) return t[i].dsc;\n")
        c.write("        int d = t[i].size - size; if (d < 0) d = -d;\n")
        c.write("        if (d < best_d) { best_d = d; best_p = t[i].dsc; }\n")
        c.write("    }\n")
        c.write("    (void)best; (void)exact;\n")
        c.write("    return best_p;\n}\n")
    print("icons", len(rows), "->", OUT_C)


if __name__ == "__main__":
    main()
