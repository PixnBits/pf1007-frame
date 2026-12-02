#!/bin/sh
# Static checks for the one-way release patch and its build wiring.
# Apply is dry-run only, and only when the prepared tree does not already
# contain the patch. image-kernel is the full apply.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PATCH=$ROOT/image/kernel/patches/pf1007-mmc-rw-release.patch
SERIES=$ROOT/image/kernel/patches/series
KPATCH=$ROOT/image/kbuild-patch.sh
KBUILD=$ROOT/image/kbuild.sh
HDR=$ROOT/image/kernel/pf1007_rw_release.h

fail() {
    printf '%s\n' "test_rw_release_patch: $*" >&2
    exit 1
}

if [ ! -f "$PATCH" ]; then
    fail "missing $PATCH"
fi
if [ ! -f "$HDR" ]; then
    fail "missing header"
fi
if ! grep -F -x -q 'pf1007-mmc-rw-release.patch' "$SERIES"; then
    fail "series does not list pf1007-mmc-rw-release.patch"
fi

# Only drivers/mmc/core/block.c.
paths=$(grep -E '^(--- |\+\+\+ |diff --git )' "$PATCH" || true)
if [ -z "$paths" ]; then
    fail "patch has no file headers"
fi
printf '%s\n' "$paths" | while IFS= read -r line; do
    case $line in
        *drivers/mmc/core/block.c*) ;;
        *) fail "patch touches another file: $line" ;;
    esac
done

added=$(grep -E '^\+' "$PATCH" | grep -v -E '^\+\+\+' || true)
if printf '%s\n' "$added" | grep -E 'atomic_(set|dec|sub|xchg|and|or|fetch)' >/dev/null; then
    fail "patch clears or mutates the release flag with atomic_set/dec"
fi
if ! printf '%s\n' "$added" | grep -F -q 'ATOMIC_INIT(0)'; then
    fail "patch does not initialise pf1007_rw_released to 0"
fi
if ! printf '%s\n' "$added" | grep -F -q 'atomic_cmpxchg(&pf1007_rw_released, 0, 1)'; then
    fail "patch does not commit with atomic_cmpxchg"
fi
if printf '%s\n' "$added" | grep -E 'pf1007_rw_released[[:space:]]*=' | grep -v ATOMIC_INIT >/dev/null; then
    fail "patch assigns pf1007_rw_released"
fi
if ! printf '%s\n' "$added" | grep -F -q '0600'; then
    fail "attribute mode 0600 missing"
fi
if ! printf '%s\n' "$added" | grep -F -q 'pf1007_md_force_ro(md)'; then
    fail "released helper is not used"
fi
if printf '%s\n' "$PATCH" | grep -F -q 'power_ro_lock'; then
    fail "patch touches power_ro_lock"
fi
if printf '%s\n' "$PATCH" | grep -E 'MMC_IOC' >/dev/null; then
    fail "patch touches MMC_IOC paths"
fi
if ! grep -F -q 'pf1007_card_force_ro' "$ROOT/image/kernel/pf1007-mmc-readonly.patch"; then
    fail "card-level force-ro helper missing from the readonly patch"
fi
# The readonly patch is what still blocks these. The release patch must
# not replace those call sites.
for needle in 'blocked power_ro_lock' 'blocked MMC_IOC_CMD' 'blocked MMC_IOC_MULTI_CMD'; do
    if ! grep -F -q "$needle" "$ROOT/image/kernel/pf1007-mmc-readonly.patch"; then
        fail "readonly patch lost: $needle"
    fi
done

if ! grep -F -q 'pf1007_rw_release.h' "$KPATCH"; then
    fail "kbuild-patch.sh does not copy the header"
fi
if grep -F -q 'are not applied' "$KPATCH"; then
    fail "kbuild-patch.sh still says the mmc patches are not applied"
fi
awk '
    /pf1007_rw_release\.h/ { if (!copy) copy = NR }
    /patches\/series/ { series = NR }
    END {
        if (!copy || !series || copy > series) exit 1
    }
' "$KPATCH" || fail "header is not copied before the series"

if ! grep -F -q 'image/kernel/pf1007_rw_release.h' "$KBUILD"; then
    fail "kbuild.sh stamp does not include the header"
fi

src=$ROOT/out/src/linux/drivers/mmc/core/block.c
if [ -f "$src" ] && ! grep -q 'pf1007_rw_released' "$src"; then
    log=$(patch -d "$ROOT/out/src/linux" -p1 --dry-run -F0 --forward -i "$PATCH" 2>&1) || {
        printf '%s\n' "$log" >&2
        fail "patch dry-run failed"
    }
    if printf '%s\n' "$log" | grep -E 'fuzz|offset|[Rr]ejected' >/dev/null; then
        printf '%s\n' "$log" >&2
        fail "patch needs fuzz or offset"
    fi
fi

printf '%s\n' "test_rw_release_patch ok"
