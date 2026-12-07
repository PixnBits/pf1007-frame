#!/bin/sh
# The one-shot flag is not assigned anywhere except the single payload
# setter, and production apply / step 7 never call that setter.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
fail() {
    printf '%s\n' "test_boot0_flag_never_set: $*" >&2
    exit 1
}

python3 - "$ROOT" << 'PY' || fail "static scan"
import os, re, sys
root = sys.argv[1]
name = "pf_emmc_" + "boot0"
asn = re.compile(r"(^|[^A-Za-z0-9_])" + name + r"\s*=")
setenv = re.compile(r"\b(?:setenv|fw_setenv)\s+" + name + r"\s+\S")
allow_line = re.compile(r"^[ \t]*" + name + r"=1[ \t]*$")
allow_path = "tests/update/test_boot_emmc.sh"
setter_path = "image/installer/lib/emmc-write.sh"
# ASCII pf_emmc_boot0. Built here so this file does not contain the hex.
key = name.encode("ascii").hex()
# Allowed sites are these exact lines in emmc-write.sh, not line numbers.
# Today they are the check (around 815), the one setter (around 830),
# and the two identical filters (around 829 and 833). A second copy, or
# any other hex spelling of the key, is not one of these lines.
check_line = (
    "_val=$(awk -F '\\t' '$1==\"%s\" { v=$2 } END { print v }' \"$_d/pairs\")"
    % key
)
filter_line = (
    "awk -F '\\t' '$1!=\"%s\"' \"$_d/pairs\" > \"$_d/pairs2\""
    % key
)
setter_line = "printf '%%s\\t%%s\\n' '%s' '31' >> \"$_d/pairs2\"" % key
# Value 31 is the ASCII byte "1". Only the setter line may carry it.
value_31 = re.compile(r"(^|[^0-9A-Fa-f])31([^0-9A-Fa-f]|$)")
parts = [key[i:i + 2] for i in range(0, len(key), 2)]
# Case-insensitive, and the same bytes with separators between them
# (spaces, 0x, \x, quotes, plus). That is another spelling, not a new key.
sep = r"(?:\\x|0x|[\s,:+'\"._-]*)"
pref = r"(?:\\x|0x)?"
hex_key = re.compile(sep.join(pref + re.escape(p) for p in parts), re.I)
skip_dirs = {".git", "out", "third_party", "__pycache__"}
skip_ext = {
    ".gz", ".bin", ".img", ".o", ".a", ".so", ".pyc", ".png", ".jpg",
    ".dtb", ".itb", ".efi", ".ko", ".gz", ".xz", ".zst", ".iso",
    # Zlib stand-in images. Compressed, same class as the extensions above.
    ".z",
}
bad = []
seen = {check_line: 0, filter_line: 0, setter_line: 0}

def has_hex_key(line):
    if key in line.lower():
        return True
    return hex_key.search(line) is not None

for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
    dirnames[:] = [
        d for d in dirnames
        if d not in skip_dirs and not os.path.islink(os.path.join(dirpath, d))
    ]
    for fn in filenames:
        path = os.path.join(dirpath, fn)
        if os.path.islink(path):
            continue
        ext = os.path.splitext(fn)[1].lower()
        if ext in skip_ext:
            continue
        rel = os.path.relpath(path, root)
        try:
            st = os.lstat(path)
        except OSError:
            continue
        if not os.path.isfile(path) or st.st_size > 2000000:
            continue
        try:
            raw = open(path, "rb").read()
        except OSError:
            continue
        # Latin-1 keeps every byte, so a stray NUL or a non-UTF-8 byte
        # cannot hide a setter. A file with those bytes that is not on
        # the extension list fails closed and names the file.
        nul = b"\x00" in raw
        try:
            raw.decode("utf-8")
            utf8_ok = True
        except UnicodeDecodeError:
            utf8_ok = False
        if nul or not utf8_ok:
            why = []
            if nul:
                why.append("NUL")
            if not utf8_ok:
                why.append("not utf-8")
            bad.append("undecodable %s: %s" % (rel, ", ".join(why)))
        lines = raw.decode("latin-1").splitlines()
        for n, line in enumerate(lines, 1):
            if has_hex_key(line):
                stripped = line.strip()
                if rel == setter_path and stripped in seen:
                    seen[stripped] += 1
                    if stripped != setter_line and value_31.search(line):
                        bad.append(
                            "value 31 %s:%s: %s" % (rel, n, stripped)
                        )
                else:
                    bad.append("hex key %s:%s: %s" % (rel, n, stripped))
            if setenv.search(line):
                bad.append("setenv %s:%s: %s" % (rel, n, line.strip()))
            if asn.search(line):
                if rel == allow_path and allow_line.match(line):
                    continue
                bad.append("assign %s:%s: %s" % (rel, n, line.strip()))
for text, want in (
    (check_line, 1),
    (filter_line, 2),
    (setter_line, 1),
):
    if seen[text] != want:
        bad.append("hex key site count %s want %s" % (seen[text], want))
if bad:
    sys.stderr.write("\n".join(bad) + "\n")
    sys.exit(1)
PY
printf '%s\n' "ok static scan"

T=$(mktemp -d "${TMPDIR:-/tmp}/boot0-never.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
    pf_tmp_shutdown
}
trap cleanup EXIT
export T
export PF_P1="$T/p1"
export PF_P4="$T/p4"
export PF_LOG="$T/log"
export PF_SCREEN="$T/screen"
export PF_WORK_DIR="$T/work"
mkdir -p "$PF_P1/install" "$PF_P1/firstboot" "$PF_P4" "$T/work" "$T/packed/installer/lib"
: > "$PF_LOG"
: > "$PF_SCREEN"
export PF_INSTALLER_TEST=1
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/targets/install.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"
export PF_LIB="$T/packed/installer/lib"
cp "$ROOT/image/installer/lib/sd-fw_env.config" "$PF_LIB/sd-fw_env.config"
unset PF_SD_ENV_VERIFIED || true
printf 'light-boot0\n' > "$T/light.bin"
"$ROOT/image/pin-boot0.sh" "$T/light.bin" "$T/packed/boot0.sha256"
cp "$T/light.bin" "$PF_P1/install/boot0.bin"
cp "$T/packed/boot0.sha256" "$PF_P1/install/boot0.sha256"
export PF_EMMC_BOOT0=uboot
export PF_BROM_SD_FIRST=1
export PF_BOOT0_PIN="$T/packed/boot0.sha256"

: > "$T/setter.log"
pf_ui() {
    return 0
}
pf_die() {
    pf_log "FAIL $1 $2 $3"
    exit 1
}
pf_emmc_boot0_request() {
    printf '%s\n' request >> "$T/setter.log"
    return 1
}
pf_emmc_boot0_env_op() {
    printf '%s\n' "op ${1:-}" >> "$T/setter.log"
    return 1
}
pf_emmc_boot0_env_py() {
    printf '%s\n' "py ${1:-} ${2:-}" >> "$T/setter.log"
    return 1
}

if ! pf_boot_proof_none "$T/proof"; then
    fail "proof none"
fi
set +e
(
    unset PF_INSTALLER_TEST || true
    unset PF_SD_ENV_VERIFIED || true
    unset PF_BROM_SD_FIRST || true
    target_apply
) >"$T/apply.out" 2>"$T/apply.err"
_arc=$?
set -e
if [ "$_arc" -eq 0 ]; then
    fail "production apply returned 0"
fi
if [ -s "$T/setter.log" ]; then
    cat "$T/setter.log" >&2
    fail "production apply reached the setter"
fi
printf '%s\n' "ok production apply does not reach the setter"

: > "$PF_LOG"
: > "$T/setter.log"
rm -f "$PF_P4/uboot.env"
# A marker alone is not proof. The step stops before the setter.
printf 'sd-before-emmc\n' > "$PF_P1/firstboot/brom-sd-first"
set +e
(
    unset PF_INSTALLER_TEST || true
    unset PF_SD_ENV_VERIFIED || true
    unset PF_BROM_SD_FIRST || true
    pf_emmc_step_boot0
) >"$T/step.out" 2>"$T/step.err"
_src=$?
set -e
if [ "$_src" -eq 0 ]; then
    fail "marker step returned 0"
fi
if [ -s "$T/setter.log" ]; then
    cat "$T/setter.log" >&2
    fail "marker step reached the setter"
fi
if [ -e "$PF_P4/uboot.env" ]; then
    fail "marker step created an env file"
fi
if ! grep -q 'boot0 proof' "$PF_LOG" "$T/step.err" "$T/step.out"; then
    cat "$PF_LOG" >&2
    fail "marker step missing boot0 proof"
fi
printf '%s\n' "ok marker alone stops at boot0 proof"

: > "$PF_LOG"
: > "$T/setter.log"
rm -f "$PF_P4/uboot.env" "$PF_P1/firstboot/brom-sd-first"
# Runtime evidence passes the proof. This fixture PF_LIB has no
# verification record, so the step stays closed at the sd-env gate.
if ! pf_boot_proof_plant "$T/proof"; then
    fail "proof plant"
fi
rm -f "$PF_P1/firstboot/brom-sd-first"
set +e
(
    unset PF_INSTALLER_TEST || true
    unset PF_SD_ENV_VERIFIED || true
    unset PF_BROM_SD_FIRST || true
    pf_emmc_step_boot0
) >"$T/step.out" 2>"$T/step.err"
_src=$?
set -e
if [ "$_src" -eq 0 ]; then
    fail "production step returned 0"
fi
if [ -s "$T/setter.log" ]; then
    cat "$T/setter.log" >&2
    fail "production step reached the setter"
fi
if [ -e "$PF_P4/uboot.env" ]; then
    fail "production step created an env file"
fi
if ! grep -q 'sd env unverified' "$PF_LOG" "$T/step.err" "$T/step.out"; then
    cat "$PF_LOG" >&2
    fail "production step missing sd env unverified"
fi
printf '%s\n' "ok production step does not reach the setter"

echo "test_boot0_flag_never_set ok"
