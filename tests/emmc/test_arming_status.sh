#!/bin/sh
# tools/emmc-arming-status.sh reads a packed initramfs, not the source tree.
# The cpio is built from list.txt.in plus the gen.sh record rule. A missing
# pack line leaves that file out, so the real-tree case fails closed.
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

# Pack only what list.txt.in names, plus the record gen.sh adds.
pack_listed() {
    _srcroot=$1
    _cpio=$2
    _stage=$(mktemp -d "$T/stage.XXXXXX")
    _list=$_srcroot/image/initramfs/list.txt.in
    if [ ! -f "$_list" ]; then
        fail "missing list $_list"
    fi
    while read -r _kind _path _file _mode _uid _gid; do
        [ "${_kind:-}" = file ] || continue
        [ -n "${_path:-}" ] || continue
        [ -n "${_file:-}" ] || continue
        _rel=${_path#/}
        _from=
        case $_file in
            @IMAGE@/boot0.sha256)
                _from=$_srcroot/image/uboot/boot0.sha256
                ;;
            @*|/*)
                continue
                ;;
            *)
                _from=$_srcroot/$_file
                ;;
        esac
        if [ -n "$_from" ] && [ -f "$_from" ] && [ ! -L "$_from" ]; then
            mkdir -p "$_stage/$(dirname "$_rel")"
            cp "$_from" "$_stage/$_rel"
        fi
    done < "$_list"
    _rec=$_srcroot/image/installer/lib/sd-env.verified
    if [ -f "$_rec" ] && [ ! -L "$_rec" ]; then
        mkdir -p "$_stage/usr/lib/pf1007"
        cp "$_rec" "$_stage/usr/lib/pf1007/sd-env.verified"
    fi
    mkdir -p "$_stage/etc"
    printf 'PF_EMMC_BOOT0=uboot\n' > "$_stage/etc/pf1007-build"
    (
        cd "$_stage"
        find . -print | LC_ALL=C sort | cpio -o -H newc
    ) > "$_cpio" 2>/dev/null
    rm -rf "$_stage"
}

run_status() {
    _cpio=$1
    set +e
    "$TOOL" "$_cpio" >"$T/status.out" 2>"$T/status.err"
    _rc=$?
    set -e
    if [ "$_rc" -ne 0 ]; then
        fail "status tool exit $_rc for $_cpio"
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

seed() {
    _dest=$1
    mkdir -p "$_dest/image/initramfs" "$_dest/image/uboot"
    cp -a "$ROOT/image/installer" "$_dest/image/installer"
    cp "$ROOT/image/initramfs/list.txt.in" "$_dest/image/initramfs/list.txt.in"
    cp "$ROOT/image/uboot/boot0.sha256" "$_dest/image/uboot/boot0.sha256"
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

assert_committed_record
pack_listed "$ROOT" "$T/real.cpio"
run_status "$T/real.cpio"
expect_lines "real tree" ok ok 1

seed "$T/removed"
rm -f "$T/removed/image/installer/lib/sd-env.verified"
pack_listed "$T/removed" "$T/removed.cpio"
run_status "$T/removed.cpio"
expect_lines "record removed" absent ok 0

seed "$T/ok"
pack_listed "$T/ok" "$T/ok.cpio"
run_status "$T/ok.cpio"
expect_lines "record and pin" ok ok 1

seed "$T/badpin"
printf '%s\n' "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" \
    > "$T/badpin/image/uboot/boot0.sha256"
pack_listed "$T/badpin" "$T/badpin.cpio"
run_status "$T/badpin.cpio"
expect_lines "altered pin" ok mismatch 0

seed "$T/badrec"
printf 'name=uboot.env\nsize=1\ncrc=ok\nmeasured_by=owner\n' \
    > "$T/badrec/image/installer/lib/sd-env.verified"
pack_listed "$T/badrec" "$T/badrec.cpio"
run_status "$T/badrec.cpio"
expect_lines "invalid record" invalid ok 0

echo "test_arming_status ok"
