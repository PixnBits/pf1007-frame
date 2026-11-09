#!/bin/sh
# Consent-1 Backup ID is the raw eMMC sha256 from MANIFEST raw_sha256.
# Backup size is raw_bytes, with the gzip size in parentheses.
# A manifest without those keys says unavailable and never the gzip hash.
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

# Direct dump. Full raw hash, grouped as the first 12 hex digits.
_sha=3f9a1c27b0e4aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
if [ "${#_sha}" -ne 64 ]; then
    fail "sample sha length ${#_sha}"
fi
dump_consent "$WORK/pair.txt" --sha "$_sha" --size 15600000000 --gz-size 373200000 --fw OK
expect_line "Backup size " "Backup size 15.6 GB (373.2 MB compressed on this card)" "$WORK/pair.txt"
expect_line "Backup ID " "Backup ID 3f9a 1c27 b0e4" "$WORK/pair.txt"
if ! grep -q 'BUTTON Next' "$WORK/pair.txt"; then
    fail "BUTTON Next missing from dump"
fi
dump_consent "$WORK/warn.txt" --sha "$_sha" --size 1 \
    --fw "2 warnings (unknown versions, continuing)"
if ! grep -q 'warnings (unknown versions, continuing)' "$WORK/warn.txt"; then
    fail "firmware warning missing from dump"
fi
expect_line "Backup size " "Backup size 1 B" "$WORK/warn.txt"

dump_consent "$WORK/none.txt" --sha unavailable --size unavailable --fw OK
expect_line "Backup ID " "Backup ID unavailable" "$WORK/none.txt"
expect_line "Backup size " "Backup size unavailable" "$WORK/none.txt"
if grep -q 'compressed' "$WORK/none.txt"; then
    fail "unavailable size included a compressed size"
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
_id=$(line_of "Backup ID " "$T/consent-screen.txt")
_sz=$(line_of "Backup size " "$T/consent-screen.txt")
_eid=$(line_of "Backup ID " "$T/expect.txt")
_esz=$(line_of "Backup size " "$T/expect.txt")
if [ "$_id" != "$_eid" ] || [ "$_sz" != "$_esz" ]; then
    fail "fresh consent id/size [$_id] [$_sz] want [$_eid] [$_esz]"
fi
dump_consent "$T/gzonly.txt" --sha "$_gz_sha" --size "$_gz_bytes" --fw OK
_gid=$(line_of "Backup ID " "$T/gzonly.txt")
_gsz=$(line_of "Backup size " "$T/gzonly.txt")
if [ "$_id" = "$_gid" ]; then
    fail "fresh Backup ID is the gzip hash"
fi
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
_id2=$(line_of "Backup ID " "$T/consent-screen.txt")
_sz2=$(line_of "Backup size " "$T/consent-screen.txt")
if [ "$_id2" != "$_id" ] || [ "$_sz2" != "$_sz" ]; then
    fail "resume consent drifted [$_id2] [$_sz2]"
fi
if ! grep -q -- "--sha $_raw_sha" "$PF_UI_LOG"; then
    fail "resume consent argv missing raw sha"
fi

awk '!/^raw_/ { print }' "$PF_P3/MANIFEST.txt" > "$T/man.strip"
mv "$T/man.strip" "$PF_P3/MANIFEST.txt"
_ms=$(sha256sum "$PF_P3/MANIFEST.txt" | awk '{ print $1 }')
printf '%s\n' "$_ms" > "$T/p1/firstboot/backup.done"
: > "$PF_UI_LOG"
if ! installer_run >"$T/out" 2>"$T/err"; then
    fail "stripped installer_run failed"
fi
dump_consent "$T/unavail.txt" --sha unavailable --size unavailable --fw OK
_uid=$(line_of "Backup ID " "$T/unavail.txt")
_usz=$(line_of "Backup size " "$T/unavail.txt")
_id3=$(line_of "Backup ID " "$T/consent-screen.txt")
_sz3=$(line_of "Backup size " "$T/consent-screen.txt")
if [ "$_id3" != "$_uid" ] || [ "$_sz3" != "$_usz" ]; then
    fail "stripped consent [$_id3] [$_sz3] want unavailable"
fi
if [ "$_id3" = "$_gid" ]; then
    fail "stripped Backup ID is the gzip hash"
fi
if grep -q -- "--gz-size" "$PF_UI_LOG"; then
    fail "stripped consent passed --gz-size"
fi
if grep -q -- "--sha $_gz_sha" "$PF_UI_LOG"; then
    fail "stripped consent passed the gzip hash"
fi

echo "test_consent_backup_id ok"
