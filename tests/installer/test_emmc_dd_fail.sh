#!/bin/sh
# A user-area copy that fails before write() must record the writer result.
# The class is any pf-ofd-dd failure: stage, errno, bytes accepted, and the
# block ro samples taken on either side of the release. Zero accepted bytes
# on every try uses the unchanged sentence, unless a user-area step marker
# was already on the card when this boot began that step. A missing bytes=
# line does not use the unchanged sentence.
# Never opens /dev/mmcblk*.
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

fail() {
    printf '%s\n' "test_emmc_dd_fail: $*" >&2
    if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then
        printf '%s\n' '--- log ---' >&2
        cat "$PF_LOG" >&2 || true
    fi
    exit 1
}

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-dd-fail.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
    pf_tmp_shutdown
}
trap cleanup EXIT

SRC=${PF_OFD_DD_SRC:-$ROOT/image/installer/pf-ofd-dd.c}
WRITE=${PF_EMMC_WRITE_SH:-$ROOT/image/installer/lib/emmc-write.sh}
gcc -O2 -Wall -Wextra -Werror -D_GNU_SOURCE -o "$T/pf-ofd-dd" "$SRC" \
    || fail "compile pf-ofd-dd"

probe() {
    _name=$1
    shift
    _err=$T/probe.err
    set +e
    "$T/pf-ofd-dd" "$@" >"$T/probe.out" 2>"$_err"
    _rc=$?
    set -e
    printf '%s\n' "$_rc"
    if ! grep -q "$_name" "$_err"; then
        printf '%s\n' "stderr:" >&2
        cat "$_err" >&2 || true
        fail "probe missing $_name"
    fi
}

printf 'abc' > "$T/small"
_dev=$(stat -c %d "$T/small")
_ino=$(stat -c %i "$T/small")
_before=$(sha256sum "$T/small" | awk '{ print $1 }')
_rc=$(probe 'stage=range errno=0 bytes=0' \
    if=/dev/zero of="$T/small" bs=512 count=1 dev="$_dev" ino="$_ino" \
    conv=notrunc status=none)
if [ "$_rc" -eq 0 ]; then
    fail "short file write returned 0"
fi
_after=$(sha256sum "$T/small" | awk '{ print $1 }')
if [ "$_before" != "$_after" ]; then
    fail "range failure changed the file"
fi

_rc=$(probe 'stage=path errno=2 bytes=0' \
    if=/dev/zero of="$T/missing-node" bs=1 count=1 dev=1 ino=1 \
    conv=notrunc status=none)
if [ "$_rc" -eq 0 ]; then
    fail "missing path returned 0"
fi

dd if=/dev/zero of="$T/fit" bs=512 count=1 status=none
_dev=$(stat -c %d "$T/fit")
_ino=$(stat -c %i "$T/fit")
set +e
"$T/pf-ofd-dd" if=/dev/zero of="$T/fit" bs=512 count=1 \
    dev="$_dev" ino="$_ino" conv=notrunc status=none \
    >"$T/probe.out" 2>"$T/probe.err"
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    cat "$T/probe.err" >&2 || true
    fail "fitting write failed"
fi
if [ -s "$T/probe.err" ]; then
    fail "fitting write printed stderr"
fi
_before=$(sha256sum "$T/fit" | awk '{ print $1 }')
_rc=$(probe 'stage=rdev errno=0 bytes=0' \
    if=/dev/zero of="$T/fit" bs=512 count=1 dev="$_dev" ino="$_ino" \
    rdev=179:16 conv=notrunc status=none)
if [ "$_rc" -eq 0 ]; then
    fail "rdev on a regular file returned 0"
fi
_after=$(sha256sum "$T/fit" | awk '{ print $1 }')
if [ "$_before" != "$_after" ]; then
    fail "rdev failure changed the file"
fi

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/report.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1090
. "$WRITE"

NODE=$T/node
printf 'keep\n' > "$NODE"
printf 'payload\n' > "$T/payload"
mkdir -p "$T/sys/block/mmcblk2" "$T/bin" "$T/work" "$T/p4" "$T/markers" "$T/p1/firstboot"
printf '1\n' > "$T/sys/block/mmcblk2/ro"
printf '1\n' > "$T/sys/block/mmcblk2/force_ro"
printf 'ro\n' > "$T/sys/block/mmcblk2/pf1007_release"
printf '1\n' > "$T/getro"
cat > "$T/bin/blockdev" << 'EOF'
#!/bin/sh
if [ "$1" != "--getro" ]; then
    exit 1
fi
case ${2:-} in
    /dev/mmcblk*) exit 2 ;;
esac
cat "${PF_FAKE_GETRO:?}"
EOF
chmod 0755 "$T/bin/blockdev"

export PATH="$T/bin:$PATH"
export PF_FAKE_GETRO=$T/getro
export PF_SYSFS=$T/sys
export PF_PROC=$T/proc
mkdir -p "$PF_PROC"
export PF_LOG=$T/log
export PF_SCREEN=$T/screen
export PF_WORK=$T/work
export PF_P4=$T/p4
export PF_P1=$T/p1
export PF_REPORT=$T/p4/pf1007-report.txt
export PF_OFD_DD=$T/pf-ofd-dd
export PF_EMMC_NAME=mmcblk2
export PF_EMMC_DEV=$NODE
export PF_EMMC_NODE=$NODE
export PF_SD_NAME=mmcblk0
: > "$PF_LOG"
: > "$PF_SCREEN"
unset PF_INSTALLER_TEST || true
unset PF_FAULT || true
unset PF_EMMC_COPY_BYTES || true

pf_log() {
    printf '%s\n' "$1" >> "$PF_LOG"
}

pf_ui() {
    printf '%s\n' "$*" >> "$T/ui.log"
    return 0
}

pf_die() {
    printf '%s\n' "$2" > "$T/sentence"
    exit 9
}

pf_marker_dir() {
    printf '%s\n' "$T/markers"
}

pf_emmc_ofd_bin() {
    printf '%s\n' "$PF_OFD_DD"
}

pf_emmc_arming_allowed() {
    return 0
}

pf_emmc_mode() {
    printf '%s\n' skip
}

pf_emmc_prod_node_ok() {
    return 0
}

pf_path_is_block() {
    if [ "${PF_INSTALLER_TEST:-}" = 1 ]; then
        return 1
    fi
    [ "$1" = "$NODE" ]
}

pf_emmc_user_rdev() {
    if [ "$1" != "$NODE" ]; then
        return 1
    fi
    printf '%s\n' '179:16'
}

pf_emmc_rw_knob_put() {
    printf '0\n' > "$T/sys/block/mmcblk2/ro"
    printf '0\n' > "$T/sys/block/mmcblk2/force_ro"
    printf '0\n' > "$T/getro"
    printf 'rw\n' > "$1"
    return 0
}

_hash=$(sha256sum "$NODE" | awk '{ print $1 }')
if pf_emmc_dd_user if="$T/payload" bs=1; then
    fail "production-shaped dd_user returned 0"
fi
_hash2=$(sha256sum "$NODE" | awk '{ print $1 }')
if [ "$_hash" != "$_hash2" ]; then
    fail "dd_user changed the node"
fi
if ! grep -q 'dd rc=1 stderr=pf-ofd-dd: write failed stage=rdev errno=0 bytes=0' "$PF_LOG"; then
    fail "log missing dd rc and stderr"
fi
if ! grep -q 'dd ro when=before sysfs=1 getro=1 force_ro=1 knob=ro' "$PF_LOG"; then
    fail "log missing ro sample before release"
fi
if ! grep -q 'dd ro when=after sysfs=0 getro=0 force_ro=0 knob=rw' "$PF_LOG"; then
    fail "log missing ro sample after release"
fi
if [ "${PF_EMMC_COPY_BYTES:-}" != 0 ]; then
    fail "copy bytes is [${PF_EMMC_COPY_BYTES:-}] want 0"
fi

# This process created the marker itself and did not begin the step over
# an older one, so the byte count is the whole story.
unset PF_EMMC_PRIOR_WRITE || true
: > "$T/markers/install.step3.started"
rm -f "$T/sentence"
(
    pf_emmc_fail E-21.04 zero
) && fail "zero-byte fail returned 0" || true
if [ "$(cat "$T/sentence")" != "$PF_EMMC_UNCHANGED" ]; then
    fail "zero-byte sentence [$(cat "$T/sentence" 2>/dev/null || true)]"
fi

PF_ERR_WHY=zero
export PF_ERR_WHY
pf_report_write E-21.04 || fail "report write"
if ! grep -q 'dd rc=1 stderr=pf-ofd-dd: write failed stage=rdev errno=0 bytes=0' "$PF_REPORT"; then
    fail "report missing dd rc and stderr"
fi
if ! grep -q 'dd ro when=before sysfs=1 getro=1 force_ro=1 knob=ro' "$PF_REPORT"; then
    fail "report missing ro sample before release"
fi
if ! grep -q 'dd ro when=after sysfs=0 getro=0 force_ro=0 knob=rw' "$PF_REPORT"; then
    fail "report missing ro sample after release"
fi
if grep -q '/home/' "$PF_REPORT"; then
    fail "report contains a home path"
fi

# Boot A accepts a write and leaves the step-3 marker. That process ends,
# so its byte count is gone. Boot B is this process: the marker is already
# there when step 3 begins, and every try this boot accepts 0 bytes.
(
    export PF_INSTALLER_TEST=1
    unset PF_EMMC_COPY_BYTES || true
    unset PF_EMMC_PRIOR_WRITE || true
    rm -f "$T/markers/install.step3.started" "$T/markers/install.step3.done"
    dd if=/dev/zero of="$NODE" bs=512 count=4 status=none
    pf_emmc_step_begin 3 || exit 1
    pf_emmc_dd_user if="$T/payload" bs=1 || exit 1
    [ "${PF_EMMC_COPY_BYTES:-}" = some ] || exit 1
) || fail "boot A did not accept a write"
_mk=$(tr -d ' \n' < "$T/markers/install.step3.started")
if [ "$_mk" != 1 ]; then
    fail "boot A marker is [${_mk}]"
fi
unset PF_EMMC_COPY_BYTES || true
unset PF_EMMC_PRIOR_WRITE || true
unset PF_INSTALLER_TEST || true
pf_emmc_step_begin 3
if pf_emmc_dd_user if="$T/payload" bs=1; then
    fail "boot B copy returned 0"
fi
if [ "${PF_EMMC_COPY_BYTES:-}" != 0 ]; then
    fail "boot B copy bytes [${PF_EMMC_COPY_BYTES:-}] want 0"
fi
rm -f "$T/sentence"
(
    pf_emmc_fail E-21.04 zero
) && fail "cross-boot fail returned 0" || true
if [ "$(cat "$T/sentence")" != "$PF_EMMC_PARTLY" ]; then
    fail "cross-boot sentence [$(cat "$T/sentence" 2>/dev/null || true)]"
fi

# A later failure with bytes=0 does not erase an earlier accepted write.
export PF_INSTALLER_TEST=1
unset PF_FAULT || true
unset PF_EMMC_COPY_BYTES || true
dd if=/dev/zero of="$NODE" bs=512 count=2 status=none
: > "$PF_LOG"
if ! pf_emmc_dd_user if="$T/payload" bs=1; then
    fail "fitting test-mode copy failed"
fi
if [ "${PF_EMMC_COPY_BYTES:-}" != some ]; then
    fail "successful copy bytes [${PF_EMMC_COPY_BYTES:-}]"
fi
: > "$NODE"
if pf_emmc_dd_user if=/dev/zero bs=512 count=1; then
    fail "empty node accepted a 512-byte write"
fi
if [ "${PF_EMMC_COPY_BYTES:-}" != some ]; then
    fail "later zero-byte try cleared an accepted write"
fi
rm -f "$T/sentence"
(
    pf_emmc_fail E-21.04 zero
) && fail "partly fail returned 0" || true
if [ "$(cat "$T/sentence")" != "$PF_EMMC_PARTLY" ]; then
    fail "accepted-write sentence [$(cat "$T/sentence" 2>/dev/null || true)]"
fi

# No bytes= line at all (the fault injection path) stays partly-changed.
unset PF_EMMC_COPY_BYTES || true
export PF_FAULT=emmc:ioerr
: > "$PF_LOG"
if pf_emmc_dd_user if="$T/payload" bs=1; then
    fail "fault injection returned 0"
fi
if [ "${PF_EMMC_COPY_BYTES:-unset}" = 0 ]; then
    fail "fault injection looked like zero bytes"
fi
if grep -q 'dd rc=' "$PF_LOG"; then
    fail "fault injection ran the writer"
fi
rm -f "$T/sentence"
(
    pf_emmc_fail E-21.04 zero
) && fail "fault fail returned 0" || true
if [ "$(cat "$T/sentence")" != "$PF_EMMC_PARTLY" ]; then
    fail "fault sentence [$(cat "$T/sentence" 2>/dev/null || true)]"
fi
unset PF_FAULT || true

: > "$T/ui.log"
pf_emmc_progress 1 preflight
pf_emmc_progress 2 stage
pf_emmc_progress 3 zero
_ui=$(cat "$T/ui.log")
_want='--progress install:1:preflight
--progress install:2:stage
--progress install:3:zero'
if [ "$_ui" != "$_want" ]; then
    printf '%s\n' "$_ui" >&2
    fail "install progress tokens"
fi

printf '%s\n' "test_emmc_dd_fail ok"
