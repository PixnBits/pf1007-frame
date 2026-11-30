#!/bin/sh
# Release trees reject manifest names, manifest hashes, list.txt sources,
# and packed uInitrd contents. With no argument this uses a synthetic tree
# and then the PF_GEN_OUT image tree when one is present.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"
# shellcheck disable=SC1091
. "$ROOT/image/gates.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT

# fwtool ships in the initramfs from issue 63. It must not look like vendor firmware.
if ! grep -qE '^file /usr/bin/fwtool ' "$ROOT/image/initramfs/list.txt.in"; then
    echo "fwtool missing from the release initramfs list" >&2
    exit 1
fi
for _upd in \
    '^file /usr/sbin/pf1007-apply .* 700 0 0$' \
    '^file /usr/sbin/fw_printenv ' \
    '^file /usr/sbin/fw_setenv @IMAGE@/fw_printenv ' \
    '^file /etc/fw_env.config ' \
    '^file /usr/share/pf1007/update-pub.pem ' \
    '^file /usr/share/pfboot/boot-emmc.cmd ' \
    '^file /usr/lib/pf1007/pf-update-commit.sh '
do
    if ! grep -qE "$_upd" "$ROOT/image/initramfs/list.txt.in"; then
        echo "update entry missing from the release initramfs list: $_upd" >&2
        exit 1
    fi
done

mkdir -p "$work/clean/p1" "$work/clean/sd-p2/config" "$work/clean/initramfs"
printf 'clean\n' > "$work/clean/p1/BUILDINFO"
printf 'prefs\n' > "$work/clean/sd-p2/config/prefs.txt"
printf 'note\n' > "$work/clean/src.txt"
printf '%s\n' "file /etc/note $work/clean/src.txt 644 0 0" \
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

# list.txt source outside the root whose bytes match a synthetic manifest.
mkdir -p "$work/outroot/p1" "$work/outroot/initramfs"
printf 'outside\n' > "$work/outside.bin"
out_hash=$(sha256sum "$work/outside.bin" | awk '{ print $1 }')
printf '%s  %s\n' "$out_hash" planted.bin > "$work/out.sha256"
printf '%s\n' "file /lib/foo $work/outside.bin 644 0 0" \
    > "$work/outroot/initramfs/list.txt"
if image_assert_release_manifest "$work/outroot" "$work/out.sha256" \
    >/dev/null 2>"$work/outsrc.err"; then
    echo "outside list source with a manifest hash was accepted" >&2
    exit 1
fi
grep -q 'firmware manifest hash' "$work/outsrc.err"

mkdir -p "$work/missroot/initramfs"
printf '%s\n' "file /lib/foo $work/does-not-exist.bin 644 0 0" \
    > "$work/missroot/initramfs/list.txt"
if image_assert_release_manifest "$work/missroot" "$work/out.sha256" \
    >/dev/null 2>"$work/misssrc.err"; then
    echo "missing list source was accepted" >&2
    exit 1
fi
grep -q 'missing list source' "$work/misssrc.err"

mkdir -p "$work/ui-clean"
printf 'ok\n' > "$work/ui-clean/hello.txt"
make_uinitrd "$work/ui-clean" "$work/clean.uInitrd"
image_assert_release_uinitrd "$work/clean.uInitrd" "$work/plant.sha256"

mkdir -p "$work/ui-hash"
printf 'plant-hash\n' > "$work/ui-hash/note.txt"
make_uinitrd "$work/ui-hash" "$work/hash.uInitrd"
if image_assert_release_uinitrd "$work/hash.uInitrd" "$work/plant.sha256" \
    >/dev/null 2>"$work/uihash.err"; then
    echo "uInitrd with a manifest hash was accepted" >&2
    exit 1
fi

mkdir -p "$work/ui-name"
printf 'name\n' > "$work/ui-name/fw_patch_8800dc_u02h.bin"
make_uinitrd "$work/ui-name" "$work/name.uInitrd"
if image_assert_release_uinitrd "$work/name.uInitrd" \
    >/dev/null 2>"$work/uiname.err"; then
    echo "uInitrd with a manifest name was accepted" >&2
    exit 1
fi

mkdir -p "$work/missing-u/p1"
printf 'x\n' > "$work/missing-u/p1/BUILDINFO"
if image_assert_release_uinitrd "$work/missing-u/p1/uInitrd" \
    >/dev/null 2>"$work/missu.err"; then
    echo "missing uInitrd was accepted" >&2
    exit 1
fi
grep -q 'missing uInitrd' "$work/missu.err"

require_uinitrd() {
    _ru=$1
    if [ ! -f "$_ru/uInitrd" ] || [ ! -f "$_ru/p1/uInitrd" ]; then
        echo "missing uInitrd" >&2
        return 1
    fi
    image_assert_release_manifest "$_ru"
    image_assert_release_uinitrd "$_ru/uInitrd"
    image_assert_release_uinitrd "$_ru/p1/uInitrd"
}

if [ -n "${1:-}" ]; then
    require_uinitrd "$1"
else
    tree=${PF_GEN_OUT:-$ROOT/out/image}
    tree=$(realpath -m "$tree")
    if [ -d "$tree" ] && { [ -f "$tree/p1/BUILDINFO" ] || [ -f "$tree/initramfs/list.txt" ]; }; then
        require_uinitrd "$tree"
    else
        echo "only the synthetic checks ran"
    fi
fi
echo "test_release_has_no_firmware ok"
