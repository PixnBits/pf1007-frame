#!/bin/sh
# #64 tripwire: later-boot gzip skip stays, and PF_FORCE_REHASH still hashes.
# Install preflight calls pf_install_full_verify. That gate does not use the
# mtime shortcut or PF_FORCE_REHASH. A file-backed write under the test
# gate is allowed. An unguarded device or boot0 write is not.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "test_emmc_write_tripwire: $*" >&2
    cat "$T/sha.log" 2>/dev/null >&2 || true
    cat "$PF_LOG" 2>/dev/null >&2 || true
    exit 1
}

TRIP_MSG='unguarded eMMC write path found: a device node or boot0 write is reachable from the installer'

scan_writes() {
    _pat_of='of=[[:space:]]*["'"'"']?(\$\{PF_EMMC_DEV\}|\$PF_EMMC_DEV|\$\{PF_BOOT0_DEV\}|\$PF_BOOT0_DEV|/dev/mmcblk2)'
    _pat_redir='(>|>>)[[:space:]]*["'"'"']?(\$\{PF_EMMC_DEV\}|\$PF_EMMC_DEV|\$\{PF_BOOT0_DEV\}|\$PF_BOOT0_DEV|/dev/mmcblk2)'
    _pat_cmd='(^|[[:space:]])(mkfs|mke2fs|sfdisk|fw_setenv|blkdiscard|flash|tee)[[:space:]].*(\$\{PF_EMMC_DEV\}|\$PF_EMMC_DEV|\$\{PF_BOOT0_DEV\}|\$PF_BOOT0_DEV|/dev/mmcblk2)'
    _hits=0
    if [ -d "$ROOT/image/installer" ]; then
        if grep -R -n -E -H "$_pat_of|$_pat_redir|$_pat_cmd" \
            --include='*.sh' "$ROOT/image/installer" 2>/dev/null
        then
            _hits=1
        fi
    fi
    if [ -d "$ROOT/image/initramfs" ]; then
        if grep -R -n -E -H "$_pat_of|$_pat_redir|$_pat_cmd" \
            "$ROOT/image/initramfs" 2>/dev/null
        then
            _hits=1
        fi
    fi
    if [ "$_hits" = 1 ]; then
        return 0
    fi
    return 1
}

ORIG_PATH=$PATH
REAL_SHA=$(command -v sha256sum)

gz_calls() {
    grep -c 'emmc-user.img.gz' "$T/sha.log" || true
}

source_libs() {
    export PF_WORK=$T/work
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/common.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/layout.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/markers.sh"
}

installer_setup
trap installer_cleanup EXIT
mkdir -p "$T/bin"
export PF_SHA_LOG=$T/sha.log
: > "$PF_SHA_LOG"
cat > "$T/bin/sha256sum" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "\$PF_SHA_LOG"
exec $REAL_SHA "\$@"
EOF
chmod 755 "$T/bin/sha256sum"
export PATH="$T/bin:$ORIG_PATH"

printf 'tripwire-gz\n' > "$T/p3/emmc-user.img.gz"
_sz=$(wc -c < "$T/p3/emmc-user.img.gz" | tr -d ' ')
_h=$($REAL_SHA "$T/p3/emmc-user.img.gz" | awk '{ print $1 }')
_mt=$(stat -c %Y "$T/p3/emmc-user.img.gz")
printf '%s  %s  emmc-user.img.gz\n' "$_h" "$_sz" > "$T/p3/MANIFEST.txt"
printf 'gz_hashed_mtime=%s\n' "$_mt" >> "$T/p3/MANIFEST.txt"
$REAL_SHA "$T/p3/MANIFEST.txt" | awk '{ print $1 }' > "$T/p1/firstboot/backup.done"

source_libs
unset PF_FORCE_REHASH
: > "$T/sha.log"
: > "$PF_LOG"
if ! pf_marker_verify_backup; then
    fail "matching mtime backup.done did not verify"
fi
if [ "$(gz_calls)" -ne 0 ]; then
    fail "matching mtime hashed emmc-user.img.gz"
fi

export PF_FORCE_REHASH=1
: > "$T/sha.log"
: > "$PF_LOG"
if ! pf_marker_verify_backup; then
    fail "PF_FORCE_REHASH of an intact gzip failed"
fi
if [ "$(gz_calls)" -ne 1 ]; then
    fail "PF_FORCE_REHASH hashed emmc-user.img.gz $(gz_calls) times, want 1"
fi
unset PF_FORCE_REHASH

fn_body() {
    _fb_file=$1
    _fb_fn=$2
    awk -v fn="$_fb_fn" '
        $0 ~ "^" fn "\\(\\) \\{" { on = 1 }
        on && /^[A-Za-z_][A-Za-z0-9_]*\(\) \{/ && $0 !~ "^" fn "\\(\\) \\{" { exit }
        on { print }
    ' "$_fb_file"
}

echo 'emmc-write-gate' >&2
_pre=$(fn_body "$ROOT/image/installer/targets/install.sh" target_preflight)
_ver=$(fn_body "$ROOT/image/installer/lib/verify.sh" pf_install_full_verify)
if ! printf '%s\n' "$_pre" | grep -q 'pf_install_full_verify'; then
    fail "target_preflight does not call pf_install_full_verify"
fi
if ! printf '%s\n' "$_ver" | grep -q 'pf_streamstat'; then
    fail "pf_install_full_verify body was not found"
fi
# The full verify must still hash the whole gzip and the whole decompressed
# stream and compare both with the manifest. Phase 1 reads the gzip through
# streamstat (the hash comes from its stat file); phase 2 hashes the raw stream.
for _need in \
    'pf_streamstat -s "$_fv_work/gz1.stat"' \
    'pf_read_stat "$_fv_work/gz1.stat"' \
    '"$_fv_gsha" != "$_fv_gh"' \
    '"$_fv_gstat_sha" != "$_fv_gsha"' \
    'pf_streamstat -s "$_fv_work/zcat.stat"' \
    '"$_fv_zsha" != "$_fv_sha"' \
    '"$_fv_zbytes" != "$_fv_bytes"'
do
    if ! printf '%s\n' "$_ver" | grep -F -q -- "$_need"; then
        fail "pf_install_full_verify lost a full-stream hash check: $_need"
    fi
done
if printf '%s\n' "$_pre" "$_ver" | grep -q 'PF_FORCE_REHASH'; then
    fail "install gate references PF_FORCE_REHASH"
fi
if printf '%s\n' "$_pre" "$_ver" | grep -F -q 'stat -c %Y'; then
    fail "install gate references stat -c %Y"
fi

echo 'emmc-write-static' >&2
if scan_writes; then
    printf '%s\n' "$TRIP_MSG" >&2
    fail "$TRIP_MSG"
fi

echo 'emmc-write-file-gate' >&2
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"
export PF_INSTALLER_TEST=1
export PF_EMMC_NODE=/dev/mmcblk2
if pf_emmc_user_path >/dev/null 2>&1; then
    fail "accepted /dev/mmcblk2"
fi
if [ -e /dev/mmcblk2 ]; then
    fail "/dev/mmcblk2 exists"
fi
_gate=$(mktemp -d)
pf_tmp_register "$_gate"
printf 'x\n' > "$_gate/real"
ln -s "$_gate/real" "$_gate/link"
export PF_EMMC_NODE=$_gate/link
if pf_emmc_user_path >/dev/null 2>&1; then
    fail "accepted a symlink"
fi
export PF_EMMC_NODE=$_gate/real
export PF_TEST_BLOCK_NODES=$_gate/real
if pf_emmc_user_path >/dev/null 2>&1; then
    fail "accepted a block-listed file"
fi
unset PF_TEST_BLOCK_NODES
export PF_EMMC_DEV=$_gate/real
_got=$(pf_emmc_user_path) || fail "regular file refused"
if [ "$_got" != "$_gate/real" ]; then
    fail "path $_got"
fi
rm -rf "$_gate"

echo "test_emmc_write_tripwire ok"
installer_cleanup
