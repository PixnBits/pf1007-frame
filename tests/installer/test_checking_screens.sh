#!/bin/sh
# Rebuild the host screen test and run the check-status rules.
# LVGL objects come from the original out/obj/screen.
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

TD=$(mktemp -d "${TMPDIR:-/tmp}/checking-screens.XXXXXX")
pf_tmp_register "$TD"
trap 'rm -rf "$TD"; pf_tmp_shutdown' EXIT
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
"$TD/bin" --check-rules

if [ -n "${PF_CHECK_TIMING:-}" ]; then
    NOTE=$PF_CHECK_TIMING
    mkdir -p "$(dirname "$NOTE")"
else
    NOTE=$TD/pf-check-timing.txt
fi
extract_us() {
    "$TD/bin" --time-extract | awk '/^extract_paint_us / { print $2; exit }'
}
idle_us=$(extract_us)
[ -n "${idle_us:-}" ] || {
    printf '%s\n' "test_checking_screens: extract paint missing" >&2
    exit 1
}
busy=$(mktemp -d "${TMPDIR:-/tmp}/pf-exjob.XXXXXX")
pf_tmp_register "$busy"
setsid nice -n 19 sh -c 'while :; do :; done' >/dev/null 2>&1 &
busy_pid=$!
sleep 0.1
loaded_us=$(extract_us)
if pf_own_group_ok "${busy_pid:-}"; then
    pf_own_group_signal TERM "$busy_pid" || true
fi
if pf_own_pid_ok "${busy_pid:-}"; then
    pf_own_pid_signal TERM "$busy_pid" || true
    wait "$busy_pid" 2>/dev/null || true
fi
rm -rf "$busy"
[ -n "${loaded_us:-}" ] || {
    printf '%s\n' "test_checking_screens: loaded extract paint missing" >&2
    exit 1
}
# A wait on the check would be seconds. Host paint noise is larger than a
# couple of milliseconds, so the gate only rejects a real stall.
if [ "$loaded_us" -gt $((idle_us * 10 + 20000)) ]; then
    printf '%s\n' "test_checking_screens: extract paint stalled idle=$idle_us loaded=$loaded_us" >&2
    exit 1
fi
{
    printf 'host extract_paint_us idle %s\n' "$idle_us"
    printf 'host extract_paint_us with nice-19 spinner %s\n' "$loaded_us"
} >> "$NOTE"
printf '%s\n' "test_checking_screens ok extract_us=$idle_us loaded=$loaded_us"
