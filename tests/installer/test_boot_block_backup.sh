#!/bin/sh
# boot0/boot1 are copied when they are not regular files (block-device seam).
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build
installer_setup

serve_fifo() {
    _src=$1
    _fifo=$2
    while cat "$_src" > "$_fifo" 2>/dev/null; do
        break # One payload: reopening before gzip closes can concatenate copies.
    done
}

mv "$T/boot0.bin" "$T/boot0.content"
mv "$T/boot1.bin" "$T/boot1.content"
mkfifo "$T/boot0.bin"
mkfifo "$T/boot1.bin"
serve_fifo "$T/boot0.content" "$T/boot0.bin" &
pid0=$!
serve_fifo "$T/boot1.content" "$T/boot1.bin" &
pid1=$!
cleanup() {
    kill "$pid0" "$pid1" 2>/dev/null || true
    wait "$pid0" "$pid1" 2>/dev/null || true
    installer_cleanup
}
trap cleanup EXIT

export PF_BACKUP_SRC_BLOCK=1
export PF_LIB=$ROOT/image/installer/lib
# shellcheck disable=SC1091
. "$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "$PF_LIB/backup.sh"
if ! pf_readable_backup_src "$T/boot0.bin"; then
    echo "fifo boot0 was not a readable backup source" >&2
    exit 1
fi

installer_run >/dev/null 2>"$T/err" || true
if [ ! -f "$T/p3/boot0.bin.gz" ] || [ ! -f "$T/p3/boot1.bin.gz" ]; then
    echo "boot0/boot1 were not backed up from the block seam" >&2
    cat "$T/err" >&2
    ls -la "$T/p3" >&2 || true
    exit 1
fi
gzip -dc "$T/p3/boot0.bin.gz" > "$T/boot0.got"
gzip -dc "$T/p3/boot1.bin.gz" > "$T/boot1.got"
cmp "$T/boot0.content" "$T/boot0.got"
cmp "$T/boot1.content" "$T/boot1.got"
installer_emmc_unchanged
echo "test_boot_block_backup ok"
