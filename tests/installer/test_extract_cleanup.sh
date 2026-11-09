#!/bin/sh
# Failed extract must remove only the installer work copy of emmc-user.img.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "$1" >&2
    cat "$T/err" 2>/dev/null >&2 || true
    cat "$PF_REPORT" 2>/dev/null >&2 || true
    exit 1
}

installer_setup
trap installer_cleanup EXIT

mkdir -p "$T/bin"
cat > "$T/bin/debugfs" << 'EOF'
#!/bin/sh
echo "stub debugfs fail" >&2
exit 1
EOF
chmod 755 "$T/bin/debugfs"
export PF_DEBUGFS=$T/bin/debugfs

printf 'keep\n' > "$T/p3/keep-me"

set +e
installer_run >"$T/out" 2>"$T/err"
set -e

if [ ! -f "$T/screen.txt" ] || ! grep -q E-09 "$T/screen.txt"; then
    fail "expected E-09 from stub debugfs"
fi
if [ -e "$PF_WORK_DIR/emmc-user.img" ]; then
    fail "work emmc-user.img left after extract failure"
fi
if [ -e "$T/p3/emmc-user.img" ]; then
    fail "p3 emmc-user.img left after extract failure"
fi
if [ ! -f "$T/p3/emmc-user.img.gz" ]; then
    fail "backup gzip was removed"
fi
if [ ! -f "$T/p3/keep-me" ]; then
    fail "unrelated p3 file was removed"
fi
installer_emmc_unchanged

# Helper: only the two known work paths, and only when PF_EXTRACT_WORK_IMG matches.
installer_cleanup
installer_setup
export PF_WORK=$T/work
export PF_P3=$T/p3
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/extract.sh"
printf 'keep\n' > "$T/p3/keep-me"
printf 'other\n' > "$T/p3/other.bin"
printf 'partial\n' > "$T/p3/emmc-user.img"
printf 'work\n' > "$T/work/emmc-user.img"
printf 'nope\n' > "$T/work/other.img"

PF_EXTRACT_WORK_IMG=$T/p3/other.bin
export PF_EXTRACT_WORK_IMG
pf_extract_remove_work_img
[ -f "$T/p3/other.bin" ] || fail "non-work p3 file was removed"

PF_EXTRACT_WORK_IMG=$T/p3/emmc-user.img
export PF_EXTRACT_WORK_IMG
pf_extract_remove_work_img
[ ! -e "$T/p3/emmc-user.img" ] || fail "p3 work img not removed"
[ -f "$T/p3/keep-me" ] || fail "keep-me removed with p3 work img"
[ -f "$T/p3/other.bin" ] || fail "other.bin removed with p3 work img"

PF_EXTRACT_WORK_IMG=$T/work/emmc-user.img
export PF_EXTRACT_WORK_IMG
pf_extract_remove_work_img
[ ! -e "$T/work/emmc-user.img" ] || fail "PF_WORK work img not removed"
[ -f "$T/work/other.img" ] || fail "unrelated PF_WORK file was removed"

echo "test_extract_cleanup ok"
