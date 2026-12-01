#!/bin/sh
# Fixture trees only. Does not measure /boot and does not open a device.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
MEASURE=$ROOT/tools/frame/measure-sd-env.sh
fail() {
    printf '%s\n' "test_sd_env_measure: $*" >&2
    exit 1
}

[ -f "$MEASURE" ] || fail "missing measure script"
python3 - "$MEASURE" << 'PY' || fail "static guards"
import re, sys
path = sys.argv[1]
text = open(path, "r", encoding="utf-8").read()
if ">" in text:
    sys.exit("write redirection")
needles = [
    "fw_" + "setenv",
    "fw_" + "printenv",
    "umount",
    "O_WRONLY",
    "O_RDWR",
    "O_CREAT",
    "os.write",
    ".write(",
]
for needle in needles:
    if needle in text:
        sys.exit("forbidden %s" % needle)
for word in ("mount", "dd", "mmc"):
    if re.search(r"\b" + word + r"\b", text):
        sys.exit("forbidden command %s" % word)
if "O_RDONLY" not in text:
    sys.exit("missing read-only open")
PY
printf '%s\n' "ok measure script has no write path"

T=$(mktemp -d "${TMPDIR:-/tmp}/sd-env-measure.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    chmod -R u+w "$T" 2>/dev/null || true
    rm -rf "$T"
    pf_tmp_shutdown
}
trap cleanup EXIT

python3 - "$T" << 'PY'
import os, sys, zlib
base = sys.argv[1]
key = "pf_emmc_" + "boot0"

def blob(pairs, size, bad_crc=False, raw_body=None):
    body = bytearray(size - 4)
    if raw_body is None:
        raw = b"\0".join(
            ("%s=%s" % (k, v)).encode() for k, v in pairs
        ) + b"\0"
        if len(raw) > len(body):
            raise SystemExit("pairs do not fit")
        body[:len(raw)] = raw
    else:
        body[:len(raw_body)] = raw_body
    crc = zlib.crc32(bytes(body)) & 0xFFFFFFFF
    if bad_crc:
        crc ^= 0xFFFFFFFF
    return crc.to_bytes(4, "little") + bytes(body)

def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(data)

good_pairs = [
    ("bootcmd", "echo fixture-boot"),
    ("bootdelay", "3"),
    (key, "0"),
    ("wifi_pass", "do-not-print-this"),
    ("boot_slot", "a"),
]
good = os.path.join(base, "good")
write(os.path.join(good, "uboot.env"), blob(good_pairs, 65536))
write(os.path.join(good, "extra.env"), blob([("bootdelay", "1")], 128))
write(os.path.join(good, "readme.txt"), b"notes\n")
os.makedirs(os.path.join(good, "sub"))
write(os.path.join(base, "badcrc", "uboot.env"), blob(good_pairs, 65536, bad_crc=True))
write(os.path.join(base, "small", "uboot.env"), blob(good_pairs, 128))
write(os.path.join(base, "notpairs", "uboot.env"), blob([], 65536, raw_body=b"not pairs"))
os.makedirs(os.path.join(base, "empty"))
os.makedirs(os.path.join(base, "mmcblk0"))
real = os.path.join(base, "real")
write(os.path.join(real, "sub", "uboot.env"), blob(good_pairs, 65536))
os.symlink(real, os.path.join(base, "via"))
os.symlink(good, os.path.join(base, "goodlink"))
write(os.path.join(base, "afile"), b"x\n")
PY

tree_hash() {
    python3 - "$1" << 'PY'
import hashlib, os, sys
root = sys.argv[1]
h = hashlib.sha256()
for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
    dirnames.sort()
    for name in sorted(filenames):
        path = os.path.join(dirpath, name)
        rel = os.path.relpath(path, root)
        if os.path.islink(path):
            h.update(b"L")
            h.update(rel.encode())
            h.update(os.readlink(path).encode())
            continue
        h.update(b"F")
        h.update(rel.encode())
        with open(path, "rb") as fh:
            h.update(fh.read())
sys.stdout.write(h.hexdigest())
PY
}

run_measure() {
    _dir=$1
    _out=$2
    set +e
    "$MEASURE" "$_dir" > "$_out" 2>"$_out.err"
    _rc=$?
    set -e
    printf '%s\n' "$_rc"
}

_before=$(tree_hash "$T/good")
_rc=$(run_measure "$T/good" "$T/good.out")
_after=$(tree_hash "$T/good")
if [ "$_before" != "$_after" ]; then
    fail "good run changed the tree"
fi
if [ "$_rc" -ne 0 ]; then
    cat "$T/good.out" >&2
    cat "$T/good.out.err" >&2
    fail "good fixture rc $_rc"
fi
if [ -s "$T/good.out.err" ]; then
    fail "good fixture wrote stderr"
fi
python3 - "$T/good.out" "$T/good/uboot.env" << 'PY' || fail "good report"
import sys
report = open(sys.argv[1], encoding="utf-8").read()
env_path = sys.argv[2]
lines = report.splitlines()
if not lines or not lines[-1].startswith("RESULT "):
    sys.exit("no RESULT")
want = "RESULT sd-env-location=%s size=65536 crc=ok name=uboot.env" % env_path
if lines[-1] != want:
    sys.exit(lines[-1])
key = "pf_emmc_" + "boot0"
if ("var %s=0" % key) not in lines:
    sys.exit("boot var")
if "var bootcmd=echo fixture-boot" not in lines:
    sys.exit("bootcmd")
if "var bootdelay=3" not in lines:
    sys.exit("bootdelay")
if "var wifi_pass" not in lines:
    sys.exit("secret name")
if "do-not-print-this" in report:
    sys.exit("secret value")
if "var wifi_pass=" in report:
    sys.exit("secret value printed")
if "env extra.env" not in lines:
    sys.exit("extra env")
if "file uboot.env 65536" not in lines:
    sys.exit("listing")
PY
printf '%s\n' "ok good fixture"

cp -a "$T/good" "$T/ro"
chmod -R a-w "$T/ro"
_ro_before=$(tree_hash "$T/ro")
_rc=$(run_measure "$T/ro" "$T/ro.out")
chmod -R u+w "$T/ro"
_ro_after=$(tree_hash "$T/ro")
if [ "$_rc" -ne 0 ]; then
    cat "$T/ro.out" >&2
    fail "read-only fixture rc $_rc"
fi
if [ "$_ro_before" != "$_ro_after" ]; then
    fail "read-only run changed the tree"
fi
printf '%s\n' "ok read-only tree is unchanged"

expect_unmeasured() {
    _dir=$1
    _reason=$2
    _tag=$3
    _list=$4
    _rc=$(run_measure "$_dir" "$T/$_tag.out")
    if [ "$_rc" -eq 0 ]; then
        cat "$T/$_tag.out" >&2
        fail "$_tag returned 0"
    fi
    _got=$(tail -n 1 "$T/$_tag.out")
    if [ "$_got" != "RESULT unmeasured $_reason" ]; then
        printf '%s\n' "$_got" >&2
        fail "$_tag result"
    fi
    if [ "$_list" = nolist ] && grep -q '^directory ' "$T/$_tag.out"; then
        fail "$_tag listed a directory"
    fi
}

expect_unmeasured "$T/empty" missing empty allow
expect_unmeasured "$T/goodlink" refused symlink nolist
expect_unmeasured "$T/via/sub" refused via nolist
expect_unmeasured /dev/pf-measure-refuse-not-real refused dev nolist
expect_unmeasured /proc/pf-measure-refuse-not-real refused proc nolist
expect_unmeasured /sys/pf-measure-refuse-not-real refused sys nolist
expect_unmeasured "$T/mmcblk0" refused block nolist
expect_unmeasured "$T/afile" not-a-directory file nolist
printf '%s\n' "ok refused and missing paths"

expect_located() {
    _dir=$1
    _tag=$2
    _rc=$(run_measure "$_dir" "$T/$_tag.out")
    if [ "$_rc" -eq 0 ]; then
        cat "$T/$_tag.out" >&2
        fail "$_tag returned 0"
    fi
    if ! tail -n 1 "$T/$_tag.out" | grep -q '^RESULT sd-env-location='; then
        cat "$T/$_tag.out" >&2
        fail "$_tag missing location line"
    fi
}

expect_located "$T/badcrc" badcrc
if ! tail -n 1 "$T/badcrc.out" | grep -q ' crc=bad '; then
    fail "bad crc RESULT"
fi
expect_located "$T/small" small
if ! tail -n 1 "$T/small.out" | grep -q ' size=128 '; then
    fail "small RESULT size"
fi
expect_located "$T/notpairs" notpairs
if ! grep -q '^parse bad$' "$T/notpairs.out"; then
    fail "notpairs parse"
fi
printf '%s\n' "ok bad crc, wrong size, and bad parse"

_after_all=$(tree_hash "$T/good")
if [ "$_before" != "$_after_all" ]; then
    fail "later runs changed the good tree"
fi

echo "test_sd_env_measure ok"
