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

# Priv watcher: read /run/pf1007/priv-request as the UI user. These cases fail
# if the proposal opens that file with a root head, ignores the owner, accepts
# a file larger than 256 bytes, or passes a literal user name to su.
# reboot, poweroff, umount, mount, kill, pidof, and sync are stubs.
host_timeout=$(command -v timeout) || {
  echo "host timeout missing" >&2
  exit 1
}
STUB=$T/stub
mkdir -p "$STUB"
printf '#!/bin/sh\nexec %s "$@"\n' "$host_timeout" > "$STUB/timeout"
cat > "$STUB/su" << 'EOF'
#!/bin/sh
if [ -n "${SU_ARGV_FILE:-}" ]; then
  printf '%s\n' "$1" "$2" "$3" "$4" "$5" "$6" >> "$SU_ARGV_FILE"
fi
[ "$#" -eq 6 ] || exit 1
[ "$1" = -s ] || exit 1
[ "$2" = /bin/sh ] || exit 1
expect=${SU_EXPECT_USER:-pf1007}
[ "$3" = "$expect" ] || exit 1
[ "$4" = -c ] || exit 1
[ "$5" = 'exec head -c 256 -- "$0"' ] || exit 1
[ -n "${6:-}" ] || exit 1
if [ -n "${SU_FAIL:-}" ]; then
  exit 1
fi
exec /usr/bin/head -c 256 -- "$6"
EOF
for c in poweroff umount mount kill pidof sync; do
  cat > "$STUB/$c" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$T/log-$c"
exit 0
EOF
done
cat > "$STUB/reboot" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$REBOOT_LOG"
exit 0
EOF
chmod 755 "$STUB"/*

# $1 name  $2 mode: ok foreign oversize sufail wantuser
priv_case() {
  name=$1
  mode=$2
  sb=$T/priv-$mode
  rm -rf "$sb"
  mkdir -p "$sb"
  raw=$sb/raw
  body=$sb/body
  start=$(grep -n '# F10 (HOOKS.md "Privileged requests")' "$PROP" | head -n 1 | cut -d: -f1)
  [ -n "$start" ] || { report 1 "$name" "no priv section"; return; }
  end=$(awk -v s="$start" 'NR >= s + 0 && index($0, "done ) &") { print NR; exit }' "$PROP")
  [ -n "$end" ] || { report 1 "$name" "no priv end"; return; }
  sed -n "${start},${end}p" "$PROP" > "$raw"
  sed \
    -e "s#/run/pf1007-priv#$sb/privdir#g" \
    -e "s#/run/pf1007/priv-request#$sb/request#g" \
    -e "s#/run/pf1007/priv-ack#$sb/ack#g" \
    -e "s#/data/log/priv.log#$sb/priv.log#g" \
    -e "s#PASSWD=/etc/passwd#PASSWD=$sb/passwd#g" \
    "$raw" > "$body"
  if grep -qF '/run/pf1007' "$body" || grep -qF '/etc/passwd' "$body" || grep -qF '/data/log' "$body"; then
    report 1 "$name" "device path left in priv extract"
    return
  fi
  user=pf1007
  uid=$ME
  case $mode in
    foreign)
      uid=65534
      [ "$ME" = "$uid" ] && uid=65533
      ;;
    wantuser)
      user=frameui
      sed "s/WANT_USER=pf1007/WANT_USER=frameui/g" "$body" > "$body.user"
      mv "$body.user" "$body"
      if grep -qF 'WANT_USER=pf1007' "$body"; then
        report 1 "$name" "literal user left"
        return
      fi
      ;;
  esac
  printf '%s:x:%s:%s::/:/bin/false\n' "$user" "$uid" "$uid" > "$sb/passwd"
  if [ "$mode" = oversize ]; then
    awk 'BEGIN { printf "id=1\nverb=reboot\n"; for (i = 0; i < 240; i++) printf "x" }' > "$sb/request"
    sz=$(stat -c %s "$sb/request")
    [ "$sz" = 257 ] || { report 1 "$name" "size=$sz"; return; }
  else
    printf 'id=1\nverb=reboot\n' > "$sb/request"
  fi
  rm -f "$STUB/head"
  poison=
  case $mode in
    ok|wantuser)
      poison=$sb/poison.log
      : > "$poison"
      cat > "$STUB/head" << EOF
#!/bin/sh
echo direct >> "$poison"
exit 1
EOF
      chmod 755 "$STUB/head"
      ;;
  esac
  argv=$sb/argv
  rlog=$sb/reboot.log
  : > "$argv"
  : > "$rlog"
  {
    echo '#!/bin/sh'
    echo 'up() { printf "%s\n" 1; }'
    cat "$body"
    echo "echo \$! > \"$sb/pid\""
    echo 'i=0'
    echo "while [ \"\$i\" -lt 6 ]; do"
    echo "  if [ -s \"$rlog\" ]; then break; fi"
    echo '  sleep 1'
    echo '  i=$((i + 1))'
    echo 'done'
    echo "if [ -s \"$sb/pid\" ]; then /bin/kill \"\$(cat \"$sb/pid\")\" 2>/dev/null || true; fi"
  } > "$sb/run.sh"
  if ! sh -n "$sb/run.sh"; then
    report 1 "$name" "syntax"
    return
  fi
  sufail=
  [ "$mode" = sufail ] && sufail=1
  SU_ARGV_FILE=$argv SU_EXPECT_USER=$user SU_FAIL=$sufail REBOOT_LOG=$rlog \
    PATH="$STUB:/usr/bin:/bin" \
    "$host_timeout" 12 sh "$sb/run.sh" > "$sb/out" 2>&1 || true
  rm -f "$STUB/head"
  detail="reboot=$(cat "$rlog" 2>/dev/null) ack=$(cat "$sb/ack" 2>/dev/null) argv=$(cat "$argv" 2>/dev/null) log=$(cat "$sb/priv.log" 2>/dev/null)"
  case $mode in
    ok|wantuser)
      want_ack=$(printf 'id=1\nresult=ok\n')
      got_ack=$(cat "$sb/ack" 2>/dev/null || true)
      if [ "$(cat "$rlog")" != "-f" ] || [ "$got_ack" != "$want_ack" ]; then
        report 1 "$name" "$detail"
        return
      fi
      if [ -s "$poison" ]; then
        report 1 "$name" "root head: $detail"
        return
      fi
      if ! grep -qxF "$user" "$argv" || ! grep -qF 'exec head -c 256 -- "$0"' "$argv" || ! grep -qxF "$sb/request" "$argv"; then
        report 1 "$name" "su argv: $detail"
        return
      fi
      report 0 "$name"
      ;;
    foreign|oversize|sufail)
      if [ -s "$rlog" ] || [ -e "$sb/ack" ]; then
        report 1 "$name" "$detail"
        return
      fi
      report 0 "$name"
      ;;
    *)
      report 1 "$name" "bad mode"
      ;;
  esac
}

ME=$(id -u)
priv_case priv-reboot-via-su ok
priv_case priv-foreign-owner-ignored foreign
priv_case priv-oversize-ignored oversize
priv_case priv-su-fail-ignored sufail
priv_case priv-want-user wantuser

echo "reboot-f tests: $pass passed, $fail failed"
[ "$fail" -eq 0 ] && [ "$pass" -gt 0 ]
