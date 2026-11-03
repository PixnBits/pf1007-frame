#!/bin/sh
# Release trees reject manifest names, manifest hashes, and p1/firmware.
# With no argument this uses a synthetic tree. With a directory argument it
# also checks that generated tree, including uInitrd when present.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
# shellcheck disable=SC1091
. "$ROOT/image/gates.sh"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mkdir -p "$work/clean/p1" "$work/clean/sd-p2/config" "$work/clean/initramfs"
printf 'clean\n' > "$work/clean/p1/BUILDINFO"
printf 'prefs\n' > "$work/clean/sd-p2/config/prefs.txt"
printf '%s\n' 'file /usr/bin/fwtool out/frame/fwtool 755 0 0' \
    > "$work/clean/initramfs/list.txt"
image_assert_release_manifest "$work/clean"

mkdir -p "$work/empty-fw/p1/firmware"
printf 'x\n' > "$work/empty-fw/p1/note.txt"
if image_assert_release_manifest "$work/empty-fw" >/dev/null 2>"$work/empty.err"; then
    echo "empty p1/firmware was accepted" >&2
    exit 1
fi

# Basename matches the manifest. The bytes do not, and the file is not under
# p1/firmware, so only the name check may reject it.
mkdir -p "$work/plant-name/p1/extra"
printf 'plant-name\n' > "$work/plant-name/p1/extra/fw_patch_8800dc_u02h.bin"
plant_hash=$(sha256sum "$work/plant-name/p1/extra/fw_patch_8800dc_u02h.bin" | awk '{ print $1 }')
if awk -v h="$plant_hash" '$1 == h { found = 1 } END { exit found ? 0 : 1 }' \
    "$ROOT/image/firmware.sha256"; then
    echo "planted name collided with a manifest hash" >&2
    exit 1
fi
if image_assert_release_manifest "$work/plant-name" >/dev/null 2>"$work/name.err"; then
    echo "planted manifest name was accepted" >&2
    exit 1
fi

# The manifest name does not match this file. The hash does, so only the
# hash check may reject it.
mkdir -p "$work/plant-hash/p1/extra"
printf 'plant-hash\n' > "$work/plant-hash/p1/extra/note.txt"
note_hash=$(sha256sum "$work/plant-hash/p1/extra/note.txt" | awk '{ print $1 }')
printf '%s  %s\n' "$note_hash" other-name.bin > "$work/plant.sha256"
if image_assert_release_manifest "$work/plant-hash" "$work/plant.sha256" \
    >/dev/null 2>"$work/hash.err"; then
    echo "planted manifest hash was accepted" >&2
    exit 1
fi

check_tree() {
    _tree=$1
    image_assert_release_manifest "$_tree"
    for _u in "$_tree/uInitrd" "$_tree/p1/uInitrd"; do
        if [ ! -f "$_u" ]; then
            continue
        fi
        _unpack=$(mktemp -d)
        dd if="$_u" of="$_unpack/payload.gz" bs=64 skip=1 status=none
        gzip -dc "$_unpack/payload.gz" > "$_unpack/initrd.cpio"
        cpio -it < "$_unpack/initrd.cpio" > "$_unpack/list.txt"
        mkdir -p "$_unpack/root"
        set +e
        (cd "$_unpack/root" && cpio -idm --quiet --no-absolute-filenames < "$_unpack/initrd.cpio") \
            >"$_unpack/cpio.err" 2>&1
        _rc=$?
        set -e
        if [ "$_rc" -ne 0 ]; then
            if grep -v -E 'mknod|Operation not permitted|privileged' "$_unpack/cpio.err" | grep -q .; then
                cat "$_unpack/cpio.err" >&2
                rm -rf "$_unpack"
                return 1
            fi
        fi
        image_assert_release_manifest "$_unpack/root"
        rm -rf "$_unpack"
    done
}

if [ -n "${1:-}" ]; then
    check_tree "$1"
fi
echo "test_release_has_no_firmware ok"
