#!/bin/sh
# Bounded driver allowlist plus redaction on every diagnostic channel.
# Mocks only: no /dev open. tools/check_installer_mutations.sh replaces
# pf_dmesg_select/pf_dmesg_emit with an unbounded cat. That must fail here.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"
installer_build

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

if grep -q 'tail -60' "$ROOT/image/initramfs/gen.sh"; then
    fail "early console still tails unbounded dmesg"
fi
if ! grep -q 'pf_dmesg_emit' "$ROOT/image/initramfs/gen.sh" \
    "$ROOT/image/installer/lib/report.sh" \
    "$ROOT/image/installer/lib/trace.sh"; then
    fail "a diagnostic path does not call pf_dmesg_emit"
fi
if grep -q 'grep -i mmc' "$ROOT/image/installer/lib/trace.sh" \
    || grep -q 'grep -iE' "$ROOT/image/installer/lib/report.sh"; then
    fail "substring dmesg selection is still present"
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
hex=ab12cd34ab12cd34ab12cd34ab12cd34
{
    printf '%s\n' \
        "[    0.000000] Kernel command line: root=/dev/mmcblk0 PFSEC_CMDLINE console=ttyS0" \
        "userspace calendar mmc reminder PFSEC_UNRELATED" \
        "[    1.234567] mmc0: error -110 whilst initialising SD card" \
        "[    1.300000] silead_ts 0-0040: probe timeout" \
        "[    1.400000] sunxi-mmc 1c0f000.mmc: data error" \
        "[    1.500000] pf1007-mmc-ro: blocked write" \
        "[    1.600000] mmc0: error code ${hex}" \
        "[    1.700000] mmc0: link ready 02:10:30:40:50:60 PFSEC_MAC" \
        "[    1.800000] mmc0: error at 10.9.8.7 PFSEC_IP" \
        "[    1.900000] mmc0: error src fe80::abcd PFSEC_IP6" \
        "[    2.000000] mmc0: Password=\"PFSEC_MIX\"" \
        "[    2.100000] mmc0: psk=PFSEC_PSK" \
        "[    2.200000] mmc0: ssid=PFSEC_SSID" \
        "[    2.300000] mmc0: token: PFSEC_TOKEN" \
        "[    2.400000] mmc0: serial: PFSEC_SERIAL" \
        "[    2.500000] mmc0: cid=PFSEC_CID"
    printf '[    2.600000] mmc0: timeout '
    _i=0
    while [ "$_i" -lt 400 ]; do
        printf 'X'
        _i=$((_i + 1))
    done
    printf ' PFSEC_OVERSIZE\n'
    _i=0
    while [ "$_i" -lt 26 ]; do
        printf '[    3.%s] mmc0: error filler %s\n' "$_i" "$_i"
        _i=$((_i + 1))
    done
    printf '%s\n' '[    9.000000] mmc0: error PFSEC_LATE'
} > "$work/dmesg.txt"

{
    printf '%s\n' '[    1.0] mmc0: error PFSEC_NEAR'
    python3 -c 'print("Q"*20000, end="")'
    printf '\n%s\n' '[    1.1] mmc0: error PFSEC_FAR'
} > "$work/byte.txt"

mkdir -p "$work/bin" "$work/p1/firstboot" "$work/p2/log" "$work/p4" "$work/w" \
    "$work/proc/device-tree" "$work/sys/block"
printf 'pixnbits,pf1007\0' > "$work/proc/device-tree/compatible"
cat > "$work/bin/dmesg" << EOF
#!/bin/sh
echo called >> "$work/dmesg.stamp"
cat "$work/dmesg.txt"
EOF
chmod +x "$work/bin/dmesg"
: > "$work/kmsg"
: > "$work/ttyGS0"

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/trace.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/report.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"

export PF_INSTALLER_TEST=1
export PF_TRACE_SPOOL=$work/spool.log
export PF_P1=$work/p1
export PF_P2=$work/p2
export PF_P4=$work/p4
export PF_LOG=$work/p2/log/firstboot.log
export PF_REPORT=$work/p4/pf1007-report.txt
export PF_WORK=$work/w
export PF_SCREEN=$work/screen.txt
export PF_PROC=$work/proc
export PF_SYSFS=$work/sys
export PF_DMESG=$work/dmesg.txt
export PF_UI=$ROOT/out/bin/pf1007-installer
export PF_NBWRITE_ANY=1
export PF_MIRROR_KMSG=$work/kmsg
export PF_MIRROR_TTY=$work/ttyGS0
unset PF_MIRROR PF_FAIL_CONTEXT
export PATH="$work/bin:$PATH"

pf_fail_context >"$work/stdout" 2>"$work/stderr"
if [ -e "$work/dmesg.stamp" ]; then
    fail "failure context called dmesg while PF_DMESG was set"
fi
pf_report_write E-07

secret_re='PFSEC_|02:10:30:40:50:60|10\.9\.8\.7|fe80::abcd|ab12cd34ab12cd34ab12cd34ab12cd34'
channels="$work/spool.log $work/stderr $work/stdout $PF_LOG $PF_P4/pf-boot.log $work/kmsg $work/ttyGS0 $PF_REPORT $PF_WORK/report.raw"
for _f in $channels; do
    if [ ! -f "$_f" ]; then
        fail "missing channel $_f"
    fi
    if grep -E "$secret_re" "$_f"; then
        fail "sentinel leaked in $_f"
    fi
done

for _f in $work/spool.log "$PF_LOG" "$PF_P4/pf-boot.log" "$work/kmsg" \
    "$work/ttyGS0" "$PF_REPORT"; do
    grep -q 'whilst initialising' "$_f" || fail "driver error missing in $_f"
    grep -q 'probe timeout' "$_f" || fail "silead probe missing in $_f"
    grep -q 'blocked write' "$_f" || fail "pf1007 line missing in $_f"
    grep -q 'data error' "$_f" || fail "sunxi-mmc line missing in $_f"
    grep -q '\[id\]' "$_f" || fail "kept line was not masked in $_f"
done

export PF_INSTALLER_TEST=0
unset PF_DMESG
: > "$work/early.txt"
PATH="$work/bin:$PATH" pf_dmesg_emit > "$work/early.txt"
if [ ! -s "$work/dmesg.stamp" ]; then
    fail "early dump did not call dmesg"
fi
if grep -E "$secret_re" "$work/early.txt"; then
    fail "sentinel leaked in the early console dump"
fi
grep -q 'whilst initialising' "$work/early.txt" || fail "early dump dropped the mmc error"
grep -q 'probe timeout' "$work/early.txt" || fail "early dump dropped the silead line"

export PF_INSTALLER_TEST=1
pf_dmesg_select < "$work/byte.txt" > "$work/byte.out"
grep -q 'PFSEC_NEAR' "$work/byte.out" || fail "byte budget dropped the first line"
if grep -q 'PFSEC_FAR' "$work/byte.out"; then
    fail "input budget did not stop the read"
fi

if [ -f "$ROOT/image/initramfs/gen.sh" ] && [ -f "$ROOT/image/common.sh" ]; then
    _gdir=$(mktemp -d)
    stub_list_sources "$ROOT" "$_gdir/out/image"
    env PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 PF_NO_FIRMWARE=1 \
        PF_GEN_OUT="$_gdir/out/image" \
        "$ROOT/image/initramfs/gen.sh" >"$_gdir/gen.log"
    if grep -q 'tail -60' "$_gdir/out/image/initramfs/init"; then
        fail "generated init still tails dmesg"
    fi
    grep -q 'pf_dmesg_emit' "$_gdir/out/image/initramfs/init" \
        || fail "generated init does not call pf_dmesg_emit"
    rm -rf "$_gdir"
fi

echo "test_diag_channels ok"
