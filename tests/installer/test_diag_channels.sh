#!/bin/sh
# Bounded driver allowlist plus redaction on every diagnostic channel.
# Mocks only: no /dev open. tools/check_installer_mutations.sh replaces
# pf_dmesg_select/pf_dmesg_emit with an unbounded cat, and replaces the
# byte normalizer or the quote masker alone. Those must fail here.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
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
pf_tmp_register "$work"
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
} > "$work/dmesg.txt"

# Synthetic bytes and quote forms. No shell read of this file: Python writes
# the bytes so NUL is not discarded before the test starts.
python3 - "$work/dmesg.txt" << 'PY'
import pathlib, sys
path = pathlib.Path(sys.argv[1])

def ol2(cp):
    return bytes([0xC0 + (cp >> 6), 0x80 + (cp & 0x3F)])

def ol3(cp):
    return bytes([0xE0 | ((cp >> 12) & 0x0F), 0x80 | ((cp >> 6) & 0x3F), 0x80 | (cp & 0x3F)])

def ol4(cp):
    return bytes([0xF0 | ((cp >> 18) & 0x07), 0x80 | ((cp >> 12) & 0x3F),
                  0x80 | ((cp >> 6) & 0x3F), 0x80 | (cp & 0x3F)])

def stamp(body):
    return b"[    4.000000] " + body + b"\n"

c, k, w = ord("c"), ord("k"), ord("w")
parts = []
parts.append(stamp(b"mmc0:\terror tab-kept"))
parts.append(b"[    4.000000] mmc0: error crlf-kept\r\n")
parts.append(b"[    4.000000] mmc0: error cr-kept\rPFSEC_CR\n")
parts.extend([stamp(b'mmc0: note="ok\rmmc0: PFSEC_CRQUOTE'), stamp(b'mmc0: note="ok' + ol2(10) + b'mmc0: PFSEC_OLQUOTE')])
parts.append(stamp(b"mm" + ol2(c) + b"0: error over-" + ol2(k) + b"ept"))
parts.append(stamp(b"mm" + ol3(c) + b"0: error over3-" + ol3(k) + b"ept"))
parts.append(stamp(b"mm" + ol4(c) + b"0: error over4-" + ol4(k) + b"ept"))
parts.append(stamp(b"mmc0: pass" + ol2(w) + b"ord=PFSEC_OVERW"))
parts.append(stamp(b"mmc0:" + ol2(9) + b"error tabover-kept"))
parts.append(stamp(b'mmc0: error quote-ok note="PFSEC_QCOMP"'))
parts.extend([stamp(b'mmc0: error quote-glued note="ok"PFSEC_GLUED'), stamp(b'mmc0: error quote-slash note="ok"\\"PFSEC_QSLASH')])
parts.append(stamp(b'mmc0: error quote-esc note="ab\\"PFSEC_QESC"'))
parts.append(stamp(b'mmc0: error quote-unterm note="PFSEC_UNTERM'))
parts.append(stamp(b"mmc0: error quote-mix note=\"PFSEC_MIX1'"))
parts.append(stamp(b"mmc0: error quote-mix2 note='PFSEC_MIX2\""))
parts.append(stamp(b'mmc0: error quote-etail note="a\\" PFSEC_ETAIL'))
parts.append(stamp(b"mmc0: error quote-sq note='ab\\'PFSEC_SQ'"))
head = b"[    4.000000] mmc0: error "
bound = head + (ol2(ord("B")) * 150) + b"".join(ol2(ord(ch)) for ch in "BOUNDEND") + b"\n"
decoded_len = len(head) + 150 + len(b"BOUNDEND")
if decoded_len > 240 or len(bound) <= 240 or b"BOUNDEND" in bound:
    raise SystemExit("bound fixture is not a normalized-text case")
parts.append(bound)
long_prefix = b"[    4.000000] mmc0: error long-prefix "
long_tail = b" PFSEC_LONGT"
long_fill = b"C" * (240 - len(long_prefix) + 8)
long_line = long_prefix + long_fill + long_tail + b"\n"
if len(long_line.rstrip(b"\n")) <= 240 or b"PFSEC_LONGT" in long_line[:240]:
    raise SystemExit("long fixture does not put the sentinel past 240")
if b"long-prefix" not in long_line[:240]:
    raise SystemExit("long fixture dropped its kept prefix")
parts.append(long_line)
parts.append(stamp(b"mmc0: error nul-prefix\x00PFSEC_NUL"))
parts.append(stamp(b"mmc0: pass\x1bword=PFSEC_ESC"))
parts.append(stamp(b"mmc0: pass\x7fword=PFSEC_DEL"))
parts.append(stamp(b"mmc0: pass\x08word=PFSEC_CTL"))
parts.append(stamp(b"mmc0: caf\xc3\xa9 PFSEC_UTF"))
parts.append(stamp(b"mmc0: error\x80PFSEC_INV"))
parts.append(stamp(b"mmc0: error\xffPFSEC_HI"))
parts.append(stamp(b"mmc0: error" + bytes([0xC0, 0x80]) + b"PFSEC_OLNUL"))
parts.append(stamp(b"mmc0: error " + bytes([0xF8, 0x80, 0x80, 0x80, 0x81]) + b"PFSEC_OVER5"))
parts.append(b"\xff\n" * 161)
parts.append(stamp(b"mmc0: error scan-kept"))
path.write_bytes(path.read_bytes() + b"".join(parts))
PY

{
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
} >> "$work/dmesg.txt"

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

# Normalized text still anchors, and the normalized line bound still applies.
# Rejected bytes must not consume the scan cap (scan-kept follows 161 bad lines).
diag_files="$work/spool.log $work/stderr $PF_LOG $PF_P4/pf-boot.log \
    $work/kmsg $work/ttyGS0 $PF_REPORT $PF_WORK/report.raw $work/early.txt"
for _mark in tab-kept over-kept over3-kept over4-kept \
    tabover-kept quote-ok quote-esc quote-unterm 'quote-mix note' \
    'quote-mix2 note' quote-etail quote-sq BOUNDEND long-prefix scan-kept \
    '[quoted]'; do
    for _f in $diag_files; do
        if ! grep -q -F "$_mark" "$_f"; then
            fail "normalized marker $_mark missing in $_f"
        fi
    done
done
python3 - "$work/early.txt" << 'PY'
import pathlib, sys
raw = pathlib.Path(sys.argv[1]).read_bytes().split(b"\n")
for line in raw:
    if len(line) > 240:
        raise SystemExit("normalized line exceeded 240 bytes")
if not any(b"long-prefix" in line and b"PFSEC_LONGT" not in line for line in raw):
    raise SystemExit("long-prefix was not kept inside the normalized bound")
if not any(b"BOUNDEND" in line for line in raw):
    raise SystemExit("BOUNDEND missing from early dump")
PY
python3 - $diag_files "$work/byte.out" << 'PY'
import pathlib, sys
for name in sys.argv[1:]:
    data = pathlib.Path(name).read_bytes()
    for index, byte in enumerate(data):
        if byte == 10 or 32 <= byte <= 126:
            continue
        raise SystemExit("unsafe byte %#x in %s at %d" % (byte, name, index))
PY

# The file sanitizer is the non-dmesg path. It must normalize before read.
python3 - "$work/direct-in.bin" << 'PY'
import pathlib, sys
path = pathlib.Path(sys.argv[1])
path.write_bytes(
    b"file-kept plain\n"
    b"note=\"ab\\\"PFSEC_FILEQ\"\n"
    b"glue\x00PFSEC_FILENUL\n"
    b"after-file\n"
)
PY
pf_sanitize_file "$work/direct-in.bin" "$work/direct-out.txt"
if grep -E 'PFSEC_FILEQ|PFSEC_FILENUL' "$work/direct-out.txt"; then
    fail "sanitizer file path leaked a sentinel"
fi
grep -q 'file-kept' "$work/direct-out.txt" || fail "sanitizer file path dropped the kept line"
grep -q 'after-file' "$work/direct-out.txt" || fail "sanitizer file path stopped at NUL"
grep -q '\[quoted\]' "$work/direct-out.txt" || fail "sanitizer file path left a quoted value"
python3 - "$work/direct-out.txt" << 'PY'
import pathlib, sys
data = pathlib.Path(sys.argv[1]).read_bytes()
for index, byte in enumerate(data):
    if byte == 10 or 32 <= byte <= 126:
        continue
    raise SystemExit("unsafe byte in sanitizer file output")
PY

if [ -f "$ROOT/image/initramfs/gen.sh" ] && [ -f "$ROOT/image/common.sh" ]; then
    _gdir=$(mktemp -d)
    pf_tmp_register "$_gdir"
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
