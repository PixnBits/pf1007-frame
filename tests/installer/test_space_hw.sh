#!/bin/sh
# Hardware-path space check: both free vars unset, PF_INSTALLER_TEST=0.
# Tests always export PF_SD_FREE_BYTES; that hid the set -u fallback abort.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

T=$(mktemp -d)
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/p3" "$T/sys/block"

# Stubs: do not source pf-firstboot (real pf_die loops when TEST=0).
pf_die() {
    printf '%s\n' "$1" > "$T/die"
    printf '%s\n' "$1 $2 $3 ${4:-}" >&2
    exit 1
}
pf_is_test() {
    [ "${PF_INSTALLER_TEST:-}" = 1 ]
}
pf_log() {
    printf '%s\n' "$1" >&2
}
pf_sys() {
    printf '%s\n' "${PF_SYSFS:-$T/sys}"
}

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/space.sh"

dd if=/dev/zero of="$T/boot0" bs=4096 count=1024 status=none
dd if=/dev/zero of="$T/boot1" bs=4096 count=1024 status=none

export PF_INSTALLER_TEST=0
export PF_P3=$T/p3
export PF_BOOT0_DEV=$T/boot0
export PF_BOOT1_DEV=$T/boot1
export PF_NONZERO=643729142
export PF_SYSFS=$T/sys
unset PF_SD_FREE_BYTES PF_BACKUP_FREE || true

# Live expansion ${X:-$Y} under set -u is the r12 abort. Comments excluded.
python3 - "$ROOT/image/installer" << 'PY'
import os, re, sys
root = sys.argv[1]
pat = re.compile(r"\$\{([A-Za-z_][A-Za-z0-9_]*):-\$([A-Za-z_][A-Za-z0-9_]*)")
bad = []
for dirpath, _, files in os.walk(root):
    for name in files:
        if not name.endswith(".sh"):
            continue
        path = os.path.join(dirpath, name)
        with open(path, encoding="utf-8") as fh:
            for i, line in enumerate(fh, 1):
                if line.lstrip().startswith("#"):
                    continue
                if pat.search(line):
                    bad.append("%s:%d:%s" % (path, i, line.rstrip()))
if bad:
    sys.stderr.write("set -u fallback hazard:\n%s\n" % "\n".join(bad))
    sys.exit(1)
PY

if grep -R -n -- 'gzip -1' "$ROOT/image/installer" >/dev/null; then
    fail "gzip -1 remains in installer"
fi

# verify hashes the DECOMPRESSED stream (the zcat hash that must equal both
# raw reads). The gzip bytes may be hashed too, but only by the same single
# read that feeds gzip -dc: `pf_streamstat -s gz.stat < "$_gz" | gzip -dc | ...`.
# A second full read of the .gz (sha256sum, a second gzip -dc, cat, dd) is a
# regression of the old rule that verify reads the file once.
_vbody=$(awk '/^pf_verify_backup\(\)/{p=1} p{print} p&&/^}/{exit}' "$ROOT/image/installer/lib/verify.sh")
[ -n "$_vbody" ] || fail "pf_verify_backup body not found"
if ! printf '%s\n' "$_vbody" | grep -q '| pf_streamstat -s "\$PF_WORK/zcat.stat"'; then
    fail "verify does not hash the decompressed stream"
fi
printf '%s\n' "$_vbody" | grep -n 'pf_streamstat' | grep -v 'gzip -dc' > "$T/ss.lines" || true
while IFS= read -r _l; do
    case "$_l" in
        *'pf_streamstat -s "$PF_WORK/gz.stat" < "$_gz"'*|*'| pf_streamstat -s "$PF_WORK/zcat.stat"'*) ;;
        *) fail "verify streamstats the .gz outside the single read: $_l" ;;
    esac
done < "$T/ss.lines"
if printf '%s\n' "$_vbody" | grep -q 'sha256sum'; then
    fail "verify hashes the .gz with sha256sum (second read)"
fi
_reads=$(printf '%s\n' "$_vbody" | grep -Ec '(<|gzip -dc|cat|dd if=|zcat) *"?\$_gz')
if [ "$_reads" -ne 1 ]; then
    fail "verify reads the .gz $_reads times, want exactly one pass"
fi

need=$(
    pf_space_check() { printf '%s\n' "$1"; }
    pf_space_after_pass1
)
# 32-bit $((nz*102)) wraps; awk must stay above ~900 MiB for this nonzero.
case "$need" in
    ''|*[!0-9]*) fail "need is not a number: $need" ;;
esac
if ! awk -v n="$need" 'BEGIN { exit (n + 0 > 800000000) ? 0 : 1 }'; then
    fail "need $need looks wrapped or too small"
fi

# Both free vars unset, TEST=0: df on PF_P3, not an unbound fallback.
rm -f "$T/die"
set +e
pf_space_after_pass1
rc=$?
set -e
if [ "$rc" -ne 0 ]; then
    fail "hardware-path space check aborted (rc=$rc)"
fi
if [ -f "$T/die" ]; then
    fail "hardware-path space check died $(cat "$T/die")"
fi

# Unmeasurable: missing PF_P3, TEST=0, both free vars unset → E-03.
rm -f "$T/die"
set +e
(
    export PF_P3=$T/missing-p3
    unset PF_SD_FREE_BYTES PF_BACKUP_FREE || true
    pf_space_check 100
)
rc=$?
set -e
if [ "$rc" -eq 0 ] || [ ! -f "$T/die" ]; then
    fail "unmeasurable free space did not fail closed"
fi
grep -qx E-03.01 "$T/die" || fail "unmeasurable free space was not E-03.01"

# TEST=1 without PF_SD_FREE_BYTES also E-03 (no trap from :?).
rm -f "$T/die"
set +e
(
    export PF_INSTALLER_TEST=1
    unset PF_SD_FREE_BYTES PF_BACKUP_FREE || true
    pf_space_check 100
)
rc=$?
set -e
if [ "$rc" -eq 0 ] || [ ! -f "$T/die" ]; then
    fail "test mode with no free override did not fail closed"
fi
grep -qx E-03.01 "$T/die" || fail "test mode unmeasurable was not E-03.01"

echo "test_space_hw ok"
