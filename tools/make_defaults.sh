#!/bin/sh
# Rebuild assets/defaults from a directory of original JPEGs.
#
# The originals are not copied into this repo. This writes only the
# pf1007-prescale renditions (<stem>.land.jpg, <stem>.port.jpg) and the
# JSON sidecars. pf1007-prescale re-encodes the RGB pixels. --keep-exif
# copies the original APP1 (GPS IFD, DateTimeOriginal, orientation 1,
# rendition pixel size; the IFD1 thumbnail is dropped). Without that
# flag a rendition has no EXIF. The sidecar keeps datetime_original,
# orientation, and the source-directory album name. It does not store
# GPS. Quality is 90. The album is the source directory's basename.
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
make -C "$ROOT" out/bin/pf1007-prescale
rm -f "$OUT"/*.land.jpg "$OUT"/*.port.jpg "$OUT"/*.json
"$ROOT/out/bin/pf1007-prescale" --keep-exif --quality 90 "$1" "$OUT"
# Installed names that differ from the original file name (stem and the
# sidecar "file" field). The original stays desert-butte.jpg in SHA256SUMS.
for pair in desert-butte:oliver-knoll; do
    from=${pair%%:*}; to=${pair#*:}
    [ -f "$OUT/$from.json" ] || continue
    mv "$OUT/$from.land.jpg" "$OUT/$to.land.jpg"
    mv "$OUT/$from.port.jpg" "$OUT/$to.port.jpg"
    sed "s/\"file\":\"$from.jpg\"/\"file\":\"$to.jpg\"/" "$OUT/$from.json" > "$OUT/$to.json"
    rm -f "$OUT/$from.json"
done
