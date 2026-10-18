#!/bin/sh
# Regenerate ui/fonts/*.c from the pinned OFL variable fonts. A clean build
# does not need to run this: the generated C files are part of the tree.
# The zips stay in FONT_CACHE. This script does not download them.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
CACHE=${FONT_CACHE:-"$HOME/pf1007/cache"}
LIT_ZIP="$CACHE/literata-3.103.zip"
SS_ZIP="$CACHE/VF-source-sans-3.052R.zip"
LIT_SHA=f7fb973cafb26cf785cbebaeaf51c18f87c15a3bcf4d82a7d4857564db5b056d
SS_SHA=d8e2ac355e06e6a0f0e0a0b1ac0c2451afa707584d7bb9d6b11ef9e4b749904c
# Inner variable fonts. Same releases as the zips above.
LIT_TTF_SHA=b41138c9373112f32abb589cc22e8674b06ed4048b0c513be922bdd26f274440
SS_TTF_SHA=1147db9a3f0edd4956068de77930148acce2742dd76d57f7239b2b1c687ac63f
FONT_DIR="$ROOT/third_party/fonts"
OUT="$ROOT/ui/fonts"
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT

sha_of() {
    sha256sum "$1" | awk '{print $1}'
}

echo "verify $LIT_ZIP"
got=$(sha_of "$LIT_ZIP")
[ "$got" = "$LIT_SHA" ] || { echo "literata sha256 mismatch: $got"; exit 1; }
echo "verify $SS_ZIP"
got=$(sha_of "$SS_ZIP")
[ "$got" = "$SS_SHA" ] || { echo "source-sans sha256 mismatch: $got"; exit 1; }

mkdir -p "$FONT_DIR" "$OUT" "$STAGE/lit" "$STAGE/ss"
unzip -q -o "$LIT_ZIP" -d "$STAGE/lit"
unzip -q -o "$SS_ZIP" -d "$STAGE/ss"

LIT_VF="$STAGE/lit/fonts/variable/Literata[opsz,wght].ttf"
SS_VF="$STAGE/ss/VF/SourceSans3VF-Upright.ttf"
echo "verify $LIT_VF"
got=$(sha_of "$LIT_VF")
[ "$got" = "$LIT_TTF_SHA" ] || { echo "literata vf sha256 mismatch: $got"; exit 1; }
echo "verify $SS_VF"
got=$(sha_of "$SS_VF")
[ "$got" = "$SS_TTF_SHA" ] || { echo "source-sans vf sha256 mismatch: $got"; exit 1; }

# The static hinted cuts are not inputs anymore.
rm -f \
    "$FONT_DIR/Literata72pt-Regular.ttf" \
    "$FONT_DIR/Literata36pt-Regular.ttf" \
    "$FONT_DIR/Literata-Regular.ttf" \
    "$FONT_DIR/SourceSans3-Regular.ttf" \
    "$FONT_DIR/SourceSans3-Medium.ttf" \
    "$FONT_DIR/SourceSans3-Semibold.ttf"

cp "$STAGE/lit/OFL.txt" "$FONT_DIR/OFL-Literata.txt"

# Pin the vendored OFL texts. The 3.052R zip has no licence file. Do not fetch
# the moving release branch or the 3.052R LICENSE.md URL: that text hashes
# differently from the file already recorded in third_party/LOCK.
LIT_OFL=8742963604cd89dc81437811a850018fc03b2bfad686d7422c8235967c87614e
SS_OFL=56af9b9c6715597e458284a474dc118a50a4150e9d547c70f7b4a33c3e6a9328
got=$(sha_of "$FONT_DIR/OFL-Literata.txt")
[ "$got" = "$LIT_OFL" ] || { echo "OFL-Literata sha256 mismatch: $got"; exit 1; }
if [ ! -f "$FONT_DIR/OFL-SourceSans3.txt" ]; then
    echo "missing $FONT_DIR/OFL-SourceSans3.txt (pinned, not downloaded)"
    exit 1
fi
got=$(sha_of "$FONT_DIR/OFL-SourceSans3.txt")
[ "$got" = "$SS_OFL" ] || { echo "OFL-SourceSans3 sha256 mismatch: $got"; exit 1; }

# fontTools lives in the user site when the distro package is absent.
export PYTHONPATH="${PYTHONPATH:+$PYTHONPATH:}$HOME/.local/lib/python3/site-packages"

# Literata opsz = 0.75 × pixel size, wght 400. One instance per size.
cut_lit() {
    px=$1
    dst=$2
    opsz=$(python3 -c 'import sys; print(int(sys.argv[1]) * 3 / 4)' "$px")
    python3 "$ROOT/tools/vf_instance.py" "$LIT_VF" "$dst" opsz="$opsz" wght=400
}
cut_lit 80 "$STAGE/lit-80.ttf"
cut_lit 56 "$STAGE/lit-56.ttf"
cut_lit 44 "$STAGE/lit-44.ttf"
python3 "$ROOT/tools/vf_instance.py" "$SS_VF" "$STAGE/ss-400.ttf" wght=400
python3 "$ROOT/tools/vf_instance.py" "$SS_VF" "$STAGE/ss-500.ttf" wght=500
python3 "$ROOT/tools/vf_instance.py" "$SS_VF" "$STAGE/ss-600.ttf" wght=600

# Base repertoire: printable ASCII plus … – · “ ” ‘ ’ •  (SPEC §2.3).
# U+2212 is only a hit-target label, not drawn; it is not in the subset.
# U+E000 is Literata T+h. U+E001 is Source Sans f+f. U+E002 is Source Sans f+t.
BASE_RANGE="32-126"
BASE_SYM=$(printf '%s' '…–·“”‘’•')
# Octal: /bin/sh printf has no \x. U+E000 is UTF-8 ee 80 80.
LIGA_TH=$(printf '\356\200\200')
LIGA_FF=$(printf '\356\200\201')
LIGA_FT=$(printf '\356\200\202')
# Printable ASCII 32-126 so the symbols layer can preview every key face.
PREVIEW_SYM=$(python3 -c 'import sys; sys.stdout.write("".join(chr(c) for c in range(32,127)))')
CODE_SYM='0123456789ABCDEFabcdef '
# '?' is the missing-glyph fallback (SPEC §2.3).
ROOM_SYM=$(printf '%s' "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .,:'’–-…%?")
DISP_SYM='Welcome to your photo frame'

# CHARS must be the same set conv passes. range mode is ASCII 32-126 plus sym.
subset_chars() {
    mode=$1
    sym=$2
    python3 -c 'import sys
mode, sym = sys.argv[1], sys.argv[2]
if mode == "range":
    sys.stdout.write("".join(chr(c) for c in range(32, 127)) + sym)
else:
    sys.stdout.write(sym)' "$mode" "$sym"
}

conv() {
    name=$1
    font=$2
    size=$3
    mode=$4
    sym=$5
    kern=$6
    liga=${7:-0}
    use=$font
    if [ "$liga" = "th" ]; then
        sym="${sym}${LIGA_TH}"
    elif [ "$liga" = "ss" ]; then
        sym="${sym}${LIGA_FF}${LIGA_FT}"
    fi
    echo "font $name ${size}px"
    if [ "$kern" = "1" ] || [ "$liga" != "0" ]; then
        chars=$(subset_chars "$mode" "$sym")
        python3 "$ROOT/tools/kern_flatten.py" "$font" "$STAGE/k-$name.ttf" "$chars" "$kern"
        use="$STAGE/k-$name.ttf"
    fi
    # Instances have no hint tables. The design raster is FreeType's
    # normal autohinter (Pillow's default). lv_font_conv's light hinter
    # leaves a different stem. --autohint-strong is TARGET_NORMAL.
    # Advances stay the unhinted linear advance, so kerning values still apply.
    if [ "$mode" = "range" ]; then
        npx -y lv_font_conv@1.5.3 \
            --font "$use" --autohint-strong --size "$size" --bpp 4 --no-compress \
            --format lvgl --lv-font-name "$name" --lv-include "lvgl.h" \
            -o "$OUT/$name.c" --range "$BASE_RANGE" --symbols "$sym"
    else
        npx -y lv_font_conv@1.5.3 \
            --font "$use" --autohint-strong --size "$size" --bpp 4 --no-compress \
            --format lvgl --lv-font-name "$name" --lv-include "lvgl.h" \
            -o "$OUT/$name.c" --symbols "$sym"
    fi
}

L80="$STAGE/lit-80.ttf"
L56="$STAGE/lit-56.ttf"
L44="$STAGE/lit-44.ttf"
REG="$STAGE/ss-400.ttf"
MED="$STAGE/ss-500.ttf"
SEMI="$STAGE/ss-600.ttf"

# kern=1 flattens a temp TTF. code, code_l and preview stay without a kern
# table: their subsets are not the Latin text runs (acceptance: no kern_dsc).
# They still receive the Source Sans liga glyphs.
conv pf_font_display "$L80" 80 symbols "$DISP_SYM" 1 th
conv pf_font_title   "$L56" 56 range   "$BASE_SYM" 1 th
conv pf_font_title_s "$L44" 44 range   "$BASE_SYM" 1 th
conv pf_font_lead    "$REG" 36 range   "$BASE_SYM" 1 ss
conv pf_font_body    "$REG" 34 range   "$BASE_SYM" 1 ss
conv pf_font_label   "$MED" 36 range   "$BASE_SYM" 1 ss
conv pf_font_meta    "$REG" 32 range   "$BASE_SYM" 1 ss
conv pf_font_action  "$SEMI" 34 range  "$BASE_SYM" 1 ss
conv pf_font_key     "$REG" 44 range   "$BASE_SYM" 1 ss
conv pf_font_keymod  "$SEMI" 32 range  "$BASE_SYM" 1 ss
conv pf_font_preview "$MED" 60 symbols "$PREVIEW_SYM" 0 ss
conv pf_font_code    "$SEMI" 40 symbols "$CODE_SYM" 0 ss
conv pf_font_code_l  "$SEMI" 56 symbols "$CODE_SYM" 0 ss
conv pf_font_room    "$SEMI" 96 symbols "$ROOM_SYM" 1 ss
# room-2: Source Sans 3 wght 400 at the same 96 px and the same subset (SPEC §2.5).
conv pf_font_room_2  "$REG" 96 symbols "$ROOM_SYM" 1 ss

echo "fonts ok -> $OUT"
