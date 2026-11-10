#!/bin/sh
# Prefix extract: only N bytes are written, then the work file is sparse
# out to raw_bytes. A short stream, a bad raw_bytes, and a small card fail
# closed. Corruption past the prefix still extracts.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "test_extract_prefix: $*" >&2
    cat "$T/err" 2>/dev/null >&2 || true
    cat "$T/screen.txt" 2>/dev/null >&2 || true
    cat "$PF_LOG" 2>/dev/null >&2 || true
    cat "$T/trunc.log" 2>/dev/null >&2 || true
    exit 1
}

ORIG_PATH=$PATH
REAL_HEAD=$(command -v head)
REAL_TRUNC=$(command -v truncate)

source_libs() {
    export PF_WORK=$T/work
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/common.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/sanitize.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/layout.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/markers.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/report.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/space.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/backup.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/verify.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/extract.sh"
}

run_extract() {
    rm -f "$T/screen.txt" "$PF_REPORT"
    set +e
    ( pf_extract ) >"$T/out" 2>"$T/err"
    _rc=$?
    set -e
}

expect_fail() {
    _why=$1
    _code=$2
    _name=$3
    if [ "$_rc" -eq 0 ]; then
        fail "$_name succeeded"
    fi
    grep -q "$_code" "$T/screen.txt" || fail "$_name was not $_code"
    grep -F -q "$_why" "$T/screen.txt" || fail "$_name missing: $_why"
    if [ -e "$T/work/emmc-user.img" ] || [ -e "$T/p3/emmc-user.img" ]; then
        fail "$_name left a work image"
    fi
}

set_raw_bytes() {
    _rb=$1
    _man=$T/p3/MANIFEST.txt
    if grep -q '^raw_bytes=' "$_man"; then
        awk -v b="$_rb" '
            BEGIN { FS = "=" }
            $1 == "raw_bytes" { print "raw_bytes=" b; next }
            { print }
        ' "$_man" > "$T/man.tmp"
    else
        cp "$_man" "$T/man.tmp"
        printf 'raw_bytes=%s\n' "$_rb" >> "$T/man.tmp"
    fi
    mv "$T/man.tmp" "$_man"
}

drop_raw_bytes() {
    grep -v '^raw_bytes=' "$T/p3/MANIFEST.txt" > "$T/man.tmp" || true
    mv "$T/man.tmp" "$T/p3/MANIFEST.txt"
}

# Smallest gzip prefix that still yields n decompressed bytes.
prefix_gz_len() {
    _n=$1
    _gz=$2
    _lo=1
    _hi=$(wc -c < "$_gz" | tr -d ' ')
    while [ "$_lo" -lt "$_hi" ]; do
        _mid=$(( (_lo + _hi) / 2 ))
        _got=$(head -c "$_mid" "$_gz" | gzip -dc 2>/dev/null | head -c "$_n" | wc -c | tr -d ' ')
        if [ "$_got" = "$_n" ]; then
            _hi=$_mid
        else
            _lo=$((_mid + 1))
        fi
    done
    printf '%s\n' "$_lo"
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

installer_setup
trap installer_cleanup EXIT

base=$(wc -c < "$T/emmc.img" | tr -d ' ')
dd if=/dev/zero bs=1048576 count=64 status=none >> "$T/emmc.img"
printf 'PF76TAIL' >> "$T/emmc.img"
raw=$(wc -c < "$T/emmc.img" | tr -d ' ')
if [ "$raw" -le "$base" ]; then
    fail "tail was not appended"
fi
installer_fake_sys
EMMC_SHA=$(sha256sum "$T/emmc.img" | awk '{ print $1 }')
export EMMC_SHA
export PF_EXTRACT_PREFIX_BYTES=$base

mkdir -p "$T/bin"
export PF_HEAD_LOG=$T/head.log
export PF_TRUNC_LOG=$T/trunc.log
: > "$PF_HEAD_LOG"
: > "$PF_TRUNC_LOG"
cat > "$T/bin/head" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "\$PF_HEAD_LOG"
exec $REAL_HEAD "\$@"
EOF
cat > "$T/bin/truncate" << EOF
#!/bin/sh
set -eu
printf '%s\n' "\$*" >> "\$PF_TRUNC_LOG"
_sz=
_prev=
for _a in "\$@"; do
    if [ "\$_prev" = -s ]; then
        _sz=\$_a
    fi
    _prev=\$_a
done
_f=
for _a in "\$@"; do
    case "\$_a" in
        -*) ;;
        *) _f=\$_a ;;
    esac
done
if [ -n "\$_f" ] && [ -e "\$_f" ]; then
    printf 'before path=%s size=%s blocks=%s\n' "\$_f" "\$(stat -c %s "\$_f")" "\$(stat -c %b "\$_f")" >> "\$PF_TRUNC_LOG"
    if tail -c 8 "\$_f" | grep -q PF76TAIL; then
        printf 'tail-present\n' >> "\$PF_TRUNC_LOG"
    else
        printf 'tail-absent\n' >> "\$PF_TRUNC_LOG"
    fi
fi
$REAL_TRUNC "\$@"
_trc=\$?
if [ -n "\$_f" ] && [ -e "\$_f" ]; then
    printf 'after path=%s size=%s blocks=%s\n' "\$_f" "\$(stat -c %s "\$_f")" "\$(stat -c %b "\$_f")" >> "\$PF_TRUNC_LOG"
fi
exit "\$_trc"
EOF
chmod 755 "$T/bin/head" "$T/bin/truncate"
export PATH="$T/bin:$ORIG_PATH"

echo 'prefix-large-tail' >&2
set +e
installer_run >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    fail "large tail extract rc $_rc"
fi
[ -f "$T/p1/firstboot/firmware.done" ] || fail "firmware.done missing"
if [ -e "$T/work/emmc-user.img" ] || [ -e "$T/p3/emmc-user.img" ]; then
    fail "work image left after success"
fi
grep -F -q -- "-c $base" "$PF_HEAD_LOG" || fail "head did not stop at the prefix"
grep -F -q "before path=$T/work/emmc-user.img size=$base " "$PF_TRUNC_LOG" \
    || fail "work file was not the prefix before truncate"
grep -F -q 'tail-absent' "$PF_TRUNC_LOG" || fail "tail marker was inside the prefix"
_after=$(awk -v p="$T/work/emmc-user.img" '
    $1 == "after" && index($0, "path=" p " ") { line = $0 }
    END { print line }
' "$PF_TRUNC_LOG")
_asz=$(printf '%s\n' "$_after" | sed -n 's/.* size=\([0-9]*\) .*/\1/p')
_ab=$(printf '%s\n' "$_after" | sed -n 's/.* blocks=\([0-9]*\).*/\1/p')
[ "$_asz" = "$raw" ] || fail "sparse size $_asz is not raw $raw"
_alloc=$((_ab * 512))
if [ "$_alloc" -gt $((base + 1048576)) ]; then
    fail "allocated $_alloc exceeds the prefix"
fi
installer_emmc_unchanged || fail "eMMC changed"
cp -a "$T/p3/emmc-user.img.gz" "$T/gz.full"
cp -a "$T/p3/MANIFEST.txt" "$T/man.full"

source_libs

echo 'prefix-gz-truncated' >&2
_gzbytes=$(wc -c < "$T/gz.full" | tr -d ' ')
_cut=$(prefix_gz_len "$base" "$T/gz.full")
if [ "$_cut" -ge "$_gzbytes" ]; then
    fail "gzip prefix $_cut is the whole file ($_gzbytes)"
fi
head -c "$_cut" "$T/gz.full" > "$T/p3/emmc-user.img.gz"
rm -f "$T/p1/firstboot/firmware.done"
export PF_EXTRACT_PREFIX_BYTES=$base
run_extract
if [ "$_rc" -ne 0 ]; then
    fail "truncated-after-prefix rc $_rc (cut $_cut of $_gzbytes)"
fi
[ -f "$T/p1/firstboot/firmware.done" ] || fail "truncated extract wrote no firmware.done"
if [ -e "$T/work/emmc-user.img" ]; then
    fail "truncated extract left the work image"
fi

echo 'prefix-corrupt-after' >&2
cp -a "$T/man.full" "$T/p3/MANIFEST.txt"
head -c "$base" "$T/emmc.img" > "$T/pref.img"
tail -c +"$((base + 1))" "$T/emmc.img" > "$T/tail.img"
gzip -c "$T/pref.img" > "$T/m1.gz"
gzip -c "$T/tail.img" > "$T/m2.gz"
cat "$T/m1.gz" "$T/m2.gz" > "$T/p3/emmc-user.img.gz"
_gzend=$(( $(wc -c < "$T/p3/emmc-user.img.gz" | tr -d ' ') - 1 ))
flip_at "$T/p3/emmc-user.img.gz" "$_gzend"
rm -f "$T/p1/firstboot/firmware.done"
run_extract
if [ "$_rc" -ne 0 ]; then
    fail "corrupt-after-prefix rc $_rc"
fi
[ -f "$T/p1/firstboot/firmware.done" ] || fail "corrupt-after wrote no firmware.done"

echo 'prefix-corrupt-inside' >&2
cp -a "$T/man.full" "$T/p3/MANIFEST.txt"
cat "$T/m1.gz" "$T/m2.gz" > "$T/p3/emmc-user.img.gz"
flip_at "$T/p3/emmc-user.img.gz" 20
rm -f "$T/p1/firstboot/firmware.done"
run_extract
if [ "$_rc" -eq 0 ]; then
    fail "corrupt-inside succeeded"
fi
if ! grep -E -q 'E-08|E-09|E-11|E-12' "$T/screen.txt"; then
    fail "corrupt-inside was not a firmware or backup error"
fi
if [ -e "$T/work/emmc-user.img" ] || [ -e "$T/p3/emmc-user.img" ]; then
    fail "corrupt-inside left a work image"
fi

echo 'prefix-short-read' >&2
cp -a "$T/gz.full" "$T/p3/emmc-user.img.gz"
cp -a "$T/man.full" "$T/p3/MANIFEST.txt"
_claimed=$((raw + 1048576))
set_raw_bytes "$_claimed"
export PF_EXTRACT_PREFIX_BYTES=$_claimed
: > "$PF_TRUNC_LOG"
run_extract
expect_fail "short read of the backup" E-08 "short read"
if grep -q '^before ' "$PF_TRUNC_LOG"; then
    fail "short read truncated a work image"
fi

echo 'prefix-raw-missing' >&2
cp -a "$T/gz.full" "$T/p3/emmc-user.img.gz"
cp -a "$T/man.full" "$T/p3/MANIFEST.txt"
drop_raw_bytes
unset PF_EMMC_BYTES
export PF_EXTRACT_PREFIX_BYTES=$base
run_extract
expect_fail "raw image size is missing or invalid" E-08 "missing raw_bytes"

echo 'prefix-raw-fallback' >&2
cp -a "$T/gz.full" "$T/p3/emmc-user.img.gz"
cp -a "$T/man.full" "$T/p3/MANIFEST.txt"
set_raw_bytes 0
export PF_EMMC_BYTES=$raw
unset PF_EXTRACT_PREFIX_BYTES
rm -f "$T/p1/firstboot/firmware.done"
run_extract
if [ "$_rc" -ne 0 ]; then
    fail "PF_EMMC_BYTES fallback rc $_rc"
fi
[ -f "$T/p1/firstboot/firmware.done" ] || fail "fallback wrote no firmware.done"
if [ -e "$T/work/emmc-user.img" ]; then
    fail "fallback left the work image"
fi

echo 'prefix-small-card' >&2
cp -a "$T/gz.full" "$T/p3/emmc-user.img.gz"
cp -a "$T/man.full" "$T/p3/MANIFEST.txt"
unset PF_EMMC_BYTES PF_BACKUP_FREE
export PF_EXTRACT_PREFIX_BYTES=$base
export PF_SD_FREE_BYTES=1024
: > "$PF_HEAD_LOG"
run_extract
expect_fail "the backup needs more free space than this card has" E-03 "small card"
if grep -F -q -- "-c $base" "$PF_HEAD_LOG"; then
    fail "small card started the decompress"
fi

echo 'prefix-system-beyond' >&2
export PF_SD_FREE_BYTES=$((800 * 1024 * 1024))
unset PF_BACKUP_FREE
# Stop at the first byte of the ext4 volume named system. The MBR and the
# extended boot records stay inside the prefix. The volume itself does not.
_sys_sec=
while IFS= read -r _pline; do
    set -- $_pline
    _lab=$("$PF_FWTOOL" ext4 "$T/emmc.img" "$2" "$3" 2>/dev/null) || _lab=
    if [ "$_lab" = system ]; then
        _sys_sec=$2
        break
    fi
done << EOF
$("$PF_FWTOOL" mbr "$T/emmc.img")
EOF
[ -n "$_sys_sec" ] || fail "fixture has no system partition"
_beyond=$((_sys_sec * 512))
if [ "$_beyond" -ge "$raw" ]; then
    fail "system start $_beyond is not inside the image"
fi
export PF_EXTRACT_PREFIX_BYTES=$_beyond
run_extract
expect_fail "no ext4 volume named system (prefix $_beyond bytes)" E-08 "system beyond prefix"

echo "test_extract_prefix ok"
installer_cleanup
