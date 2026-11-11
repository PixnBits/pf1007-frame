#!/bin/sh
# tests/fw/lib.sh must not plant stub files in the repository out/frame
# or out/image. Snapshot those trees, run a caller that omits the frame
# directory, then require the old files to match and no tiny new file.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"
T=$(mktemp -d "${TMPDIR:-/tmp}/no-repo-stubs.XXXXXX")
trap 'rm -rf "$T"' EXIT

{
    for _top in out/frame out/image; do
        if [ ! -d "$_top" ]; then
            continue
        fi
        find "$_top" -type f | LC_ALL=C sort | while read -r _f; do
            sha256sum "$_f"
        done
    done
} > "$T/before"
if [ ! -s "$T/before" ]; then
    echo "snapshot of out/frame and out/image is empty" >&2
    exit 1
fi

sh "$ROOT/tests/fw/test_firmware_modes.sh"
sha256sum -c "$T/before" >/dev/null

for _top in out/frame out/image; do
    if [ ! -d "$_top" ]; then
        continue
    fi
    find "$_top" -type f -size -100c > "$T/tiny"
    if [ -s "$T/tiny" ]; then
        echo "tiny file under $_top" >&2
        cat "$T/tiny" >&2
        exit 1
    fi
done
echo "check_no_repo_stubs ok"
