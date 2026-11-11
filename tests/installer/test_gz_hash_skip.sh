#!/bin/sh
# The gzip hash taken during verify is reused. Later boots skip sha256sum
# only while size and mtime still match. Tamper, force, and verify.fail
# hash again. A same-size same-mtime bit flip is the accepted fast path.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "test_gz_hash_skip: $*" >&2
    echo "--- sha log ---" >&2
    cat "$T/sha.log" 2>/dev/null >&2 || true
    echo "--- screen ---" >&2
    cat "$T/screen.txt" 2>/dev/null >&2 || true
    echo "--- log ---" >&2
    cat "$PF_LOG" 2>/dev/null >&2 || true
    echo "--- err ---" >&2
    cat "$T/err" 2>/dev/null >&2 || true
    exit 1
}

ORIG_PATH=$PATH
REAL_SHA=$(command -v sha256sum)

gz_calls() {
    grep -c 'emmc-user.img.gz' "$T/sha.log" || true
}

hex64() {
    _c=$1
    _i=0
    _s=
    while [ "$_i" -lt 64 ]; do
        _s=${_s}${_c}
        _i=$((_i + 1))
    done
    printf '%s\n' "$_s"
}

flip_at() {
    _f=$1
    _off=$2
    _b=$(od -An -tu1 -N1 -j "$_off" "$_f" | tr -d ' ')
    if [ "$_b" = 1 ]; then
        _nb=2
    else
        _nb=1
    fi
    printf "\\$(printf '%03o' "$_nb")" | dd of="$_f" bs=1 seek="$_off" conv=notrunc status=none
}

restore_good() {
    cp -a "$T/gz.good" "$T/p3/emmc-user.img.gz"
    cp -a "$T/man.good" "$T/p3/MANIFEST.txt"
    cp -a "$T/done.good" "$T/p1/firstboot/backup.done"
    rm -f "$T/p1/firstboot/verify.fail"
    unset PF_FORCE_REHASH
}

source_libs() {
    export PF_WORK=$T/work
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/common.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/layout.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/markers.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/backup.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/verify.sh"
}

marker_rc() {
    : > "$T/sha.log"
    : > "$PF_LOG"
    set +e
    pf_marker_verify_backup
    _rc=$?
    set -e
}

line1_hash() {
    awk 'NR==1 { print $1; exit }' "$1"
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

echo 'gz-hash-first-run' >&2
set +e
installer_run >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    fail "first run rc $_rc"
fi
_man=$T/p3/MANIFEST.txt
_gz=$T/p3/emmc-user.img.gz
_line=$(line1_hash "$_man")
_real=$($REAL_SHA "$_gz" | awk '{ print $1 }')
_raw=$(awk -F= '$1=="raw_sha256" { print $2; exit }' "$_man")
[ "$_line" = "$_real" ] || fail "manifest gzip hash is not the file"
[ "$_line" != "$_raw" ] || fail "manifest recorded the raw hash"
grep -q '^gz_hashed_mtime=[0-9][0-9]*$' "$_man" || fail "gz_hashed_mtime missing"
_mt=$(awk -F= '$1=="gz_hashed_mtime" { print $2; exit }' "$_man")
_now=$(stat -c %Y "$_gz")
[ "$_mt" = "$_now" ] || fail "recorded mtime $_mt is not $_now"
if [ "$(gz_calls)" -ne 0 ]; then
    fail "sha256sum hashed the gzip during verify or manifest"
fi
installer_emmc_unchanged || fail "first run changed eMMC"

echo 'gz-hash-second-boot' >&2
: > "$T/sha.log"
set +e
installer_run >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    fail "second boot rc $_rc"
fi
grep -F -q 'backup.done verified (recorded hash, mtime unchanged)' "$PF_LOG" \
    || fail "fast path was not logged"
if [ "$(gz_calls)" -ne 0 ]; then
    fail "second boot hashed the gzip"
fi
installer_emmc_unchanged || fail "second boot changed eMMC"

cp -a "$_gz" "$T/gz.good"
cp -a "$_man" "$T/man.good"
cp -a "$T/p1/firstboot/backup.done" "$T/done.good"
source_libs

echo 'gz-hash-fallback' >&2
unset PF_GZ_SHA PF_GZ_BYTES PF_GZ_HASHED_MTIME PF_PASS1_SHA
: > "$T/sha.log"
_out=$(pf_manifest_lines "" "")
_line=$(printf '%s\n' "$_out" | awk 'NR==1 { print $1; exit }')
[ "$_line" = "$_real" ] || fail "fallback manifest hash $_line"
if [ "$(gz_calls)" -eq 0 ]; then
    fail "fallback did not hash the gzip"
fi

echo 'gz-hash-delete-mtime' >&2
restore_good
grep -v '^gz_hashed_mtime=' "$T/p3/MANIFEST.txt" > "$T/man.tmp"
mv "$T/man.tmp" "$T/p3/MANIFEST.txt"
$REAL_SHA "$T/p3/MANIFEST.txt" | awk '{ print $1 }' > "$T/p1/firstboot/backup.done"
marker_rc
if [ "$_rc" -ne 0 ]; then
    fail "missing mtime did not verify by rehash ($_rc)"
fi
if [ "$(gz_calls)" -eq 0 ]; then
    fail "missing mtime did not hash the gzip"
fi
grep -F -q 'backup.done verified (rehashed)' "$PF_LOG" || fail "rehash was not logged"

echo 'gz-hash-mtime-change' >&2
restore_good
flip_at "$T/p3/emmc-user.img.gz" 32
marker_rc
if [ "$_rc" -eq 0 ]; then
    fail "changed gzip with a new mtime was accepted"
fi

echo 'gz-hash-size-change' >&2
restore_good
_sz=$(wc -c < "$T/p3/emmc-user.img.gz" | tr -d ' ')
truncate -s $((_sz - 1)) "$T/p3/emmc-user.img.gz"
touch -r "$T/gz.good" "$T/p3/emmc-user.img.gz"
marker_rc
if [ "$_rc" -eq 0 ]; then
    fail "truncated gzip with the old mtime was accepted"
fi

echo 'gz-hash-manifest-edit' >&2
restore_good
_first=$(dd if="$T/p3/MANIFEST.txt" bs=1 count=1 status=none)
_flip=0
[ "$_first" = 0 ] && _flip=1
printf '%s' "$_flip" | dd of="$T/p3/MANIFEST.txt" bs=1 seek=0 conv=notrunc status=none
marker_rc
if [ "$_rc" -eq 0 ]; then
    fail "edited manifest was accepted"
fi

echo 'gz-hash-force' >&2
restore_good
export PF_FORCE_REHASH=1
marker_rc
if [ "$_rc" -ne 0 ]; then
    fail "forced rehash of an intact gzip failed"
fi
if [ "$(gz_calls)" -eq 0 ]; then
    fail "PF_FORCE_REHASH did not hash the gzip"
fi
grep -F -q 'backup.done verified (rehashed)' "$PF_LOG" || fail "forced rehash was not logged"
unset PF_FORCE_REHASH

echo 'gz-hash-verify-fail' >&2
restore_good
printf '1\n' > "$T/p1/firstboot/verify.fail"
marker_rc
if [ "$_rc" -ne 0 ]; then
    fail "verify.fail rehash of an intact gzip failed"
fi
if [ "$(gz_calls)" -eq 0 ]; then
    fail "verify.fail did not hash the gzip"
fi
rm -f "$T/p1/firstboot/verify.fail"

echo 'gz-hash-residual' >&2
restore_good
# pf_marker_verify_backup reuses _sz, so measure the good gzip here.
_gz_sz=$(wc -c < "$T/gz.good" | tr -d ' ')
_end=$((_gz_sz - 1))
flip_at "$T/p3/emmc-user.img.gz" "$_end"
touch -r "$T/gz.good" "$T/p3/emmc-user.img.gz"
_sznow=$(wc -c < "$T/p3/emmc-user.img.gz" | tr -d ' ')
[ "$_sznow" = "$_gz_sz" ] || fail "residual flip changed the size"
marker_rc
if [ "$_rc" -ne 0 ]; then
    fail "same-size same-mtime bit flip was not left on the fast path"
fi
if [ "$(gz_calls)" -ne 0 ]; then
    fail "fast path hashed the bit-flipped gzip"
fi
export PF_FORCE_REHASH=1
marker_rc
if [ "$_rc" -eq 0 ]; then
    fail "PF_FORCE_REHASH accepted the bit flip"
fi
if [ "$(gz_calls)" -eq 0 ]; then
    fail "PF_FORCE_REHASH did not hash the bit flip"
fi
unset PF_FORCE_REHASH
restore_good
flip_at "$T/p3/emmc-user.img.gz" "$_end"
touch -r "$T/gz.good" "$T/p3/emmc-user.img.gz"
printf '1\n' > "$T/p1/firstboot/verify.fail"
marker_rc
if [ "$_rc" -eq 0 ]; then
    fail "verify.fail accepted the bit flip"
fi
if [ "$(gz_calls)" -eq 0 ]; then
    fail "verify.fail did not hash the bit flip"
fi

echo 'gz-stat-bytes-mismatch' >&2
restore_good
mkdir -p "$PF_WORK"
_fake=$(hex64 a)
printf 'bytes=1\nnonzero=0\nsha256=%s\n' "$_fake" > "$PF_WORK/gz.stat"
unset PF_GZ_SHA PF_GZ_BYTES PF_GZ_HASHED_MTIME
pf_take_gz_hash "$T/p3/emmc-user.img.gz"
if [ -n "${PF_GZ_SHA:-}" ] || [ -n "${PF_GZ_BYTES:-}" ]; then
    fail "gz.stat byte mismatch exported PF_GZ_SHA"
fi

echo 'gz-manifest-ignores-bad-bytes' >&2
export PF_GZ_SHA=$_fake
export PF_GZ_BYTES=1
export PF_PASS1_SHA=$(hex64 b)
unset PF_GZ_HASHED_MTIME
: > "$T/sha.log"
_out=$(pf_manifest_lines "$PF_PASS1_SHA" 12345)
_line=$(printf '%s\n' "$_out" | awk 'NR==1 { print $1; exit }')
[ "$_line" = "$_real" ] || fail "bad PF_GZ_BYTES was recorded ($_line)"
[ "$_line" != "$_fake" ] || fail "fake sha was recorded"

echo 'gz-manifest-uses-gz-sha' >&2
export PF_GZ_SHA=$_real
export PF_GZ_BYTES=$(wc -c < "$T/p3/emmc-user.img.gz" | tr -d ' ')
export PF_GZ_HASHED_MTIME=$(stat -c %Y "$T/p3/emmc-user.img.gz")
export PF_PASS1_SHA=$(hex64 b)
: > "$T/sha.log"
_out=$(pf_manifest_lines "$PF_PASS1_SHA" 12345)
_line=$(printf '%s\n' "$_out" | awk 'NR==1 { print $1; exit }')
[ "$_line" = "$_real" ] || fail "recorded path did not use the gzip hash"
[ "$_line" != "$PF_PASS1_SHA" ] || fail "recorded path used the raw hash"
if [ "$(gz_calls)" -ne 0 ]; then
    fail "recorded path hashed the gzip again"
fi
unset PF_GZ_SHA PF_GZ_BYTES PF_GZ_HASHED_MTIME PF_PASS1_SHA

installer_emmc_unchanged || fail "hash tests changed eMMC"
echo "test_gz_hash_skip ok"
installer_cleanup
