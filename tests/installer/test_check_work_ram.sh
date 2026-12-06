#!/bin/sh
# RAM-backed work dir for the background check (tmpfs, ramfs, initramfs root).
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
INST=${PF_INSTALLER_ROOT:-$ROOT/image/installer}

fail() {
    printf '%s\n' "test_check_work_ram: $*" >&2
    if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then
        printf '%s\n' '--- PF_LOG ---' >&2
        cat "$PF_LOG" >&2 || true
    fi
    if [ -n "${PF_WORK:-}" ] && [ -d "$PF_WORK" ]; then
        printf '%s\n' "--- PF_WORK ($PF_WORK) ---" >&2
        ls -la "$PF_WORK" >&2 || true
    fi
    exit 1
}

stop_left() {
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.pgid" ]; then
        _pg=$(cat "$PF_WORK/chk.pgid" 2>/dev/null || true)
        if pf_own_group_ok "${_pg:-}"; then
            pf_own_group_signal KILL "$_pg" || true
        fi
        if pf_own_pid_ok "${_pg:-}"; then
            pf_own_pid_signal KILL "$_pg" || true
            wait "$_pg" 2>/dev/null || true
        fi
    fi
}

T=$(mktemp -d)
pf_tmp_register "$T"
trap 'stop_left; rm -rf "$T" "${DISK:-}"' EXIT
mkdir -p "$T/work" "$T/p3" "$T/p4"
W=$T/work
MF=$T/mounts
export PF_INSTALLER_TEST=1
export PF_INSTALLER_ROOT=$INST
export PF_LIB=$INST/lib
export PF_LOG=$T/log
export PF_P3=$T/p3
export PF_P4=$T/p4
export PF_WORK=$W
: > "$PF_LOG"

# shellcheck disable=SC1091
. "$INST/lib/common.sh"
# shellcheck disable=SC1091
. "$INST/lib/check.sh"

canon_of() {
    ( cd -P -- "$1" && pwd -P )
}

enc_space() {
    printf '%s\n' "$1" | sed 's/ /\\040/g'
}

write_mf() {
    cat > "$MF"
    PF_MOUNTS_FILE=$MF
    export PF_MOUNTS_FILE
}

frame_rootfs() {
    printf '%s\n' \
        'rootfs / rootfs rw,size=498364k,nr_inodes=124591 0 0' \
        'dev /dev devtmpfs rw,relatime,size=498364k,nr_inodes=124591,mode=755 0 0'
}

assert_is() {
    _name=$1
    _want_rc=$2
    _want_fs=${3:-}
    set +e
    pf_work_is_tmpfs
    _rc=$?
    set -e
    _fs=$(pf_work_fstype)
    if [ "$_rc" -ne "$_want_rc" ]; then
        fail "$_name: rc=$_rc want=$_want_rc fs=${_fs:-empty}"
    fi
    if [ -n "$_want_fs" ] && [ "$_fs" != "$_want_fs" ]; then
        fail "$_name: fs=${_fs:-empty} want=$_want_fs"
    fi
}

assert_empty_fs() {
    _name=$1
    _fs=$(pf_work_fstype)
    [ -z "$_fs" ] || fail "$_name: fstype=${_fs} want empty"
}

assert_skip_exact() {
    _want=$1
    _n=$(grep -c -x "$_want" "$PF_LOG" 2>/dev/null || true)
    [ "$_n" = 1 ] || fail "skip line count=$_n want=1 line=$_want"
    _nf=$(grep -x "$_want" "$PF_LOG" | awk '{ print NF; exit }')
    _wnf=$(printf '%s\n' "$_want" | awk '{ print NF; exit }')
    [ "$_nf" = "$_wnf" ] || fail "skip fields $_nf want=$_wnf"
}

assert_no_chk() {
    _name=$1
    if ls "$PF_WORK"/chk.* >/dev/null 2>&1; then
        fail "$_name: skip wrote chk files"
    fi
}

WC=$(canon_of "$W")
PARENT=$(dirname "$WC")

# --- initramfs: exact frame /proc/mounts text ---
write_mf << 'EOF'
rootfs / rootfs rw,size=498364k,nr_inodes=124591 0 0
dev /dev devtmpfs rw,relatime,size=498364k,nr_inodes=124591,mode=755 0 0
EOF
PF_WORK=$W
export PF_WORK
assert_is initramfs-rootfs 0 rootfs

# --- tmpfs covering the work dir ---
write_mf << EOF
none $WC tmpfs rw 0 0
EOF
assert_is tmpfs-exact 0 tmpfs

write_mf << EOF
none $PARENT ramfs rw 0 0
EOF
assert_is ramfs-parent 0 ramfs

write_mf << EOF
rootfs / rootfs rw,size=498364k,nr_inodes=124591 0 0
none $PARENT tmpfs rw 0 0
EOF
assert_is rootfs-plus-tmpfs-parent 0 tmpfs

# --- card-backed ---
write_mf << EOF
rootfs / rootfs rw,size=498364k,nr_inodes=124591 0 0
none $PARENT vfat rw 0 0
EOF
assert_is vfat-nested 1 vfat

write_mf << EOF
none $PARENT ext4 rw 0 0
EOF
assert_is ext4-parent 1 ext4

write_mf << EOF
none $PARENT exfat rw 0 0
EOF
assert_is exfat-parent 1 exfat

write_mf << EOF
none $WC vfat rw 0 0
EOF
assert_is vfat-exact 1 vfat

write_mf << EOF
none $WC ext4 rw 0 0
EOF
assert_is ext4-exact 1 ext4

write_mf << EOF
rootfs / rootfs rw,size=498364k,nr_inodes=124591 0 0
none $PARENT vfat rw 0 0
EOF
assert_is vfat-parent-longest 1 vfat

write_mf << EOF
none / tmpfs rw 0 0
none $PARENT vfat rw 0 0
EOF
assert_is tmpfs-root-vfat-parent 1 vfat

# octal decode: work dir name with a space
SP=$T/with\ space/work
mkdir -p "$SP"
SPC=$(canon_of "$SP")
SPP=$(dirname "$SPC")
SPE=$(enc_space "$SPP")

write_mf << EOF
none $SPE vfat rw 0 0
EOF
PF_WORK=$SP
export PF_WORK
assert_is octal-vfat 1 vfat

write_mf << EOF
none $SPE tmpfs rw 0 0
EOF
assert_is octal-tmpfs 0 tmpfs

PF_WORK=$W
export PF_WORK

# --- rootfs rules ---
write_mf << EOF
none $PARENT rootfs rw 0 0
EOF
assert_is rootfs-non-root 1 rootfs

write_mf << EOF
rootfs / rootfs rw 0 0
/dev/root / ext4 rw 0 0
EOF
assert_is post-switch-root 1 ext4

write_mf << EOF
none $WC tmpfs rw 0 0
none $WC vfat rw 0 0
EOF
assert_is later-vfat 1 vfat

write_mf << EOF
none $WC vfat rw 0 0
none $WC tmpfs rw 0 0
EOF
assert_is later-tmpfs 0 tmpfs

# --- garbage / empty / missing / short / relative / uncovered ---
write_mf << EOF
this is not a mount table
foo bar
EOF
assert_is garbage 1
assert_empty_fs garbage

: > "$MF"
PF_MOUNTS_FILE=$MF
export PF_MOUNTS_FILE
assert_is empty-file 1
assert_empty_fs empty-file

PF_MOUNTS_FILE=$T/missing-mounts
export PF_MOUNTS_FILE
rm -f "$PF_MOUNTS_FILE"
assert_is missing-file 1
assert_empty_fs missing-file

write_mf << EOF
none /
short line
none $WC tmpfs
EOF
assert_is short-lines 1
assert_empty_fs short-lines

write_mf << EOF
none tmpfs-rel tmpfs rw 0 0
none ./here vfat rw 0 0
EOF
assert_is relative-mounts 1
assert_empty_fs relative-mounts

write_mf << EOF
none /mnt/x vfat rw 0 0
EOF
assert_is uncovered 1
assert_empty_fs uncovered

# --- symlink: link under rootfs, target under vfat ---
REAL=$T/real-target
mkdir -p "$REAL"
LINKDIR=$T/linkdir
mkdir -p "$LINKDIR"
ln -s "$REAL" "$LINKDIR/work"
REALC=$(canon_of "$REAL")
write_mf << EOF
rootfs / rootfs rw,size=498364k,nr_inodes=124591 0 0
none $REALC vfat rw 0 0
EOF
PF_WORK=$LINKDIR/work
export PF_WORK
assert_is symlink-to-vfat 1 vfat

PF_WORK=
export PF_WORK
assert_is empty-work 1
assert_empty_fs empty-work

mkdir -p "$T/rel-work"
_oldpwd=$PWD
cd "$T"
PF_WORK=rel-work
export PF_WORK
assert_is relative-work 1
assert_empty_fs relative-work
cd "$_oldpwd"

PF_WORK=$T/no-such-dir
export PF_WORK
assert_is missing-dir 1
assert_empty_fs missing-dir

printf 'x\n' > "$T/regular-file"
PF_WORK=$T/regular-file
export PF_WORK
assert_is regular-file 1
assert_empty_fs regular-file

PF_WORK=$W
export PF_WORK

# --- production ignores the seam ---
# diskwork must be disk-backed. $T follows $TMPDIR, which is often tmpfs,
# and mutation copies of this test also live on tmpfs. Prefer $ROOT/out
# when the work tree is on disk; otherwise the source tree via image-src.
pf_test_fstype() {
    df -T "$1" 2>/dev/null | awk 'NR==2 { print $2 }'
}
pf_test_is_ram() {
    case $(pf_test_fstype "$1") in
        tmpfs | ramfs | rootfs) return 0 ;;
    esac
    return 1
}
DISK=
_src=
if [ -L "$ROOT/image-src" ]; then
    _src=$(readlink -f "$ROOT/image-src") || _src=
    _src=${_src%/*}
fi
for _base in "$ROOT" "$_src"; do
    [ -n "$_base" ] || continue
    _cand=$_base/out/pf-check-diskwork
    mkdir -p "$_cand" || continue
    if ! pf_test_is_ram "$_cand"; then
        DISK=$_cand/diskwork
        break
    fi
done
if [ -z "$DISK" ]; then
    DISK=$T/diskwork
fi
mkdir -p "$DISK"
DISKC=$(canon_of "$DISK")
write_mf << EOF
none $DISKC tmpfs rw 0 0
EOF
PF_WORK=$DISK
export PF_WORK
set +e
(
    unset PF_MOUNTS_FILE
    unset PF_INSTALLER_TEST
    pf_work_is_tmpfs
)
_real_rc=$?
set -e
if [ "$_real_rc" -eq 0 ]; then
    printf '%s\n' "test_check_work_ram: note: $DISK is RAM-backed on this host; skip production-seam assertion" >&2
else
    set +e
    (
        unset PF_INSTALLER_TEST
        export PF_MOUNTS_FILE=$MF
        export PF_WORK=$DISK
        pf_work_is_tmpfs
    )
    _prod_rc=$?
    set -e
    if [ "$_prod_rc" -ne 1 ]; then
        fail "production honored PF_MOUNTS_FILE (rc=$_prod_rc)"
    fi
fi

PF_WORK=$W
export PF_WORK
export PF_INSTALLER_TEST=1

# --- pf_check_start skip / pass ---
target_preflight() { return 0; }

# grep: no-setsid skip line sits next to the setsid guard
awk '
    /command -v setsid/ { s = NR }
    /event=check-skip reason=no-setsid/ { l = NR }
    END {
        if (!s || !l) exit 1
        d = s - l
        if (d < 0) d = -d
        exit (d <= 8) ? 0 : 1
    }
' "$INST/lib/check.sh" || fail "no-setsid skip line is not next to the setsid guard"

write_mf << 'EOF'
rootfs / rootfs rw,size=498364k,nr_inodes=124591 0 0
dev /dev devtmpfs rw,relatime,size=498364k,nr_inodes=124591,mode=755 0 0
EOF
rm -rf "$W"
mkdir -p "$W"
PF_WORK=$W
export PF_WORK
: > "$PF_LOG"
setsid() { :; }
pf_check_start || fail "rootfs start returned"
unset -f setsid
if [ ! -f "$PF_WORK/chk.pgid" ]; then
    fail "rootfs start did not write chk.pgid"
fi
if grep -q 'event=check-skip' "$PF_LOG"; then
    fail "rootfs start logged a skip"
fi
stop_left
rm -f "$PF_WORK"/chk.*

# vfat skip
write_mf << EOF
none $WC vfat rw 0 0
EOF
rm -rf "$W"
mkdir -p "$W"
PF_WORK=$W
export PF_WORK
: > "$PF_LOG"
pf_check_start || fail "vfat start returned"
if [ -f "$PF_WORK/chk.pgid" ]; then
    fail "vfat start wrote chk.pgid"
fi
assert_skip_exact "event=check-skip reason=work-not-ram fstype=vfat"
assert_no_chk vfat-skip

# ext4 skip
write_mf << EOF
none $WC ext4 rw 0 0
EOF
: > "$PF_LOG"
pf_check_start || fail "ext4 start returned"
assert_skip_exact "event=check-skip reason=work-not-ram fstype=ext4"
assert_no_chk ext4-skip

# garbage skip: fstype=unknown
write_mf << EOF
not a table
EOF
: > "$PF_LOG"
pf_check_start || fail "garbage start returned"
assert_skip_exact "event=check-skip reason=work-not-ram fstype=unknown"
assert_no_chk garbage-skip

# once per skipped call
: > "$PF_LOG"
pf_check_start || true
pf_check_start || true
_n=$(grep -c -x 'event=check-skip reason=work-not-ram fstype=unknown' "$PF_LOG" || true)
[ "$_n" = 2 ] || fail "skip not once per call ($_n)"

# no PF_WORK
write_mf << 'EOF'
rootfs / rootfs rw,size=498364k,nr_inodes=124591 0 0
EOF
: > "$PF_LOG"
PF_WORK=
export PF_WORK
pf_check_start || fail "no-work start returned"
assert_skip_exact "event=check-skip reason=no-work"

# restore work dir for remaining skip tests
PF_WORK=$W
export PF_WORK
mkdir -p "$W"

# no target_preflight
: > "$PF_LOG"
unset -f target_preflight
write_mf << 'EOF'
rootfs / rootfs rw,size=498364k,nr_inodes=124591 0 0
EOF
pf_check_start || fail "no-preflight start returned"
if [ -f "$PF_WORK/chk.pgid" ]; then
    fail "no-preflight wrote chk.pgid"
fi
assert_skip_exact "event=check-skip reason=no-preflight"
assert_no_chk no-preflight
target_preflight() { return 0; }

# no-setsid via a reduced PATH (plus the grep above)
tiny=$T/tinybin
mkdir -p "$tiny"
for _t in awk dirname mkdir cat rm mv ls sed grep tr cut head wc date true false chmod ln sleep kill; do
    _p=$(command -v "$_t") || continue
    ln -sf "$_p" "$tiny/$_t"
done
[ -x "$tiny/awk" ] || fail "tiny PATH missing awk"
[ -x "$tiny/mkdir" ] || fail "tiny PATH missing mkdir"
[ -x "$tiny/dirname" ] || fail "tiny PATH missing dirname"
write_mf << 'EOF'
rootfs / rootfs rw,size=498364k,nr_inodes=124591 0 0
dev /dev devtmpfs rw,relatime,size=498364k,nr_inodes=124591,mode=755 0 0
EOF
rm -rf "$W"
mkdir -p "$W"
PF_WORK=$W
export PF_WORK
: > "$PF_LOG"
set +e
(
    set -eu
    PATH=$tiny
    export PATH
    pf_check_start
)
_ns_rc=$?
set -e
[ "$_ns_rc" -eq 0 ] || fail "no-setsid start rc=$_ns_rc"
if [ -f "$PF_WORK/chk.pgid" ]; then
    fail "no-setsid wrote chk.pgid"
fi
assert_skip_exact "event=check-skip reason=no-setsid"
assert_no_chk no-setsid

printf '%s\n' "test_check_work_ram ok"
