#!/bin/sh
# The verification record is not in this tree, so the initramfs list
# does not ship it. It is added only after the owner measures a frame.
set -eu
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

_repo=$ROOT/image/installer/lib/sd-env.verified
if [ -e "$_repo" ] || [ -L "$_repo" ]; then
    fail "image/installer/lib/sd-env.verified is present. It is added only after the owner measures the SD env on a frame and commits the record. This tree must not ship it."
fi
if grep -n 'sd-env.verified' "$ROOT/image/initramfs/list.txt.in"; then
    fail "list.txt.in names sd-env.verified"
fi
printf '%s\n' "ok repo has no sd env record"

T=$(mktemp -d "${TMPDIR:-/tmp}/sd-env-pack.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
    pf_tmp_shutdown
}
trap cleanup EXIT

pack_line='file /usr/lib/pf1007/sd-env.verified image/installer/lib/sd-env.verified 644 0 0'

run_gen() {
    _out=$1
    shift
    mkdir -p "$_out"
    stub_list_sources "$ROOT" "$_out" "$_out/frame"
    printf 'u-boot-emmc-fixture\n' > "$_out/u-boot-emmc.bin"
    set +e
    # -u clears a caller-set test mode. A later NAME=value in "$@" sets it again.
    env -u PF_FIRMWARE_DIR -u PF_INSTALLER_TEST -u PF_SD_ENV_RECORD_SRC \
        PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
        PF_GEN_OUT="$_out" \
        PF_FRAME_DIR="$_out/frame" \
        "$@" \
        "$ROOT/image/initramfs/gen.sh" >"$_out.stdout" 2>"$_out.stderr"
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

has_line() {
    grep -F -x -q -- "$pack_line" "$1/initramfs/list.txt"
}

run_gen "$T/absent"
if has_line "$T/absent"; then
    fail "shipped list contains sd-env.verified without a record in the tree"
fi
printf '%s\n' "ok generated initramfs list omits the record"

printf 'name=uboot.env\nsize=65536\ncrc=ok\nmeasured_by=owner\n' > "$T/rec"
run_gen "$T/present" PF_INSTALLER_TEST=1 PF_SD_ENV_RECORD_SRC="$T/rec"
_present_line="file /usr/lib/pf1007/sd-env.verified $T/rec 644 0 0"
if ! grep -F -x -q -- "$_present_line" "$T/present/initramfs/list.txt"; then
    fail "test-mode record was not packed"
fi
if has_line "$T/present"; then
    fail "test-mode list used the repo path while the repo file is absent"
fi
printf '%s\n' "ok a regular test record is listed"

ln -s "$T/rec" "$T/rec.link"
run_gen "$T/link" PF_INSTALLER_TEST=1 PF_SD_ENV_RECORD_SRC="$T/rec.link"
if has_line "$T/link"; then
    fail "symlink record was packed"
fi
printf '%s\n' "ok a symlink record is not packed"

run_gen "$T/prod" PF_SD_ENV_RECORD_SRC="$T/rec"
if has_line "$T/prod"; then
    fail "production gen honored PF_SD_ENV_RECORD_SRC"
fi
printf '%s\n' "ok production gen ignores the test record path"

echo "test_sd_env_pack ok"
