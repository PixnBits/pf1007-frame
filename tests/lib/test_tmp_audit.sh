#!/bin/sh
# Fail when a test or test tool calls mktemp without a guaranteed cleanup.
# A file passes that check if it sources tests/lib/tmpclean.sh, or its own
# trap commands name EXIT and INT and TERM, or its exact path is listed in
# tests/lib/tmp-audit-exempt.txt without a literal-tmp reason. An EXIT-only
# trap does not pass: dash does not run EXIT when TERM or HUP kills the shell.
# A mktemp template that is a literal /tmp or /var/tmp path also fails,
# unless that exempt line's reason starts with "literal-tmp:".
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
    # $(...) starts a fresh quoting context, including inside double quotes.
    # A quoted heredoc there is still a heredoc (device scripts in flows-frame).
    qstack = []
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
        if not in_s and line.startswith("$(", i):
            qstack.append((in_s, in_d))
            in_s = False
            in_d = False
            i += 2
            continue
        if not in_s and not in_d and c == ")" and qstack:
            in_s, in_d = qstack.pop()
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


def shell_words(segment):
    words = []
    cur = []
    i = 0
    n = len(segment)
    while i < n:
        c = segment[i]
        if c in " \t":
            if cur:
                words.append("".join(cur))
                cur = []
            i += 1
            continue
        if c in ";|&()\n":
            break
        if c in "'\"":
            q = c
            i += 1
            while i < n and segment[i] != q:
                if q == '"' and segment[i] == "\\" and i + 1 < n:
                    cur.append(segment[i + 1])
                    i += 2
                    continue
                cur.append(segment[i])
                i += 1
            if i < n and segment[i] == q:
                i += 1
            continue
        if c == "\\" and i + 1 < n:
            cur.append(segment[i + 1])
            i += 2
            continue
        cur.append(c)
        i += 1
    if cur:
        words.append("".join(cur))
    return words


def word_is_literal_tmp(word):
    if "${TMPDIR" in word or "$TMPDIR" in word:
        return False
    return (
        word in ("/tmp", "/var/tmp")
        or word.startswith("/tmp/")
        or word.startswith("/var/tmp/")
    )


def literal_mktemp_line(line):
    i = 0
    n = len(line)
    in_s = False
    in_d = False
    qstack = []
    while i < n:
        c = line[i]
        if not in_s and not in_d and c == "\\":
            i += 2
            continue
        if not in_d and c == "'":
            in_s = not in_s
            i += 1
            continue
        if not in_s and c == '"':
            in_d = not in_d
            i += 1
            continue
        if not in_s and line.startswith("$(", i):
            qstack.append((in_s, in_d))
            in_s = False
            in_d = False
            i += 2
            continue
        if not in_s and not in_d and c == ")" and qstack:
            in_s, in_d = qstack.pop()
            i += 1
            continue
        if not in_s and not in_d and c == "#":
            break
        if not in_s and not in_d and line.startswith("mktemp", i):
            before_ok = i == 0 or line[i - 1] in " \t;|&("
            after = i + 6
            after_ok = after >= n or line[after] in " \t;|&)"
            if before_ok and after_ok:
                for word in shell_words(line[after:]):
                    if word_is_literal_tmp(word):
                        return True
            i = after
            continue
        i += 1
    return False


def scan_text(text):
    mk = False
    literal = False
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
        if literal_mktemp_line(code_line):
            literal = True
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
    return mk, covered, sourced, literal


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
    for rel, reason in rows:
        if rel in seen:
            errors.append("duplicate exemption: %s" % rel)
        seen.add(rel)
        path = os.path.join(root, rel)
        if not os.path.isfile(path):
            errors.append("exemption path missing: %s" % rel)
            continue
        mk, covered, sourced, literal = scan_path(path)
        if reason.startswith("literal-tmp:"):
            detail = reason[len("literal-tmp:") :].strip()
            if not detail:
                errors.append("literal-tmp exemption needs a reason: %s" % rel)
            if rel in ALLOW:
                errors.append("literal-tmp exemption is in the frozen allow-list: %s" % rel)
            if not literal:
                errors.append("literal-tmp exemption has no literal /tmp mktemp: %s" % rel)
            continue
        if rel not in ALLOW:
            errors.append("exemption is not in the frozen allow-list: %s" % rel)
        if not mk:
            errors.append("exemption has no mktemp: %s" % rel)
        if covered or sourced:
            errors.append("exemption is not load-bearing: %s" % rel)
    return errors


def repo_failures(cleanup_exempt, literal_exempt):
    bad = []
    for base in ("tests", "tools"):
        for dirpath, _dirs, files in os.walk(os.path.join(root, base)):
            for name in files:
                if not name.endswith(".sh"):
                    continue
                path = os.path.join(dirpath, name)
                rel = os.path.relpath(path, root)
                mk, covered, sourced, literal = scan_path(path)
                if mk and not sourced and not covered and rel not in cleanup_exempt:
                    bad.append("no guaranteed cleanup: %s" % rel)
                if literal and rel not in literal_exempt:
                    bad.append("literal tmp mktemp: %s" % rel)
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
        mk, covered, sourced, _literal = scan_path(path)
        flagged = mk and not covered and not sourced
        if flagged != should_fail:
            cases.append(
                "%s: flagged=%s want_fail=%s" % (name, flagged, should_fail)
            )

    def add_lit(name, body, should_flag):
        path = write_mutant(name, body)
        _mk, _covered, _sourced, literal = scan_path(path)
        if literal != should_flag:
            cases.append(
                "%s: literal=%s want=%s" % (name, literal, should_flag)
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
    add_lit(
        "lit-tmp.sh",
        "#!/bin/sh\nset -eu\nd=$(mktemp -d /tmp/foo.XXXXXX)\n",
        True,
    )
    add_lit(
        "lit-var.sh",
        "#!/bin/sh\nset -eu\nd=$(mktemp -d /var/tmp/foo.XXXXXX)\n",
        True,
    )
    add_lit(
        "lit-p.sh",
        "#!/bin/sh\nset -eu\nd=$(mktemp -d -p /tmp foo.XXXXXX)\n",
        True,
    )
    add_lit(
        "lit-pvar.sh",
        "#!/bin/sh\nset -eu\nd=$(mktemp -d -p /var/tmp foo.XXXXXX)\n",
        True,
    )
    add_lit(
        "lit-quoted.sh",
        '#!/bin/sh\nset -eu\nd=$(mktemp -d "/tmp/foo.XXXXXX")\n',
        True,
    )
    add_lit(
        "lit-env.sh",
        '#!/bin/sh\nset -eu\nd=$(mktemp -d "${TMPDIR:-/tmp}/foo.XXXXXX")\n',
        False,
    )
    add_lit(
        "lit-penv.sh",
        '#!/bin/sh\nset -eu\nd=$(mktemp -d -p "${TMPDIR:-/tmp}" foo.XXXXXX)\n',
        False,
    )
    add_lit(
        "lit-comment.sh",
        "#!/bin/sh\n# d=$(mktemp -d /tmp/foo.XXXXXX)\nexit 0\n",
        False,
    )
    add_lit(
        "lit-heredoc.sh",
        "#!/bin/sh\ncat << 'EOF'\nd=$(mktemp -d /tmp/foo.XXXXXX)\nEOF\nexit 0\n",
        False,
    )
    add_lit(
        "lit-sourced.sh",
        "#!/bin/sh\nset -eu\n"
        "PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh\n"
        ". \"$PF_TMP_HELPER\"\n"
        "d=$(mktemp -d /tmp/foo.XXXXXX)\n",
        True,
    )
    add_lit(
        "lit-nested-heredoc.sh",
        "#!/bin/sh\nout=$(cat \"$(cat <<'EOF'\n"
        "d=$(mktemp -d /tmp/foo.XXXXXX)\n"
        "EOF\n"
        "\")\nexit 0\n",
        False,
    )
    add_lit(
        "lit-after-nested.sh",
        "#!/bin/sh\nout=$(cat \"$(cat <<'EOF'\n"
        "EOF\n"
        "\")\nd=$(mktemp -d /tmp/foo.XXXXXX)\n",
        True,
    )
    add_lit(
        "lit-quoted-cmd.sh",
        '#!/bin/sh\necho "$(mktemp -d /tmp/foo.XXXXXX)"\n',
        True,
    )
    for name in os.listdir(parent):
        os.remove(os.path.join(parent, name))
    return cases


def main():
    exempt_path = os.path.join(root, "tests/lib/tmp-audit-exempt.txt")
    rows = load_exempt(exempt_path)
    cleanup_exempt = set()
    literal_exempt = set()
    for rel, reason in rows:
        if reason.startswith("literal-tmp:"):
            literal_exempt.add(rel)
        else:
            cleanup_exempt.add(rel)
    errors = check_exempt(rows)
    if args[:1] == ["--file"]:
        if len(args) != 2:
            sys.exit("usage: test_tmp_audit.sh --file PATH")
        mk, covered, sourced, literal = scan_path(args[1])
        rel = os.path.relpath(args[1], root)
        cleanup_bad = mk and not covered and not sourced and rel not in cleanup_exempt
        literal_bad = literal and rel not in literal_exempt
        flagged = cleanup_bad or literal_bad
        print(
            "mk=%s covered=%s sourced=%s literal=%s flagged=%s"
            % (mk, covered, sourced, literal, flagged)
        )
        sys.exit(1 if flagged else 0)
    errors.extend(check_mutants())
    bad = repo_failures(cleanup_exempt, literal_exempt)
    for rel in bad:
        errors.append(rel)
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
