#!/bin/sh
# pf-boot.log keeps earlier boots, one separator per boot, and one old copy.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/trace.sh"

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
export PF_INSTALLER_TEST=1
mkdir -p "$work/p4" "$work/p2/log" "$work/snap"
export PF_P4=$work/p4
export PF_P2=$work/p2
export PF_LOG=$work/p2/log/firstboot.log
export PF_TRACE_SPOOL=$work/spool.log
export PF_TRACE_STATE=$work/state
export PF_BOOT_LOG_CAP=2000000
unset PF_MIRROR PF_UI PF_UI_LOG_PERSIST PF_NBWRITE_ANY
LIVE_P4=$PF_P4/pf-boot.log
LIVE_P2=$PF_LOG

fail() {
    printf '%s\n' "$1" >&2
    if [ -f "$LIVE_P4" ]; then
        printf '%s\n' '--- p4 ---' >&2
        cat "$LIVE_P4" >&2
    fi
    exit 1
}

file_sig() {
    if [ -f "$1" ]; then
        cksum "$1" | awk '{ print $1, $2 }'
    else
        printf 'missing\n'
    fi
}

last_arg() {
    while [ "$#" -gt 1 ]; do
        shift
    done
    printf '%s\n' "$1"
}

# The live log changes only by rename. A copy must not land on it.
cp() {
    if [ "${PF_LOG_GUARD:-}" != 1 ]; then
        command cp "$@"
        return $?
    fi
    _dest=$(last_arg "$@")
    if [ "$_dest" = "$LIVE_P4" ] || [ "$_dest" = "$LIVE_P2" ]; then
        printf 'cp targeted live log %s\n' "$_dest" >&2
        exit 1
    fi
    _before4=$(file_sig "$LIVE_P4")
    _before2=$(file_sig "$LIVE_P2")
    command cp "$@" || return $?
    if [ "$(file_sig "$LIVE_P4")" != "$_before4" ] || [ "$(file_sig "$LIVE_P2")" != "$_before2" ]; then
        printf 'cp changed a live log\n' >&2
        exit 1
    fi
}

mv() {
    if [ "${PF_LOG_GUARD:-}" != 1 ]; then
        command mv "$@"
        return $?
    fi
    _mv_src=
    _mv_dst=
    for _a in "$@"; do
        case $_a in
            -*) ;;
            *)
                if [ -z "$_mv_src" ]; then
                    _mv_src=$_a
                else
                    _mv_dst=$_a
                fi
                ;;
        esac
    done
    if [ "$_mv_dst" = "$LIVE_P4" ] || [ "$_mv_dst" = "$LIVE_P2" ]; then
        case $_mv_src in
            *.tmp) ;;
            *)
                printf 'mv onto live log from %s\n' "$_mv_src" >&2
                exit 1
                ;;
        esac
    fi
    if [ "$_mv_src" = "$LIVE_P4" ] || [ "$_mv_src" = "$LIVE_P2" ]; then
        case $_mv_dst in
            *.1) ;;
            *)
                printf 'mv of live log to %s\n' "$_mv_dst" >&2
                exit 1
                ;;
        esac
        printf '%s\n' "$_mv_src" >> "$work/rot-moves"
    fi
    command mv "$@"
}

export PF_LOG_GUARD=1
: > "$work/rot-moves"

sep_count() {
    if [ ! -f "$1" ]; then
        printf '0\n'
        return 0
    fi
    grep -c '^=== boot ' "$1" 2>/dev/null || true
}

last_sep() {
    grep '^=== boot ' "$1" | tail -n 1
}

new_boot() {
    rm -rf "$PF_TRACE_STATE"
    : > "$PF_TRACE_SPOOL"
}

reset_card() {
    rm -f "$LIVE_P4" "$LIVE_P4.1" "$LIVE_P4.2" "$LIVE_P4.tmp" \
        "$LIVE_P2" "$LIVE_P2.1" "$LIVE_P2.2" "$LIVE_P2.tmp"
    new_boot
    : > "$work/rot-moves"
}

no_extra() {
    _hit=$(find "$work/p4" "$work/p2" -type f \( -name '*.tmp' -o -name '*.2' \) || true)
    if [ -n "$_hit" ]; then
        printf '%s\n' "$_hit" >&2
        fail "unexpected card file"
    fi
}

is_prefix() {
    _old=$1
    _new=$2
    _n=$(wc -c < "$_old" | tr -d ' ')
    head -c "$_n" "$_new" | cmp -s - "$_old"
}

persist() {
    pf_trace_persist || fail "persist failed"
    no_extra
}

# Boot 1, then more lines in the same boot, then a deleted card file rebuilt
# from the RAM snapshot.
reset_card
printf 'boot1-a\nboot1-b\nboot1-c\n' > "$PF_TRACE_SPOOL"
persist
grep -q 'boot1-a' "$LIVE_P4" || fail "boot 1 line missing on p4"
grep -q 'boot1-a' "$LIVE_P2" || fail "boot 1 line missing on p2"
if [ "$(sep_count "$LIVE_P4")" -ne 1 ] || [ "$(sep_count "$LIVE_P2")" -ne 1 ]; then
    fail "boot 1 separator count"
fi
last_sep "$LIVE_P4" | grep -E -q '^=== boot id=[A-Za-z0-9-]+ up=[0-9.]+ n=1 ===$' \
    || fail "boot 1 separator shape"
if [ -e "$LIVE_P4.1" ] || [ -e "$LIVE_P2.1" ]; then
    fail "boot 1 rotated"
fi
command cp "$LIVE_P4" "$work/snap/boot1"
printf 'boot1-d\n' >> "$PF_TRACE_SPOOL"
persist
if [ "$(sep_count "$LIVE_P4")" -ne 1 ]; then
    fail "same boot wrote a second separator"
fi
is_prefix "$work/snap/boot1" "$LIVE_P4" || fail "same boot truncated the log"
grep -q 'boot1-d' "$LIVE_P4" || fail "same boot dropped the new line"
rm -f "$LIVE_P4" "$LIVE_P2"
persist
grep -q 'boot1-a' "$LIVE_P4" || fail "rebuild dropped the snapshotted boot"
grep -q 'boot1-d' "$LIVE_P4" || fail "rebuild dropped the spool"
if [ "$(sep_count "$LIVE_P4")" -ne 1 ]; then
    fail "rebuild repeated the separator"
fi

# Boot 2 and boot 3 keep the earlier lines and advance the counter.
command cp "$LIVE_P4" "$work/snap/after1"
new_boot
printf 'boot2-only\n' > "$PF_TRACE_SPOOL"
persist
grep -q 'boot1-a' "$LIVE_P4" || fail "boot 2 dropped boot 1"
grep -q 'boot2-only' "$LIVE_P4" || fail "boot 2 line missing"
if [ "$(sep_count "$LIVE_P4")" -ne 2 ]; then
    fail "boot 2 separator count $(sep_count "$LIVE_P4")"
fi
last_sep "$LIVE_P4" | grep -q 'n=2 ' || fail "boot 2 counter $(last_sep "$LIVE_P4")"
is_prefix "$work/snap/after1" "$LIVE_P4" || fail "boot 2 did not keep boot 1 as a prefix"
awk '
    /^=== boot / { n++; buf = ""; next }
    { buf = buf $0 "\n" }
    END {
        if (n != 2) exit 1
        if (buf !~ /boot2-only/) exit 1
        if (buf ~ /boot1-a/) exit 1
    }
' "$LIVE_P4" || fail "boot 2 section mixed with boot 1"
new_boot
printf 'boot3-only\n' > "$PF_TRACE_SPOOL"
persist
if [ "$(sep_count "$LIVE_P4")" -ne 3 ]; then
    fail "boot 3 separator count"
fi
last_sep "$LIVE_P4" | grep -q 'n=3 ' || fail "boot 3 counter $(last_sep "$LIVE_P4")"
grep -q 'boot1-a' "$LIVE_P4" || fail "boot 3 dropped boot 1"
grep -q 'boot2-only' "$LIVE_P4" || fail "boot 3 dropped boot 2"

# Counter stops at 9999.
reset_card
awk 'BEGIN { for (i = 0; i < 9999; i++) print "=== boot id=none up=0 n=1 ===" }' \
    > "$LIVE_P4"
printf 'old-body\n' >> "$LIVE_P4"
printf 'cap-line\n' > "$PF_TRACE_SPOOL"
persist
last_sep "$LIVE_P4" | grep -q 'n=9999 ' || fail "counter passed 9999: $(last_sep "$LIVE_P4")"
if [ "$(sep_count "$LIVE_P4")" -ne 10000 ]; then
    fail "9999 base was not kept"
fi

# A previous boot's success line does not satisfy this boot.
reset_card
printf '2001-01-01T00:00:00Z up=1 step=firstboot-complete result=ok\n' > "$PF_TRACE_SPOOL"
persist
new_boot
printf '2001-01-02T00:00:00Z up=2 step=other result=no\n' > "$PF_TRACE_SPOOL"
persist
grep -q 'step=firstboot-complete result=ok' "$LIVE_P4" || fail "fixture lost the old ok line"
(
    pf_trace() { :; }
    if pf_trace_claim_success; then
        exit 1
    fi
    exit 0
) || fail "claim honored an older boot"
pf_trace_claim_success || fail "claim ignored this boot"
awk '
    /^=== boot / { buf = ""; seen = 1; next }
    { buf = buf $0 "\n" }
    END {
        if (!seen) exit 1
        if (index(buf, "step=firstboot-complete result=ok") == 0) exit 1
    }
' "$LIVE_P4" || fail "this boot section has no ok line"

# p4 and p2 keep separate bases.
reset_card
printf 'p4-old\n' > "$LIVE_P4"
printf 'p2-old\n' > "$LIVE_P2"
printf 'shared-new\n' > "$PF_TRACE_SPOOL"
persist
grep -q 'p4-old' "$LIVE_P4" || fail "p4 lost its base"
grep -q 'shared-new' "$LIVE_P4" || fail "p4 missed the new spool"
if grep -q 'p2-old' "$LIVE_P4"; then
    fail "p4 took the p2 base"
fi
grep -q 'p2-old' "$LIVE_P2" || fail "p2 lost its base"
grep -q 'shared-new' "$LIVE_P2" || fail "p2 missed the new spool"
if grep -q 'p4-old' "$LIVE_P2"; then
    fail "p2 took the p4 base"
fi

# Rotation once per boot. The new .1 replaces the previous .1.
export PF_BOOT_LOG_CAP=2000
reset_card
awk 'BEGIN { for (i = 0; i < 20; i++) printf "boot1-line-%s\n", i }' > "$PF_TRACE_SPOOL"
persist
if [ -e "$LIVE_P4.1" ] || [ -e "$LIVE_P2.1" ]; then
    fail "small boot rotated"
fi
_sz=$(wc -c < "$LIVE_P4" | tr -d ' ')
if [ "$_sz" -gt 3024 ]; then
    fail "small boot already over the slack cap ($_sz)"
fi
command cp "$LIVE_P4" "$work/snap/rot-boot1-p4"
command cp "$LIVE_P2" "$work/snap/rot-boot1-p2"
: > "$work/rot-moves"
new_boot
awk 'BEGIN { for (i = 0; i < 80; i++) printf "boot2-line-%s-padding\n", i }' > "$PF_TRACE_SPOOL"
persist
_moves=$(grep -c -F "$LIVE_P4" "$work/rot-moves" || true)
if [ "$_moves" -ne 1 ]; then
    fail "p4 rotations in boot 2: $_moves"
fi
_moves=$(grep -c -F "$LIVE_P2" "$work/rot-moves" || true)
if [ "$_moves" -ne 1 ]; then
    fail "p2 rotations in boot 2: $_moves"
fi
cmp -s "$LIVE_P4.1" "$work/snap/rot-boot1-p4" || fail "p4 .1 is not the previous log"
cmp -s "$LIVE_P2.1" "$work/snap/rot-boot1-p2" || fail "p2 .1 is not the previous log"
if [ -e "$LIVE_P4.2" ] || [ -e "$LIVE_P2.2" ]; then
    fail "rotation kept two old copies"
fi
_sz=$(wc -c < "$LIVE_P4" | tr -d ' ')
if [ "$_sz" -gt 3024 ]; then
    fail "rotated p4 is $_sz bytes"
fi
_sig1=$(file_sig "$LIVE_P4.1")
printf 'boot2-more\n' >> "$PF_TRACE_SPOOL"
persist
_moves=$(grep -c -F "$LIVE_P4" "$work/rot-moves" || true)
if [ "$_moves" -ne 1 ]; then
    fail "boot 2 rotated again ($_moves)"
fi
if [ "$(file_sig "$LIVE_P4.1")" != "$_sig1" ]; then
    fail "second persist replaced .1"
fi
command cp "$LIVE_P4" "$work/snap/rot-boot2-p4"
command cp "$LIVE_P2" "$work/snap/rot-boot2-p2"
new_boot
awk 'BEGIN { for (i = 0; i < 80; i++) printf "boot3-line-%s-padding\n", i }' > "$PF_TRACE_SPOOL"
persist
cmp -s "$LIVE_P4.1" "$work/snap/rot-boot2-p4" || fail "second rotation did not replace p4 .1"
cmp -s "$LIVE_P2.1" "$work/snap/rot-boot2-p2" || fail "second rotation did not replace p2 .1"
if [ -e "$LIVE_P4.2" ] || [ -e "$LIVE_P2.2" ]; then
    fail "second rotation kept two old copies"
fi
if cmp -s "$LIVE_P4.1" "$work/snap/rot-boot1-p4"; then
    fail "first rotation copy was kept beside the new .1"
fi

# One spool larger than the cap keeps a head, a marker, and a tail.
export PF_BOOT_LOG_CAP=200000
reset_card
python3 - "$PF_TRACE_SPOOL" << 'PY'
import pathlib, sys
path = pathlib.Path(sys.argv[1])
head = b"HEADSTART\n" + b"H" * 40000
mid = b"\nMIDDLETOKEN\n" + b"M" * 200000
tail = b"T" * 40000 + b"\nTAILEND\n"
path.write_bytes(head + mid + tail)
PY
persist
python3 - "$LIVE_P4" "$PF_BOOT_LOG_CAP" << 'PY'
import pathlib, sys
data = pathlib.Path(sys.argv[1]).read_bytes()
cap = int(sys.argv[2])
if len(data) > cap + 1024:
    raise SystemExit("persisted %d bytes" % len(data))
if b"HEADSTART" not in data or b"TAILEND" not in data:
    raise SystemExit("head or tail missing")
if b"MIDDLETOKEN" in data:
    raise SystemExit("middle was kept")
if b"... truncated " not in data or b" bytes ..." not in data:
    raise SystemExit("marker missing")
text = data.decode("ascii", "strict")
ok = False
for line in text.split("\n"):
    if line.startswith("... truncated ") and line.endswith(" bytes ..."):
        n = line[len("... truncated "):-len(" bytes ...")]
        if n.isdigit() and int(n) > 0:
            ok = True
if not ok:
    raise SystemExit("marker line shape")
PY
python3 - "$LIVE_P2" "$PF_BOOT_LOG_CAP" << 'PY'
import pathlib, sys
data = pathlib.Path(sys.argv[1]).read_bytes()
cap = int(sys.argv[2])
if len(data) > cap + 1024:
    raise SystemExit("p2 persisted %d bytes" % len(data))
if b"HEADSTART" not in data or b"TAILEND" not in data or b"MIDDLETOKEN" in data:
    raise SystemExit("p2 head/tail mismatch")
PY

# Default head is 32 KiB and the tail is cap-64 KiB when that pair fits.
export PF_BOOT_LOG_CAP=200000
reset_card
python3 - "$PF_TRACE_SPOOL" << 'PY'
import pathlib, sys
path = pathlib.Path(sys.argv[1])
path.write_bytes(b"H" * 32768 + b"M" * 200000 + b"TAIL-MARK-END!!")
PY
persist
python3 - "$LIVE_P4" << 'PY'
import pathlib, sys
data = pathlib.Path(sys.argv[1]).read_bytes()
mark = b"... truncated "
at = data.find(mark)
if at < 0:
    raise SystemExit("wide marker missing")
head = data[:at]
if not head.rstrip(b"\n").endswith(b"H" * 32768):
    raise SystemExit("head is not 32 KiB of H")
if not data.endswith(b"TAIL-MARK-END!!"):
    raise SystemExit("tail marker missing")
tail_at = data.rfind(b"TAIL-MARK-END!!")
window = data[at:tail_at]
# sep + head, then the marker line, then the tail. The tail length is cap-64 KiB.
nl = data.find(b"\n", at)
tail = data[nl + 1:]
if len(tail) != 200000 - 65536:
    raise SystemExit("tail len %d" % len(tail))
PY

_outside=$(find "$work" -type f \
    ! -path "$work/p4/*" \
    ! -path "$work/p2/*" \
    ! -path "$work/state/*" \
    ! -path "$work/snap/*" \
    ! -path "$work/spool.log" \
    ! -path "$work/rot-moves" \
    || true)
if [ -n "$_outside" ]; then
    printf '%s\n' "$_outside" >&2
    fail "wrote outside p4, p2, and the RAM state"
fi
no_extra

echo "test_boot_log_append ok"
