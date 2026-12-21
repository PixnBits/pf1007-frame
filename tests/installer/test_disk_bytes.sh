#!/bin/sh
# Disk size comes from sysfs sectors or blockdev, never from reading contents.
# Regular files in test mode use stat. No block-device nodes are created.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

COMMON=$ROOT/image/installer/lib/common.sh
# The block branch calls pf_refuse_node before it measures.
awk '
    $0 ~ /^pf_disk_bytes\(\)/ { p = 1 }
    p && /pf_refuse_node/ && r == 0 { r = NR }
    p && /pf_block_bytes_meta/ && m == 0 { m = NR }
    p && /^}/ { exit }
    END { if (r == 0 || m == 0 || r > m) exit 1 }
' "$COMMON" || fail "whitelist is not before the size read"

WORK=$(mktemp -d)
pf_tmp_register "$WORK"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/mocks" "$WORK/sys/class/block"
printf 'not-the-size\n' > "$WORK/dummy"
mkfifo "$WORK/fifo"

cat > "$WORK/mocks/blockdev" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$WORK/blockdev.log"
if [ "\${BLOCKDEV_READ:-}" = 1 ]; then
    dd if="\$2" of=/dev/null bs=1 count=1 status=none
fi
case "\${BLOCKDEV_OUT:-bad}" in
    bad) printf 'nope\n'; exit 0 ;;
    fail) exit 1 ;;
    *) printf '%s\n' "\$BLOCKDEV_OUT"; exit 0 ;;
esac
EOF
cat > "$WORK/mocks/wc" << EOF
#!/bin/sh
printf 'wc %s\n' "\$*" >> "$WORK/scanned"
exit 1
EOF
cat > "$WORK/mocks/dd" << EOF
#!/bin/sh
printf 'dd %s\n' "\$*" >> "$WORK/scanned"
exit 1
EOF
cat > "$WORK/mocks/cat" << EOF
#!/bin/sh
printf 'cat %s\n' "\$*" >> "$WORK/scanned"
exit 1
EOF
chmod 755 "$WORK/mocks/blockdev" "$WORK/mocks/wc" "$WORK/mocks/dd" "$WORK/mocks/cat"

reset_logs() {
    : > "$WORK/blockdev.log"
    : > "$WORK/scanned"
    : > "$WORK/size.log"
}

# $1 test flag (1 or empty), $2 command name, $3+ args. Stdout is the size.
run_sh() {
    _flag=$1
    _cmd=$2
    shift 2
    timeout 2 /bin/sh -c '
        set -eu
        # shellcheck disable=SC1090
        . "$1"
        if [ -n "$2" ]; then
            export PF_INSTALLER_TEST=1
        else
            unset PF_INSTALLER_TEST
        fi
        export PF_SYSFS="$3"
        export PF_LOG="$4"
        export PATH="$5"
        export BLOCKDEV_OUT="${BLOCKDEV_OUT:-bad}"
        export BLOCKDEV_READ="${BLOCKDEV_READ:-}"
        "$6" "$7" "$8"
    ' run "$COMMON" "$_flag" "$WORK/sys" "$WORK/size.log" "$WORK/mocks:/usr/bin:/bin" \
        "$_cmd" "$1" "$2"
}

want5=$(awk 'BEGIN { printf "%.0f\n", 10485760 * 512 }')
[ "$want5" = 5368709120 ] || fail "5 GiB expectation drifted"
want6=$(awk 'BEGIN { printf "%.0f\n", 12884901888 * 512 }')
[ "$want6" = 6597069766656 ] || fail "6 TiB expectation drifted"

mkdir -p "$WORK/sys/class/block/mmcblk2"
printf '10485760\n' > "$WORK/sys/class/block/mmcblk2/size"
reset_logs
export BLOCKDEV_OUT=1 BLOCKDEV_READ=1
got=$(run_sh 1 pf_block_bytes_meta mmcblk2 "$WORK/fifo") || fail "sysfs 5 GiB failed"
[ "$got" = "$want5" ] || fail "sysfs 5 GiB got $got"
[ ! -s "$WORK/blockdev.log" ] || fail "valid sysfs called blockdev"
[ ! -s "$WORK/scanned" ] || fail "valid sysfs scanned contents"

printf '12884901888\n' > "$WORK/sys/class/block/mmcblk2/size"
reset_logs
got=$(run_sh 1 pf_block_bytes_meta mmcblk2 "$WORK/dummy") || fail "sysfs 6 TiB failed"
[ "$got" = "$want6" ] || fail "sysfs 6 TiB got $got"
[ ! -s "$WORK/blockdev.log" ] || fail "6 TiB sysfs called blockdev"

for _bad in nope 0 010 ''; do
    printf '%s\n' "$_bad" > "$WORK/sys/class/block/mmcblk2/size"
    reset_logs
    export BLOCKDEV_OUT=$want5 BLOCKDEV_READ=
    got=$(run_sh 1 pf_block_bytes_meta mmcblk2 "$WORK/dummy") || fail "fallback for [$_bad] failed"
    [ "$got" = "$want5" ] || fail "fallback for [$_bad] got $got"
    [ -s "$WORK/blockdev.log" ] || fail "fallback for [$_bad] skipped blockdev"
    [ ! -s "$WORK/scanned" ] || fail "fallback for [$_bad] scanned contents"
done

rm -f "$WORK/sys/class/block/mmcblk2/size"
reset_logs
export BLOCKDEV_OUT=$want6 BLOCKDEV_READ=
got=$(run_sh 1 pf_block_bytes_meta mmcblk2 "$WORK/fifo") || fail "missing sysfs fallback failed"
[ "$got" = "$want6" ] || fail "missing sysfs fallback got $got"
[ ! -s "$WORK/scanned" ] || fail "missing sysfs scanned contents"

reset_logs
export BLOCKDEV_OUT=bad BLOCKDEV_READ=
if run_sh 1 pf_block_bytes_meta mmcblk2 "$WORK/fifo" >/dev/null 2>"$WORK/err"; then
    fail "invalid sysfs and blockdev succeeded"
fi
[ ! -s "$WORK/scanned" ] || fail "invalid pair scanned contents"

reset_logs
export BLOCKDEV_OUT=100
if run_sh 1 pf_block_bytes_meta mmcblk2 "$WORK/dummy" >/dev/null 2>"$WORK/err"; then
    fail "non-sector blockdev size succeeded"
fi

mv "$WORK/mocks/blockdev" "$WORK/mocks/blockdev.real"
reset_logs
export BLOCKDEV_OUT=bad
if run_sh 1 pf_block_bytes_meta mmcblk2 "$WORK/fifo" >/dev/null 2>"$WORK/err"; then
    fail "missing sysfs and blockdev succeeded"
fi
[ ! -s "$WORK/scanned" ] || fail "neither source scanned contents"
mv "$WORK/mocks/blockdev.real" "$WORK/mocks/blockdev"

# Symlink sysfs must not be followed into a content read.
printf '10485760\n' > "$WORK/real-size"
ln -sfn "$WORK/real-size" "$WORK/sys/class/block/mmcblk2/size"
reset_logs
export BLOCKDEV_OUT=$want5
got=$(run_sh 1 pf_block_bytes_meta mmcblk2 "$WORK/dummy") || fail "symlink sysfs did not fall through"
[ "$got" = "$want5" ] || fail "symlink sysfs got $got"
[ -s "$WORK/blockdev.log" ] || fail "symlink sysfs skipped blockdev"

# Test seam: regular file uses stat, even when sysfs and blockdev disagree.
printf 'hello\n' > "$WORK/reg"
mkdir -p "$WORK/sys/class/block/reg"
printf '10485760\n' > "$WORK/sys/class/block/reg/size"
reset_logs
export BLOCKDEV_OUT=512
got=$(run_sh 1 pf_disk_bytes "$WORK/reg" emmc) || fail "regular file seam failed"
[ "$got" = "$(stat -c %s "$WORK/reg")" ] || fail "regular file seam got $got"
[ ! -s "$WORK/blockdev.log" ] || fail "regular file called blockdev"
[ ! -s "$WORK/scanned" ] || fail "regular file scanned contents"

reset_logs
if run_sh '' pf_disk_bytes "$WORK/reg" emmc >/dev/null 2>"$WORK/err"; then
    fail "production regular file was sized"
fi
grep -F -q 'size: emmc is not a block device' "$WORK/size.log" || fail "production log"
[ ! -s "$WORK/blockdev.log" ] || fail "production regular file called blockdev"
[ ! -s "$WORK/scanned" ] || fail "production regular file scanned contents"

ln -sfn "$WORK/reg" "$WORK/link"
reset_logs
if run_sh 1 pf_disk_bytes "$WORK/link" sd >/dev/null 2>"$WORK/err"; then
    fail "symlink was sized"
fi
grep -F -q 'size: sd is a symlink' "$WORK/size.log" || fail "symlink log"

: > "$WORK/zero"
reset_logs
if run_sh 1 pf_disk_bytes "$WORK/zero" emmc >/dev/null 2>"$WORK/err"; then
    fail "zero file was sized"
fi
grep -F -q 'size: emmc file size is not usable' "$WORK/size.log" || fail "zero log"

# Installer: a fifo node is not read. wc -c of it would block.
installer_build
installer_setup
trap 'rm -rf "$WORK"; installer_cleanup' EXIT
mkfifo "$T/emmc.fifo"
export PF_EMMC_NODE=$T/emmc.fifo
export PF_MKFS_LOG=$T/mkfs.log
: > "$PF_MKFS_LOG"
p3_before=$(dd if="$T/sd.img" bs=1 skip=478 count=16 status=none | od -An -tx1)
mkdir -p "$T/wcbin"
cat > "$T/wcbin/wc" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$T/wc.log"
# Only a wc -c that reads the fifo node counts (argument or stdin). Other
# files (the boot log size cap, the backup gzip) are fine to size.
_in=\$(readlink /proc/self/fd/0 2>/dev/null || true)
case " \$* " in
    *" -c "*|*" -c ")
        case "\$* \$_in" in
            *emmc.fifo*) printf 'wc-c\n' >> "$T/wc.flag" ;;
        esac
        ;;
esac
exec /usr/bin/wc "\$@"
EOF
chmod 755 "$T/wcbin/wc"
: > "$T/wc.log"
: > "$T/wc.flag"
set +e
PATH="$T/wcbin:$PATH" timeout 15 sh "$ROOT/image/installer/pf-firstboot.sh" >"$T/out" 2>"$T/err"
_rc=$?
set -e
if [ "$_rc" -eq 124 ]; then
    fail "size read blocked on the fifo"
fi
if [ "$_rc" -eq 0 ]; then
    fail "missing size succeeded"
fi
grep -q '^error=E-16.01$' "$PF_REPORT" || fail "expected E-16.01"
grep -q '^step=size$' "$PF_REPORT" || fail "size step"
grep -q '^report_persist=sd-p4$' "$PF_REPORT" || fail "size persist"
grep -q 'E-16' "$T/screen.txt" || fail "screen E-16"
grep -F -q 'device size unavailable' "$T/screen.txt" || fail "screen what"
grep -F -q 'size: emmc sysfs and blockdev unavailable' "$PF_TRACE_SPOOL" || fail "size log"
if [ -s "$T/wc.flag" ]; then
    fail "wc -c was used to learn the size"
fi
_p3=$(dd if="$T/sd.img" bs=1 skip=478 count=16 status=none | od -An -tx1)
[ "$_p3" = "$p3_before" ] || fail "size failure wrote p3"
if [ -s "$PF_MKFS_LOG" ]; then
    fail "size failure ran mkfs"
fi
installer_emmc_unchanged || fail "size failure changed eMMC"
if grep -q '^step=layout$' "$PF_REPORT"; then
    fail "size failure reached layout"
fi

# The same images the rest of the suite uses still size by stat.
got=$(/bin/sh -c '
    set -eu
    # shellcheck disable=SC1090
    . "$1"
    export PF_INSTALLER_TEST=1
    export PF_SYSFS="$2"
    export PF_LOG=/dev/null
    pf_disk_bytes "$3" emmc
' run "$COMMON" "$T/sys" "$T/emmc.img")
[ "$got" = "$(stat -c %s "$T/emmc.img")" ] || fail "emmc image seam $got"
got=$(/bin/sh -c '
    set -eu
    # shellcheck disable=SC1090
    . "$1"
    export PF_INSTALLER_TEST=1
    export PF_SYSFS="$2"
    export PF_LOG=/dev/null
    pf_disk_bytes "$3" sd
' run "$COMMON" "$T/sys" "$T/sd.img")
[ "$got" = "$(stat -c %s "$T/sd.img")" ] || fail "sd image seam $got"

echo "test_disk_bytes ok"
