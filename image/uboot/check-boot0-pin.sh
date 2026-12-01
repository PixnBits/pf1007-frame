#!/bin/sh
# Fail unless boot0.sha256 is 64 lowercase hex digits plus a newline and
# equals sha256 of the binary. Optional third argument: write the raw
# 32-byte digest there. Host-runnable POSIX sh. No docker.
# Usage: check-boot0-pin.sh u-boot-emmc.bin boot0.sha256 [raw-out]
set -eu

if [ $# -lt 2 ] || [ $# -gt 3 ]; then
    echo "usage: check-boot0-pin.sh u-boot-emmc.bin boot0.sha256 [raw-out]" >&2
    exit 2
fi
bin=$1
pin=$2
raw=${3:-}

if [ -L "$bin" ] || [ ! -f "$bin" ]; then
    echo "boot0 pin: need a regular binary: $bin" >&2
    exit 1
fi
if [ -L "$pin" ] || [ ! -f "$pin" ]; then
    echo "boot0 pin: committed pin missing or not a regular file: $pin" >&2
    exit 1
fi
if [ -n "$raw" ] && [ -L "$raw" ]; then
    echo "boot0 pin: raw output is a symlink: $raw" >&2
    exit 1
fi

python3 - "$bin" "$pin" "$raw" << 'PY'
import hashlib, sys
bin_path, pin_path, raw_out = sys.argv[1], sys.argv[2], sys.argv[3]
data = open(pin_path, "rb").read()
if not data.endswith(b"\n") or data.count(b"\n") != 1:
    sys.stderr.write("boot0 pin: committed pin must be 64 lowercase hex digits plus a newline\n")
    sys.exit(1)
text = data[:-1]
if len(text) != 64 or text != text.lower():
    sys.stderr.write("boot0 pin: committed pin must be 64 lowercase hex digits plus a newline\n")
    sys.exit(1)
try:
    hex_s = text.decode("ascii")
except UnicodeDecodeError:
    sys.stderr.write("boot0 pin: committed pin must be 64 lowercase hex digits plus a newline\n")
    sys.exit(1)
if any(c not in "0123456789abcdef" for c in hex_s):
    sys.stderr.write("boot0 pin: committed pin must be 64 lowercase hex digits plus a newline\n")
    sys.exit(1)
want = bytes.fromhex(hex_s)
got = hashlib.sha256(open(bin_path, "rb").read()).digest()
if got != want:
    sys.stderr.write(
        "boot0 pin: u-boot-emmc.bin sha256 %s does not match %s\n"
        % (got.hex(), hex_s)
    )
    sys.exit(1)
if raw_out:
    open(raw_out, "wb").write(want)
print(hex_s)
PY
