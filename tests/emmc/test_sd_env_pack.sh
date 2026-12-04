#!/bin/sh
# The committed record is a regular file. list.txt.in does not name it.
# gen.sh adds the pack line only when that file is a regular non-symlink.
# Absent, symlink, and test-override cases use a fixture root under mktemp.
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"
fail() {
    printf '%s\n' "test_sd_env_pack: $*" >&2
    exit 1
}

T=$(mktemp -d "${TMPDIR:-/tmp}/sd-env-pack.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
    pf_tmp_shutdown
}
trap cleanup EXIT

{
    printf 'name=uboot.env\n'
    printf 'size=65536\n'
    printf 'crc=ok\n'
    printf 'measured_by=owner\n'
} > "$T/four"

pack_line='file /usr/lib/pf1007/sd-env.verified image/installer/lib/sd-env.verified 644 0 0'

_repo=$ROOT/image/installer/lib/sd-env.verified
if [ -L "$_repo" ]; then
    fail "image/installer/lib/sd-env.verified is a symlink"
fi
if [ ! -f "$_repo" ]; then
    fail "image/installer/lib/sd-env.verified is not a regular file"
fi
if [ -e "$ROOT/.git" ]; then
    _idx=$(git -C "$ROOT" ls-files -s -- image/installer/lib/sd-env.verified)
    _mode=${_idx%% *}
    if [ "$_mode" != 100644 ]; then
        fail "record index mode ${_mode:-missing}, want 100644"
    fi
else
    printf '%s\n' "note: not a git checkout, skipping sd-env.verified index mode"
fi
if ! cmp -s "$_repo" "$T/four"; then
    fail "record is not the four-line form"
fi
if grep -n 'sd-env.verified' "$ROOT/image/initramfs/list.txt.in"; then
    fail "list.txt.in names sd-env.verified"
fi
printf '%s\n' "ok committed record; list.txt.in does not name it"

# Enough of the tree for gen.sh to compute ROOT from its own path.
# The record is not copied. Callers add a regular file or a symlink.
copy_gen_root() {
    _dest=$1
    mkdir -p "$_dest/image/initramfs" "$_dest/image/update" \
        "$_dest/image/installer/lib" "$_dest/out/image"
    cp "$ROOT/image/initramfs/gen.sh" "$_dest/image/initramfs/gen.sh"
    cp "$ROOT/image/initramfs/init" "$_dest/image/initramfs/init"
    cp "$ROOT/image/initramfs/list.txt.in" "$_dest/image/initramfs/list.txt.in"
    cp "$ROOT/image/common.sh" "$_dest/image/common.sh"
    cp "$ROOT/image/gates.sh" "$_dest/image/gates.sh"
    cp "$ROOT/image/modes.sh" "$_dest/image/modes.sh"
    cp "$ROOT/image/pin-boot0.sh" "$_dest/image/pin-boot0.sh"
    cp "$ROOT/image/firmware.sha256" "$_dest/image/firmware.sha256"
    cp "$ROOT/image/update/update-pub.pem" "$_dest/image/update/update-pub.pem"
    chmod 755 "$_dest/image/initramfs/gen.sh" "$_dest/image/pin-boot0.sh"
}

run_gen() {
    _root=$1
    _out=$2
    shift 2
    mkdir -p "$_out"
    stub_list_sources "$_root" "$_out" "$_out/frame"
    printf 'u-boot-emmc-fixture\n' > "$_out/u-boot-emmc.bin"
    set +e
    # -u clears a caller-set test mode. A later NAME=value in "$@" sets it again.
    env -u PF_FIRMWARE_DIR -u PF_INSTALLER_TEST -u PF_SD_ENV_RECORD_SRC \
        PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
        PF_GEN_OUT="$_out" \
        PF_FRAME_DIR="$_out/frame" \
        "$@" \
        "$_root/image/initramfs/gen.sh" >"$_out.stdout" 2>"$_out.stderr"
    _rc=$?
    set -e
    if [ "$_rc" -ne 0 ]; then
        cat "$_out.stderr" >&2
        fail "gen.sh failed for $_out"
    fi
    if [ ! -f "$_out/initramfs/list.txt" ]; then
        fail "gen.sh wrote no list for $_out"
    fi
}

line_count() {
    _lc_file=$1
    _lc_line=$2
    _lc_n=$(grep -F -x -c -- "$_lc_line" "$_lc_file" || true)
    printf '%s\n' "${_lc_n:-0}"
}

# Production gen.sh on the real tree lists the repo path once.
run_gen "$ROOT" "$T/real"
_real_n=$(line_count "$T/real/initramfs/list.txt" "$pack_line")
if [ "$_real_n" -ne 1 ]; then
    fail "real tree pack line count $_real_n, want 1"
fi
_real_any=$(grep -c 'sd-env.verified' "$T/real/initramfs/list.txt" || true)
if [ "${_real_any:-0}" -ne 1 ]; then
    fail "real tree sd-env.verified mentions ${_real_any:-0}, want 1"
fi
printf '%s\n' "ok production gen lists the record once"

# No record in a fixture root: production omits the line.
copy_gen_root "$T/norec"
run_gen "$T/norec" "$T/norec-out"
_norec_n=$(line_count "$T/norec-out/initramfs/list.txt" "$pack_line")
if [ "$_norec_n" -ne 0 ]; then
    fail "fixture without a record packed the line"
fi
printf '%s\n' "ok fixture without a record omits the line"

# Symlink record is not packed. The target is a regular file so a check
# that only uses -f would still pack it.
cp "$T/four" "$T/rec"
copy_gen_root "$T/linkroot"
ln -s "$T/rec" "$T/linkroot/image/installer/lib/sd-env.verified"
run_gen "$T/linkroot" "$T/link-out"
_link_n=$(line_count "$T/link-out/initramfs/list.txt" "$pack_line")
if [ "$_link_n" -ne 0 ]; then
    fail "symlink record was packed"
fi
printf '%s\n' "ok a symlink record is not packed"

# Production ignores PF_SD_ENV_RECORD_SRC when the fixture has no record.
copy_gen_root "$T/prodroot"
run_gen "$T/prodroot" "$T/prod-out" PF_SD_ENV_RECORD_SRC="$T/rec"
_prod_n=$(line_count "$T/prod-out/initramfs/list.txt" "$pack_line")
if [ "$_prod_n" -ne 0 ]; then
    fail "production gen honored PF_SD_ENV_RECORD_SRC"
fi
printf '%s\n' "ok production gen ignores the test record path"

# Test mode packs the override and puts that absolute path in the source column.
copy_gen_root "$T/testroot"
run_gen "$T/testroot" "$T/test-out" PF_INSTALLER_TEST=1 PF_SD_ENV_RECORD_SRC="$T/rec"
_present_line="file /usr/lib/pf1007/sd-env.verified $T/rec 644 0 0"
_present_n=$(line_count "$T/test-out/initramfs/list.txt" "$_present_line")
if [ "$_present_n" -ne 1 ]; then
    fail "test-mode record was not packed from the override path"
fi
_repo_n=$(line_count "$T/test-out/initramfs/list.txt" "$pack_line")
if [ "$_repo_n" -ne 0 ]; then
    fail "test-mode list used the repo path"
fi
printf '%s\n' "ok a regular test record is listed"

echo "test_sd_env_pack ok"
