#!/bin/sh
# #64 tripwire: later-boot gzip skip stays, PF_FORCE_REHASH hashes, and no
# installer eMMC write path exists yet.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "test_emmc_write_tripwire: $*" >&2
    cat "$T/sha.log" 2>/dev/null >&2 || true
    cat "$PF_LOG" 2>/dev/null >&2 || true
    exit 1
}

TRIP_MSG='eMMC write path found: #64 must force PF_FORCE_REHASH=1 and a full decompress+sha256 against raw_sha256 before any eMMC write; update this tripwire with that gate'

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

echo 'emmc-write-static' >&2
if scan_writes; then
    printf '%s\n' "$TRIP_MSG" >&2
    fail "$TRIP_MSG"
fi

echo "test_emmc_write_tripwire ok"
installer_cleanup
