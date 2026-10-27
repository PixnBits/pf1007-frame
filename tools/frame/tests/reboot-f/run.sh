#!/bin/sh
# Static check: reboot and poweroff commands in the stage2 proposal are
# `reboot -f` and `poweroff -f`, with sync on the same line or the line before.
# Comments, case labels (`reboot)`), and quoted strings are ignored.
# A plain reboot under this init does nothing on the device.
set -u
H=$(cd "$(dirname "$0")" && pwd)
PROP=$H/../../pf-standalone.proposed.sh
T=$(mktemp -d "${TMPDIR:-/tmp}/reboot-f.XXXXXX") || exit 1
fail=0
pass=0

cleanup() {
  rm -rf "$T"
}
trap cleanup EXIT INT TERM

report() {
  if [ "$1" -eq 0 ]; then
    pass=$((pass + 1))
    echo "ok   $2"
  else
    fail=$((fail + 1))
    echo "FAIL $2"
    if [ -n "${3:-}" ]; then
      printf '%s\n' "$3"
    fi
  fi
}

# Prints nothing and exits 0 when every command is `reboot -f` or `poweroff -f`
# with sync earlier on that line or on the immediately previous line.
# A comment or a blank line does not carry sync. Exit 1 lists violations.
check() {
  python3 - "$1" << 'PY'
import sys

def strip_code(line):
    out = []
    i = 0
    n = len(line)
    while i < n:
        c = line[i]
        if c == "#":
            break
        if c in "\"'":
            q = c
            i += 1
            while i < n and line[i] != q:
                if q == '"' and line[i] == "\\" and i + 1 < n:
                    i += 2
                    continue
                i += 1
            out.append(" ")
            if i < n and line[i] == q:
                i += 1
            continue
        out.append(c)
        i += 1
    return "".join(out)

SEPS = set(" \t;|&()")

def tokens(code):
    i = 0
    n = len(code)
    while i < n:
        if code[i] in SEPS or code[i].isspace():
            i += 1
            continue
        j = i
        while j < n and code[j] not in SEPS and not code[j].isspace():
            j += 1
        yield i, code[i:j]
        i = j

def has_sync(code, before=None):
    for pos, tok in tokens(code):
        if before is not None and pos >= before:
            break
        if tok == "sync":
            return True
    return False

def violations(path):
    lines = open(path, encoding="utf-8").read().splitlines()
    errs = []
    prev = None
    for n, raw in enumerate(lines, 1):
        if raw.strip() == "" or raw.lstrip().startswith("#"):
            code = None
        else:
            code = strip_code(raw)
        if code is not None:
            toks = list(tokens(code))
            for idx, (pos, tok) in enumerate(toks):
                if tok not in ("reboot", "poweroff"):
                    continue
                after = pos + len(tok)
                if after < len(code) and code[after] == ")":
                    continue
                nxt = toks[idx + 1][1] if idx + 1 < len(toks) else ""
                if nxt != "-f":
                    errs.append("%d: %s must be %s -f" % (n, tok, tok))
                    continue
                same = has_sync(code, before=pos)
                prior = prev is not None and has_sync(prev)
                if not same and not prior:
                    errs.append("%d: %s -f has no sync on this line or the line before" % (n, tok))
        prev = code
    return errs

errs = violations(sys.argv[1])
if errs:
    sys.stdout.write("\n".join(errs) + "\n")
    raise SystemExit(1)
PY
}

out=$T/out
if check "$PROP" > "$out" 2>&1; then
  report 0 proposed-reboot-poweroff-f
else
  report 1 proposed-reboot-poweroff-f "$(cat "$out")"
fi

cat > "$T/ok-forms.sh" << 'EOF'
# reboot
# poweroff -f
reboot)
poweroff)
echo "priv id=$ID reboot t=$(up)"
echo "ui failed 3 times in 60 s: reboot"
sync
reboot -f
sync; poweroff -f
echo "sync"; sync; reboot -f
EOF
if check "$T/ok-forms.sh" > "$out" 2>&1; then
  report 0 reboot-f-ignores-comments-labels-echo
else
  report 1 reboot-f-ignores-comments-labels-echo "$(cat "$out")"
fi

printf '%s\n' 'reboot' > "$T/plain.sh"
if check "$T/plain.sh" > "$out" 2>&1; then
  report 1 reboot-f-rejects-plain "checker accepted a plain reboot"
else
  report 0 reboot-f-rejects-plain
fi

printf '%s\n' 'reboot -f' > "$T/nosync.sh"
if check "$T/nosync.sh" > "$out" 2>&1; then
  report 1 reboot-f-rejects-without-sync "checker accepted reboot -f with no sync"
else
  report 0 reboot-f-rejects-without-sync
fi

printf '%s\n' 'sync' 'echo still' 'reboot -f' > "$T/not-prev.sh"
if check "$T/not-prev.sh" > "$out" 2>&1; then
  report 1 reboot-f-rejects-sync-not-on-previous "checker accepted sync two lines above"
else
  report 0 reboot-f-rejects-sync-not-on-previous
fi

printf '%s\n' 'echo "sync"' 'reboot -f' > "$T/echo-sync.sh"
if check "$T/echo-sync.sh" > "$out" 2>&1; then
  report 1 reboot-f-rejects-sync-inside-echo "checker counted sync inside an echo string"
else
  report 0 reboot-f-rejects-sync-inside-echo
fi

echo "reboot-f tests: $pass passed, $fail failed"
[ "$fail" -eq 0 ] && [ "$pass" -gt 0 ]
