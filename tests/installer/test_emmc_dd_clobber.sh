#!/bin/sh
# pf_emmc_dd_user must pass the bound node to pf-ofd-dd after pf_log
# mirrors a line. POSIX sh has no local: pf_trace_mirror_one used to
# assign _path=$2, and the last production mirror is the gadget tty.
# This script uses the real pf_log / pf_trace / pf_trace_mirror_one
# path. A non-test-mode-shaped pf_trace_mirror still calls the real
# pf_trace_mirror_one, with fake kmsg/console files under the temp dir
# (never /dev/ttyGS0 or /dev/mmcblk*). A stub writer records of=.
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

fail() {
    printf '%s\n' "test_emmc_dd_clobber: $*" >&2
    if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then
        printf '%s\n' '--- log ---' >&2
        cat "$PF_LOG" >&2 || true
    fi
    if [ -n "${T:-}" ] && [ -f "$T/ofd.argv" ]; then
        printf '%s\n' '--- ofd argv ---' >&2
        cat "$T/ofd.argv" >&2 || true
    fi
    exit 1
}

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-dd-clobber.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
    pf_tmp_shutdown
}
trap cleanup EXIT INT TERM HUP

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/trace.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"

NODE=$T/node
printf 'keep\n' > "$NODE"
printf 'payload\n' > "$T/payload"
mkdir -p "$T/sys/block/mmcblk2" "$T/mirrors" "$T/work" "$T/p4"
printf '1\n' > "$T/sys/block/mmcblk2/ro"
printf '1\n' > "$T/sys/block/mmcblk2/force_ro"
printf 'ro\n' > "$T/sys/block/mmcblk2/pf1007_release"
: > "$T/mirrors/kmsg"
: > "$T/mirrors/ttyGS0"
: > "$T/mirrors/ttyA"
: > "$T/mirrors/ttyB"
: > "$T/mirrors/ttyC"

cat > "$T/nbwrite" << 'EOF'
#!/bin/sh
# argv: --nbwrite PATH. stdin is the mirrored line.
if [ "$1" = --nbwrite ] && [ -n "$2" ]; then
    cat >> "$2" || true
fi
EOF
chmod 0755 "$T/nbwrite"

cat > "$T/stub-ofd" << EOF
#!/bin/sh
: > "$T/ofd.argv"
: > "$T/got-of"
for a in "\$@"; do
    printf '%s\\n' "\$a" >> "$T/ofd.argv"
    case \$a in
        of=*) printf '%s\\n' "\${a#of=}" > "$T/got-of" ;;
    esac
done
exit 0
EOF
chmod 0755 "$T/stub-ofd"

export PATH="$T/bin:${PATH:-/usr/bin}"
export PF_SYSFS=$T/sys
export PF_PROC=$T/proc
mkdir -p "$PF_PROC"
export PF_LOG=$T/log
export PF_SCREEN=$T/screen
export PF_WORK=$T/work
export PF_P4=$T/p4
export PF_TRACE_SPOOL=$T/spool.log
export PF_OFD_DD=$T/stub-ofd
export PF_EMMC_NAME=mmcblk2
export PF_EMMC_DEV=$NODE
export PF_EMMC_NODE=$NODE
export PF_SD_NAME=mmcblk0
export PF_INSTALLER_TEST=1
: > "$PF_LOG"
: > "$PF_SCREEN"
unset PF_FAULT || true
unset PF_TRACE_MIRROR_HOOK || true
unset PF_MIRROR PF_MIRROR_KMSG PF_MIRROR_TTY || true

pf_ui() {
    return 0
}

pf_emmc_ofd_bin() {
    printf '%s\n' "$PF_OFD_DD"
}

# Production-shaped mirror: kmsg, then the gadget console. Destinations
# are regular files under $T. Set both _tm and _pftm_tm so the real
# pf_trace_mirror_one can read the line before and after the rename.
pf_trace_mirror() {
    _tm=$1
    _pftm_tm=$1
    pf_trace_mirror_one "$T/nbwrite" "$T/mirrors/kmsg"
    pf_trace_mirror_one "$T/nbwrite" "$T/mirrors/ttyGS0"
}

run_dd_user() {
    unset PF_EMMC_COPY_BYTES || true
    unset PF_EMMC_BIND_PATH PF_EMMC_BIND_DEV PF_EMMC_BIND_INO PF_EMMC_BIND_RDEV || true
    : > "$T/ofd.argv"
    : > "$T/got-of"
    : > "$PF_LOG"
    : > "$PF_TRACE_SPOOL"
    : > "$T/mirrors/kmsg"
    : > "$T/mirrors/ttyGS0"
    : > "$T/mirrors/ttyA"
    : > "$T/mirrors/ttyB"
    : > "$T/mirrors/ttyC"
    if ! pf_emmc_dd_user if="$T/payload" bs=1; then
        fail "$1: pf_emmc_dd_user returned nonzero"
    fi
    _got=$(cat "$T/got-of")
    _bind=${PF_EMMC_BIND_PATH:-}
    if [ -z "$_bind" ]; then
        fail "$1: PF_EMMC_BIND_PATH unset after dd_user"
    fi
    if [ "$_got" != "$_bind" ]; then
        fail "$1: of=[$_got] bind=[$_bind]"
    fi
    if [ "$_got" = "$T/mirrors/ttyGS0" ] || [ "$_got" = "$T/mirrors/ttyC" ]; then
        fail "$1: of= is the last mirror path"
    fi
    if ! grep -q "^of=$_bind\$" "$T/ofd.argv"; then
        fail "$1: ofd argv missing of= bind path"
    fi
    if [ -n "${PF_EMMC_BIND_DEV:-}" ] && ! grep -q "^dev=$PF_EMMC_BIND_DEV\$" "$T/ofd.argv"; then
        fail "$1: ofd argv missing bind dev"
    fi
    if [ -n "${PF_EMMC_BIND_INO:-}" ] && ! grep -q "^ino=$PF_EMMC_BIND_INO\$" "$T/ofd.argv"; then
        fail "$1: ofd argv missing bind ino"
    fi
}

run_dd_user 'kmsg+console'

# Several tty mirrors; the last path is not the bind node.
pf_trace_mirror() {
    _tm=$1
    _pftm_tm=$1
    pf_trace_mirror_one "$T/nbwrite" "$NODE"
    pf_trace_mirror_one "$T/nbwrite" "$T/mirrors/ttyA"
    pf_trace_mirror_one "$T/nbwrite" "$T/mirrors/ttyB"
    pf_trace_mirror_one "$T/nbwrite" "$T/mirrors/ttyC"
}

run_dd_user 'multi-tty'

printf '%s\n' "test_emmc_dd_clobber ok"
