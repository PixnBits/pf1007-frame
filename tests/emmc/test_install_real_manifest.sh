#!/bin/sh
# An old manifest, with none of the newer identity keys, must still install.
# A manifest from the current writer must install, and a wrong new key must
# fail. This file plants a missing key only in the case that requires it.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"
installer_build
trap installer_cleanup EXIT

BAD=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef

rewrite_done() {
    sha256sum "$T/p3/MANIFEST.txt" | awk '{ print $1 }' > "$T/p1/firstboot/backup.done"
}

# Drop manifest keys. $1 is a '|' list of key names.
strip_keys() {
    grep -E -v "^(${1})=" "$T/p3/MANIFEST.txt" > "$T/man.tmp"
    mv "$T/man.tmp" "$T/p3/MANIFEST.txt"
    rewrite_done
}

replace_key() {
    awk -v k="$1" -v v="$2" '
        index($0, k "=") == 1 { print k "=" v; next }
        { print }
    ' "$T/p3/MANIFEST.txt" > "$T/man.tmp"
    mv "$T/man.tmp" "$T/p3/MANIFEST.txt"
    rewrite_done
}

# Live ext_csd comes from debugfs, not PF_EXT_CSD. Plant mmc1 only so a
# hard-coded mmc2 host cannot pass.
plant_debugfs() {
    _src=$1
    _card=$(basename "$(readlink -f "$T/sys/block/mmcblk2/device")")
    case $_card in
        ''|*[!A-Za-z0-9:_-]*) emmc_fail "card name [$_card]" ;;
    esac
    mkdir -p "$T/debug/mmc1/$_card"
    if [ -d "$T/debug/mmc2" ]; then
        emmc_fail "debugfs planted mmc2"
    fi
    cp "$_src" "$T/debug/mmc1/$_card/ext_csd"
    unset PF_EXT_CSD
    PF_DEBUGFS_ROOT=$T/debug
    export PF_DEBUGFS_ROOT
}

expect_closed() {
    _name=$1
    _code=$2
    set +e
    emmc_apply
    _rc=$?
    set -e
    if [ "$_rc" -eq 0 ]; then
        emmc_fail "$_name apply returned 0"
    fi
    if [ "$(emmc_sha_now)" != "$EMMC_SHA" ]; then
        emmc_fail "$_name wrote the user image"
    fi
    if ! grep -q "^error=${_code}$" "$PF_REPORT"; then
        emmc_fail "$_name report want $_code"
    fi
    if [ -f "$T/p1/firstboot/install.step3.started" ]; then
        emmc_fail "$_name wrote step3.started"
    fi
    if [ -f "$T/p1/firstboot/install.done" ]; then
        emmc_fail "$_name wrote install.done"
    fi
}

# Old live-card shape: no emmc_name, ext_csd_sha256, or boot0 raw pair.
# The writer emits those when it can. This case removes them.
emmc_prepare
unset PF_DEBUGFS_ROOT
strip_keys 'boot0_raw_sha256|boot0_raw_bytes|emmc_name|ext_csd_sha256'
if grep -E -q '^(boot0_raw_sha256|boot0_raw_bytes|emmc_bytes|emmc_name|ext_csd_sha256)=' \
    "$T/p3/MANIFEST.txt"; then
    emmc_fail "old shape still has a new key"
fi
plant_debugfs "$T/p3/ext_csd.bin"
if [ -n "${PF_EXT_CSD:-}" ]; then
    emmc_fail "PF_EXT_CSD still set"
fi
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    emmc_fail "live-card apply rc $_rc"
fi
emmc_assert_layout uboot
if ! grep -q '^serial=0x2ae2b418$' "$T/p1/firstboot/install.identity"; then
    emmc_fail "fresh identity serial"
fi

# Current writer. The new keys are checked, and the install completes.
emmc_prepare
unset PF_DEBUGFS_ROOT
_ext=$(sha256sum "$T/p3/ext_csd.bin" | awk '{ print $1 }')
if ! grep -q "^ext_csd_sha256=${_ext}$" "$T/p3/MANIFEST.txt"; then
    emmc_fail "writer omitted ext_csd_sha256"
fi
if ! grep -q '^emmc_name=goodman$' "$T/p3/MANIFEST.txt"; then
    emmc_fail "writer omitted emmc_name"
fi
_b0sha=$(gzip -dc "$T/p3/boot0.bin.gz" | sha256sum | awk '{ print $1 }')
_b0n=$(gzip -dc "$T/p3/boot0.bin.gz" | wc -c | tr -d ' ')
if ! grep -q "^boot0_raw_sha256=${_b0sha}$" "$T/p3/MANIFEST.txt"; then
    emmc_fail "writer omitted boot0_raw_sha256"
fi
if ! grep -q "^boot0_raw_bytes=${_b0n}$" "$T/p3/MANIFEST.txt"; then
    emmc_fail "writer omitted boot0_raw_bytes"
fi
plant_debugfs "$T/p3/ext_csd.bin"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    emmc_fail "new writer apply rc $_rc"
fi
emmc_assert_layout uboot
if ! grep -q '^serial=0x2ae2b418$' "$T/p1/firstboot/install.identity"; then
    emmc_fail "new writer identity serial"
fi

# A wrong new boot0 raw key fails before identity.
emmc_prepare
unset PF_DEBUGFS_ROOT
replace_key boot0_raw_sha256 "$BAD"
expect_closed "wrong boot0_raw_sha256" E-20.06

emmc_prepare
unset PF_DEBUGFS_ROOT
replace_key boot0_raw_bytes 1
expect_closed "wrong boot0_raw_bytes" E-20.06

emmc_prepare
unset PF_DEBUGFS_ROOT
replace_key ext_csd_sha256 "$BAD"
expect_closed "wrong ext_csd_sha256" E-20.07

emmc_prepare
unset PF_DEBUGFS_ROOT
replace_key emmc_name other
expect_closed "wrong emmc_name" E-20.07

# Both raw keys present and wrong, plus wrong identity extras. Boot0 is
# checked first, so this is E-20.06.
emmc_prepare
unset PF_DEBUGFS_ROOT
strip_keys 'boot0_raw_sha256|boot0_raw_bytes|emmc_name|ext_csd_sha256'
{
    cat "$T/p3/MANIFEST.txt"
    printf 'boot0_raw_sha256=%s\n' "$BAD"
    printf 'boot0_raw_bytes=1\n'
    printf 'emmc_bytes=1\n'
    printf 'emmc_name=other\n'
    printf 'ext_csd_sha256=%s\n' "$BAD"
} > "$T/man.tmp"
mv "$T/man.tmp" "$T/p3/MANIFEST.txt"
rewrite_done
expect_closed "wrong boot0 raw pair" E-20.06

# Identity extras only. Boot0 raw keys stay absent.
emmc_prepare
unset PF_DEBUGFS_ROOT
strip_keys 'boot0_raw_sha256|boot0_raw_bytes|emmc_name|ext_csd_sha256'
{
    cat "$T/p3/MANIFEST.txt"
    printf 'emmc_bytes=1\n'
    printf 'emmc_name=other\n'
    printf 'ext_csd_sha256=%s\n' "$BAD"
} > "$T/man.tmp"
mv "$T/man.tmp" "$T/p3/MANIFEST.txt"
rewrite_done
if grep -q '^boot0_raw_' "$T/p3/MANIFEST.txt"; then
    emmc_fail "identity case planted boot0 raw keys"
fi
expect_closed "wrong identity extras" E-20.07

# One raw key alone fails closed.
emmc_prepare
unset PF_DEBUGFS_ROOT
strip_keys 'boot0_raw_sha256|boot0_raw_bytes'
printf 'boot0_raw_sha256=%s\n' "$BAD" >> "$T/p3/MANIFEST.txt"
rewrite_done
expect_closed "one boot0 raw key" E-20.06

# Keys absent. Live boot0 size does not match the decompressed gzip.
emmc_prepare
unset PF_DEBUGFS_ROOT
strip_keys 'boot0_raw_sha256|boot0_raw_bytes'
printf '16\n' > "$T/sys/block/mmcblk2boot0/size"
expect_closed "boot0 size mismatch" E-20.06

# Compressed line matches the damaged gzip. gzip -t must still fail.
emmc_prepare
unset PF_DEBUGFS_ROOT
printf 'X' >> "$T/p3/boot0.bin.gz"
if gzip -t "$T/p3/boot0.bin.gz"; then
    emmc_fail "damaged boot0.gz passed gzip -t"
fi
_sha=$(sha256sum "$T/p3/boot0.bin.gz" | awk '{ print $1 }')
_sz=$(wc -c < "$T/p3/boot0.bin.gz" | tr -d ' ')
awk -v sha="$_sha" -v sz="$_sz" '
    $3 == "boot0.bin.gz" { printf "%s  %s  boot0.bin.gz\n", sha, sz; next }
    { print }
' "$T/p3/MANIFEST.txt" > "$T/man.tmp"
mv "$T/man.tmp" "$T/p3/MANIFEST.txt"
rewrite_done
expect_closed "boot0 gzip -t" E-20.06

# No extra keys. Live ext_csd does not match the backup file. Step 3 has
# not started, so the full live compare still fails closed.
emmc_prepare
awk 'BEGIN { for (i = 0; i < 512; i++) printf "ff"; printf "\n" }' > "$T/bad-ext"
plant_debugfs "$T/bad-ext"
expect_closed "live ext_csd" E-20.07

# After step 3 has started, a volatile live byte is not E-20.07. The
# backup file is still required to match the manifest.
emmc_prepare
plant_debugfs "$T/p3/ext_csd.bin"
_card=$(basename "$(readlink -f "$T/sys/block/mmcblk2/device")")
export PF_FAULT=install:kill3
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 137 ]; then
    emmc_fail "ext_csd kill3 rc $_rc"
fi
if [ ! -f "$T/p1/firstboot/install.step3.started" ]; then
    emmc_fail "ext_csd kill3 did not start step 3"
fi
if ! grep -q '^serial=0x2ae2b418$' "$T/p1/firstboot/install.identity"; then
    emmc_fail "kill3 identity serial"
fi
# Case must not split one device. The live file stays 0x2ae2b418.
sed -i 's/^serial=.*/serial=0x2AE2B418/' "$T/p1/firstboot/install.identity"
printf 'ff' | dd of="$T/debug/mmc1/$_card/ext_csd" bs=1 count=2 conv=notrunc status=none
unset PF_FAULT
rm -f "$PF_REPORT"
: > "$PF_LOG"
: > "$PF_SCREEN"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    emmc_fail "ext_csd resume after step 3 rc $_rc"
fi
if grep -q 'E-20.07' "$PF_LOG"; then
    emmc_fail "ext_csd resume after step 3 failed the live compare"
fi
if [ -f "$PF_REPORT" ] && grep -q 'E-20.07' "$PF_REPORT"; then
    emmc_fail "ext_csd resume after step 3 wrote E-20.07"
fi
emmc_assert_layout uboot

emmc_prepare
plant_debugfs "$T/p3/ext_csd.bin"
export PF_FAULT=install:kill3
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 137 ]; then
    emmc_fail "ext_csd backup kill3 rc $_rc"
fi
printf 'x' >> "$T/p3/ext_csd.bin"
unset PF_FAULT
rm -f "$PF_REPORT"
: > "$PF_LOG"
: > "$PF_SCREEN"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    emmc_fail "ext_csd backup mismatch after step 3 returned 0"
fi
if ! grep -q '^error=E-20.07$' "$PF_REPORT"; then
    emmc_fail "ext_csd backup mismatch after step 3 want E-20.07"
fi

# A step-3 marker on an untouched device is not this eMMC's identity.
emmc_prepare
plant_debugfs "$T/p3/ext_csd.bin"
printf '1\n' > "$T/p1/firstboot/install.step3.started"
rm -f "$T/p1/firstboot/install.identity"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    emmc_fail "stale step3 apply returned 0"
fi
if [ "$(emmc_sha_now)" != "$EMMC_SHA" ]; then
    emmc_fail "stale step3 wrote the user image"
fi
if ! grep -q '^error=E-20.07$' "$PF_REPORT"; then
    emmc_fail "stale step3 want E-20.07"
fi
if [ -f "$T/p1/firstboot/install.done" ]; then
    emmc_fail "stale step3 wrote install.done"
fi

# The marker's cid and serial have to be this device.
plant_bad_identity() {
    _bad_cid=$1
    _bad_ser=$2
    emmc_prepare
    plant_debugfs "$T/p3/ext_csd.bin"
    _ext=$(sha256sum "$T/p3/ext_csd.bin" | awk '{ print $1 }')
    printf 'ext_csd_sha256=%s\ncid=%s\nserial=%s\n' "$_ext" "$_bad_cid" "$_bad_ser" \
        > "$T/p1/firstboot/install.identity"
    printf '1\n' > "$T/p1/firstboot/install.step3.started"
    set +e
    emmc_apply
    _rc=$?
    set -e
    if [ "$_rc" -eq 0 ]; then
        emmc_fail "$3 apply returned 0"
    fi
    if [ "$(emmc_sha_now)" != "$EMMC_SHA" ]; then
        emmc_fail "$3 wrote the user image"
    fi
    if ! grep -q '^error=E-20.07$' "$PF_REPORT"; then
        emmc_fail "$3 want E-20.07"
    fi
}

plant_bad_identity deadbeef 0x2ae2b418 "wrong cid"
plant_bad_identity 1501004d4147324743032ae2b418b055 0x00000001 "wrong serial"

# The device id is read after the live ext_csd compare and before step 3.
reject_serial() {
    emmc_prepare
    plant_debugfs "$T/p3/ext_csd.bin"
    printf '%s\n' "$1" > "$T/sys/block/mmcblk2/device/serial"
    expect_closed "$2" E-20.07
    if ! grep -q '^why=identity$' "$PF_REPORT"; then
        emmc_fail "$2 why not identity"
    fi
}

reject_serial '12 34' "serial spaces"
reject_serial '0x' "serial bare prefix"
reject_serial 'zz' "serial garbage"

echo "test_install_real_manifest ok"
