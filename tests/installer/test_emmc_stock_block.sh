#!/bin/sh
# Stock layout reads block nodes. Test mode lists fifo paths so [ -f ] is false.
# No real block device is created or opened.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
T=$(mktemp -d)
pf_tmp_register "$T"
PIDS=

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

stop_writers() {
    for _p in $PIDS; do
        kill "$_p" 2>/dev/null || true
    done
    if [ -n "$PIDS" ]; then
        # shellcheck disable=SC2086
        wait $PIDS 2>/dev/null || true
    fi
    PIDS=
}

cleanup() {
    stop_writers
    rm -rf "$T"
}
trap cleanup EXIT

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/identify.sh"

export PF_INSTALLER_TEST=1
export PF_LOG=$T/log
export PF_SYSFS=$T/sys
mkdir -p "$T/sys"

python3 - "$ROOT/image/installer/lib" << 'PY'
import os, re, sys
root = sys.argv[1]
names = ("PF_EMMC_DEV", "PF_BOOT0_DEV", "PF_BOOT1_DEV", "PF_SD_DEV", "PF_SD_NODE")
name_re = re.compile(r"\$\{?(?:" + "|".join(names) + r")\b")
bracket = re.compile(r"(?:\[\[|\[)\s*!?\s*-f\s+([^\]]*)\]")
testop = re.compile(r"\btest\s+!?\s*-f\s+(\S+)")
readlink = re.compile(r"\breadlink\s+-f\b")

def hits(text):
    found = []
    for i, line in enumerate(text.splitlines(), 1):
        scrub = readlink.sub("READLINK", line)
        for rx in (bracket, testop):
            for m in rx.finditer(scrub):
                if name_re.search(m.group(1)):
                    found.append((i, line.rstrip()))
    return found

sample = '[ ! -f "$PF_EMMC_DEV" ]\nreadlink -f "$PF_SD_DEV"\n[ -f "$other" ]\ntest -f "${PF_BOOT0_DEV}"\n'
got = hits(sample)
if len(got) != 2:
    sys.exit("lint self-check saw %s" % len(got))
bad = []
for dirpath, _, files in os.walk(root):
    for fn in files:
        if not fn.endswith(".sh"):
            continue
        path = os.path.join(dirpath, fn)
        with open(path, encoding="utf-8") as fh:
            text = fh.read()
        for lineno, line in hits(text):
            bad.append("%s:%d:%s" % (path, lineno, line))
if bad:
    sys.stderr.write("\n".join(bad) + "\n")
    sys.exit(1)
PY

plant() {
    python3 - "$@" << 'PY'
import sys
path = sys.argv[1]
data = bytearray(8300)
i = 2
while i < len(sys.argv):
    off = int(sys.argv[i])
    blob = bytes.fromhex(sys.argv[i + 1])
    data[off:off + len(blob)] = blob
    i += 2
with open(path, "wb") as fh:
    fh.write(data)
PY
}

start_writer() {
    _src=$1
    _fifo=$2
    rm -f "$_fifo"
    mkfifo "$_fifo"
    # Block until a reader opens, then write one full payload and close.
    python3 - "$_src" "$_fifo" <<'PY' &
import os, sys, signal
signal.signal(signal.SIGPIPE, signal.SIG_IGN)
src, fifo = sys.argv[1], sys.argv[2]
data = open(src, "rb").read()
while True:
    fd = os.open(fifo, os.O_WRONLY)
    try:
        view = memoryview(data)
        while len(view):
            n = os.write(fd, view)
            view = view[n:]
    except BrokenPipeError:
        pass
    finally:
        os.close(fd)
PY
    PIDS="$PIDS $!"
}

# eGON.BT0
EGON=65474f4e2e425430

prepare_user_8196() {
    stop_writers
    plant "$T/user.bin" 510 55aa 8196 "$EGON"
    plant "$T/boot0.bin" 4 00000000
    plant "$T/boot1.bin"
    start_writer "$T/user.bin" "$T/user.fifo"
    start_writer "$T/boot0.bin" "$T/boot0.fifo"
    start_writer "$T/boot1.bin" "$T/boot1.fifo"
}

prepare_boot0_4() {
    stop_writers
    plant "$T/user.bin" 510 55aa
    plant "$T/boot0.bin" 4 "$EGON"
    plant "$T/boot1.bin"
    start_writer "$T/user.bin" "$T/user.fifo"
    start_writer "$T/boot0.bin" "$T/boot0.fifo"
    start_writer "$T/boot1.bin" "$T/boot1.fifo"
}

prepare_none() {
    stop_writers
    plant "$T/user.bin" 510 55aa
    plant "$T/boot0.bin"
    plant "$T/boot1.bin"
    start_writer "$T/user.bin" "$T/user.fifo"
    start_writer "$T/boot0.bin" "$T/boot0.fifo"
    start_writer "$T/boot1.bin" "$T/boot1.fifo"
}

arm_devs() {
    PF_EMMC_DEV=$T/user.fifo
    PF_BOOT0_DEV=$T/boot0.fifo
    PF_BOOT1_DEV=$T/boot1.fifo
    export PF_EMMC_DEV PF_BOOT0_DEV PF_BOOT1_DEV
    PF_TEST_BLOCK_NODES="$PF_EMMC_DEV
$PF_BOOT0_DEV
$PF_BOOT1_DEV"
    export PF_TEST_BLOCK_NODES
    if [ -f "$PF_EMMC_DEV" ] || [ -f "$PF_BOOT0_DEV" ]; then
        fail "seam path is a regular file"
    fi
    # Writers block in open(O_WRONLY) until the first reader; nothing else to sync.
}

prepare_user_8196
arm_devs
if ! pf_emmc_stock_layout; then
    fail "user eGON at 8196 was not stock"
fi

prepare_boot0_4
arm_devs
if ! pf_emmc_stock_layout; then
    fail "boot0 eGON at 4 was not stock"
fi

prepare_none
arm_devs
if pf_emmc_stock_layout; then
    fail "missing eGON was accepted"
fi

# Listed block path that is not one of the three device variables.
prepare_user_8196
arm_devs
start_writer "$T/user.bin" "$T/other.fifo"
PF_TEST_BLOCK_NODES="$PF_TEST_BLOCK_NODES
$T/other.fifo"
export PF_TEST_BLOCK_NODES
mkdir -p "$T/bin"
cat > "$T/bin/dd" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$T/dd.log"
exit 1
EOF
chmod 755 "$T/bin/dd"
: > "$T/dd.log"
(
    PATH="$T/bin:$PATH"
    export PATH
    if pf_emmc_has_egon "$T/other.fifo"; then
        echo "unlisted block node was accepted" >&2
        exit 1
    fi
    if [ -s "$T/dd.log" ]; then
        echo "unlisted block node was read" >&2
        exit 1
    fi
) || fail "other node"

# Whitelist refusal happens before the read, including the MBR bytes.
: > "$T/dd.log"
(
    PATH="$T/bin:$PATH"
    export PATH
    pf_refuse_node() { return 1; }
    if pf_emmc_has_egon "$PF_EMMC_DEV"; then
        echo "refused node was accepted" >&2
        exit 1
    fi
    if pf_emmc_stock_layout; then
        echo "refused node passed stock layout" >&2
        exit 1
    fi
    if [ -s "$T/dd.log" ]; then
        echo "refused node was read" >&2
        exit 1
    fi
) || fail "refused node"

# Regular files stay on the file path. The seam list is empty.
stop_writers
unset PF_TEST_BLOCK_NODES
plant "$T/file-user.bin" 510 55aa 8196 "$EGON"
plant "$T/file-boot0.bin"
PF_EMMC_DEV=$T/file-user.bin
PF_BOOT0_DEV=$T/file-boot0.bin
PF_BOOT1_DEV=$T/file-boot0.bin
export PF_EMMC_DEV PF_BOOT0_DEV PF_BOOT1_DEV
if ! pf_emmc_stock_layout; then
    fail "regular file stock layout failed"
fi

plant "$T/bad-mbr.bin" 510 aa55 8196 "$EGON"
PF_EMMC_DEV=$T/bad-mbr.bin
export PF_EMMC_DEV
if pf_emmc_stock_layout; then
    fail "swapped MBR bytes were accepted"
fi

plant "$T/short-mbr.bin" 510 55ab 8196 "$EGON"
PF_EMMC_DEV=$T/short-mbr.bin
export PF_EMMC_DEV
if pf_emmc_stock_layout; then
    fail "non-signature MBR bytes were accepted"
fi

plant "$T/off-mbr.bin" 508 55aa 8196 "$EGON"
PF_EMMC_DEV=$T/off-mbr.bin
export PF_EMMC_DEV
if pf_emmc_stock_layout; then
    fail "MBR bytes off offset 510 were accepted"
fi

# od text matches the loose glob. The two bytes at 510 are not 55 aa.
mkdir -p "$T/odbin"
cat > "$T/odbin/od" << 'EOF'
#!/bin/sh
printf ' 55 xx aa\n'
EOF
chmod 755 "$T/odbin/od"
plant "$T/bait.bin" 510 0000 8196 "$EGON"
PF_EMMC_DEV=$T/bait.bin
PF_BOOT0_DEV=$T/file-boot0.bin
export PF_EMMC_DEV PF_BOOT0_DEV
(
    PATH="$T/odbin:$PATH"
    export PATH
    if pf_emmc_stock_layout; then
        echo "loose MBR text was accepted" >&2
        exit 1
    fi
) || fail "loose MBR"

echo "test_emmc_stock_block ok"
