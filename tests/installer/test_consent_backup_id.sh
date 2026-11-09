#!/bin/sh
# Consent-1 size prefers MANIFEST raw_bytes, then sysfs eMMC size, then
# gzip-only wording. The third row is the path on the card, never a hash.
# A backup file never shows the word unavailable.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

ui=$ROOT/out/bin/pf1007-installer
WORK=$(mktemp -d)

fail() {
    echo "test_consent_backup_id: $*" >&2
    if [ -n "${T:-}" ]; then
        echo '--- manifest ---' >&2
        cat "${PF_P3:-}/MANIFEST.txt" >&2 || true
        echo '--- consent ---' >&2
        cat "$T/consent-screen.txt" >&2 || true
        echo '--- ui.log ---' >&2
        cat "$T/ui.log" >&2 || true
        echo '--- err ---' >&2
        cat "$T/err" >&2 || true
    fi
    exit 1
}

cleanup() {
    rm -rf "$WORK"
    if [ -n "${T:-}" ]; then
        rm -rf "$T"
    fi
}
trap cleanup EXIT

line_of() {
    _lof_key=$1
    _lof_file=$2
    awk -v k="$_lof_key" 'index($0, k) == 1 { print; exit }' "$_lof_file"
}

dump_consent() {
    _dc_out=$1
    shift
    if ! "$ui" --consent "$@" --question q --decision notnow --dump "$_dc_out"; then
        fail "dump failed"
    fi
}

expect_line() {
    _el_got=$(line_of "$1" "$3")
    _el_want=$2
    if [ "$_el_got" != "$_el_want" ]; then
        fail "$1 got [$_el_got] want [$_el_want]"
    fi
}

expect_saved_at() {
    expect_line "Saved at " "Saved at /backup/emmc-user.img.gz" "$1"
    if grep -q 'Backup ID' "$1"; then
        fail "Backup ID still on dump $1"
    fi
}

expect_no_unavailable() {
    if grep -q unavailable "$1"; then
        fail "unavailable on $1 while a backup exists"
    fi
}

expect_no_gz_hash() {
    _nh_file=$1
    _nh_sha=$2
    if grep -F "$_nh_sha" "$_nh_file" >/dev/null 2>&1; then
        fail "gzip hash on $_nh_file"
    fi
}

# Direct dump. New MANIFEST pair: two-line size and Saved at.
_sha=3f9a1c27b0e4aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
if [ "${#_sha}" -ne 64 ]; then
    fail "sample sha length ${#_sha}"
fi
dump_consent "$WORK/pair.txt" --sha "$_sha" --size 15600000000 --gz-size 373200000 --fw OK
expect_line "Backup size " "Backup size 15.6 GB" "$WORK/pair.txt"
if ! grep -qx '373.2 MB compressed on this card' "$WORK/pair.txt"; then
    fail "compressed size line missing from pair dump"
fi
if grep -q '(' "$WORK/pair.txt"; then
    fail "parenthetical compressed size still in dump"
fi
expect_saved_at "$WORK/pair.txt"
expect_no_unavailable "$WORK/pair.txt"
if ! grep -q 'BUTTON Next' "$WORK/pair.txt"; then
    fail "BUTTON Next missing from dump"
fi
dump_consent "$WORK/warn.txt" --sha "$_sha" --size 1 \
    --fw "2 warnings (unknown versions, continuing)"
if ! grep -q 'warnings (unknown versions, continuing)' "$WORK/warn.txt"; then
    fail "firmware warning missing from dump"
fi
expect_line "Backup size " "Backup size 1 B" "$WORK/warn.txt"
expect_saved_at "$WORK/warn.txt"

dump_consent "$WORK/none.txt" --sha unavailable --size unavailable --fw OK
expect_line "Backup size " "Backup size unavailable" "$WORK/none.txt"
expect_saved_at "$WORK/none.txt"
if grep -q 'compressed' "$WORK/none.txt"; then
    fail "unavailable size included a compressed size"
fi

dump_consent "$WORK/gzonly.txt" --gz-size 373200000 --fw OK
expect_line "Backup size " "Backup size 373.2 MB compressed on this card" \
    "$WORK/gzonly.txt"
expect_saved_at "$WORK/gzonly.txt"
expect_no_unavailable "$WORK/gzonly.txt"
if grep -q '15.6 GB' "$WORK/gzonly.txt"; then
    fail "gz-only dump still has a raw size"
fi

installer_setup
cat > "$T/uiwrap" << 'EOF'
#!/bin/sh
set -eu
printf '%s\n' "$*" >> "${PF_UI_LOG:?}"
set +e
"${PF_UI_REAL:?}" "$@"
rc=$?
set -e
case " $* " in
    *" --consent "*)
        prev=
        dump=
        for a in "$@"; do
            if [ "$prev" = --dump ]; then
                dump=$a
            fi
            prev=$a
        done
        if [ -n "$dump" ] && [ -f "$dump" ]; then
            cp "$dump" "${PF_CONSENT_SCREEN:?}"
        fi
        ;;
esac
exit "$rc"
EOF
chmod 0755 "$T/uiwrap"
export PF_UI="$T/uiwrap"
export PF_UI_REAL="$ui"
export PF_UI_LOG="$T/ui.log"
export PF_CONSENT_SCREEN="$T/consent-screen.txt"
: > "$PF_UI_LOG"

if ! installer_run >"$T/out" 2>"$T/err"; then
    fail "fresh installer_run failed"
fi
if [ ! -f "$T/consent-screen.txt" ]; then
    fail "fresh run did not dump consent-1"
fi
_raw_sha=$(awk -F= '$1=="raw_sha256" { print $2; exit }' "$PF_P3/MANIFEST.txt")
_raw_bytes=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$PF_P3/MANIFEST.txt")
_emmc_bytes=$(wc -c < "$T/emmc.img" | tr -d ' ')
_gz_sha=$(awk 'NR==1 { print $1 }' "$PF_P3/MANIFEST.txt")
_gz_bytes=$(wc -c < "$PF_P3/emmc-user.img.gz" | tr -d ' ')
if [ "$_raw_sha" != "$EMMC_SHA" ]; then
    fail "raw_sha256 $_raw_sha != image $EMMC_SHA"
fi
if [ "$_raw_bytes" != "$_emmc_bytes" ]; then
    fail "raw_bytes $_raw_bytes != image $_emmc_bytes"
fi
if [ "$_raw_sha" = "$_gz_sha" ]; then
    fail "raw_sha256 equals the gzip hash"
fi
if ! awk '$3=="emmc-user.img.gz" { found=1 } END { exit found ? 0 : 1 }' \
    "$PF_P3/MANIFEST.txt"; then
    fail "gzip file line missing"
fi
dump_consent "$T/expect.txt" --sha "$_raw_sha" --size "$_raw_bytes" --gz-size "$_gz_bytes" --fw OK
_sz=$(line_of "Backup size " "$T/consent-screen.txt")
_loc=$(line_of "Saved at " "$T/consent-screen.txt")
_esz=$(line_of "Backup size " "$T/expect.txt")
_eloc=$(line_of "Saved at " "$T/expect.txt")
if [ "$_sz" != "$_esz" ] || [ "$_loc" != "$_eloc" ]; then
    fail "fresh consent size/path [$_sz] [$_loc] want [$_esz] [$_eloc]"
fi
expect_saved_at "$T/consent-screen.txt"
expect_no_unavailable "$T/consent-screen.txt"
expect_no_gz_hash "$T/consent-screen.txt" "$_gz_sha"
dump_consent "$T/gzsize.txt" --sha "$_gz_sha" --size "$_gz_bytes" --fw OK
_gsz=$(line_of "Backup size " "$T/gzsize.txt")
if [ "$_sz" = "$_gsz" ]; then
    fail "fresh Backup size is the gzip size alone"
fi
if ! grep -q -- "--sha $_raw_sha" "$PF_UI_LOG"; then
    fail "consent argv missing raw sha"
fi
if ! grep -q -- "--size $_raw_bytes" "$PF_UI_LOG"; then
    fail "consent argv missing raw bytes"
fi
if ! grep -q -- "--gz-size $_gz_bytes" "$PF_UI_LOG"; then
    fail "consent argv missing gzip bytes"
fi
cp "$T/consent-screen.txt" "$T/fresh-screen.txt"

: > "$PF_UI_LOG"
if ! installer_run >"$T/out" 2>"$T/err"; then
    fail "resume installer_run failed"
fi
if ! grep -q 'backup.done verified' "$PF_LOG"; then
    fail "resume did not verify backup.done"
fi
_sz2=$(line_of "Backup size " "$T/consent-screen.txt")
_loc2=$(line_of "Saved at " "$T/consent-screen.txt")
if [ "$_sz2" != "$_sz" ] || [ "$_loc2" != "$_loc" ]; then
    fail "resume consent drifted [$_sz2] [$_loc2]"
fi
if ! grep -q -- "--sha $_raw_sha" "$PF_UI_LOG"; then
    fail "resume consent argv missing raw sha"
fi
expect_no_gz_hash "$T/consent-screen.txt" "$_gz_sha"

awk '!/^raw_/ { print }' "$PF_P3/MANIFEST.txt" > "$T/man.strip"
mv "$T/man.strip" "$PF_P3/MANIFEST.txt"
_ms=$(sha256sum "$PF_P3/MANIFEST.txt" | awk '{ print $1 }')
printf '%s\n' "$_ms" > "$T/p1/firstboot/backup.done"
: > "$PF_UI_LOG"
if ! installer_run >"$T/out" 2>"$T/err"; then
    fail "stripped installer_run failed"
fi
dump_consent "$T/sysfs.txt" --size "$_emmc_bytes" --gz-size "$_gz_bytes" --fw OK
_sz3=$(line_of "Backup size " "$T/consent-screen.txt")
_loc3=$(line_of "Saved at " "$T/consent-screen.txt")
_ssz=$(line_of "Backup size " "$T/sysfs.txt")
_sloc=$(line_of "Saved at " "$T/sysfs.txt")
if [ "$_sz3" != "$_ssz" ] || [ "$_loc3" != "$_sloc" ]; then
    fail "stripped consent [$_sz3] [$_loc3] want sysfs size [$_ssz] [$_sloc]"
fi
expect_saved_at "$T/consent-screen.txt"
expect_no_unavailable "$T/consent-screen.txt"
expect_no_gz_hash "$T/consent-screen.txt" "$_gz_sha"
if [ "$_sz3" = "$_gsz" ]; then
    fail "stripped Backup size is the gzip size alone"
fi
if ! grep -q -- "--size $_emmc_bytes" "$PF_UI_LOG"; then
    fail "stripped consent argv missing sysfs bytes"
fi
if ! grep -q -- "--gz-size $_gz_bytes" "$PF_UI_LOG"; then
    fail "stripped consent argv missing gzip bytes"
fi
if grep -q -- "--sha $_gz_sha" "$PF_UI_LOG"; then
    fail "stripped consent passed the gzip hash"
fi

# disk_bytes missing: drive pf_consent with a broken eMMC path so the
# display falls back to gz-only wording.
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/verify.sh"
pf_marker_write() { cat >/dev/null; return 0; }
eval "$(sed -n '/^pf_consent()/,/^}/p' "$ROOT/image/installer/pf-firstboot.sh")"
PF_EMMC_DEV=$T/missing-emmc
export PF_EMMC_DEV
: > "$PF_UI_LOG"
pf_consent
dump_consent "$T/gzfb.txt" --gz-size "$_gz_bytes" --fw OK
_sz4=$(line_of "Backup size " "$T/consent-screen.txt")
_gzfb=$(line_of "Backup size " "$T/gzfb.txt")
if [ "$_sz4" != "$_gzfb" ]; then
    fail "gz-fallback consent [$_sz4] want [$_gzfb]"
fi
expect_saved_at "$T/consent-screen.txt"
expect_no_unavailable "$T/consent-screen.txt"
expect_no_gz_hash "$T/consent-screen.txt" "$_gz_sha"
if grep -q -- "--size " "$PF_UI_LOG"; then
    fail "gz-fallback consent passed --size"
fi
if ! grep -q -- "--gz-size $_gz_bytes" "$PF_UI_LOG"; then
    fail "gz-fallback consent argv missing gzip bytes"
fi

echo "test_consent_backup_id ok"
