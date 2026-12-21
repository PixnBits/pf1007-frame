#!/bin/sh
# Every production pf_die / pf_emmc_fail / pf_fw_show_error site has a
# unique table subcode. The same code is on the error dump, in the QR
# URL, and (for installer fails) in report.txt. Subcodes never carry
# secrets, MACs, or serials.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

fail() {
    printf '%s\n' "test_err_subcodes: $*" >&2
    exit 1
}

TABLE=$ROOT/image/installer/lib/err-subcodes.txt
[ -f "$TABLE" ] || fail "missing $TABLE"
grep -q 'Numbers are never reused' "$TABLE" || fail "table missing never-reuse rule"

python3 - "$ROOT" "$TABLE" <<'PY' || fail "static scan"
import os, re, sys

root, table_path = sys.argv[1], sys.argv[2]
codes = {}
retired = set()
with open(table_path, encoding="utf-8") as f:
    for ln, line in enumerate(f, 1):
        if line.startswith("#") or not line.strip():
            continue
        if "\t" not in line:
            print("table line %d is not code<TAB>name" % ln)
            sys.exit(1)
        code, name = line.rstrip("\n").split("\t", 1)
        if not re.fullmatch(r"E-[0-9]{2}\.[0-9]{2}", code):
            print("table line %d bad code %r" % (ln, code))
            sys.exit(1)
        if code in codes:
            print("duplicate table code %s" % code)
            sys.exit(1)
        if name.startswith("retired:"):
            retired.add(code)
        codes[code] = name

if not codes:
    print("empty table")
    sys.exit(1)

# Secret-shaped table text is a bug: the table is packed and copied to docs.
blob = open(table_path, encoding="utf-8").read()
if re.search(r"([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}", blob):
    print("table contains a MAC")
    sys.exit(1)
if re.search(r"psk=", blob, re.I):
    print("table contains psk=")
    sys.exit(1)

prod = [
    os.path.join(root, "image/installer/pf-firstboot.sh"),
    os.path.join(root, "image/initramfs/pf-firmware-load.sh"),
]
lib = os.path.join(root, "image/installer/lib")
for name in sorted(os.listdir(lib)):
    if name.endswith(".sh"):
        prod.append(os.path.join(lib, name))

call_re = re.compile(
    r"(?<![A-Za-z0-9_])(pf_die|pf_emmc_fail|pf_fw_show_error|pf_extract_nonzero_file)\b"
)
bare_re = re.compile(r"^E-[0-9]{2}$")
full_re = re.compile(r"^E-[0-9]{2}\.[0-9]{2}$")
var_re = re.compile(r'^(\$[A-Za-z0-9_]+|"\$\{?[A-Za-z0-9_]+\}?"|"\$[0-9]")$')

used = {}
errors = []

def next_token(src, i):
    n = len(src)
    while i < n and src[i] in " \t\\\n":
        if src[i] == "\\" and i + 1 < n and src[i + 1] == "\n":
            i += 2
            continue
        i += 1
    if i >= n:
        return None, i
    if src[i] in "\"'":
        q = src[i]
        j = i + 1
        while j < n and src[j] != q:
            if src[j] == "\\" and j + 1 < n:
                j += 2
                continue
            j += 1
        return src[i : j + 1] if j < n else src[i:], j + 1 if j < n else n
    j = i
    while j < n and src[j] not in " \t\n;|&)":
        j += 1
    return src[i:j], j

for path in prod:
    rel = os.path.relpath(path, root)
    src = open(path, encoding="utf-8").read()
    for m in call_re.finditer(src):
        fn = m.group(1)
        line_start = src.rfind("\n", 0, m.start()) + 1
        if re.match(r"\s*#", src[line_start:]):
            continue
        after = m.end()
        # Function definition: pf_die() {
        k = after
        while k < len(src) and src[k] in " \t":
            k += 1
        if k < len(src) and src[k] == "(":
            continue
        tok, pos = next_token(src, after)
        if fn == "pf_extract_nonzero_file":
            # path, then code
            tok, pos = next_token(src, pos)
        if tok is None:
            errors.append("%s: %s missing argument" % (rel, fn))
            continue
        if var_re.match(tok):
            continue
        if tok.startswith('"') or tok.startswith("'"):
            inner = tok[1:-1]
        else:
            inner = tok
        if bare_re.match(inner):
            errors.append("%s: %s %s is a bare family" % (rel, fn, inner))
            continue
        if not full_re.match(inner):
            errors.append("%s: %s first/code arg %s is not E-NN.MM" % (rel, fn, tok))
            continue
        if inner not in codes:
            errors.append("%s: %s %s is not in the table" % (rel, fn, inner))
            continue
        if inner in retired:
            errors.append("%s: %s uses retired %s" % (rel, fn, inner))
            continue
        used.setdefault(inner, []).append("%s:%s" % (rel, fn))

if errors:
    print("\n".join(errors))
    sys.exit(1)

missing = sorted(c for c in codes if c not in retired and c not in used)
if missing:
    print("table codes never used: " + " ".join(missing))
    sys.exit(1)

docs = os.path.join(root, "docs/FIRST-BOOT.md")
doc = open(docs, encoding="utf-8").read()
doc_miss = [c for c in sorted(codes) if c not in retired and c not in doc]
if doc_miss:
    print("docs/FIRST-BOOT.md missing " + " ".join(doc_miss))
    sys.exit(1)

lst = os.path.join(root, "image/initramfs/list.txt.in")
want = "file /usr/lib/pf1007/installer/lib/err-subcodes.txt image/installer/lib/err-subcodes.txt "
if want not in open(lst, encoding="utf-8").read():
    print("err-subcodes.txt is not in list.txt.in")
    sys.exit(1)

print("static scan ok codes=%d used=%d" % (len(codes), len(used)))
PY

# Behavioural: dump CODE and QR URL carry the subcode. A non-code is not
# copied into the QR payload.
installer_build
d=$(mktemp -d "${TMPDIR:-/tmp}/err-subcodes.XXXXXX")
pf_tmp_register "$d"
ui=$d/pf1007-installer
cc -std=c11 -Wall -Wextra -Werror -O2 -D_GNU_SOURCE -DPF_INSTALLER_TEST \
    -I"$ROOT/src/installer" \
    -o "$ui" \
    "$ROOT/src/installer/main.c" \
    "$ROOT/src/installer/screens.c" \
    "$ROOT/src/installer/screens_copy.c" \
    "$ROOT/src/installer/qr.c" \
    "$ROOT/src/installer/ui_log.c" || fail "compile installer"

dump=$d/dump.txt
"$ui" --error E-20.07 --what "eMMC unchanged for dump" --why identity --dump "$dump" \
    || fail "dump rc"
grep -q '^CODE E-20.07$' "$dump" || fail "dump missing CODE E-20.07: $(cat "$dump")"
grep -q 'title=E-20.07' "$dump" || fail "dump QR URL missing title=E-20.07: $(cat "$dump")"
grep -q '^URL https://github.com/PixnBits/pf1007-frame/issues/new?template=install-failure.yml&title=E-20.07$' "$dump" \
    || fail "dump URL line: $(grep '^URL ' "$dump")"

bad=$d/bad.txt
"$ui" --error 'psk=not-a-real-secret' --what x --why y --dump "$bad" \
    || fail "bad-code dump rc"
if grep -q 'psk=' "$bad"; then
    fail "QR/dump carried a secret: $(cat "$bad")"
fi
grep -q '^URL https://github.com/PixnBits/pf1007-frame/issues/new?template=install-failure.yml$' "$bad" \
    || fail "invalid code must encode the URL only: $(grep '^URL ' "$bad")"

mac=$d/mac.txt
"$ui" --error '02:11:22:33:44:55' --what x --why y --dump "$mac" \
    || fail "mac dump rc"
if grep -q '02:11:22:33:44:55' "$mac"; then
    fail "QR/dump carried a MAC: $(cat "$mac")"
fi

echo "test_err_subcodes ok"
