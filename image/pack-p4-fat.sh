#!/bin/sh
# Pack the PFREPORT FAT16 image: README.TXT and a deterministic uboot.env.
# Regular files only. No loop device.
# The env blob is built from a u-boot-initial-env text file so a valid
# FAT load keeps the compiled-in defaults (including bootcmd). An empty
# env_t would import successfully and clear those defaults.
set -eu
export PYTHONDONTWRITEBYTECODE=1
if [ $# -ne 4 ]; then
    echo "usage: pack-p4-fat.sh MKFAT16 IMAGE WORKDIR INITIAL_ENV" >&2
    exit 2
fi
mk=$1
img=$2
work=$3
initial=$4
case "$img" in
    /dev | /dev/*)
        echo "refuse $img" >&2
        exit 1
        ;;
esac
if [ -L "$img" ] || [ -b "$img" ] || [ -c "$img" ]; then
    echo "refuse special file $img" >&2
    exit 1
fi
if [ -e "$img" ] && [ ! -f "$img" ]; then
    echo "refuse non-regular $img" >&2
    exit 1
fi
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
"$mk" format "$img" $((32 * 1048576))
note=$work/p4-note.txt
printf 'PF1007 report will appear here after first boot.\n' > "$note"
"$mk" put "$img" "$note" README.TXT
envf=$work/uboot.env
python3 "$root/image/sd-env-blob.py" "$initial" "$envf"
"$mk" put "$img" "$envf" uboot.env
