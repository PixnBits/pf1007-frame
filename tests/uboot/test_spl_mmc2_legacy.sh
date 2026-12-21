#!/bin/sh
# SPL/legacy sunxi_mmc_init must force controller 2 to 4-bit, no HS, 26 MHz.
# Inspects the pinned no-mmc-hs patch. When the U-Boot archive is present,
# also applies that patch's sunxi_mmc.c hunks and checks the function.
# No docker, no network, no block device.
set -eu
export PYTHONDONTWRITEBYTECODE=1
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
CHECK=$ROOT/image/uboot/check-spl-mmc2-legacy.py
PATCH=$ROOT/image/uboot/pf1007l-v2025.10-no-mmc-hs.patch
CACHE=${PF_SRC_CACHE:-$ROOT/out/src-cache}
ARCHIVE=$CACHE/uboot
WANT_SHA=930c0db37adedb1b7939f6c7099ab8b6209c165b426066cd11e81f830242aac0

fail() {
    printf '%s\n' "test_spl_mmc2_legacy: $*" >&2
    exit 1
}

if [ ! -f "$CHECK" ]; then
    fail "missing $CHECK"
fi
if [ -L "$PATCH" ] || [ ! -f "$PATCH" ]; then
    fail "need a regular patch file: $PATCH"
fi

if ! python3 "$CHECK" --patch "$PATCH"; then
    fail "patch does not force SPL mmc2 to 4-bit / no-HS / 26 MHz"
fi

if [ -f "$ARCHIVE" ]; then
    got=$(sha256sum "$ARCHIVE" | awk '{ print $1 }')
    if [ "$got" != "$WANT_SHA" ]; then
        fail "uboot archive sha256 is $got"
    fi
    T=$(mktemp -d "${TMPDIR:-/tmp}/spl-mmc2.XXXXXX")
    pf_tmp_register "$T"
    cleanup() {
        rm -rf "$T"
    }
    trap cleanup EXIT
    _top=$(tar -tjf "$ARCHIVE" | sed -n '1s#/.*##p')
    if [ -z "$_top" ]; then
        fail "could not read archive prefix"
    fi
    mkdir -p "$T/drivers/mmc"
    tar -xjf "$ARCHIVE" -C "$T" --strip-components=1 \
        "$_top/drivers/mmc/sunxi_mmc.c"
    python3 - "$PATCH" "$T/mmc.patch" << 'PY'
import sys
from pathlib import Path
src = Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace")
keep = False
out = []
for line in src.splitlines(True):
    if line.startswith("diff --git "):
        keep = "drivers/mmc/sunxi_mmc.c" in line
    if keep:
        out.append(line)
Path(sys.argv[2]).write_text("".join(out), encoding="utf-8")
PY
    log=$(patch -d "$T" -p1 --dry-run -F0 --forward -i "$T/mmc.patch" 2>&1) || {
        printf '%s\n' "$log" >&2
        fail "sunxi_mmc.c patch dry-run failed"
    }
    if printf '%s\n' "$log" | grep -E 'fuzz|offset|[Rr]ejected' >/dev/null; then
        printf '%s\n' "$log" >&2
        fail "sunxi_mmc.c patch needs fuzz or offset"
    fi
    patch -d "$T" -p1 -F0 --forward -i "$T/mmc.patch" >/dev/null
    if ! python3 "$CHECK" --source "$T/drivers/mmc/sunxi_mmc.c"; then
        fail "patched sunxi_mmc_init does not force mmc2 to 4-bit / no-HS / 26 MHz"
    fi
fi

echo "test_spl_mmc2_legacy ok"
