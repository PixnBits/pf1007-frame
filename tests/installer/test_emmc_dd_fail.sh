#!/bin/sh
# A user-area copy that fails before write() must record the writer result.
# The class is any pf-ofd-dd failure: stage, errno, bytes accepted, and the
# block ro samples taken on either side of the release. The unchanged
# sentence is only for a try that cannot have called write(), or for
# stage=write with errno 1, 13, or 30 and bytes exactly 0, and only when
# every observed try qualifies and no earlier boot left a user-area marker.
# The log keeps stage=, reason=, errno=, bytes=, and on a type refusal
# kind=, rdev=, parent=, and leaf=. It does not keep the raw writer line.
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

# New cases collect every mismatch so a bytes=0-only library still runs
# the rest of the script. Setup failures still exit immediately.
misses=0
miss() {
    printf '%s\n' "test_emmc_dd_fail: $*" >&2
    misses=$((misses + 1))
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

_rc=$(probe 'stage=path reason=fstatat errno=2 bytes=0' \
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
# Loose check: e0c4cd0 logs the raw writer line, the fix logs tokens only.
# The strict line is a miss so this script still reaches the later cases.
if ! grep -q 'stage=rdev errno=0 bytes=0' "$PF_LOG"; then
    fail "log missing dd rc and stderr"
fi
if grep -q 'pf-ofd-dd:' "$PF_LOG"; then
    miss "log kept raw writer text"
fi
if ! grep -q 'dd rc=1 stderr=stage=rdev errno=0 bytes=0' "$PF_LOG"; then
    miss "log stderr is not tokens only"
fi
if ! grep -q 'dd ro when=before sysfs=1 getro=1 force_ro=1 knob=ro' "$PF_LOG"; then
    fail "log missing ro sample before release"
fi
if ! grep -q 'dd ro when=after sysfs=0 getro=0 force_ro=0 knob=rw' "$PF_LOG"; then
    fail "log missing ro sample after release"
fi
if ! grep -q '^node meta dashb=0 dashL=0 modehex=[0-9a-fA-F][0-9a-fA-F]* rdev=[0-9a-fA-F][0-9a-fA-F]*:[0-9a-fA-F][0-9a-fA-F]*$' "$PF_LOG"; then
    miss "log missing node meta"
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
if ! grep -q 'stage=rdev errno=0 bytes=0' "$PF_REPORT"; then
    fail "report missing dd rc and stderr"
fi
if grep -q 'pf-ofd-dd:' "$PF_REPORT"; then
    miss "report kept raw writer text"
fi
if ! grep -q 'dd rc=1 stderr=stage=rdev errno=0 bytes=0' "$PF_REPORT"; then
    miss "report stderr is not tokens only"
fi
if ! grep -q 'dd ro when=before sysfs=1 getro=1 force_ro=1 knob=ro' "$PF_REPORT"; then
    fail "report missing ro sample before release"
fi
if ! grep -q 'dd ro when=after sysfs=0 getro=0 force_ro=0 knob=rw' "$PF_REPORT"; then
    fail "report missing ro sample after release"
fi
if ! grep -q '^node meta dashb=0 dashL=0 modehex=[0-9a-fA-F][0-9a-fA-F]* rdev=[0-9a-fA-F][0-9a-fA-F]*:[0-9a-fA-F][0-9a-fA-F]*$' "$PF_REPORT"; then
    miss "report missing node meta"
fi
if grep -q '/home/' "$PF_REPORT"; then
    fail "report contains a home path"
fi

# Boot A accepts a write and leaves the step-3 marker. That process ends,
# so its byte count is gone. Boot B is this process: the marker is already
# there when step 3 begins, and every try this boot accepts 0 bytes.
# The assignment stays inside the function. A subshell export of
# PF_INSTALLER_TEST is what shellcheck SC2030/SC2031 flagged.
boot_a_accepts_write() {
    PF_INSTALLER_TEST=1
    unset PF_EMMC_COPY_BYTES || true
    unset PF_EMMC_COPY_SAFE || true
    unset PF_EMMC_PRIOR_WRITE || true
    unset PF_FAULT || true
    rm -f "$T/markers/install.step3.started" "$T/markers/install.step3.done"
    dd if=/dev/zero of="$NODE" bs=512 count=4 status=none
    pf_emmc_step_begin 3 || return 1
    pf_emmc_dd_user if="$T/payload" bs=1 || return 1
    [ "${PF_EMMC_COPY_BYTES:-}" = some ]
}
(
    boot_a_accepts_write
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

# Stubbed writer lines. bytes=0 alone is the old rule. The line below has
# bytes=0 and no stage= or errno=, so that rule still says unchanged.
cat > "$T/stub-dd" << EOF
#!/bin/sh
cat "$T/stub.err" >&2
exit 1
EOF
chmod 0755 "$T/stub-dd"
export PF_OFD_DD=$T/stub-dd

stub_sentence() {
    _ss_err=$1
    _ss_want=$2
    _ss_name=$3
    printf '%s\n' "$_ss_err" > "$T/stub.err"
    rm -f "$T/markers/install.step3.done"
    printf '1\n' > "$T/markers/install.step3.started"
    : > "$PF_LOG"
    rm -f "$T/sentence"
    (
        unset PF_EMMC_COPY_BYTES || true
        unset PF_EMMC_COPY_SAFE || true
        unset PF_EMMC_PRIOR_WRITE || true
        unset PF_INSTALLER_TEST || true
        unset PF_FAULT || true
        pf_emmc_dd_user if=/dev/zero bs=512 count=1 || true
        pf_emmc_fail E-21.04 zero
    ) && miss "$_ss_name fail returned 0" || true
    _ss_got=$(cat "$T/sentence" 2>/dev/null || true)
    if [ "$_ss_got" != "$_ss_want" ]; then
        miss "$_ss_name sentence"
        printf '%s\n' "  want the $(if [ "$_ss_want" = "$PF_EMMC_UNCHANGED" ]; then printf unchanged; else printf partly; fi) sentence" >&2
    fi
}

stub_sentence 'pf-ofd-dd: write failed stage=write errno=30 bytes=0' \
    "$PF_EMMC_UNCHANGED" 'write EROFS'
stub_sentence 'pf-ofd-dd: write failed stage=write errno=1 bytes=0' \
    "$PF_EMMC_UNCHANGED" 'write EPERM'
stub_sentence 'pf-ofd-dd: write failed stage=write errno=13 bytes=0' \
    "$PF_EMMC_UNCHANGED" 'write EACCES'
stub_sentence 'pf-ofd-dd: write failed stage=write errno=5 bytes=0' \
    "$PF_EMMC_PARTLY" 'write EIO'
stub_sentence 'pf-ofd-dd: write failed stage=fsync errno=5 bytes=0' \
    "$PF_EMMC_PARTLY" 'fsync EIO'
stub_sentence 'pf-ofd-dd: write failed stage=fsync errno=30 bytes=0' \
    "$PF_EMMC_PARTLY" 'fsync EROFS'
stub_sentence 'pf-ofd-dd: write failed stage=close errno=5 bytes=0' \
    "$PF_EMMC_PARTLY" 'close EIO'
stub_sentence 'pf-ofd-dd: write failed stage=read errno=5 bytes=0' \
    "$PF_EMMC_PARTLY" 'read EIO'
stub_sentence 'pf-ofd-dd: write failed stage=unknown errno=0 bytes=0' \
    "$PF_EMMC_PARTLY" 'unknown stage'
stub_sentence 'pf-ofd-dd: write failed stage=devino errno=0 bytes=0' \
    "$PF_EMMC_UNCHANGED" 'devino'
stub_sentence 'pf-ofd-dd: write failed stage=path reason=ident errno=18 bytes=0' \
    "$PF_EMMC_UNCHANGED" 'path ident'
if ! grep -q 'dd rc=1 stderr=stage=path reason=ident errno=18 bytes=0' "$PF_LOG"; then
    miss "log dropped reason="
fi
stub_sentence 'pf-ofd-dd: write failed stage=path reason=type errno=22 bytes=0 kind=dir rdev=179:2 parent=/dev leaf=mmcblk2' \
    "$PF_EMMC_UNCHANGED" 'path type'
if ! grep -q 'dd rc=1 stderr=stage=path reason=type errno=22 bytes=0 kind=dir rdev=179:2 parent=/dev leaf=mmcblk2' "$PF_LOG"; then
    miss "log dropped type diagnostics"
fi
stub_sentence 'pf-ofd-dd: write failed stage=write errno=EROFS bytes=0' \
    "$PF_EMMC_PARTLY" 'errno name'
stub_sentence 'pf-ofd-dd: write failed stage=write errno=01 bytes=0' \
    "$PF_EMMC_PARTLY" 'errno leading zero'
stub_sentence 'writer said bytes=0 and then stopped' \
    "$PF_EMMC_PARTLY" 'unparseable stderr'

# First try is pre-write. Second try is write+EIO. Both accept 0 bytes.
# Unchanged only when every try qualifies.
cat > "$T/stub-two" << EOF
#!/bin/sh
n=0
if [ -f "$T/stub.n" ]; then
    n=\$(tr -d ' \n' < "$T/stub.n")
fi
n=\$((n + 1))
printf '%s\n' "\$n" > "$T/stub.n"
if [ "\$n" -eq 1 ]; then
    printf '%s\n' 'pf-ofd-dd: write failed stage=rdev errno=0 bytes=0' >&2
else
    printf '%s\n' 'pf-ofd-dd: write failed stage=write errno=5 bytes=0' >&2
fi
exit 1
EOF
chmod 0755 "$T/stub-two"
export PF_OFD_DD=$T/stub-two
rm -f "$T/stub.n"
stub_sentence 'unused' "$PF_EMMC_PARTLY" 'mixed rdev then write EIO'

# Hostile stderr. The tokens are past a long line, controls, and shell
# metacharacters. The report line is only those tokens.
{
    dd if=/dev/zero bs=10000 count=1 status=none | tr '\0' 'A'
    printf '\n'
    printf '%s\n' '$(rm -rf /)'
    printf '%s\n' '`reboot`'
    printf '%s\n' ';|&<>$(){}'
    printf '\001\032\177\n'
    printf '%s\n' 'stage=write errno=1 bytes=0'
} > "$T/stub.err"
export PF_OFD_DD=$T/stub-dd
rm -f "$T/markers/install.step3.done"
printf '1\n' > "$T/markers/install.step3.started"
: > "$PF_LOG"
rm -f "$T/sentence"
(
    unset PF_EMMC_COPY_BYTES || true
    unset PF_EMMC_COPY_SAFE || true
    unset PF_EMMC_PRIOR_WRITE || true
    unset PF_INSTALLER_TEST || true
    unset PF_FAULT || true
    pf_emmc_dd_user if=/dev/zero bs=512 count=1 || true
    pf_emmc_fail E-21.04 zero
) && miss "hostile fail returned 0" || true
_ss_got=$(cat "$T/sentence" 2>/dev/null || true)
if [ "$_ss_got" != "$PF_EMMC_UNCHANGED" ]; then
    miss "hostile sentence"
fi
_n=$(grep -c '^dd rc=1 stderr=stage=write errno=1 bytes=0$' "$PF_LOG" || true)
_all=$(grep -c '^dd rc=' "$PF_LOG" || true)
if [ "$_n" != 2 ] || [ "$_all" != 2 ]; then
    miss "hostile log lines n=$_n all=$_all"
fi
if grep -F 'AAAAAAAAAA' "$PF_LOG" >/dev/null 2>&1; then
    miss "hostile log kept raw padding"
fi
if grep -F '$(rm' "$PF_LOG" >/dev/null 2>&1; then
    miss "hostile log kept a command substitution"
fi
if grep -F '`' "$PF_LOG" >/dev/null 2>&1; then
    miss "hostile log kept a backtick"
fi
if grep -F 'pf-ofd-dd:' "$PF_LOG" >/dev/null 2>&1; then
    miss "hostile log kept a writer prefix"
fi
if tr -d '\n' < "$PF_LOG" | grep -q '[[:cntrl:]]'; then
    miss "hostile log kept a control character"
fi
PF_ERR_WHY=zero
export PF_ERR_WHY
pf_report_write E-21.04 || miss "hostile report write"
_n=$(grep -c '^dd rc=1 stderr=stage=write errno=1 bytes=0$' "$PF_REPORT" || true)
if [ "$_n" != 2 ]; then
    miss "hostile report lines n=$_n"
fi
if grep -F 'AAAAAAAAAA' "$PF_REPORT" >/dev/null 2>&1; then
    miss "hostile report kept raw padding"
fi
if grep -F '$(rm' "$PF_REPORT" >/dev/null 2>&1; then
    miss "hostile report kept a command substitution"
fi
if grep -F '`' "$PF_REPORT" >/dev/null 2>&1; then
    miss "hostile report kept a backtick"
fi
if grep -F 'pf-ofd-dd:' "$PF_REPORT" >/dev/null 2>&1; then
    miss "hostile report kept a writer prefix"
fi

# Type tokens survive. Extra kind/rdev/parent/leaf values and shell
# metacharacters do not. The first well-formed token of each kind wins.
{
    printf '%s\n' 'kind=nope rdev=1:2:3 parent=../etc leaf=a/b'
    printf '%s\n' '$(rm -rf /)'
    printf '%s\n' '`reboot`'
    printf '%s\n' 'stage=path reason=type errno=22 bytes=0 kind=dir rdev=179:2 parent=/dev leaf=mmcblk2'
    printf '%s\n' 'kind=blk rdev=9:9 parent=/tmp/../etc leaf=other'
} > "$T/stub.err"
export PF_OFD_DD=$T/stub-dd
rm -f "$T/markers/install.step3.done"
printf '1\n' > "$T/markers/install.step3.started"
: > "$PF_LOG"
rm -f "$T/sentence"
(
    unset PF_EMMC_COPY_BYTES || true
    unset PF_EMMC_COPY_SAFE || true
    unset PF_EMMC_PRIOR_WRITE || true
    unset PF_INSTALLER_TEST || true
    unset PF_FAULT || true
    pf_emmc_dd_user if=/dev/zero bs=512 count=1 || true
    pf_emmc_fail E-21.04 zero
) && miss "hostile type fail returned 0" || true
if ! grep -q '^dd rc=1 stderr=stage=path reason=type errno=22 bytes=0 kind=dir rdev=179:2 parent=/dev leaf=mmcblk2$' "$PF_LOG"; then
    miss "hostile type log line"
fi
if grep -F '$(rm' "$PF_LOG" >/dev/null 2>&1; then
    miss "hostile type log kept a command substitution"
fi
if grep -F '`' "$PF_LOG" >/dev/null 2>&1; then
    miss "hostile type log kept a backtick"
fi
if grep -F 'kind=blk' "$PF_LOG" >/dev/null 2>&1; then
    miss "hostile type log kept a later kind"
fi
if grep -F 'parent=/tmp' "$PF_LOG" >/dev/null 2>&1; then
    miss "hostile type log kept a dotdot parent"
fi
if grep -F 'leaf=a/b' "$PF_LOG" >/dev/null 2>&1; then
    miss "hostile type log kept a slash leaf"
fi
if grep -F 'leaf=other' "$PF_LOG" >/dev/null 2>&1; then
    miss "hostile type log kept a later leaf"
fi
PF_ERR_WHY=zero
export PF_ERR_WHY
pf_report_write E-21.04 || miss "hostile type report write"
if ! grep -q '^dd rc=1 stderr=stage=path reason=type errno=22 bytes=0 kind=dir rdev=179:2 parent=/dev leaf=mmcblk2$' "$PF_REPORT"; then
    miss "hostile type report line"
fi
if grep -F '`' "$PF_REPORT" >/dev/null 2>&1; then
    miss "hostile type report kept a backtick"
fi

# A fifo passes the test gate's block seam and fails the writer type check.
# The real writer line, not a stub, must reach the log.
# parent= is kept only at 40 characters or fewer. make test nests TMPDIR,
# so this fixture is a short directory directly under /tmp.
_tf_dir=
for _i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
    _c=$(mktemp -d /tmp/edf-fifo.XXXXXX)
    case "${_c##*/edf-fifo.}" in
        *-t*|*-T*) rm -rf "$_c" ;;
        *) _tf_dir=$_c; break ;;
    esac
done
[ -n "$_tf_dir" ] || fail "short fifo directory"
pf_tmp_register "$_tf_dir" || fail "register fifo directory"
[ "${#_tf_dir}" -le 40 ] || fail "fifo parent exceeds the report cap"
mkfifo "$_tf_dir/type-fifo"
_tf_dev=$(stat -c %d "$_tf_dir/type-fifo")
_tf_ino=$(stat -c %i "$_tf_dir/type-fifo")
_tf_parent=$(dirname "$_tf_dir/type-fifo")
export PF_OFD_DD=$T/pf-ofd-dd
unset PF_EMMC_BIND_RDEV || true
: > "$PF_LOG"
if pf_emmc_dd_once "$_tf_dir/type-fifo" "$_tf_dev" "$_tf_ino" if="$T/payload" bs=1; then
    miss "fifo of= returned 0"
fi
if ! grep -q "kind=fifo" "$PF_LOG"; then
    miss "fifo of= log missing kind=fifo"
fi
if ! grep -q "rdev=0:0" "$PF_LOG"; then
    miss "fifo of= log missing rdev"
fi
if ! grep -q "parent=$_tf_parent" "$PF_LOG"; then
    miss "fifo of= log missing parent"
fi
if ! grep -q 'leaf=type-fifo' "$PF_LOG"; then
    miss "fifo of= log missing leaf"
fi
if ! grep -q '^node meta dashb=0 dashL=0 ' "$PF_LOG"; then
    miss "fifo of= log missing node meta"
fi
if [ ! -p "$_tf_dir/type-fifo" ]; then
    miss "fifo of= removed the fifo"
fi

# A later apply must not keep copy flags from an earlier call. The writer
# fails at rdev, before write(), and this boot's step 3 marker is new.
export PF_OFD_DD=$T/pf-ofd-dd
PF_EMMC_COPY_BYTES=some
PF_EMMC_PRIOR_WRITE=1
PF_EMMC_COPY_SAFE=0
export PF_EMMC_COPY_BYTES PF_EMMC_PRIOR_WRITE PF_EMMC_COPY_SAFE
unset PF_INSTALLER_TEST || true
unset PF_FAULT || true
unset PF_EMMC_LIVE_OK || true
rm -f "$T/markers"/install.step*.started "$T/markers"/install.step*.done
: > "$PF_LOG"
rm -f "$T/sentence"
(
    pf_emmc_preflight_write() { return 0; }
    pf_emmc_step_stage() { return 0; }
    pf_disk_bytes() { printf '%s\n' 16777216; }
    pf_emmc_install_apply
) && miss "stale apply returned 0" || true
_ss_got=$(cat "$T/sentence" 2>/dev/null || true)
if [ "$_ss_got" != "$PF_EMMC_UNCHANGED" ]; then
    miss "stale apply sentence"
fi
if ! grep -q 'stage=rdev errno=0 bytes=0' "$PF_LOG"; then
    miss "stale apply did not reach the writer"
fi

if [ "$misses" -ne 0 ]; then
    fail "$misses new case(s) mismatched"
fi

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
