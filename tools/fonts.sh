#!/bin/sh
# Regenerate ui/fonts/*.c from the pinned OFL zips. A clean build does not
# need to run this: the generated C files are part of the tree.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
CACHE=${FONT_CACHE:-"$HOME/pf1007/cache"}
LIT_ZIP="$CACHE/literata-3.103.zip"
SS_ZIP="$CACHE/TTF-source-sans-3.052R.zip"
LIT_SHA=f7fb973cafb26cf785cbebaeaf51c18f87c15a3bcf4d82a7d4857564db5b056d
SS_SHA=1b0dd1ec44b39f1dd98bbd153a1a3815f083639874ddee02c842bd601bad3d21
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

# Static optical-size cuts. The release has 7pt / 36pt / 72pt / default Regular,
# not a cut at every pixel size. Map each Literata style to the nearest cut
# (opsz axis is in points, max 72): 80px and 56px -> 72pt, 44px -> 36pt.
cp "$STAGE/lit/fonts/ttf/Literata72pt-Regular.ttf" "$FONT_DIR/Literata72pt-Regular.ttf"
cp "$STAGE/lit/fonts/ttf/Literata36pt-Regular.ttf" "$FONT_DIR/Literata36pt-Regular.ttf"
cp "$STAGE/lit/fonts/ttf/Literata-Regular.ttf" "$FONT_DIR/Literata-Regular.ttf"
cp "$STAGE/lit/OFL.txt" "$FONT_DIR/OFL-Literata.txt"
cp "$STAGE/ss/TTF/SourceSans3-Regular.ttf" "$FONT_DIR/SourceSans3-Regular.ttf"
cp "$STAGE/ss/TTF/SourceSans3-Medium.ttf" "$FONT_DIR/SourceSans3-Medium.ttf"
cp "$STAGE/ss/TTF/SourceSans3-Semibold.ttf" "$FONT_DIR/SourceSans3-Semibold.ttf"

if [ ! -f "$FONT_DIR/OFL-SourceSans3.txt" ]; then
    curl -fsSL -o "$FONT_DIR/OFL-SourceSans3.txt" \
        https://raw.githubusercontent.com/adobe-fonts/source-sans/release/LICENSE.md
fi

# Base repertoire: printable ASCII plus … – · “ ” ‘ ’ •  (SPEC §2.3).
# U+2212 is only a hit-target label, not drawn; it is not in the subset.
BASE_RANGE="32-126"
BASE_SYM=$(printf '%s' '…–·“”‘’•')
PREVIEW_SYM='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .-'
CODE_SYM='0123456789ABCDEFabcdef '
ROOM_SYM=$(printf '%s' "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .,:'’–-…%")
DISP_SYM='Welcome to your photo frame'

conv() {
    name=$1
    font=$2
    size=$3
    mode=$4
    sym=$5
    echo "font $name ${size}px"
    if [ "$mode" = "range" ]; then
        npx -y lv_font_conv@1.5.3 \
            --font "$font" --size "$size" --bpp 4 --no-compress --no-kerning \
            --format lvgl --lv-font-name "$name" --lv-include "lvgl.h" \
            -o "$OUT/$name.c" --range "$BASE_RANGE" --symbols "$sym"
    else
        npx -y lv_font_conv@1.5.3 \
            --font "$font" --size "$size" --bpp 4 --no-compress --no-kerning \
            --format lvgl --lv-font-name "$name" --lv-include "lvgl.h" \
            -o "$OUT/$name.c" --symbols "$sym"
    fi
}

L72="$FONT_DIR/Literata72pt-Regular.ttf"
L36="$FONT_DIR/Literata36pt-Regular.ttf"
REG="$FONT_DIR/SourceSans3-Regular.ttf"
MED="$FONT_DIR/SourceSans3-Medium.ttf"
SEMI="$FONT_DIR/SourceSans3-Semibold.ttf"

conv pf_font_display "$L72" 80 symbols "$DISP_SYM"
conv pf_font_title   "$L72" 56 range   "$BASE_SYM"
conv pf_font_title_s "$L36" 44 range   "$BASE_SYM"
conv pf_font_lead    "$REG" 36 range   "$BASE_SYM"
conv pf_font_body    "$REG" 34 range   "$BASE_SYM"
conv pf_font_label   "$MED" 36 range   "$BASE_SYM"
conv pf_font_meta    "$REG" 32 range   "$BASE_SYM"
conv pf_font_action  "$SEMI" 34 range  "$BASE_SYM"
conv pf_font_key     "$REG" 44 range   "$BASE_SYM"
conv pf_font_keymod  "$SEMI" 32 range  "$BASE_SYM"
conv pf_font_preview "$MED" 60 symbols "$PREVIEW_SYM"
conv pf_font_code    "$SEMI" 40 symbols "$CODE_SYM"
conv pf_font_code_l  "$SEMI" 56 symbols "$CODE_SYM"
conv pf_font_room    "$SEMI" 96 symbols "$ROOM_SYM"
# room-2: Source Sans 3 400 at the same 96 px and the same subset (SPEC §2.5).
conv pf_font_room_2  "$REG" 96 symbols "$ROOM_SYM"

echo "fonts ok -> $OUT"
