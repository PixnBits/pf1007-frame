#!/bin/sh
# Install preflight always hashes and decompresses the gzip.
# A matching size and mtime does not skip that read.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"

fail() {
    printf '%s\n' "test_install_full_verify: $*" >&2
    echo '--- sha log ---' >&2
    cat "$T/sha.log" >&2 || true
    echo '--- stream log ---' >&2
    cat "$T/ss.log" >&2 || true
    echo '--- log ---' >&2
    cat "$PF_LOG" >&2 || true
    exit 1
}

if [ ! -x "$ROOT/out/host/streamstat" ]; then
    make -C "$ROOT" -s out/host/streamstat
fi

T=$(mktemp -d)
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/p3" "$T/work" "$T/p1/firstboot" "$T/bin"
export PF_P3=$T/p3
export PF_WORK=$T/work
export PF_P1=$T/p1
export PF_LOG=$T/log
: > "$PF_LOG"

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/backup.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/verify.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/targets/install.sh"

ORIG_PATH=$PATH
REAL_SHA=$(command -v sha256sum)
REAL_SS=$ROOT/out/host/streamstat
export PF_SHA_LOG=$T/sha.log
export PF_SS_LOG=$T/ss.log
: > "$PF_SHA_LOG"
: > "$PF_SS_LOG"

cat > "$T/bin/sha256sum" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "\$PF_SHA_LOG"
_out=\$($REAL_SHA "\$@") || exit \$?
printf '%s\n' "\$_out" >> "\$PF_SHA_LOG"
printf '%s\n' "\$_out"
EOF
cat > "$T/bin/streamstat" << EOF
#!/bin/sh
printf 'call %s\n' "\$*" >> "\$PF_SS_LOG"
$REAL_SS "\$@"
_rc=\$?
_prev=
for _a in "\$@"; do
    if [ "\$_prev" = "-s" ] && [ -f "\$_a" ]; then
        cat "\$_a" >> "\$PF_SS_LOG"
        printf '\\n' >> "\$PF_SS_LOG"
    fi
    _prev=\$_a
done
exit "\$_rc"
EOF
chmod 755 "$T/bin/sha256sum" "$T/bin/streamstat"
export PATH="$T/bin:$ORIG_PATH"
export PF_STREAMSTAT=$T/bin/streamstat

gz_calls() {
    grep -c 'emmc-user.img.gz' "$PF_SHA_LOG" || true
}

ss_gz1_calls() {
    grep -c 'gz1.stat' "$PF_SS_LOG" || true
}

expect_code() {
    if [ "${PF_VERIFY_CODE:-}" != "$1" ]; then
        fail "code ${PF_VERIFY_CODE:-unset} want $1"
    fi
}

digest() {
    $REAL_SHA "$1" | awk '{ print $1 }'
}

bytes() {
    wc -c < "$1" | tr -d ' '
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

write_pair() {
    _wp_gz=$1
    _wp_raw_sha=$2
    _wp_raw_n=$3
    _wp_mt=$4
    _wp_h=$(digest "$_wp_gz")
    _wp_s=$(bytes "$_wp_gz")
    printf '%s  %s  emmc-user.img.gz\n' "$_wp_h" "$_wp_s" > "$PF_P3/MANIFEST.txt"
    printf 'raw_sha256=%s\n' "$_wp_raw_sha" >> "$PF_P3/MANIFEST.txt"
    printf 'raw_bytes=%s\n' "$_wp_raw_n" >> "$PF_P3/MANIFEST.txt"
    if [ -n "$_wp_mt" ]; then
        printf 'gz_hashed_mtime=%s\n' "$_wp_mt" >> "$PF_P3/MANIFEST.txt"
    fi
}

run_preflight() {
    : > "$PF_LOG"
    unset PF_VERIFY_CODE
    if target_preflight; then
        _rp=0
    else
        _rp=1
    fi
}

printf 'aaaaaaaaaaaaaaaa' > "$T/raw1"
printf 'bbbbbbbbbbbbbbbb' > "$T/raw2"
gzip -c -n < "$T/raw1" > "$T/gz1"
cp -a "$T/gz1" "$PF_P3/emmc-user.img.gz"
RAW1=$(digest "$T/raw1")
RAW2=$(digest "$T/raw2")
N1=$(bytes "$T/raw1")
MT=$(stat -c %Y "$PF_P3/emmc-user.img.gz")
unset PF_FORCE_REHASH

echo 'full-verify-good' >&2
write_pair "$PF_P3/emmc-user.img.gz" "$RAW1" "$N1" "$MT"
: > "$PF_SHA_LOG"
: > "$PF_SS_LOG"
run_preflight
if [ "$_rp" -ne 0 ]; then
    fail "good backup was refused"
fi
if [ "$(gz_calls)" -ne 0 ]; then
    fail "phase 1 still hashed the gzip with sha256sum"
fi
if [ "$(ss_gz1_calls)" -lt 1 ]; then
    fail "phase 1 did not streamstat the gzip"
fi
if ! grep -F -q "$RAW1" "$PF_SS_LOG"; then
    fail "decompress hash was not recorded"
fi
GZ1=$(digest "$PF_P3/emmc-user.img.gz")
if ! grep -F -q "$GZ1" "$PF_SS_LOG"; then
    fail "streamstat did not hash the gzip"
fi
if [ -e "$PF_WORK/gz.stat" ] || [ -e "$PF_WORK/zcat.stat" ] || [ -e "$PF_WORK/gz.rc" ] \
    || [ -e "$PF_WORK/gz1.stat" ]; then
    fail "stat files were left behind"
fi

echo 'full-verify-flip' >&2
cp -a "$T/gz1" "$PF_P3/emmc-user.img.gz"
write_pair "$PF_P3/emmc-user.img.gz" "$RAW1" "$N1" "$MT"
_mid=$(( $(bytes "$PF_P3/emmc-user.img.gz") / 2 ))
flip_at "$PF_P3/emmc-user.img.gz" "$_mid"
touch -d "@$MT" "$PF_P3/emmc-user.img.gz"
_now=$(stat -c %Y "$PF_P3/emmc-user.img.gz")
[ "$_now" = "$MT" ] || fail "mtime was not restored ($_now vs $MT)"
[ "$(bytes "$PF_P3/emmc-user.img.gz")" = "$(bytes "$T/gz1")" ] || fail "flip changed the size"
run_preflight
if [ "$_rp" -eq 0 ]; then
    fail "flipped gzip was accepted"
fi
if ! grep -F -q 'install full verify refused: gzip hash' "$PF_LOG"; then
    fail "flipped gzip was not logged"
fi
expect_code E-21

echo 'full-verify-other-raw' >&2
gzip -c -n < "$T/raw2" > "$PF_P3/emmc-user.img.gz"
write_pair "$PF_P3/emmc-user.img.gz" "$RAW1" "$N1" ""
# Line 1 now matches this gzip. Only the raw hash still names raw1.
run_preflight
if [ "$_rp" -eq 0 ]; then
    fail "different raw image was accepted"
fi
if ! grep -F -q 'install full verify refused: raw hash' "$PF_LOG"; then
    fail "different raw image was not a raw-hash refusal"
fi
expect_code E-21

echo 'full-verify-raw-bytes' >&2
cp -a "$T/gz1" "$PF_P3/emmc-user.img.gz"
write_pair "$PF_P3/emmc-user.img.gz" "$RAW1" "$((N1 + 1))" ""
run_preflight
if [ "$_rp" -eq 0 ]; then
    fail "wrong raw_bytes was accepted"
fi
if ! grep -F -q 'install full verify refused: raw bytes' "$PF_LOG"; then
    fail "wrong raw_bytes was not a byte-count refusal"
fi
expect_code E-21

echo 'full-verify-truncated' >&2
cp -a "$T/gz1" "$T/gz.trunc"
_sz=$(bytes "$T/gz.trunc")
if [ "$_sz" -lt 16 ]; then
    fail "gzip is too small to truncate"
fi
dd if="$T/gz1" of="$T/gz.trunc" bs=1 count=$((_sz - 8)) status=none
set +e
gzip -dc < "$T/gz.trunc" >/dev/null 2>"$T/gz.err"
_grc=$?
set -e
if [ "$_grc" -eq 0 ]; then
    fail "truncated gzip still decompressed"
fi
cp -a "$T/gz.trunc" "$PF_P3/emmc-user.img.gz"
write_pair "$PF_P3/emmc-user.img.gz" "$RAW1" "$N1" ""
run_preflight
if [ "$_rp" -eq 0 ]; then
    fail "truncated gzip was accepted"
fi
if ! grep -x -F -q 'install full verify refused: gzip' "$PF_LOG"; then
    fail "truncated gzip was not a gzip refusal"
fi
expect_code E-21

echo 'full-verify-bad-gz-hash' >&2
cp -a "$T/gz1" "$PF_P3/emmc-user.img.gz"
write_pair "$PF_P3/emmc-user.img.gz" "$RAW1" "$N1" "1"
# Keep the recorded size. Replace only the line-1 hash.
_bad=dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd
_sz=$(bytes "$PF_P3/emmc-user.img.gz")
sed "1s/.*/$_bad  $_sz  emmc-user.img.gz/" "$PF_P3/MANIFEST.txt" > "$T/man.tmp"
mv "$T/man.tmp" "$PF_P3/MANIFEST.txt"
run_preflight
if [ "$_rp" -eq 0 ]; then
    fail "wrong gzip hash was accepted"
fi
if ! grep -F -q 'install full verify refused: gzip hash' "$PF_LOG"; then
    fail "wrong gzip hash was not a gzip-hash refusal"
fi
expect_code E-21

echo 'full-verify-fast-path-still-hashes' >&2
cp -a "$T/gz1" "$PF_P3/emmc-user.img.gz"
touch -d "@$MT" "$PF_P3/emmc-user.img.gz"
write_pair "$PF_P3/emmc-user.img.gz" "$RAW1" "$N1" "$MT"
$REAL_SHA "$PF_P3/MANIFEST.txt" | awk '{ print $1 }' > "$T/p1/firstboot/backup.done"
: > "$PF_SHA_LOG"
: > "$PF_LOG"
if ! pf_marker_verify_backup; then
    fail "matching mtime backup.done did not verify"
fi
if [ "$(gz_calls)" -ne 0 ]; then
    fail "backup.done hashed the gzip on the fast path"
fi
: > "$PF_SHA_LOG"
: > "$PF_SS_LOG"
run_preflight
if [ "$_rp" -ne 0 ]; then
    fail "preflight refused a backup the fast path accepted"
fi
if [ "$(gz_calls)" -ne 0 ]; then
    fail "preflight hashed the gzip with sha256sum after the fast path"
fi
if [ "$(ss_gz1_calls)" -lt 1 ]; then
    fail "preflight did not streamstat the gzip after the fast path"
fi

echo 'full-verify-missing-gz' >&2
write_pair "$T/gz1" "$RAW1" "$N1" ""
rm -f "$PF_P3/emmc-user.img.gz"
run_preflight
if [ "$_rp" -eq 0 ]; then
    fail "missing gzip was accepted"
fi
if ! grep -F -q 'install full verify refused: emmc-user.img.gz missing' "$PF_LOG"; then
    fail "missing gzip was not logged"
fi
expect_code E-22

echo 'full-verify-gzip-size' >&2
cp -a "$T/gz1" "$PF_P3/emmc-user.img.gz"
write_pair "$PF_P3/emmc-user.img.gz" "$RAW1" "$N1" ""
_sz=$(bytes "$PF_P3/emmc-user.img.gz")
_h=$(awk 'NR==1 { print $1 }' "$PF_P3/MANIFEST.txt")
awk -v h="$_h" -v s="$((_sz + 1))" 'NR==1 { printf "%s  %s  emmc-user.img.gz\n", h, s; next } { print }' \
    "$PF_P3/MANIFEST.txt" > "$T/man.tmp"
mv "$T/man.tmp" "$PF_P3/MANIFEST.txt"
run_preflight
if [ "$_rp" -eq 0 ]; then
    fail "wrong gzip size was accepted"
fi
if ! grep -F -q 'install full verify refused: gzip size' "$PF_LOG"; then
    fail "wrong gzip size was not logged"
fi
expect_code E-22

# The two raw images differ, so a skipped raw-hash compare is the only way
# this case would pass. Checked above. The byte and gzip-hash cases are the
# same shape for their own compares.
[ "$RAW1" != "$RAW2" ] || fail "raw fixtures hashed the same"

echo "test_install_full_verify ok"
