#!/bin/sh
# tests/fw/lib.sh must not plant stub files in the repository out/frame
# or out/image. Snapshot those trees, run a caller that omits the frame
# directory, then require the old files to match and no tiny new file.
# An empty snapshot (clean checkout, no out/frame or out/image) is ok.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"
T=$(mktemp -d "${TMPDIR:-/tmp}/no-repo-stubs.XXXXXX")
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT

snapshot_trees() {
    _dest=$1
    {
        for _top in out/frame out/image; do
            if [ ! -d "$_top" ]; then
                continue
            fi
            find "$_top" -type f | LC_ALL=C sort | while read -r _f; do
                sha256sum "$_f"
            done
        done
    } > "$_dest"
}

verify_snapshot() {
    if [ ! -s "$1" ]; then
        return 0
    fi
    sha256sum -c "$1" >/dev/null
}

# Self-check: empty before-file, and a dirty tree whose files stay put.
self_dir=$T/self
mkdir -p "$self_dir/out/frame"
: > "$T/empty-before"
verify_snapshot "$T/empty-before"
printf 'artifact\n' > "$self_dir/out/frame/x"
(
    cd "$self_dir"
    snapshot_trees "$T/self-before"
)
if [ ! -s "$T/self-before" ]; then
    echo "dirty-tree snapshot was empty" >&2
    exit 1
fi
(
    cd "$self_dir"
    verify_snapshot "$T/self-before"
)
printf 'artifact\n' > "$self_dir/out/frame/x"
(
    cd "$self_dir"
    verify_snapshot "$T/self-before"
)

snapshot_trees "$T/before"
sh "$ROOT/tests/fw/test_firmware_modes.sh"
verify_snapshot "$T/before"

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
