#!/bin/sh
# Consent-1 size is MANIFEST raw_bytes with gzip as a second line.
# The third row is Saved at /backup/emmc-user.img.gz (never a hash).
# Missing raw_* shows unavailable; old cards need a fresh image.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

ui=$ROOT/out/bin/pf1007-installer
WORK=$(mktemp -d)
pf_tmp_register "$WORK"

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
        echo '--- PF_LOG ---' >&2
        cat "${PF_LOG:-/dev/null}" >&2 || true
    fi
    exit 1
}

# Install decision on a bad manifest must die E-22 before target_apply.
# $1 labels the failure. $2 is a number that must not appear in UI argv.
# $3, when set, must appear in PF_LOG. The ext4 pin takes the foreground
# gate, which logs the preflight sentence. The tmpfs pin's check finishes
# first; pf_consent dies from that result and pf_die removes the job spool,
# so the sentence is not in PF_LOG. Requiring it there would be a race.
expect_install_e22() {
    _ee_label=$1
    _ee_bad=${2:-}
    _ee_why=${3:-}
    : > "$PF_UI_LOG"
    : > "$PF_LOG"
    : > "$PF_TRACE_SPOOL"
    rm -rf "$(dirname "$PF_TRACE_SPOOL")/pf-trace-state"
    if installer_run >"$T/out" 2>"$T/err"; then
        fail "$_ee_label install decision returned 0"
    fi
    if ! grep -F -q 'FAIL E-22' "$PF_LOG"; then
        fail "$_ee_label missing FAIL E-22"
    fi
    if [ -n "$_ee_why" ] && ! grep -F -q "$_ee_why" "$PF_LOG"; then
        fail "$_ee_label missing [$_ee_why]"
    fi
    if ! installer_emmc_unchanged; then
        fail "$_ee_label wrote the emmc image"
    fi
    if grep -F -q 'install target is not available in this build' "$PF_LOG"; then
        fail "$_ee_label reached target_apply"
    fi
    if [ -n "$_ee_bad" ] && grep -F -q -- "$_ee_bad" "$PF_UI_LOG"; then
        fail "$_ee_label leaked $_ee_bad into ui argv"
    fi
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

dump_consent "$WORK/over26.txt" --sha "$_sha" --size 99999999999999999999999999 --fw OK
expect_line "Backup size " "Backup size unavailable" "$WORK/over26.txt"
if grep -F '99999999999999999999999999' "$WORK/over26.txt" >/dev/null; then
    fail "26-digit size rendered in dump"
fi
if line_of "Backup size " "$WORK/over26.txt" | grep -E '[0-9]' >/dev/null; then
    fail "26-digit Backup size line contains a digit"
fi
dump_consent "$WORK/overu64.txt" --sha "$_sha" --size 18446744073709551615 --fw OK
expect_line "Backup size " "Backup size unavailable" "$WORK/overu64.txt"
if grep -F '18446744073709551615' "$WORK/overu64.txt" >/dev/null; then
    fail "u64 size rendered in dump"
fi
if line_of "Backup size " "$WORK/overu64.txt" | grep -E '[0-9]' >/dev/null; then
    fail "u64 Backup size line contains a digit"
fi

installer_setup
cat > "$T/uiwrap" << 'WRAP'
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
WRAP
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

cp "$PF_P3/MANIFEST.txt" "$T/manifest.fresh"
cp "$T/p1/firstboot/backup.done" "$T/backup.fresh"

stage_oversize() {
    _so=$1
    awk -F= -v b="$_so" 'BEGIN{OFS="="} $1=="raw_bytes" {$2=b} {print}' \
        "$T/manifest.fresh" > "$PF_P3/MANIFEST.txt"
    _ms=$(sha256sum "$PF_P3/MANIFEST.txt" | awk '{ print $1 }')
    printf '%s\n' "$_ms" > "$T/p1/firstboot/backup.done"
}

oversize_raw() {
    _or=$1
    installer_pin_work_fs ext4
    export PF_INSTALLER_DECISION=notnow
    stage_oversize "$_or"
    : > "$PF_UI_LOG"
    _skip_before=$(grep -c -F 'event=check-skip reason=work-not-ram fstype=ext4' "$PF_LOG" 2>/dev/null || true)
    _skip_before=${_skip_before:-0}
    if ! installer_run >"$T/out" 2>"$T/err"; then
        fail "oversize $_or installer_run failed"
    fi
    if ! grep -q -- '--size unavailable' "$PF_UI_LOG"; then
        fail "oversize $_or did not pass --size unavailable"
    fi
    if grep -q -- '--gz-size' "$PF_UI_LOG"; then
        fail "oversize $_or passed --gz-size"
    fi
    if grep -F "$_or" "$PF_UI_LOG" >/dev/null; then
        fail "oversize $_or leaked into ui argv"
    fi
    if grep -F "$_or" "$T/consent-screen.txt" >/dev/null; then
        fail "oversize $_or leaked into consent text"
    fi
    _osz=$(line_of "Backup size " "$T/consent-screen.txt")
    if [ "$_osz" != "Backup size unavailable" ]; then
        fail "oversize consent [$_osz]"
    fi
    _skip_after=$(grep -c -F 'event=check-skip reason=work-not-ram fstype=ext4' "$PF_LOG" 2>/dev/null || true)
    _skip_after=${_skip_after:-0}
    if [ "$_skip_after" -le "$_skip_before" ]; then
        fail "oversize $_or missing check-skip on ext4"
    fi
    cp "$PF_P3/MANIFEST.txt" "$T/man.e22"
    cp "$T/p1/firstboot/backup.done" "$T/bak.e22"

    installer_pin_work_fs tmpfs
    export PF_INSTALLER_DECISION=install
    cp "$T/man.e22" "$PF_P3/MANIFEST.txt"
    cp "$T/bak.e22" "$T/p1/firstboot/backup.done"
    expect_install_e22 "oversize $_or tmpfs" "$_or"

    installer_pin_work_fs ext4
    export PF_INSTALLER_DECISION=install
    cp "$T/man.e22" "$PF_P3/MANIFEST.txt"
    cp "$T/bak.e22" "$T/p1/firstboot/backup.done"
    expect_install_e22 "oversize $_or ext4" "$_or" \
        "install preflight refused: raw_bytes"

    cp "$T/man.e22" "$PF_P3/MANIFEST.txt"
    cp "$T/bak.e22" "$T/p1/firstboot/backup.done"
    installer_pin_work_fs ext4
    export PF_INSTALLER_DECISION=notnow
}

oversize_raw 99999999999999999999999999
oversize_raw 18446744073709551615
cp "$T/manifest.fresh" "$PF_P3/MANIFEST.txt"
cp "$T/backup.fresh" "$T/p1/firstboot/backup.done"

# Old-format MANIFEST (no raw_*): size is unavailable; path still shown.
# Fresh re-image is required for size; no sysfs/gz fallback.
installer_pin_work_fs ext4
export PF_INSTALLER_DECISION=notnow
awk '!/^raw_/ { print }' "$PF_P3/MANIFEST.txt" > "$T/man.strip"
mv "$T/man.strip" "$PF_P3/MANIFEST.txt"
_ms=$(sha256sum "$PF_P3/MANIFEST.txt" | awk '{ print $1 }')
printf '%s\n' "$_ms" > "$T/p1/firstboot/backup.done"
: > "$PF_UI_LOG"
_skip_before=$(grep -c -F 'event=check-skip reason=work-not-ram fstype=ext4' "$PF_LOG" 2>/dev/null || true)
_skip_before=${_skip_before:-0}
if ! installer_run >"$T/out" 2>"$T/err"; then
    fail "stripped installer_run failed"
fi
dump_consent "$T/unavail.txt" --sha unavailable --size unavailable --fw OK
_sz3=$(line_of "Backup size " "$T/consent-screen.txt")
_loc3=$(line_of "Saved at " "$T/consent-screen.txt")
_usz=$(line_of "Backup size " "$T/unavail.txt")
_uloc=$(line_of "Saved at " "$T/unavail.txt")
if [ "$_sz3" != "$_usz" ] || [ "$_loc3" != "$_uloc" ]; then
    fail "stripped consent [$_sz3] [$_loc3] want unavailable [$_usz] [$_uloc]"
fi
expect_saved_at "$T/consent-screen.txt"
expect_no_gz_hash "$T/consent-screen.txt" "$_gz_sha"
if [ "$_sz3" = "$_gsz" ]; then
    fail "stripped Backup size is the gzip size alone"
fi
if grep -q -- "--gz-size" "$PF_UI_LOG"; then
    fail "stripped consent passed --gz-size"
fi
if grep -q -- "--sha $_gz_sha" "$PF_UI_LOG"; then
    fail "stripped consent passed the gzip hash"
fi
_skip_after=$(grep -c -F 'event=check-skip reason=work-not-ram fstype=ext4' "$PF_LOG" 2>/dev/null || true)
_skip_after=${_skip_after:-0}
if [ "$_skip_after" -le "$_skip_before" ]; then
    fail "stripped missing check-skip on ext4"
fi
cp "$PF_P3/MANIFEST.txt" "$T/man.e22"
cp "$T/p1/firstboot/backup.done" "$T/bak.e22"

installer_pin_work_fs tmpfs
export PF_INSTALLER_DECISION=install
cp "$T/man.e22" "$PF_P3/MANIFEST.txt"
cp "$T/bak.e22" "$T/p1/firstboot/backup.done"
expect_install_e22 "stripped tmpfs"

installer_pin_work_fs ext4
export PF_INSTALLER_DECISION=install
cp "$T/man.e22" "$PF_P3/MANIFEST.txt"
cp "$T/bak.e22" "$T/p1/firstboot/backup.done"
expect_install_e22 "stripped ext4" "" "install preflight refused: raw pair"

cp "$T/man.e22" "$PF_P3/MANIFEST.txt"
cp "$T/bak.e22" "$T/p1/firstboot/backup.done"
installer_pin_work_fs ext4
export PF_INSTALLER_DECISION=notnow

echo "test_consent_backup_id ok"
