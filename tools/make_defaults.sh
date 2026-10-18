#!/bin/sh
# Rebuild assets/defaults from a directory of original JPEGs.
#
# The originals are not copied into this repo. This writes only the
# pf1007-prescale renditions (<stem>.land.jpg, <stem>.port.jpg) and the
# JSON sidecars. pf1007-prescale re-encodes the RGB pixels and does not
# copy APP1, so the rendition JPEGs have no EXIF and no GPS. The sidecar
# keeps datetime_original, orientation, and the source-directory album
# name. Quality is 90.
#
# Usage: tools/make_defaults.sh <originals-dir>
# The frame image installs those files at /usr/share/pf1007/defaults
# (staged by `make frame` under out/frame/share/pf1007/defaults).
set -eu
if [ $# -ne 1 ] || [ ! -d "$1" ]; then
    echo "usage: tools/make_defaults.sh <originals-dir>" >&2
    exit 1
fi
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
OUT="$ROOT/assets/defaults"
mkdir -p "$OUT" "$ROOT/out/bin"
if [ ! -x "$ROOT/out/bin/pf1007-prescale" ]; then
    make -C "$ROOT" out/bin/pf1007-prescale
fi
"$ROOT/out/bin/pf1007-prescale" --quality 90 "$1" "$OUT"
