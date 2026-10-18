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
# not a cut at every pixel size. SPEC v6.2.2: display 80 on 72pt, title 56 and
# title-s 44 on the 36pt cut. Kerning stays on (no --no-kerning).
cp "$STAGE/lit/fonts/ttf/Literata72pt-Regular.ttf" "$FONT_DIR/Literata72pt-Regular.ttf"
cp "$STAGE/lit/fonts/ttf/Literata36pt-Regular.ttf" "$FONT_DIR/Literata36pt-Regular.ttf"
cp "$STAGE/lit/fonts/ttf/Literata-Regular.ttf" "$FONT_DIR/Literata-Regular.ttf"
cp "$STAGE/lit/OFL.txt" "$FONT_DIR/OFL-Literata.txt"
cp "$STAGE/ss/TTF/SourceSans3-Regular.ttf" "$FONT_DIR/SourceSans3-Regular.ttf"
cp "$STAGE/ss/TTF/SourceSans3-Medium.ttf" "$FONT_DIR/SourceSans3-Medium.ttf"
cp "$STAGE/ss/TTF/SourceSans3-Semibold.ttf" "$FONT_DIR/SourceSans3-Semibold.ttf"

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

# Base repertoire: printable ASCII plus … – · “ ” ‘ ’ •  (SPEC §2.3).
# U+2212 is only a hit-target label, not drawn; it is not in the subset.
BASE_RANGE="32-126"
BASE_SYM=$(printf '%s' '…–·“”‘’•')
# Printable ASCII 32-126 so the symbols layer can preview every key face.
PREVIEW_SYM=$(python3 -c 'import sys; sys.stdout.write("".join(chr(c) for c in range(32,127)))')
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
            --font "$font" --size "$size" --bpp 4 --no-compress \
            --format lvgl --lv-font-name "$name" --lv-include "lvgl.h" \
            -o "$OUT/$name.c" --range "$BASE_RANGE" --symbols "$sym"
    else
        npx -y lv_font_conv@1.5.3 \
            --font "$font" --size "$size" --bpp 4 --no-compress \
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
conv pf_font_title   "$L36" 56 range   "$BASE_SYM"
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
