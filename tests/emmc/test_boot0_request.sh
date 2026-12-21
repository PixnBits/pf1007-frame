#!/bin/sh
# Option A boot0 step: Linux writes only a regular SD FAT env file, never a
# device node. File fakes only. No /dev/mmcblk*, no adb, no eFuses.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"
installer_build
trap installer_cleanup EXIT

env_flag() {
    python3 - "$1" << 'PY'
import os, sys, zlib
path = sys.argv[1]
if not os.path.isfile(path):
    sys.exit(2)
size = os.path.getsize(path)
blob = open(path, "rb").read()
if len(blob) != size or size < 16:
    sys.exit(1)
crc = int.from_bytes(blob[:4], "little")
data = blob[4:]
if (zlib.crc32(data) & 0xFFFFFFFF) != crc:
    sys.exit(1)
pairs = {}
for item in data.split(b"\0"):
    if not item or b"=" not in item:
        continue
    k, v = item.split(b"=", 1)
    pairs[k.decode("ascii", "replace")] = v.decode("ascii", "replace")
print(pairs.get("pf_emmc_boot0", ""))
PY
}

stage_boot0() {
    mkdir -p "$PF_P1/install"
    cp "$T/p1/u-boot-emmc.bin" "$PF_P1/install/boot0.bin"
    cp "$T/p1/boot0.sha256" "$PF_P1/install/boot0.sha256"
}

run_step() {
    emmc_source
    set +e
    (
        pf_emmc_step_boot0
    ) >"$T/step.out" 2>"$T/step.err"
    _rc=$?
    set -e
    printf '%s\n' "$_rc"
}

emmc_prepare
emmc_source
stage_boot0
rm -f "$PF_P4/uboot.env"
# Pure payload. render prints bytes and does not create the env file.
if ! pf_emmc_boot0_env_render set - 65536 > "$T/render.env"; then
    emmc_fail "render returned nonzero"
fi
if [ -e "$PF_P4/uboot.env" ]; then
    emmc_fail "render created an env file"
fi
python3 - "$T/render.env" << 'PY' || emmc_fail "render blob"
import os, sys, zlib
path = sys.argv[1]
blob = open(path, "rb").read()
if len(blob) != 65536:
    sys.exit("size %s" % len(blob))
data = blob[4:]
crc = int.from_bytes(blob[:4], "little")
if (zlib.crc32(data) & 0xFFFFFFFF) != crc:
    sys.exit("crc")
key = "pf_emmc_" + "boot0"
pairs = {}
for item in data.split(b"\0"):
    if not item or b"=" not in item:
        continue
    k, v = item.split(b"=", 1)
    pairs[k.decode()] = v.decode()
if pairs.get(key) != "1":
    sys.exit("payload")
if os.path.basename(path) == "uboot.env":
    sys.exit("name")
PY
printf '%s\n' "ok render returns the payload and does not create the env file"

# FIXTURE: one serialisation of the env file, under mktemp, test mode only.
case $T in
    /tmp|/tmp/*) ;;
    *) emmc_fail "fixture dir is not under /tmp" ;;
esac
case $PF_P1 in
    "$T"/*) ;;
    *) emmc_fail "PF_P1 is not under the fixture dir" ;;
esac
if [ "${PF_INSTALLER_TEST:-}" != 1 ]; then
    emmc_fail "FIXTURE request requires test mode"
fi
if [ -z "${PF_SD_ENV_VERIFIED:-}" ] || [ ! -f "$PF_SD_ENV_VERIFIED" ]; then
    emmc_fail "FIXTURE request requires the test verification record"
fi
rm -f "$PF_P4/uboot.env"
if ! pf_emmc_boot0_request; then
    emmc_fail "FIXTURE request returned nonzero"
fi
if [ -L "$PF_P4/uboot.env" ] || [ ! -f "$PF_P4/uboot.env" ]; then
    emmc_fail "FIXTURE request did not write a regular SD env file"
fi
_flag=$(env_flag "$PF_P4/uboot.env") || emmc_fail "FIXTURE request wrote a bad env CRC"
if [ "$_flag" != 1 ]; then
    emmc_fail "FIXTURE request flag value $_flag"
fi
if [ -e "$PF_P1/uboot.env" ]; then
    emmc_fail "FIXTURE request wrote the env on p1"
fi
# Request must not touch the hardware boot0 node or the user image.
if [ "$(emmc_sha_now)" != "$EMMC_SHA" ]; then
    emmc_fail "request wrote the user image"
fi
_b0=$(sha256sum "$PF_BOOT0_NODE" | awk '{ print $1 }')
_b0_want=$(sha256sum "$T/boot0.bin" | awk '{ print $1 }')
if [ "$_b0" != "$_b0_want" ]; then
    emmc_fail "request wrote the boot0 node"
fi
printf '%s\n' "ok FIXTURE request serialises only the SD env file"

# Path refuses. These call the path check, not the setter.
emmc_prepare
emmc_source
mkdir -p "$T/name-mmcblk-x"
export PF_SD_ENV_FILE="$T/name-mmcblk-x/uboot.env"
if pf_emmc_boot0_env_path >/dev/null 2>"$T/req.err"; then
    emmc_fail "env path accepted a mmcblk path"
fi
if [ -e "$T/name-mmcblk-x/uboot.env" ]; then
    emmc_fail "env path created a mmcblk-named env file"
fi
unset PF_SD_ENV_FILE
export PF_SD_ENV_FILE=/dev/mmcblk0p1/uboot.env
if pf_emmc_boot0_env_path >/dev/null 2>"$T/req.err"; then
    emmc_fail "env path accepted /dev/mmcblk0p1"
fi
unset PF_SD_ENV_FILE
export PF_SD_ENV_FILE=/dev/sda1/uboot.env
if pf_emmc_boot0_env_path >/dev/null 2>"$T/req.err"; then
    emmc_fail "env path accepted /dev/sda1"
fi
unset PF_SD_ENV_FILE
ln -s "$T/p1/uboot.env" "$T/env.link"
export PF_SD_ENV_FILE="$T/env.link"
if pf_emmc_boot0_env_path >/dev/null 2>"$T/req.err"; then
    emmc_fail "env path accepted a symlink env"
fi
unset PF_SD_ENV_FILE
printf '%s\n' "ok env path refuses device, mmcblk, and symlink paths"

# Wrong pin: E-23, no request.
emmc_prepare
emmc_source
stage_boot0
dd if=/dev/zero of="$PF_P1/install/boot0.sha256" bs=1 count=32 status=none
rm -f "$PF_P4/uboot.env" "$PF_WORK/reboot"
_rc=$(run_step)
if [ "$_rc" -eq 0 ]; then
    emmc_fail "wrong pin step returned 0"
fi
if ! grep -q 'E-23' "$PF_LOG" "$T/step.err" "$T/step.out"; then
    emmc_fail "wrong pin missing E-23"
fi
if [ -f "$PF_P4/uboot.env" ]; then
    emmc_fail "wrong pin wrote the SD env"
fi
if [ -f "$PF_WORK/reboot" ]; then
    emmc_fail "wrong pin requested reboot"
fi
if [ -f "$T/boot0-sim.ran" ]; then
    emmc_fail "wrong pin ran the sim"
fi
printf '%s\n' "ok wrong pin is E-23 and no request"

# Missing proof: E-23, no request.
emmc_prepare
emmc_source
stage_boot0
unset PF_BROM_SD_FIRST
rm -f "$T/p1/firstboot/brom-sd-first"
rm -f "$PF_P4/uboot.env"
_rc=$(run_step)
if [ "$_rc" -eq 0 ]; then
    emmc_fail "missing proof step returned 0"
fi
if ! grep -q 'E-23' "$PF_LOG" "$T/step.err" "$T/step.out"; then
    emmc_fail "missing proof missing E-23"
fi
if [ -f "$PF_P4/uboot.env" ]; then
    emmc_fail "missing proof wrote the SD env"
fi
if [ -f "$T/boot0-sim.ran" ]; then
    emmc_fail "missing proof ran the sim"
fi
printf '%s\n' "ok missing proof is E-23 and no request"

# No SIM: request, reboot marker, exit 75. Then simulate the one-shot and resume.
emmc_prepare
emmc_source
stage_boot0
unset PF_EMMC_BOOT0_SIM
rm -f "$PF_P4/uboot.env" "$PF_WORK/reboot"
: > "$PF_LOG"
_rc=$(run_step)
if [ "$_rc" -ne 75 ]; then
    cat "$T/step.err" >&2
    emmc_fail "no-sim step rc $_rc want 75"
fi
if [ ! -f "$PF_WORK/reboot" ]; then
    emmc_fail "no-sim missing reboot marker"
fi
if [ ! -f "$T/p1/firstboot/install.boot0.req" ]; then
    emmc_fail "no-sim missing install.boot0.req"
fi
_flag=$(env_flag "$PF_P4/uboot.env") || emmc_fail "no-sim env CRC"
if [ "$_flag" != 1 ]; then
    emmc_fail "no-sim flag value $_flag"
fi
if [ -f "$T/p1/firstboot/install.step7.done" ]; then
    emmc_fail "no-sim completed step 7"
fi
# Simulate the SD U-Boot one-shot: write boot0 node, clear the flag.
dd if="$PF_P1/install/boot0.bin" of="$PF_BOOT0_NODE" conv=notrunc status=none
if ! pf_emmc_boot0_clear_flag; then
    emmc_fail "sim one-shot clear_flag"
fi
_flag=$(env_flag "$PF_P4/uboot.env") || emmc_fail "cleared env CRC"
if [ -n "$_flag" ] && [ "$_flag" != 0 ]; then
    emmc_fail "cleared flag value $_flag"
fi
: > "$PF_LOG"
_rc=$(run_step)
if [ "$_rc" -ne 0 ]; then
    cat "$T/step.err" >&2
    cat "$PF_LOG" >&2
    emmc_fail "resume after one-shot rc $_rc"
fi
if [ ! -f "$T/p1/firstboot/install.step7.done" ]; then
    emmc_fail "resume did not complete step 7"
fi
printf '%s\n' "ok request, reboot, flag-cleared resume"

# Flag still set on resume is E-23.
# FIXTURE payload bytes only: the renderer prints them, the test stores
# the blob on the throw-away env file. This does not call the setter.
emmc_prepare
emmc_source
stage_boot0
dd if="$PF_P1/install/boot0.bin" of="$PF_BOOT0_NODE" conv=notrunc status=none
if ! pf_emmc_boot0_env_render set - 65536 > "$PF_P4/uboot.env"; then
    emmc_fail "flag-set payload"
fi
sha256sum "$PF_P1/install/boot0.bin" | awk '{ print $1 }' \
    | pf_marker_write install.boot0.req
: > "$PF_LOG"
_rc=$(run_step)
if [ "$_rc" -eq 0 ]; then
    emmc_fail "flag still set returned 0"
fi
if ! grep -q 'E-23' "$PF_LOG" "$T/step.err" "$T/step.out"; then
    emmc_fail "flag still set missing E-23"
fi
printf '%s\n' "ok flag still set is E-23"

# Readback mismatch on resume is E-23.
# Cleared payload only. The flag value 1 is not written.
emmc_prepare
emmc_source
stage_boot0
if ! pf_emmc_boot0_env_render clear - 65536 > "$PF_P4/uboot.env"; then
    emmc_fail "readback payload"
fi
sha256sum "$PF_P1/install/boot0.bin" | awk '{ print $1 }' \
    | pf_marker_write install.boot0.req
# Node still the 0xA5 fill from emmc_prepare, not the staged image.
: > "$PF_LOG"
_rc=$(run_step)
if [ "$_rc" -eq 0 ]; then
    emmc_fail "readback mismatch returned 0"
fi
if ! grep -q 'E-23' "$PF_LOG" "$T/step.err" "$T/step.out"; then
    emmc_fail "readback mismatch missing E-23"
fi
printf '%s\n' "ok readback mismatch is E-23"

# Production apply cannot reach the request: the user-area gate fails first.
emmc_prepare
emmc_source
stage_boot0
rm -f "$PF_P4/uboot.env"
pf_die() {
    pf_log "FAIL $1 $2"
    exit 1
}
set +e
(
    unset PF_INSTALLER_TEST || true
    target_apply
) >"$T/prod.out" 2>"$T/prod.err"
_prc=$?
set -e
if [ "$_prc" -eq 0 ]; then
    emmc_fail "production apply returned 0"
fi
if [ -f "$PF_P4/uboot.env" ]; then
    emmc_fail "production apply wrote the SD env"
fi
if [ "$(emmc_sha_now)" != "$EMMC_SHA" ]; then
    emmc_fail "production apply wrote the user image"
fi
if ! grep -q 'not armed\|not a test file\|FAIL E-20\|FAIL E-23' "$PF_LOG" "$T/prod.err" "$T/prod.out"; then
    cat "$PF_LOG" >&2
    cat "$T/prod.err" >&2
    emmc_fail "production apply missing gate log"
fi
printf '%s\n' "ok production apply cannot reach the request"

echo "test_boot0_request ok"
