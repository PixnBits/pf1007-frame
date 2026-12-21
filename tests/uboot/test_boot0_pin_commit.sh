#!/bin/sh
# The committed pin file is 64 lowercase hex digits plus a newline.
# No docker. No block device. Does not hash a binary (that is the
# image-uboot pin check).
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PIN=$ROOT/image/uboot/boot0.sha256

fail() {
    printf '%s\n' "test_boot0_pin_commit: $*" >&2
    exit 1
}

if [ -L "$PIN" ] || [ ! -f "$PIN" ]; then
    fail "image/uboot/boot0.sha256 missing or not a regular file"
fi
python3 - "$PIN" << 'PY' || fail "committed pin is not 64 lowercase hex digits plus a newline"
import sys
data = open(sys.argv[1], "rb").read()
if not data.endswith(b"\n") or data.count(b"\n") != 1:
    sys.exit(1)
text = data[:-1]
if len(text) != 64 or text != text.lower():
    sys.exit(1)
try:
    hex_s = text.decode("ascii")
except UnicodeDecodeError:
    sys.exit(1)
if any(c not in "0123456789abcdef" for c in hex_s):
    sys.exit(1)
print(hex_s)
PY

echo "test_boot0_pin_commit ok"
