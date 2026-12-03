#!/bin/sh
# tools/emmc-arming-status.sh is read-only. The committed record and the
# boot0 pin arm the real tree. A fixture with the record removed, a bad
# pin, or an invalid record stays unarmed.
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
fail() {
    printf '%s\n' "test_arming_status: $*" >&2
    if [ -n "${T:-}" ] && [ -f "$T/status.out" ]; then
        cat "$T/status.out" >&2 || true
        cat "$T/status.err" >&2 || true
    fi
    exit 1
}

TOOL=$ROOT/tools/emmc-arming-status.sh
if [ ! -f "$TOOL" ]; then
    fail "missing tools/emmc-arming-status.sh"
fi

T=$(mktemp -d "${TMPDIR:-/tmp}/arming-status.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

{
    printf 'name=uboot.env\n'
    printf 'size=65536\n'
    printf 'crc=ok\n'
    printf 'measured_by=owner\n'
} > "$T/four"

run_status() {
    _tree=$1
    set +e
    "$TOOL" "$_tree" >"$T/status.out" 2>"$T/status.err"
    _rc=$?
    set -e
    if [ "$_rc" -ne 0 ]; then
        fail "status tool exit $_rc for $_tree"
    fi
}

expect_lines() {
    _name=$1
    _rec=$2
    _pin=$3
    _danger=$4
    if ! grep -F -x -q "sd_env_record=$_rec" "$T/status.out"; then
        fail "$_name: want sd_env_record=$_rec"
    fi
    if ! grep -F -x -q "boot0_pin=$_pin" "$T/status.out"; then
        fail "$_name: want boot0_pin=$_pin"
    fi
    if ! grep -F -x -q "brom_proof_producer=runtime" "$T/status.out"; then
        fail "$_name: want brom_proof_producer=runtime"
    fi
    if ! grep -F -x -q "ARMING_DANGEROUS=$_danger" "$T/status.out"; then
        fail "$_name: want ARMING_DANGEROUS=$_danger"
    fi
    if ! grep -F -x -q "rw_release=kernel-one-way" "$T/status.out"; then
        fail "$_name: want rw_release=kernel-one-way"
    fi
    _n=$(wc -l < "$T/status.out" | tr -d ' ')
    if [ "$_n" -ne 5 ]; then
        fail "$_name: want 5 lines, got $_n"
    fi
    printf '%s\n' "ok $_name"
}

copy_needed() {
    _dest=$1
    mkdir -p "$_dest/image/installer/lib" "$_dest/image/uboot" "$_dest/tools"
    cp "$ROOT/image/installer/lib/common.sh" "$_dest/image/installer/lib/common.sh"
    cp "$ROOT/image/installer/lib/emmc-write.sh" "$_dest/image/installer/lib/emmc-write.sh"
    cp "$ROOT/image/installer/lib/sd-fw_env.config" \
        "$_dest/image/installer/lib/sd-fw_env.config"
    cp "$ROOT/image/uboot/boot0.sha256" "$_dest/image/uboot/boot0.sha256"
    cp "$TOOL" "$_dest/tools/emmc-arming-status.sh"
    chmod 755 "$_dest/tools/emmc-arming-status.sh"
}

assert_committed_record() {
    _path=$ROOT/image/installer/lib/sd-env.verified
    if [ -L "$_path" ]; then
        fail "committed record is a symlink"
    fi
    if [ ! -f "$_path" ]; then
        fail "committed record is not a regular file"
    fi
    if [ -e "$ROOT/.git" ]; then
        _idx=$(git -C "$ROOT" ls-files -s -- image/installer/lib/sd-env.verified)
        _mode=${_idx%% *}
        if [ "$_mode" != 100644 ]; then
            fail "committed record index mode ${_mode:-missing}, want 100644"
        fi
    else
        printf '%s\n' "note: not a git checkout, skipping sd-env.verified index mode"
    fi
    if ! cmp -s "$_path" "$T/four"; then
        fail "committed record is not the four-line form"
    fi
    printf '%s\n' "ok committed record"
}

# Real tree: committed record, pin present, armed.
assert_committed_record
run_status "$ROOT"
expect_lines "real tree" ok ok 1

# Fixture: copy the committed record, then remove it. Armed stays false.
copy_needed "$T/removed"
cp "$ROOT/image/installer/lib/sd-env.verified" \
    "$T/removed/image/installer/lib/sd-env.verified"
rm -f "$T/removed/image/installer/lib/sd-env.verified"
run_status "$T/removed"
expect_lines "record removed" absent ok 0

# Record and pin both present in a fixture copy -> armed.
copy_needed "$T/ok"
cp "$ROOT/image/installer/lib/sd-env.verified" \
    "$T/ok/image/installer/lib/sd-env.verified"
run_status "$T/ok"
expect_lines "record and pin" ok ok 1

# Same record with an altered pin -> unarmed.
copy_needed "$T/badpin"
cp "$ROOT/image/installer/lib/sd-env.verified" \
    "$T/badpin/image/installer/lib/sd-env.verified"
printf '%s\n' "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" \
    > "$T/badpin/image/uboot/boot0.sha256"
run_status "$T/badpin"
expect_lines "altered pin" ok mismatch 0

# Invalid record -> unarmed and sd_env_record=invalid.
copy_needed "$T/badrec"
printf 'name=uboot.env\nsize=1\ncrc=ok\nmeasured_by=owner\n' \
    > "$T/badrec/image/installer/lib/sd-env.verified"
run_status "$T/badrec"
expect_lines "invalid record" invalid ok 0

echo "test_arming_status ok"
