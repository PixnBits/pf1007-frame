#!/bin/sh
# Fail when a test or test tool calls mktemp without a guaranteed cleanup.
# A file passes if it sources tests/lib/tmpclean.sh, or its own trap
# commands name EXIT and INT and TERM, or its exact path is listed in
# tests/lib/tmp-audit-exempt.txt. An EXIT-only trap does not pass:
# dash does not run EXIT when TERM or HUP kills the shell.
# shellcheck shell=sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
PARENT=$(mktemp -d "${TMPDIR:-/tmp}/pf-tmp-audit.XXXXXX")
trap 'rm -rf "$PARENT"' EXIT INT TERM HUP
export PYTHONDONTWRITEBYTECODE=1
python3 - "$ROOT" "$PARENT" "$@" << 'PY'
import os
import re
import sys

root = sys.argv[1]
parent = sys.argv[2]
args = sys.argv[3:]

ALLOW = (
    "tools/frame/pf-standalone-reapply.sh",
    "tools/frame/pf-standalone.proposed.sh",
    "tools/build_jpeg.sh",
    "tools/build_mbedtls.sh",
    "tools/fonts.sh",
    "tools/dev/extract-firmware.sh",
)
SIGNAME = {
    "EXIT": "EXIT",
    "0": "EXIT",
    "INT": "INT",
    "SIGINT": "INT",
    "2": "INT",
    "TERM": "TERM",
    "SIGTERM": "TERM",
    "15": "TERM",
    "HUP": "HUP",
    "SIGHUP": "HUP",
    "1": "HUP",
}


def strip_quotes(line):
    out = []
    i = 0
    n = len(line)
    while i < n:
        c = line[i]
        if c == "\\" and i + 1 < n:
            i += 2
            continue
        if c == "'":
            i += 1
            while i < n:
                if line.startswith("'\\''", i):
                    i += 4
                    continue
                if line[i] == "'":
                    i += 1
                    break
                i += 1
            out.append(" ")
            continue
        if c == '"':
            i += 1
            while i < n:
                if line[i] == "\\" and i + 1 < n:
                    i += 2
                    continue
                if line[i] == '"':
                    i += 1
                    break
                i += 1
            out.append(" ")
            continue
        if c == "#":
            break
        out.append(c)
        i += 1
    return "".join(out)


def find_heredocs(line):
    found = []
    i = 0
    n = len(line)
    in_s = False
    in_d = False
    while i < n:
        c = line[i]
        if not in_s and not in_d and c == "\\":
            i += 2
            continue
        if not in_d and c == "'":
            if in_s and line.startswith("'\\''", i):
                i += 4
                continue
            in_s = not in_s
            i += 1
            continue
        if not in_s and c == '"':
            if c == '"' and i + 1 < n and line[i] == "\\":
                i += 2
                continue
            in_d = not in_d
            i += 1
            continue
        if not in_s and not in_d and line.startswith("<<", i):
            j = i + 2
            tabs = False
            if j < n and line[j] == "-":
                tabs = True
                j += 1
            while j < n and line[j] in " \t":
                j += 1
            word = ""
            if j < n and line[j] in "'\"":
                q = line[j]
                j += 1
                k = j
                while k < n and line[k] != q:
                    k += 1
                word = line[j:k]
                j = k + 1 if k < n else k
            else:
                k = j
                while k < n and (line[k].isalnum() or line[k] == "_"):
                    k += 1
                word = line[j:k]
                j = k
            if word:
                found.append((i, word, tabs))
            i = j
            continue
        i += 1
    return found


def trap_sigs(code):
    found = set()
    for seg in re.split(r"[;&|()]+", code):
        parts = seg.split()
        if not parts or parts[0] != "trap":
            continue
        if len(parts) >= 2 and parts[1] == "-":
            continue
        for part in parts[1:]:
            if part in SIGNAME:
                found.add(SIGNAME[part])
    return found


def has_mktemp(code):
    return re.search(
        r"(^|[;&|(])\s*(?:[A-Za-z_][A-Za-z0-9_]*=\$\()?mktemp\b",
        code,
    ) is not None


def scan_text(text):
    mk = False
    sigs = set()
    helper_set = False
    sourced = False
    stack = []
    for line in text.splitlines():
        if stack:
            marker, tabs = stack[-1]
            check = line.lstrip("\t") if tabs else line
            if check.strip() == marker:
                stack.pop()
            continue
        opens = find_heredocs(line)
        code_line = line
        if opens:
            code_line = line[: opens[0][0]]
            for _off, marker, tabs in opens:
                stack.append((marker, tabs))
        if code_line.lstrip().startswith("#"):
            continue
        code = strip_quotes(code_line)
        if has_mktemp(code):
            mk = True
        sigs |= trap_sigs(code)
        if "tmpclean.sh" in code_line and re.search(
            r"(^|[;&|(])\s*\.\s+|\bsource\s+", code_line
        ):
            sourced = True
        if re.search(r"\bPF_TMP_HELPER=.*tmpclean\.sh", code_line):
            helper_set = True
        if helper_set and re.search(
            r"(^|[;&|(])\s*\.\s+[\"']?\$\{?PF_TMP_HELPER\b", code_line
        ):
            sourced = True
    covered = "EXIT" in sigs and "INT" in sigs and "TERM" in sigs
    return mk, covered, sourced


def scan_path(path):
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        return scan_text(fh.read())


def load_exempt(path):
    rows = []
    with open(path, "r", encoding="utf-8") as fh:
        for lineno, line in enumerate(fh, 1):
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            if "\t" not in line:
                sys.exit("exempt line %d: path and reason must be tab-separated" % lineno)
            rel, reason = line.rstrip("\n").split("\t", 1)
            if not reason.strip():
                sys.exit("exempt line %d: empty reason" % lineno)
            if rel != rel.strip() or rel.startswith("/") or ".." in rel.split("/"):
                sys.exit("exempt line %d: exact repo-relative path required" % lineno)
            rows.append((rel, reason.strip()))
    return rows


def check_exempt(rows):
    errors = []
    seen = set()
    for rel, _reason in rows:
        if rel not in ALLOW:
            errors.append("exemption is not in the frozen allow-list: %s" % rel)
        if rel in seen:
            errors.append("duplicate exemption: %s" % rel)
        seen.add(rel)
        path = os.path.join(root, rel)
        if not os.path.isfile(path):
            errors.append("exemption path missing: %s" % rel)
            continue
        mk, covered, sourced = scan_path(path)
        if not mk:
            errors.append("exemption has no mktemp: %s" % rel)
        if covered or sourced:
            errors.append("exemption is not load-bearing: %s" % rel)
    return errors


def repo_failures(exempt):
    bad = []
    for base in ("tests", "tools"):
        for dirpath, _dirs, files in os.walk(os.path.join(root, base)):
            for name in files:
                if not name.endswith(".sh"):
                    continue
                path = os.path.join(dirpath, name)
                rel = os.path.relpath(path, root)
                mk, covered, sourced = scan_path(path)
                if not mk:
                    continue
                if sourced or covered or rel in exempt:
                    continue
                bad.append(rel)
    return sorted(bad)


def write_mutant(name, body):
    path = os.path.join(parent, name)
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(body)
    return path


def check_mutants():
    cases = []

    def add(name, body, should_fail):
        path = write_mutant(name, body)
        mk, covered, sourced = scan_path(path)
        flagged = mk and not covered and not sourced
        if flagged != should_fail:
            cases.append(
                "%s: flagged=%s want_fail=%s" % (name, flagged, should_fail)
            )

    add("bare.sh", "#!/bin/sh\nset -eu\nd=$(mktemp -d)\n", True)
    add(
        "exit-only.sh",
        "#!/bin/sh\nset -eu\nd=$(mktemp -d)\ntrap 'rm -rf \"$d\"' EXIT\n",
        True,
    )
    add(
        "words-inside.sh",
        "#!/bin/sh\nset -eu\nd=$(mktemp -d)\ntrap 'echo INT TERM' EXIT\n",
        True,
    )
    add(
        "echo-trap.sh",
        "#!/bin/sh\nset -eu\nd=$(mktemp -d)\n"
        "echo \"trap 'rm' EXIT INT TERM\"\n",
        True,
    )
    add(
        "full.sh",
        "#!/bin/sh\nset -eu\nd=$(mktemp -d)\n"
        "trap 'rm -rf \"$d\"' EXIT INT TERM\n",
        False,
    )
    add(
        "split.sh",
        "#!/bin/sh\nset -eu\nd=$(mktemp -d)\n"
        "trap 'rm -rf \"$d\"' EXIT\ntrap 'exit 2' INT TERM\n",
        False,
    )
    add("comment.sh", "#!/bin/sh\n# d=$(mktemp -d)\nexit 0\n", False)
    add(
        "heredoc.sh",
        "#!/bin/sh\ncat << 'EOF'\nd=$(mktemp -d)\nEOF\nexit 0\n",
        False,
    )
    add(
        "grep-string.sh",
        "#!/bin/sh\ngrep -q 'mktemp' \"$0\" || true\n",
        False,
    )
    add(
        "sourced.sh",
        "#!/bin/sh\nset -eu\n"
        "PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh\n"
        ". \"$PF_TMP_HELPER\"\n"
        "d=$(mktemp -d)\n",
        False,
    )
    add(
        "unset-trap.sh",
        "#!/bin/sh\nset -eu\nd=$(mktemp -d)\ntrap - EXIT INT TERM\n",
        True,
    )
    for name in os.listdir(parent):
        os.remove(os.path.join(parent, name))
    return cases


def main():
    exempt_path = os.path.join(root, "tests/lib/tmp-audit-exempt.txt")
    rows = load_exempt(exempt_path)
    exempt = {rel for rel, _reason in rows}
    errors = check_exempt(rows)
    if args[:1] == ["--file"]:
        if len(args) != 2:
            sys.exit("usage: test_tmp_audit.sh --file PATH")
        mk, covered, sourced = scan_path(args[1])
        rel = os.path.relpath(args[1], root)
        flagged = mk and not covered and not sourced and rel not in exempt
        print("mk=%s covered=%s sourced=%s flagged=%s" % (mk, covered, sourced, flagged))
        sys.exit(1 if flagged else 0)
    errors.extend(check_mutants())
    bad = repo_failures(exempt)
    for rel in bad:
        errors.append("no guaranteed cleanup: %s" % rel)
    if errors:
        print("tmp audit: %d problem(s)" % len(errors))
        for item in errors:
            print(item)
        sys.exit(1)
    print("tmp audit ok (%d exemptions)" % len(rows))


main()
PY
status=$?
left=$(find "$PARENT" -mindepth 1 -print | wc -l | tr -d ' ')
if [ "$left" != 0 ]; then
    echo "audit scratch not empty: $left" >&2
    find "$PARENT" -mindepth 1 -print >&2
    exit 1
fi
exit "$status"
