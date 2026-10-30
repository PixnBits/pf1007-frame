#!/bin/sh
# List-level tests for tools/frame/cpio-order.sh. No gen_init_cpio.
# Each case runs under host sh/awk and under BusyBox sh/awk.
set -u
H=$(cd "$(dirname "$0")" && pwd)
TOOL=$H/../../cpio-order.sh
FIX=$H/fixtures
DOC=$H/../../CPIO-ORDER.md
WORK=${TMPDIR:-/tmp}/cpio-order-cases
rm -rf "$WORK"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
pass=0
fail=0

if ! command -v busybox >/dev/null 2>&1; then
  echo "FAIL busybox is required" >&2
  exit 1
fi
BB=$WORK/bb
mkdir -p "$BB"
for a in awk od tail mktemp cat rm; do
  ln -sf "$(command -v busybox)" "$BB/$a"
done

report() {
  if [ "$1" -eq 0 ]; then
    pass=$((pass + 1))
    printf 'ok   %s\n' "$2"
  else
    fail=$((fail + 1))
    printf 'FAIL %s\n' "$2"
  fi
}

show() {
  printf 'rc=%s\n' "$rc"
  if [ -s "$e" ]; then
    printf 'stderr:\n'
    cat "$e"
  fi
  if [ -s "$o" ]; then
    printf 'stdout:\n'
    cat "$o"
  fi
}

ord() {
  if [ "$ENG" = bb ]; then
    PATH="$BB:$PATH" busybox sh "$TOOL" "$@"
  else
    "$TOOL" "$@"
  fi
}

io() {
  o=$WORK/$ENG-$1.out
  e=$WORK/$ENG-$1.err
}

# Byte-identical success: stdout == file, empty stderr, exit 0.
same_file() {
  name=$1
  src=$2
  io "$name"
  ord "$src" >"$o" 2>"$e"
  rc=$?
  bad=0
  [ "$rc" -eq 0 ] || bad=1
  [ ! -s "$e" ] || bad=1
  cmp -s "$src" "$o" || bad=1
  report "$bad" "$ENG $name"
  if [ "$bad" -ne 0 ]; then
    show
    diff -u "$src" "$o" || true
  fi
}

# Success with expected stdout file.
match_out() {
  name=$1
  src=$2
  exp=$3
  shift 3
  io "$name"
  ord "$@" "$src" >"$o" 2>"$e"
  rc=$?
  bad=0
  [ "$rc" -eq 0 ] || bad=1
  [ ! -s "$e" ] || bad=1
  cmp -s "$exp" "$o" || bad=1
  report "$bad" "$ENG $name"
  if [ "$bad" -ne 0 ]; then
    show
    diff -u "$exp" "$o" || true
  fi
}

# Failure: exit want, stderr contains fixed string, stdout empty.
# Optional trailing args are extra tool flags before the input file.
want_err() {
  name=$1
  src=$2
  want=$3
  needle=$4
  shift 4
  io "$name"
  ord "$@" "$src" >"$o" 2>"$e"
  rc=$?
  bad=0
  [ "$rc" -eq "$want" ] || bad=1
  [ ! -s "$o" ] || bad=1
  grep -F -q -- "$needle" "$e" || bad=1
  report "$bad" "$ENG $name"
  if [ "$bad" -ne 0 ]; then
    show
    printf 'want rc=%s needle=%s\n' "$want" "$needle"
  fi
}

t_empty() {
  src=$WORK/empty.txt
  : > "$src"
  same_file empty "$src"
  printf '# only\n\n' > "$src"
  same_file comments-only "$src"
}

t_ordered() {
  src=$WORK/ordered.txt
  {
    printf '%s\n' '# kept'
    printf '\n'
    printf '%s\n' 'dir /bin 755 0 0'
    printf '%s\n' 'slink /bin/sh ../busybox 777 0 0'
    printf '%s\n' 'file /bin/busybox src/../busybox 755 0 0'
    printf '%s\n' 'dir /tmp 1777 0 0'
    printf '%s\n' 'pipe /tmp/fifo 644 0 0'
    printf '%s\n' 'sock /tmp/sock 644 0 0'
    printf '   \n'
    printf '%s\n' '# tail'
  } > "$src"
  same_file ordered "$src"
}

t_no_final_nl() {
  src=$WORK/no-nl.txt
  printf 'dir /a 755 0 0' > "$src"
  same_file no-final-nl "$src"
}

t_sample() {
  same_file sample-shaped "$FIX/sample-shaped.txt"
}

t_sample_stdin() {
  io sample-stdin
  ord < "$FIX/sample-shaped.txt" >"$o" 2>"$e"
  rc=$?
  bad=0
  [ "$rc" -eq 0 ] || bad=1
  [ ! -s "$e" ] || bad=1
  cmp -s "$FIX/sample-shaped.txt" "$o" || bad=1
  report "$bad" "$ENG sample-stdin"
  if [ "$bad" -ne 0 ]; then
    show
    diff -u "$FIX/sample-shaped.txt" "$o" || true
  fi
}

t_reorder() {
  src=$WORK/reorder-in.txt
  exp=$WORK/reorder-exp.txt
  {
    printf '%s\n' '# f'
    printf '%s\n' 'file /a/b loc 644 0 0'
    printf '\n'
    printf '%s\n' '# z'
    printf '%s\n' 'dir /z 755 0 0'
    printf '%s\n' '# a'
    printf '%s\n' 'dir /a 755 0 0'
  } > "$src"
  {
    printf '%s\n' '# a'
    printf '%s\n' 'dir /a 755 0 0'
    printf '%s\n' '# f'
    printf '%s\n' 'file /a/b loc 644 0 0'
    printf '\n'
    printf '%s\n' '# z'
    printf '%s\n' 'dir /z 755 0 0'
  } > "$exp"
  match_out reorder "$src" "$exp"
  io reorder-again
  ord "$src" >"$o" 2>"$e"
  rc=$?
  bad=0
  [ "$rc" -eq 0 ] || bad=1
  cmp -s "$WORK/$ENG-reorder.out" "$o" || bad=1
  report "$bad" "$ENG reorder-twice"
  if [ "$bad" -ne 0 ]; then
    show
  fi
}

t_deep() {
  src=$WORK/deep-in.txt
  exp=$WORK/deep-exp.txt
  cat > "$src" << 'EOF'
file /a/b/c/d loc 644 0 0
dir /a/b/c 755 0 0
dir /a/b 755 0 0
dir /a 755 0 0
EOF
  cat > "$exp" << 'EOF'
dir /a 755 0 0
dir /a/b 755 0 0
dir /a/b/c 755 0 0
file /a/b/c/d loc 644 0 0
EOF
  match_out deep "$src" "$exp"
}

t_hardlink() {
  src=$WORK/link-in.txt
  exp=$WORK/link-exp.txt
  cat > "$src" << 'EOF'
file /bin/busybox loc 755 0 0 /sbin/init
dir /sbin 755 0 0
dir /bin 755 0 0
EOF
  cat > "$exp" << 'EOF'
dir /sbin 755 0 0
dir /bin 755 0 0
file /bin/busybox loc 755 0 0 /sbin/init
EOF
  match_out hardlink "$src" "$exp"
}

t_add_parents() {
  src=$WORK/add-in.txt
  exp=$WORK/add-exp.txt
  cat > "$src" << 'EOF'
file /usr/lib/pf1007/pf1007-timeset src/t 4750 0 1007
dir /usr 755 0 0
EOF
  cat > "$exp" << 'EOF'
dir /usr 755 0 0
dir /usr/lib 0755 0 1007
dir /usr/lib/pf1007 0755 0 1007
file /usr/lib/pf1007/pf1007-timeset src/t 4750 0 1007
EOF
  match_out add-parents "$src" "$exp" --add-parents 0755 0 1007
}

t_missing() {
  src=$WORK/missing.txt
  printf '%s\n' 'file /usr/lib/pf1007/x src 644 0 0' > "$src"
  want_err missing "$src" 2 'missing parent /usr/lib/pf1007 for /usr/lib/pf1007/x'
  want_err missing-check "$src" 2 'missing parent /usr/lib/pf1007 for /usr/lib/pf1007/x' --check
}

t_dup() {
  src=$WORK/dup.txt
  cat > "$src" << 'EOF'
dir /a 755 0 0
dir /a 755 0 0
EOF
  want_err duplicate "$src" 2 'line 2: duplicate path /a'
}

t_dotdot() {
  src=$WORK/dotdot.txt
  printf '%s\n' 'dir /a/../b 755 0 0' > "$src"
  want_err dotdot "$src" 2 'invalid path /a/../b'
}

t_dot() {
  src=$WORK/dot.txt
  printf '%s\n' 'dir /a/./b 755 0 0' > "$src"
  want_err dot "$src" 2 'invalid path /a/./b'
}

t_relative() {
  src=$WORK/rel.txt
  printf '%s\n' 'dir a 755 0 0' > "$src"
  want_err relative "$src" 2 'relative path a'
  printf '%s\n' 'dir ../a 755 0 0' > "$src"
  want_err relative-dotdot "$src" 2 'relative path ../a'
}

t_slash() {
  src=$WORK/slash.txt
  printf '%s\n' 'dir /a/ 755 0 0' > "$src"
  want_err trailing-slash "$src" 2 'trailing slash /a/'
}

t_dslash() {
  src=$WORK/dslash.txt
  printf '%s\n' 'dir /a//b 755 0 0' > "$src"
  want_err double-slash "$src" 2 'invalid path /a//b'
}

t_file_parent() {
  src=$WORK/fparent.txt
  cat > "$src" << 'EOF'
file /a loc 644 0 0
file /a/b loc 644 0 0
EOF
  want_err file-parent "$src" 2 'parent /a is not a directory'
  cat > "$src" << 'EOF'
file /a/b loc 644 0 0
file /a loc 644 0 0
EOF
  want_err file-parent-later "$src" 2 'parent /a is not a directory'
}

t_fields() {
  src=$WORK/fields.txt
  printf '%s\n' 'dir /a 755 0' > "$src"
  want_err field-count "$src" 2 'wrong field count'
  printf '%s\n' 'nod /dev/null 666 0 0 c 1' > "$src"
  want_err field-count-nod "$src" 2 'wrong field count'
}

t_cr() {
  src=$WORK/cr.txt
  printf 'dir /a 755 0 0\r\n' > "$src"
  want_err cr "$src" 2 'line 1: control character'
}

t_tab() {
  src=$WORK/tab.txt
  printf 'dir\t/a 755 0 0\n' > "$src"
  want_err tab "$src" 2 'line 1: control character'
}

t_nul() {
  src=$WORK/nul.txt
  printf 'dir /a 755 0 0\0\n' > "$src"
  want_err nul "$src" 2 'line 1: control character'
}

t_unknown() {
  src=$WORK/unk.txt
  printf '%s\n' 'fifo /a 755 0 0' > "$src"
  want_err unknown "$src" 2 'unknown type fifo'
}

t_tail_comment() {
  src=$WORK/tail-in.txt
  exp=$WORK/tail-exp.txt
  cat > "$src" << 'EOF'
file /a/b loc 644 0 0
dir /a 755 0 0
# tail
EOF
  cat > "$exp" << 'EOF'
dir /a 755 0 0
file /a/b loc 644 0 0
# tail
EOF
  match_out tail-comment "$src" "$exp"
}

t_add_noop() {
  match_out add-noop "$FIX/sample-shaped.txt" "$FIX/sample-shaped.txt" --add-parents 755 0 0
}

t_check_good() {
  io check-good
  ord --check "$FIX/sample-shaped.txt" >"$o" 2>"$e"
  rc=$?
  bad=0
  [ "$rc" -eq 0 ] || bad=1
  [ ! -s "$e" ] || bad=1
  [ ! -s "$o" ] || bad=1
  report "$bad" "$ENG check-good"
  if [ "$bad" -ne 0 ]; then
    show
  fi
}

t_check_bad() {
  src=$WORK/check-bad.txt
  cat > "$src" << 'EOF'
file /a/b loc 644 0 0
dir /z 755 0 0
dir /a 755 0 0
EOF
  want_err check-bad "$src" 1 'line 1: before parent /a: file /a/b loc 644 0 0' --check
}

t_usage() {
  io usage-both
  ord --check --add-parents 755 0 0 "$FIX/sample-shaped.txt" >"$o" 2>"$e"
  rc=$?
  bad=0
  [ "$rc" -eq 2 ] || bad=1
  [ ! -s "$o" ] || bad=1
  grep -F -q -- '--check does not take --add-parents' "$e" || bad=1
  report "$bad" "$ENG check-and-add"
  if [ "$bad" -ne 0 ]; then
    show
  fi
  io usage-bad-mode
  ord --add-parents 789 0 0 "$FIX/sample-shaped.txt" >"$o" 2>"$e"
  rc=$?
  bad=0
  [ "$rc" -eq 2 ] || bad=1
  [ ! -s "$o" ] || bad=1
  grep -F -q -- 'bad --add-parents mode' "$e" || bad=1
  report "$bad" "$ENG bad-add-mode"
  if [ "$bad" -ne 0 ]; then
    show
  fi
}

t_hash() {
  sum=$(sha256sum "$TOOL" | awk '{print $1}')
  bad=0
  grep -F -q -- "$sum" "$DOC" || bad=1
  report "$bad" "$ENG sha256-doc"
  if [ "$bad" -ne 0 ]; then
    printf 'script %s\n' "$sum"
  fi
}

for ENG in host bb; do
  t_empty
  t_ordered
  t_no_final_nl
  t_sample
  t_sample_stdin
  t_reorder
  t_deep
  t_hardlink
  t_add_parents
  t_add_noop
  t_tail_comment
  t_missing
  t_dup
  t_dotdot
  t_dot
  t_relative
  t_slash
  t_dslash
  t_file_parent
  t_fields
  t_cr
  t_tab
  t_nul
  t_unknown
  t_check_good
  t_check_bad
  t_usage
  t_hash
done

printf '%s passed, %s failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
