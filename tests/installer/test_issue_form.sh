#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
form=$ROOT/.github/ISSUE_TEMPLATE/install-failure.yml
cfg=$ROOT/.github/ISSUE_TEMPLATE/config.yml
[ -f "$form" ]
[ -f "$cfg" ]
python3 - << PY
import pathlib, re, sys
root = pathlib.Path("$ROOT")
text = (root / ".github/ISSUE_TEMPLATE/install-failure.yml").read_text()
cfg = (root / ".github/ISSUE_TEMPLATE/config.yml").read_text()
need = ["error_code", "installer_version", "sd_card", "screen", "original_software", "report", "privacy"]
for n in need:
    if "id: %s" % n not in text:
        sys.exit("missing field %s" % n)
if "install-failure" not in text or "triage" not in text:
    sys.exit("missing labels")
if "blank_issues_enabled: true" not in cfg:
    sys.exit("config.yml missing blank_issues_enabled")
urls = re.findall(r"https?://[^\\s]+", text + "\n" + cfg)
for u in urls:
    if "github.com/PixnBits/pf1007-frame" not in u:
        sys.exit("external url %s" % u)
print("form ok")
PY
phrase_a='full eMMC dump'
phrase_b='must never be uploaded'
for f in \
    "$ROOT/docs/FIRST-BOOT.md" \
    "$ROOT/src/installer/screens.c" \
    "$ROOT/image/installer/lib/report.sh" \
    "$ROOT/.github/ISSUE_TEMPLATE/install-failure.yml"
do
    grep -q "$phrase_a" "$f" || {
        echo "missing full eMMC dump wording in $f" >&2
        exit 1
    }
    grep -q "$phrase_b" "$f" || {
        echo "missing never-upload wording in $f" >&2
        exit 1
    }
done
grep -q 'pf1007-report.txt' "$ROOT/.github/ISSUE_TEMPLATE/install-failure.yml"
grep -q '| E-18 |' "$ROOT/docs/FIRST-BOOT.md"
grep -q 'backup partition format failed' "$ROOT/docs/FIRST-BOOT.md"
grep -q 'E-18' "$form"
grep -q 'error=' "$ROOT/docs/FIRST-BOOT.md"
if grep -q 'curl ' "$ROOT/image/installer/lib/report.sh"; then
    echo "report.sh grew an upload path" >&2
    exit 1
fi
echo "test_issue_form ok"
