#!/usr/bin/env python3
"""Generate ui/layout_gen.c and ui/layout_gen.h from src/layout.json.

layout.json is authoritative for coordinates (SPEC tables are generated from it).
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "layout.json")
OUT_C = os.path.join(ROOT, "ui", "layout_gen.c")
OUT_H = os.path.join(ROOT, "ui", "layout_gen.h")
NAMES_C = os.path.join(ROOT, "ui", "screen_names.c")
NAMES_H = os.path.join(ROOT, "ui", "screen_names.h")

KINDS = [
    "text", "rule", "button", "icon", "hit", "disabled", "caret",
    "keyboard", "key", "key-preview", "panel", "box", "bar",
    "progress", "photo", "touch", "holdbar", "progressbar",
    "image", "status",
]
STYLES = [
    "", "display", "title", "title-s", "lead", "body", "label", "meta",
    "action", "key", "keymod", "preview", "code", "code-l", "room", "room-2",
]
COLORS = [
    "bg", "surface", "surface-2", "line", "text", "text-2", "text-3",
    "accent", "accent-2", "on-accent", "ok", "err", "err-2", "focus",
    "hold", "hold-2", "on-hold",
]
VARIANTS = ["", "primary", "hold", "char", "mod", "act"]
ICONS = [
    "", "back", "chev", "wifi", "wifi-off", "lock", "check", "dots",
    "alert", "plus", "minus", "ring", "shift", "bksp", "nas", "album",
    "pause", "play", "next", "prev", "wifi-x", "space",
]
ANCHORS = {"ls": 1, "ms": 2, "rs": 3}
TARGETS = [
    "", "checkbox", "field", "icon-action", "option", "row", "text-action", "zone",
    "gesture",
]

F_PROGRESS = 1
F_SELECTED = 2
F_CHECKED = 4
F_OVERLAY = 8
F_STALE = 16


def c_string(s):
    out = ['"']
    for ch in s:
        o = ord(ch)
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif o < 32:
            out.append("\\x%02x" % o)
        else:
            out.append(ch)
    out.append('"')
    return "".join(out)


def idx(table, value, what):
    if value is None or value == "":
        return 0
    if value not in table:
        raise SystemExit("unknown %s %r" % (what, value))
    return table.index(value)


_ROW_PREFIX = re.compile(r"^(src\[\d+\]|conn\[\d+\])")


def _mentions_google(value):
    return isinstance(value, str) and "google" in value.lower()


def _element_mentions_google(el):
    if not isinstance(el, dict):
        return False
    for key in ("name", "text", "label"):
        if _mentions_google(el.get(key)):
            return True
    return False


def _row_prefix(name):
    if not isinstance(name, str) or not name:
        return None
    if name == "src.google" or name.startswith("src.google."):
        return "src.google"
    match = _ROW_PREFIX.match(name)
    if match:
        return match.group(1)
    return None


def strip_google(data):
    """Drop Google Photos screens and elements. Idempotent.

    A row prefix (src.google, src[N], conn[N]) is removed whole when any
    element of that prefix names Google. Other Google phrases lose only
    the clause " or a Google shared album". An element that still says
    Google after that is dropped. Coordinates of what remains are kept.
    """
    for key in list(data):
        screen = key.split("@", 1)[0]
        if screen == "06g-google-link" or screen.startswith("06g"):
            del data[key]
    for key, els in list(data.items()):
        if not isinstance(els, list):
            continue
        doomed = set()
        for el in els:
            if not _element_mentions_google(el):
                continue
            prefix = _row_prefix(el.get("name"))
            if prefix:
                doomed.add(prefix)
        kept = []
        for el in els:
            if not isinstance(el, dict):
                kept.append(el)
                continue
            name = el.get("name") if isinstance(el.get("name"), str) else ""
            if any(name == prefix or name.startswith(prefix + ".") for prefix in doomed):
                continue
            if _mentions_google(name):
                continue
            drop = False
            for field in ("text", "label"):
                value = el.get(field)
                if not _mentions_google(value):
                    continue
                updated = value.replace(" or a Google shared album", "")
                if _mentions_google(updated):
                    drop = True
                    break
                el[field] = updated
            if drop:
                continue
            kept.append(el)
        data[key] = kept
    return data


def main():
    with open(SRC, encoding="utf-8") as f:
        data = json.load(f)
    strip_google(data)

    strings = [""]
    smap = {"": 0}

    def sid(s):
        if s is None:
            return 0
        if s not in smap:
            smap[s] = len(strings)
            strings.append(s)
        return smap[s]

    screens = []
    for key in data:
        if "@" not in key:
            raise SystemExit("bad key %s" % key)
        sid_name, orient = key.split("@", 1)
        if orient not in ("landscape", "portrait"):
            raise SystemExit("bad orient %s" % key)
        portrait = 1 if orient == "portrait" else 0
        w, h = (800, 1280) if portrait else (1280, 800)
        els = []
        for e in data[key]:
            kind = e["kind"]
            flags = 0
            progress = 0
            if "progress" in e:
                flags |= F_PROGRESS
                progress = int(round(float(e["progress"]) * 1000))
            elif "value" in e and kind == "progress":
                flags |= F_PROGRESS
                progress = int(round(float(e["value"]) * 1000))
            if e.get("selected"):
                flags |= F_SELECTED
            if e.get("checked"):
                flags |= F_CHECKED
            if e.get("tier") or e.get("placement"):
                flags |= F_OVERLAY
            if e.get("stale"):
                flags |= F_STALE
            text = e.get("text")
            if text is None:
                text = e.get("label") if kind in ("button", "hit", "disabled", "key") else None
            atx = int(e["at"][0]) if "at" in e else 0
            aty = int(e["at"][1]) if "at" in e else 0
            anchor = ANCHORS.get(e.get("anchor") or "", 0)
            level = int(e["level"]) if "level" in e else 255
            if level < 0 or level > 255:
                raise SystemExit("bad level on %s" % e.get("name"))
            target = e.get("target") or ""
            els.append({
                "name": sid(e["name"]),
                "kind": idx(KINDS, kind, "kind"),
                "style": idx(STYLES, e.get("style") or "", "style"),
                "color": idx(COLORS, e.get("color"), "color") if e.get("color") else 255,
                "anchor": anchor,
                "variant": idx(VARIANTS, e.get("variant") or "", "variant"),
                "icon": idx(ICONS, e.get("icon") or "", "icon"),
                "x": int(e["x"]), "y": int(e["y"]),
                "w": int(e["w"]), "h": int(e["h"]),
                "at_x": atx, "at_y": aty,
                "text": sid(text) if text else 0,
                "aux": progress,
                "weight": int(e.get("weight") or 0),
                "flags": flags,
                "placeholder": {"A": 1, "B": 2, "C": 3}.get(e.get("placeholder") or "", 0),
                "level": level,
                "target": idx(TARGETS, target, "target"),
            })
        screens.append({
            "id": sid(sid_name),
            "portrait": portrait,
            "w": w, "h": h,
            "els": els,
        })

    os.makedirs(os.path.dirname(OUT_H), exist_ok=True)
    with open(OUT_H, "w", encoding="utf-8") as h:
        h.write("""#ifndef PF_LAYOUT_GEN_H
#define PF_LAYOUT_GEN_H
/* Generated by tools/gen_layout.py from src/layout.json. Do not edit. */
#include <stdint.h>

typedef enum {
    PF_EL_TEXT = 0,
    PF_EL_RULE,
    PF_EL_BUTTON,
    PF_EL_ICON,
    PF_EL_HIT,
    PF_EL_DISABLED,
    PF_EL_CARET,
    PF_EL_KEYBOARD,
    PF_EL_KEY,
    PF_EL_KEY_PREVIEW,
    PF_EL_PANEL,
    PF_EL_BOX,
    PF_EL_BAR,
    PF_EL_PROGRESS,
    PF_EL_PHOTO,
    PF_EL_TOUCH,
    PF_EL_HOLDBAR,
    PF_EL_PROGRESSBAR,
    PF_EL_IMAGE,
    PF_EL_STATUS
} pf_el_kind_t;

typedef enum {
    PF_STYLE_NONE = 0,
    PF_STYLE_DISPLAY,
    PF_STYLE_TITLE,
    PF_STYLE_TITLE_S,
    PF_STYLE_LEAD,
    PF_STYLE_BODY,
    PF_STYLE_LABEL,
    PF_STYLE_META,
    PF_STYLE_ACTION,
    PF_STYLE_KEY,
    PF_STYLE_KEYMOD,
    PF_STYLE_PREVIEW,
    PF_STYLE_CODE,
    PF_STYLE_CODE_L,
    PF_STYLE_ROOM,
    PF_STYLE_ROOM_2
} pf_style_t;

typedef enum {
    PF_C_BG = 0,
    PF_C_SURFACE,
    PF_C_SURFACE_2,
    PF_C_LINE,
    PF_C_TEXT,
    PF_C_TEXT_2,
    PF_C_TEXT_3,
    PF_C_ACCENT,
    PF_C_ACCENT_2,
    PF_C_ON_ACCENT,
    PF_C_OK,
    PF_C_ERR,
    PF_C_ERR_2,
    PF_C_FOCUS,
    PF_C_HOLD,
    PF_C_HOLD_2,
    PF_C_ON_HOLD,
    PF_C_NONE = 255
} pf_color_id_t;

typedef enum {
    PF_VAR_NONE = 0,
    PF_VAR_PRIMARY,
    PF_VAR_HOLD,
    PF_VAR_CHAR,
    PF_VAR_MOD,
    PF_VAR_ACT
} pf_variant_t;

typedef enum {
    PF_ICON_NONE = 0,
    PF_ICON_BACK,
    PF_ICON_CHEV,
    PF_ICON_WIFI,
    PF_ICON_WIFI_OFF,
    PF_ICON_LOCK,
    PF_ICON_CHECK,
    PF_ICON_DOTS,
    PF_ICON_ALERT,
    PF_ICON_PLUS,
    PF_ICON_MINUS,
    PF_ICON_RING,
    PF_ICON_SHIFT,
    PF_ICON_BKSP,
    PF_ICON_NAS,
    PF_ICON_ALBUM,
    PF_ICON_PAUSE,
    PF_ICON_PLAY,
    PF_ICON_NEXT,
    PF_ICON_PREV,
    PF_ICON_WIFI_X,
    PF_ICON_SPACE
} pf_icon_id_t;

enum {
    PF_ANCHOR_NONE = 0,
    PF_ANCHOR_LS = 1,
    PF_ANCHOR_MS = 2,
    PF_ANCHOR_RS = 3
};

enum {
    PF_F_PROGRESS = 1,
    PF_F_SELECTED = 2,
    PF_F_CHECKED = 4,
    PF_F_OVERLAY = 8,
    PF_F_STALE = 16
};

typedef struct {
    uint16_t name;
    uint8_t kind;
    uint8_t style;
    uint8_t color;
    uint8_t anchor;
    uint8_t variant;
    uint8_t icon;
    int16_t x, y, w, h;
    int16_t at_x, at_y;
    uint16_t text;
    int16_t aux;
    int16_t weight;
    uint8_t flags;
    uint8_t placeholder; /* 0 none, 1 A, 2 B, 3 C */
    uint8_t level;       /* wifi arc count 0-3; 255 means the layout omitted it */
    uint8_t target;      /* hit target: 0 none, else checkbox/field/icon-action/option/row/text-action/zone/gesture */
} pf_el_t;

typedef struct {
    uint16_t id;
    uint8_t portrait;
    int16_t w, h;
    const pf_el_t *els;
    int n;
} pf_layout_t;

const char *pf_str(uint16_t id);
int pf_layout_count(void);
const pf_layout_t *pf_layout_at(int i);
const pf_layout_t *pf_layout_get(const char *id, int portrait);

#endif
""")

    with open(OUT_C, "w", encoding="utf-8") as c:
        c.write("/* Generated by tools/gen_layout.py from src/layout.json. Do not edit. */\n")
        c.write('#include "layout_gen.h"\n')
        c.write("#include <string.h>\n\n")
        c.write("static const char *const pf_strings[] = {\n")
        for s in strings:
            c.write("    %s,\n" % c_string(s))
        c.write("};\n\n")
        c.write("const char *pf_str(uint16_t id) {\n")
        c.write("    if (id >= %d) return \"\";\n" % len(strings))
        c.write("    return pf_strings[id];\n}\n\n")
        for i, sc in enumerate(screens):
            c.write("static const pf_el_t pf_els_%d[] = {\n" % i)
            for e in sc["els"]:
                c.write(
                    "    {%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d},\n"
                    % (
                        e["name"], e["kind"], e["style"], e["color"], e["anchor"],
                        e["variant"], e["icon"], e["x"], e["y"], e["w"], e["h"],
                        e["at_x"], e["at_y"], e["text"], e["aux"], e["weight"],
                        e["flags"], e["placeholder"], e["level"], e["target"],
                    )
                )
            c.write("};\n\n")
        c.write("static const pf_layout_t pf_layouts[] = {\n")
        for i, sc in enumerate(screens):
            c.write(
                "    {%d,%d,%d,%d,pf_els_%d,%d},\n"
                % (sc["id"], sc["portrait"], sc["w"], sc["h"], i, len(sc["els"]))
            )
        c.write("};\n\n")
        c.write("int pf_layout_count(void) { return %d; }\n\n" % len(screens))
        c.write("const pf_layout_t *pf_layout_at(int i) {\n")
        c.write("    if (i < 0 || i >= %d) return 0;\n" % len(screens))
        c.write("    return &pf_layouts[i];\n}\n\n")
        c.write("const pf_layout_t *pf_layout_get(const char *id, int portrait) {\n")
        c.write("    int i;\n")
        c.write("    if (!id) return 0;\n")
        c.write("    for (i = 0; i < %d; i++) {\n" % len(screens))
        c.write("        if (pf_layouts[i].portrait == (uint8_t)portrait &&\n")
        c.write("            strcmp(pf_strings[pf_layouts[i].id], id) == 0)\n")
        c.write("            return &pf_layouts[i];\n")
        c.write("    }\n")
        c.write("    return 0;\n}\n")

    names = []
    seen = set()
    for key in data:
        if not key.endswith("@landscape"):
            continue
        name = key.split("@", 1)[0]
        if name in seen:
            raise SystemExit("duplicate screen %s" % name)
        seen.add(name)
        names.append(name)
    with open(NAMES_H, "w", encoding="utf-8") as h:
        h.write("""#ifndef PF_SCREEN_NAMES_H
#define PF_SCREEN_NAMES_H
/* Generated by tools/gen_layout.py from src/layout.json. Do not edit. */

typedef struct {
    const char *config_dir;
    const char *photo_dir;
    const char *screen;
    int list;
    const char *error;
} pf_cli_t;

int pf_screen_count(void);
const char *pf_screen_name(int i);
int pf_screen_find(const char *name);
void pf_screen_list_print(void);
/* 0 ok. 1 and o->error set on a bad flag or an unknown --screen name. */
int pf_cli_parse(int argc, char **argv, pf_cli_t *o);

#endif
""")
    with open(NAMES_C, "w", encoding="utf-8") as c:
        c.write("/* Generated by tools/gen_layout.py from src/layout.json. Do not edit. */\n")
        c.write('#include "screen_names.h"\n')
        c.write("#include <stdio.h>\n#include <string.h>\n\n")
        c.write("static const char *const pf_screen_names[] = {\n")
        for name in names:
            c.write("    %s,\n" % c_string(name))
        c.write("};\n\n")
        c.write("int pf_screen_count(void) { return %d; }\n\n" % len(names))
        c.write("const char *pf_screen_name(int i) {\n")
        c.write("    if (i < 0 || i >= %d) return \"\";\n" % len(names))
        c.write("    return pf_screen_names[i];\n}\n\n")
        c.write("int pf_screen_find(const char *name) {\n")
        c.write("    int i;\n")
        c.write("    if (!name) return -1;\n")
        c.write("    for (i = 0; i < %d; i++)\n" % len(names))
        c.write("        if (strcmp(pf_screen_names[i], name) == 0) return i;\n")
        c.write("    return -1;\n}\n\n")
        c.write("void pf_screen_list_print(void) {\n")
        c.write("    int i;\n")
        c.write("    for (i = 0; i < %d; i++) puts(pf_screen_names[i]);\n" % len(names))
        c.write("}\n\n")
        c.write("""int pf_cli_parse(int argc, char **argv, pf_cli_t *o) {
    int i;
    if (!o) return 1;
    o->config_dir = 0;
    o->photo_dir = 0;
    o->screen = 0;
    o->list = 0;
    o->error = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--list-screens") == 0) {
            o->list = 1;
            continue;
        }
        if (strcmp(argv[i], "--screen") == 0) {
            if (i + 1 >= argc) { o->error = "missing screen name"; return 1; }
            o->screen = argv[++i];
            if (pf_screen_find(o->screen) < 0 &&
                strcmp(o->screen, "03-wifi-password-upper") != 0 &&
                strcmp(o->screen, "03-wifi-password-caps") != 0) {
                o->error = "unknown screen"; return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--config-dir") == 0) {
            if (i + 1 >= argc) { o->error = "missing config dir"; return 1; }
            o->config_dir = argv[++i];
            continue;
        }
        if (strcmp(argv[i], "--photo-dir") == 0) {
            if (i + 1 >= argc) { o->error = "missing photo dir"; return 1; }
            o->photo_dir = argv[++i];
            continue;
        }
        o->error = "unknown argument";
        return 1;
    }
    return 0;
}
""")
    print("screens", len(screens), "names", len(names), "strings", len(strings), "->", OUT_C)


if __name__ == "__main__":
    main()
