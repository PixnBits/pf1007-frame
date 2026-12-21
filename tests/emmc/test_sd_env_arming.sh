#!/bin/sh
# Arming is false unless the verification record matches the SD env config
# and the boot0 pin matches. The no-record case is a fixture: the tree
# record is not staged here. This test does not call the setter unless
# the store guard is present, and the unarmed request must not create
# an env file.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
fail() {
    printf '%s\n' "test_sd_env_arming: $*" >&2
    exit 1
}

T=$(mktemp -d "${TMPDIR:-/tmp}/sd-env-arming.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
    pf_tmp_shutdown
}
trap cleanup EXIT
export T
export PF_LOG="$T/log"
export PF_SCREEN="$T/screen"
export PF_P1="$T/p1"
export PF_P4="$T/p4"
export PF_WORK_DIR="$T/work"
mkdir -p "$PF_P1/install" "$PF_P1/firstboot" "$PF_P4" "$T/work" "$T/norec/installer/lib"
cp "$ROOT/image/uboot/boot0.sha256" "$T/norec/boot0.sha256"
: > "$PF_LOG"
: > "$PF_SCREEN"
export PF_INSTALLER_TEST=1
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"
cp "$ROOT/image/installer/lib/sd-fw_env.config" "$T/norec/installer/lib/sd-fw_env.config"
export PF_LIB="$T/norec/installer/lib"
unset PF_SD_ENV_VERIFIED || true
unset PF_SD_FW_ENV_CONFIG || true

python3 - "$ROOT/image/installer/lib/emmc-write.sh" << 'PY' || fail "user path shape"
import sys
text = open(sys.argv[1], encoding="utf-8").read()
def block(start, end):
    a = text.find(start)
    b = text.find(end)
    if a < 0 or b < a:
        sys.exit("missing %s" % start)
    return text[a:b]
comment = block(
    "# mutation-anchor: sd-env-user-comment",
    "# mutation-anchor: sd-env-user-comment-end",
)
if "pf_emmc_arming_allowed" not in comment:
    sys.exit("comment")
gate = block(
    "# mutation-anchor: emmc-path-u1",
    "# mutation-anchor: emmc-path-u1-end",
)
if "if ! pf_is_test" not in gate:
    sys.exit("production branch")
if "pf_emmc_arming_allowed" not in gate:
    sys.exit("production branch")
if "return 1" not in gate:
    sys.exit("production branch")
PY
printf '%s\n' "ok user path comment and production branch"

printf 'x\n' > "$T/plain"
export PF_EMMC_NODE="$T/plain"
export PF_EMMC_DEV="$T/plain"
_got=$(pf_emmc_user_path) || fail "test mode refused a regular file"
if [ "$_got" != "$T/plain" ]; then
    fail "user path $_got"
fi
set +e
(
    unset PF_INSTALLER_TEST || true
    pf_emmc_user_path
) >/dev/null 2>&1
_prc=$?
set -e
if [ "$_prc" -eq 0 ]; then
    fail "production user path allowed a file"
fi
export PF_INSTALLER_TEST=1
unset PF_EMMC_NODE || true
unset PF_EMMC_DEV || true
printf '%s\n' "ok production user path still refuses"

_cfg_line=$(python3 - "$ROOT/image/installer/lib/sd-fw_env.config" << 'PY'
import sys
for line in open(sys.argv[1]):
    s = line.split("#", 1)[0].strip()
    if not s:
        continue
    parts = s.split()
    if len(parts) < 3:
        sys.exit(1)
    sys.stdout.write("%s %s\n" % (parts[0], int(parts[2], 0)))
    break
PY
)
_cfg_name=${_cfg_line%% *}
_cfg_size=${_cfg_line#* }

write_record() {
    _dest=$1
    _name=$2
    _size=$3
    _crc=${4:-ok}
    _who=${5:-owner}
    _extra=${6:-}
    {
        printf 'name=%s\n' "$_name"
        printf 'size=%s\n' "$_size"
        printf 'crc=%s\n' "$_crc"
        printf 'measured_by=%s\n' "$_who"
        if [ -n "$_extra" ]; then
            printf '%s\n' "$_extra"
        fi
    } > "$_dest"
}

expect_closed() {
    if pf_emmc_sd_env_verified; then
        fail "$1"
    fi
    if pf_emmc_arming_allowed; then
        fail "$1 arming"
    fi
}

export PF_INSTALLER_TEST=1
export PF_SD_ENV_VERIFIED="$T/missing"
expect_closed "missing record"
: > "$T/empty"
export PF_SD_ENV_VERIFIED="$T/empty"
expect_closed "empty record"
write_record "$T/ok.rec" "$_cfg_name" "$_cfg_size"
ln -s "$T/ok.rec" "$T/ok.link"
export PF_SD_ENV_VERIFIED="$T/ok.link"
expect_closed "symlink record"
write_record "$T/badname.rec" "not-the-env" "$_cfg_size"
export PF_SD_ENV_VERIFIED="$T/badname.rec"
expect_closed "wrong name"
write_record "$T/badsize.rec" "$_cfg_name" 1
export PF_SD_ENV_VERIFIED="$T/badsize.rec"
expect_closed "wrong size"
write_record "$T/hexsize.rec" "$_cfg_name" 0x10000
export PF_SD_ENV_VERIFIED="$T/hexsize.rec"
expect_closed "non-decimal size"
write_record "$T/badcrc.rec" "$_cfg_name" "$_cfg_size" bad
export PF_SD_ENV_VERIFIED="$T/badcrc.rec"
expect_closed "crc"
write_record "$T/badwho.rec" "$_cfg_name" "$_cfg_size" ok someone
export PF_SD_ENV_VERIFIED="$T/badwho.rec"
expect_closed "measured_by"
write_record "$T/extra.rec" "$_cfg_name" "$_cfg_size" ok owner extra=1
export PF_SD_ENV_VERIFIED="$T/extra.rec"
expect_closed "extra key"
printf 'other.env 0x00000 0x20000\n' > "$T/alt.cfg"
export PF_SD_FW_ENV_CONFIG="$T/alt.cfg"
export PF_SD_ENV_VERIFIED="$T/ok.rec"
expect_closed "config mismatch"
unset PF_SD_FW_ENV_CONFIG
printf '%s\n' "ok record rejects bad fixtures"

unset PF_SD_ENV_VERIFIED || true
export PF_LIB="$T/norec/installer/lib"
export PF_INSTALLER_TEST=1
if pf_emmc_sd_env_verified || pf_emmc_arming_allowed; then
    fail "norec lib verified"
fi
export PF_SD_ENV_VERIFIED="$T/ok.rec"
set +e
(
    unset PF_INSTALLER_TEST || true
    pf_emmc_sd_env_verified
)
_orc=$?
set -e
if [ "$_orc" -eq 0 ]; then
    fail "production honored PF_SD_ENV_VERIFIED"
fi
export PF_INSTALLER_TEST=1
unset PF_SD_ENV_VERIFIED || true
printf '%s\n' "ok override is test-only and an absent record stays closed"

python3 - "$ROOT/image/installer/lib/emmc-write.sh" << 'PY' || fail "store guard"
import sys
text = open(sys.argv[1], encoding="utf-8").read()
start = "# mutation-anchor: boot0-set-armed"
end = "# mutation-anchor: boot0-set-armed-end"
a = text.find(start)
b = text.find(end)
if a < 0 or b < a:
    sys.exit("missing store guard")
block = text[a:b]
if "pf_emmc_arming_allowed" not in block or "return 1" not in block:
    sys.exit("store does not require arming")
PY
unset PF_SD_ENV_VERIFIED || true
export PF_LIB="$T/norec/installer/lib"
export PF_INSTALLER_TEST=1
if pf_emmc_arming_allowed; then
    fail "refusing to call request while arming is true"
fi
rm -f "$PF_P4/uboot.env"
unset PF_SD_ENV_FILE || true
if pf_emmc_boot0_request; then
    fail "unarmed request returned 0"
fi
if [ -e "$PF_P4/uboot.env" ]; then
    fail "unarmed request created an env file"
fi
printf '%s\n' "ok unarmed request does not create an env file"

export PF_INSTALLER_TEST=1
export PF_SD_ENV_VERIFIED="$T/ok.rec"
if ! pf_emmc_sd_env_verified; then
    fail "test override did not verify"
fi
if ! pf_emmc_arming_allowed; then
    fail "test override did not arm"
fi
unset PF_SD_ENV_VERIFIED || true
mkdir -p "$T/usr/lib/pf1007/installer/lib"
cp "$ROOT/image/installer/lib/sd-fw_env.config" \
    "$T/usr/lib/pf1007/installer/lib/sd-fw_env.config"
cp "$ROOT/image/uboot/boot0.sha256" "$T/usr/lib/pf1007/boot0.sha256"
write_record "$T/usr/lib/pf1007/sd-env.verified" "$_cfg_name" "$_cfg_size"
export PF_LIB="$T/usr/lib/pf1007/installer/lib"
if ! pf_emmc_sd_env_verified; then
    fail "production path record did not verify in test mode"
fi
set +e
(
    unset PF_INSTALLER_TEST || true
    pf_emmc_sd_env_verified
)
_prc2=$?
set -e
if [ "$_prc2" -ne 0 ]; then
    fail "production path record did not verify outside test mode"
fi
export PF_INSTALLER_TEST=1
printf '%s\n' "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" \
    > "$T/usr/lib/pf1007/boot0.sha256"
if pf_emmc_arming_allowed; then
    fail "altered pin with a matching record stayed armed"
fi
cp "$ROOT/image/uboot/boot0.sha256" "$T/usr/lib/pf1007/boot0.sha256"
if ! pf_emmc_arming_allowed; then
    fail "restored pin did not arm"
fi
printf '%s\n' "ok record and pin are both required"
rm -f "$T/usr/lib/pf1007/sd-env.verified"
unset PF_SD_ENV_VERIFIED || true
export PF_LIB="$T/norec/installer/lib"
if pf_emmc_arming_allowed; then
    fail "record removal did not close arming"
fi
printf '%s\n' "ok a matching record verifies and this test does not store the flag"

printf 'light-boot0\n' > "$T/light.bin"
"$ROOT/image/pin-boot0.sh" "$T/light.bin" "$T/b0.sha256"
cp "$T/light.bin" "$PF_P1/install/boot0.bin"
cp "$T/b0.sha256" "$PF_P1/install/boot0.sha256"
export PF_BOOT0_PIN="$T/b0.sha256"
export PF_EMMC_BOOT0=uboot
export PF_BROM_SD_FIRST=1
export PF_INSTALLER_TEST=1
unset PF_SD_ENV_VERIFIED || true
rm -f "$PF_P4/uboot.env"
: > "$PF_LOG"
pf_die() {
    pf_log "FAIL $1 $2"
    exit 1
}
set +e
(
    pf_emmc_step_boot0
) >"$T/step.out" 2>"$T/step.err"
_src=$?
set -e
if [ "$_src" -eq 0 ]; then
    fail "step without a record returned 0"
fi
if [ -e "$PF_P4/uboot.env" ]; then
    fail "step without a record created an env file"
fi
if ! grep -q 'sd env unverified' "$PF_LOG" "$T/step.err" "$T/step.out"; then
    cat "$PF_LOG" >&2
    fail "step missing sd env unverified"
fi
printf '%s\n' "ok step 7 fails closed when the sd env is unverified"

echo "test_sd_env_arming ok"
