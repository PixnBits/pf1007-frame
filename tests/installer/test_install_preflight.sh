#!/bin/sh
# Install preflight accepts only one valid raw_sha256 and one valid raw_bytes.
# The full gzip read is stubbed here so a dropped pair check is visible.
# The end-to-end run uses the real check.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"

fail() {
    printf '%s\n' "test_install_preflight: $*" >&2
    if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then
        printf '%s\n' '--- log ---' >&2
        cat "$PF_LOG" >&2 || true
    fi
    if [ -n "${T:-}" ] && [ -f "$T/err" ]; then
        printf '%s\n' '--- err ---' >&2
        cat "$T/err" >&2 || true
    fi
    exit 1
}

GZ=cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc
SHA=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
SHA_UP=AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
SHA_G=gggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggg

U=$(mktemp -d)
pf_tmp_register "$U"
cleanup_u() {
    rm -rf "$U"
    if [ -n "${T:-}" ]; then
        installer_cleanup
    fi
}
trap cleanup_u EXIT

mkdir -p "$U/p3" "$U/work" "$U/p1/firstboot"
export PF_P3=$U/p3
export PF_WORK=$U/work
export PF_P1=$U/p1
export PF_LOG=$U/log
: > "$PF_LOG"

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/verify.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/targets/install.sh"

# Pair gate only. A real full verify would also refuse a bad hash and hide
# a dropped sha or bytes check.
pf_install_full_verify() {
    return 0
}

write_man() {
    printf '%s\n' "$1" > "$PF_P3/MANIFEST.txt"
}

expect_ok() {
    _eo_name=$1
    : > "$PF_LOG"
    if ! target_preflight; then
        fail "$_eo_name refused"
    fi
    if grep -F -q 'install preflight refused' "$PF_LOG"; then
        fail "$_eo_name logged a refusal"
    fi
}

expect_no() {
    _en_name=$1
    _en_why=$2
    : > "$PF_LOG"
    if target_preflight; then
        fail "$_en_name accepted"
    fi
    if ! grep -F -q "$_en_why" "$PF_LOG"; then
        fail "$_en_name missing [$_en_why]"
    fi
}

line1="$GZ  12  emmc-user.img.gz"

write_man "$line1
raw_sha256=$SHA
raw_bytes=4096"
expect_ok "valid pair"

write_man "$line1"
expect_no "missing both" "install preflight refused: raw pair"

write_man "$line1
raw_sha256=$SHA"
expect_no "only sha" "install preflight refused: raw pair"

write_man "$line1
raw_bytes=4096"
expect_no "only bytes" "install preflight refused: raw pair"

write_man "$line1
raw_sha256=abcd
raw_bytes=4096"
expect_no "short sha" "install preflight refused: raw_sha256"

write_man "$line1
raw_sha256=$SHA_UP
raw_bytes=4096"
expect_no "uppercase sha" "install preflight refused: raw_sha256"

write_man "$line1
raw_sha256=$SHA_G
raw_bytes=4096"
expect_no "non-hex sha" "install preflight refused: raw_sha256"

write_man "$line1
raw_sha256=$SHA
raw_bytes=0"
expect_no "zero bytes" "install preflight refused: raw_bytes"

write_man "$line1
raw_sha256=$SHA
raw_bytes=01"
expect_no "leading zero" "install preflight refused: raw_bytes"

write_man "$line1
raw_sha256=$SHA
raw_bytes=12x"
expect_no "non-digit bytes" "install preflight refused: raw_bytes"

write_man "$line1
raw_sha256=$SHA
raw_bytes=10000000000000000000"
expect_no "twenty digits" "install preflight refused: raw_bytes"

write_man "$line1
raw_sha256=$SHA
raw_bytes=9223372036854775808"
expect_no "above int64" "install preflight refused: raw_bytes"

write_man "$line1
raw_sha256=$GZ
raw_bytes=4096"
expect_no "sha equals gzip hash" "install preflight refused: raw hash matches gzip hash"

rm -f "$PF_P3/MANIFEST.txt"
expect_no "missing manifest" "install preflight refused: MANIFEST.txt missing"

write_man "$line1
raw_sha256=$SHA
raw_sha256=$SHA
raw_bytes=4096"
expect_no "duplicate sha" "install preflight refused: raw pair"

write_man "$line1
raw_sha256=${SHA}=extra
raw_bytes=4096"
expect_no "garbage sha field" "install preflight refused: raw pair"

write_man "$line1
raw_sha256=$SHA
raw_bytes=4096"
printf '\000' >> "$PF_P3/MANIFEST.txt"
expect_no "nul byte" "install preflight refused: raw pair"
if [ "${PF_VERIFY_CODE:-}" != E-22 ]; then
    fail "nul byte code ${PF_VERIFY_CODE:-unset}"
fi

(
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/targets/none.sh"
    if ! target_preflight; then
        printf '%s\n' 'none preflight refused' >&2
        exit 1
    fi
) || fail "none target preflight"

# End to end. A good pair reaches the install stub. A manifest without the
# pair stops before it. backup.done is rewritten so the missing pair is kept.
installer_build
installer_setup
export PF_INSTALLER_DECISION=notnow
set +e
installer_run >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    fail "backup run rc $_rc"
fi
grep -q '^raw_sha256=' "$PF_P3/MANIFEST.txt" || fail "backup did not record raw_sha256"
grep -q '^raw_bytes=' "$PF_P3/MANIFEST.txt" || fail "backup did not record raw_bytes"

export PF_INSTALLER_DECISION=install
: > "$PF_LOG"
: > "$T/err"
set +e
installer_run >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    fail "good pair run rc $_rc"
fi
if ! grep -F -q 'install target is not available in this build' "$PF_LOG" "$T/err"; then
    fail "good pair did not reach target_apply"
fi
if grep -F -q 'install preflight refused' "$PF_LOG" "$T/err"; then
    fail "good pair was refused by preflight"
fi

grep -v -E '^(raw_sha256|raw_bytes)=' "$PF_P3/MANIFEST.txt" > "$T/man.tmp"
mv "$T/man.tmp" "$PF_P3/MANIFEST.txt"
sha256sum "$PF_P3/MANIFEST.txt" | awk '{ print $1 }' > "$T/p1/firstboot/backup.done"
: > "$PF_LOG"
: > "$T/err"
set +e
installer_run >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    fail "missing pair run rc $_rc"
fi
# stderr is this run. The p2 log keeps earlier boots, including a good apply.
if ! grep -F -q 'install preflight refused' "$T/err"; then
    fail "missing pair did not refuse"
fi
if ! grep -F -q 'E-22' "$T/screen.txt"; then
    fail "missing pair screen was not E-22"
fi
if grep -F -q 'install target is not available in this build' "$T/err"; then
    fail "missing pair reached target_apply"
fi
if grep -F -q 'target apply refused' "$T/err"; then
    fail "missing pair called target_apply"
fi

echo "test_install_preflight ok"
