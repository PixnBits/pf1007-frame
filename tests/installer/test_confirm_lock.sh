#!/bin/sh
# Rebuild the host installer-screen test from this tree and run the
# confirm-lock and size-bound cases. LVGL objects come from the original
# out/obj/screen. This script does not build LVGL.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
if [ -L "$ROOT/out/obj" ]; then
    _obj=$(readlink -f "$ROOT/out/obj")
    ORIG=$(CDPATH= cd -- "$(dirname "$_obj")/.." && pwd)
else
    ORIG=$ROOT
fi
if [ ! -d "$ORIG/out/obj/screen/third_party/lvgl" ]; then
    printf '%s\n' "out/obj/screen is missing; build out/bin/pf1007-installer-screens first" >&2
    exit 1
fi

TD=$(mktemp -d "${TMPDIR:-/tmp}/confirm-lock.XXXXXX")
pf_tmp_register "$TD"
trap 'rm -rf "$TD"' EXIT
CC=${CC:-gcc}
SHA=$(git -C "$ORIG" rev-parse HEAD 2>/dev/null || printf '%s' unknown)

cflags() {
    # shellcheck disable=SC2086
    "$CC" -std=c11 -Wall -Wextra -Wno-unused-parameter -O2 -D_GNU_SOURCE \
        -DLV_CONF_INCLUDE_SIMPLE \
        -DPF_BUILD_SHA="\"$SHA\"" \
        -I"$ROOT/src/installer" \
        -I"$ORIG" \
        -I"$ORIG/ui" \
        -I"$ORIG/platform" \
        -I"$ORIG/backend" \
        -I"$ORIG/config" \
        -I"$ORIG/input" \
        -I"$ORIG/photo" \
        -I"$ORIG/third_party/lvgl" \
        -I"$ORIG/out/libjpeg/native/include" \
        -pthread \
        -c "$1" -o "$2"
}

cflags "$ROOT/src/installer/screens.c" "$TD/screens.o"
cflags "$ROOT/src/installer/screens_copy.c" "$TD/screens_copy.o"
cflags "$ROOT/src/installer/qr.c" "$TD/qr.o"
cflags "$ROOT/src/installer/ui_log.c" "$TD/ui_log.o"
cflags "$ROOT/tests/test_installer_screens.c" "$TD/test.o"

find "$ORIG/third_party/lvgl/src" -name '*.c' \
    ! -path '*/drivers/*' \
    ! -path '*/libs/*' \
    ! -path '*/draw/nxp/*' \
    ! -path '*/draw/vg_lite/*' \
    ! -path '*/draw/sdl/*' \
    ! -path '*/draw/eve/*' \
    ! -path '*/draw/dma2d/*' \
    ! -path '*/draw/nema_gfx/*' \
    ! -path '*/draw/opengles/*' \
    ! -path '*/draw/nanovg/*' \
    ! -path '*/draw/espressif/*' \
    ! -path '*/draw/sifli/*' \
    ! -path '*/draw/snapshot/*' \
    ! -path '*/draw/renesas/*' \
    ! -path '*/font/freetype/*' \
    ! -path '*/font/tiny_ttf/*' \
    ! -path '*/font/binfont_loader/*' \
    ! -path '*/font/font_manager/*' \
    ! -path '*/font/imgfont/*' \
    ! -name 'lv_font_montserrat_*' \
    ! -name 'lv_font_dejavu_*' \
    ! -name 'lv_font_unscii_*' \
    ! -name 'lv_font_source_han_*' \
    ! -path '*/debugging/*' \
    ! -path '*/others/*' \
    | sort > "$TD/lvgl.c"

: > "$TD/objs"
while IFS= read -r _c; do
    _rel=${_c#"$ORIG/"}
    _rel=${_rel%.c}
    _obj="$ORIG/out/obj/screen/$_rel.o"
    if [ ! -f "$_obj" ]; then
        printf '%s\n' "missing $_obj" >&2
        exit 1
    fi
    printf '%s\n' "$_obj" >> "$TD/objs"
done < "$TD/lvgl.c"

for _extra in \
    ui/fonts/pf_font_body.o \
    ui/fonts/pf_font_title.o \
    ui/fonts/pf_font_title_s.o \
    ui/fonts/pf_font_lead.o \
    ui/fonts/pf_font_label.o \
    ui/fonts/pf_font_meta.o \
    ui/fonts/pf_font_action.o \
    ui/icons_gen.o \
    ui/theme.o \
    platform/pngwrite.o \
    platform/rotate270.o
do
    _obj="$ORIG/out/obj/screen/$_extra"
    if [ ! -f "$_obj" ]; then
        printf '%s\n' "missing $_obj" >&2
        exit 1
    fi
    printf '%s\n' "$_obj" >> "$TD/objs"
done

{
    printf '%s\n' "$TD/screens.o" "$TD/screens_copy.o" "$TD/qr.o" "$TD/ui_log.o" "$TD/test.o"
    cat "$TD/objs"
} > "$TD/link.rsp"
"$CC" -o "$TD/bin" @"$TD/link.rsp" -lm -pthread

"$TD/bin" --confirm-lock-only
"$TD/bin" --size-bounds-only
printf '%s\n' "test_confirm_lock ok"
