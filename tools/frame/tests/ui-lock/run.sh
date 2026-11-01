#!/bin/sh
# Host checks for the UI lock helpers in tools/frame/pf-standalone.proposed.sh.
# The device script has no /proc root override. This runner extracts the helpers
# and points the copy at a fake /proc. One case flocks a real temp file and
# compares ui_dev_tag to /proc/locks. It does not open /dev/fb0.
set -u
H=$(cd "$(dirname "$0")" && pwd)
PROP=$H/../../pf-standalone.proposed.sh
T=$(mktemp -d "${TMPDIR:-/tmp}/ui-lock.XXXXXX") || exit 1
RAW=$T/raw.sh
FAKE_SH=$T/fake.sh
FAKE=$T/proc
LOCK=$T/run/ui.lock
HB=$T/run/pf1007-ui.heartbeat
KILLLOG=$T/kills
LOG=$T/ui.log
pass=0
fail=0
py=0

cleanup() {
  if [ "$py" -gt 0 ]; then
    /bin/kill "$py" 2>/dev/null || true
    wait "$py" 2>/dev/null || true
  fi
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

awk '
  $0 == "# PF_UI_LOCK_BEGIN" { on = 1; next }
  $0 == "# PF_UI_LOCK_END" { on = 0 }
  on { print }
' "$PROP" > "$RAW"
if ! grep -q ui_lock_kill "$RAW"; then
  echo "FAIL extract helpers"
  exit 1
fi
if ! busybox ash -n "$RAW"; then
  echo "FAIL ash -n helpers"
  exit 1
fi

sed \
  -e "s|/proc/|${FAKE}/|g" \
  -e "s|/run/pf1007/ui.lock|${LOCK}|g" \
  -e "s|/run/pf1007/pf1007-ui.heartbeat|${HB}|g" \
  "$RAW" > "$FAKE_SH"

busybox ash -c '
. "$1"
ok=0
bad=0
check() {
  got=$(ui_dev_encode "$1" "$2")
  rc=$?
  if [ "$rc" -eq 0 ] && [ "$got" = "$3" ]; then
    ok=$((ok + 1))
  else
    bad=$((bad + 1))
    echo "encode $1 $2 -> rc=$rc got=${got:-} want=$3" >&2
  fi
}
check 66309 9 103:05:9
check 1114885 9 103:105:9
check 47 9 00:2f:9
check 2049 9 08:01:9
check 1048576 9 00:100:9
got=$(ui_dev_encode 2147483647 3)
rc=$?
if [ "$rc" -eq 0 ] && [ -n "$got" ]; then ok=$((ok + 1)); else bad=$((bad + 1)); echo "max dev failed rc=$rc got=${got:-}" >&2; fi
got=$(ui_dev_encode 2147483648 3)
rc=$?
if [ "$rc" -ne 0 ]; then ok=$((ok + 1)); else bad=$((bad + 1)); echo "oversize dev accepted $got" >&2; fi
echo "$ok $bad"
' _ "$RAW" > "$T/encode.out"
enc=$(cat "$T/encode.out")
enc_ok=${enc%% *}
enc_bad=${enc##* }
report "$enc_bad" "dev encode" "$enc"

: > "$T/real.lock"
python3 -c 'import fcntl,os,sys,time
fd=os.open(sys.argv[1], os.O_RDWR)
fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
time.sleep(30)
' "$T/real.lock" &
py=$!
i=0
tag=
while [ "$i" -lt 20 ]; do
  tag=$(busybox ash -c '. "$1"; ui_dev_tag "$2"' _ "$RAW" "$T/real.lock" 2>/dev/null || true)
  if [ -n "$tag" ] && grep -F " $py " /proc/locks | grep -F " $tag " >/dev/null; then
    break
  fi
  i=$((i + 1))
  sleep 0.1
done
if [ -n "$tag" ] && grep -F " $py " /proc/locks | grep -F " $tag " >/dev/null; then
  report 0 "real flock tag $tag"
else
  report 1 "real flock tag" "tag=${tag:-} pid=$py"
fi
/bin/kill "$py" 2>/dev/null || true
wait "$py" 2>/dev/null || true
py=0

busybox ash -c '
. "$1"
FAKE=$2
LOCK=$3
HB=$4
KILLLOG=$5
LOG=$6
pass=0
fail=0
report() {
  if [ "$1" -eq 0 ]; then
    pass=$((pass + 1))
    echo "ok   $2"
  else
    fail=$((fail + 1))
    echo "FAIL $2"
    if [ -n "${3:-}" ]; then
      printf "%s\n" "$3"
    fi
  fi
}
kill() { printf "%s\n" "$*" >> "$KILLLOG"; return 0; }
UP=1000.25
up() { printf "%s\n" "$UP"; }
setup_pid() {
  mkdir -p "$FAKE/$1"
  ln -sfn "$2" "$FAKE/$1/exe"
  printf "Name:\tx\nUid:\t%s\t%s\t%s\t%s\n" "$3" "$4" "$3" "$3" > "$FAKE/$1/status"
  printf "%s (name) S %s %s 0 0 0\n" "$1" "$5" "$6" > "$FAKE/$1/stat"
}
reset_case() {
  rm -rf "$FAKE"
  mkdir -p "$FAKE" "$(dirname "$LOCK")" "$(dirname "$HB")"
  : > "$KILLLOG"
  : > "$LOG"
  ui_child=
  ui_born=
  L=$LOG
  UID_=1007
}
killed() { grep -qx -- "-9 $1" "$KILLLOG"; }
no_kill() { [ ! -s "$KILLLOG" ]; }

reset_case
printf "pid=9999\n" > "$LOCK"
tag=$(ui_dev_tag "$LOCK") || { echo "FAIL tag"; exit 1; }
setup_pid 4242 /usr/bin/pf1007-ui 1007 1007 1 9
setup_pid 9999 /usr/bin/pf1007-ui 1007 1007 1 8
setup_pid 1111 /usr/bin/pf1007-ui 1007 1007 1 7
setup_pid 2222 /usr/bin/pf1007-ui 1007 1007 1 6
printf "%s\n" \
  "1: FLOCK  ADVISORY  WRITE 4242 $tag 0 EOF" \
  "2: POSIX  ADVISORY  WRITE 1111 $tag 0 EOF" \
  "3: -> FLOCK  ADVISORY  WRITE 2222 $tag 0 EOF" \
  > "$FAKE/locks"
ui_lock_kill
if killed 4242 && ! killed 9999 && ! killed 1111 && ! killed 2222; then
  report 0 "kill flock holder not pid= line"
else
  report 1 "kill flock holder not pid= line" "$(cat "$KILLLOG")"
fi

reset_case
printf "pid=4242\n" > "$LOCK"
tag=$(ui_dev_tag "$LOCK")
setup_pid 4242 /tmp/pf1007-ui 1007 1007 1 9
printf "%s\n" "1: FLOCK ADVISORY WRITE 4242 $tag 0 EOF" > "$FAKE/locks"
ui_lock_kill
if no_kill; then report 0 "wrong exe"; else report 1 "wrong exe" "$(cat "$KILLLOG")"; fi

reset_case
printf "pid=1\n" > "$LOCK"
tag=$(ui_dev_tag "$LOCK")
setup_pid 4242 "/usr/bin/pf1007-ui (deleted)" 1007 1007 1 9
printf "%s\n" "1: FLOCK ADVISORY WRITE 4242 $tag 0 EOF" > "$FAKE/locks"
ui_lock_kill
if killed 4242; then report 0 "deleted exact exe"; else report 1 "deleted exact exe" "$(cat "$KILLLOG")"; fi

reset_case
printf "pid=1\n" > "$LOCK"
tag=$(ui_dev_tag "$LOCK")
setup_pid 4242 "/tmp/pf1007-ui (deleted)" 1007 1007 1 9
printf "%s\n" "1: FLOCK ADVISORY WRITE 4242 $tag 0 EOF" > "$FAKE/locks"
ui_lock_kill
if no_kill; then report 0 "other deleted exe"; else report 1 "other deleted exe" "$(cat "$KILLLOG")"; fi

reset_case
printf "pid=1\n" > "$LOCK"
tag=$(ui_dev_tag "$LOCK")
setup_pid 4242 /usr/bin/pf1007-ui 0 1007 1 9
printf "%s\n" "1: FLOCK ADVISORY WRITE 4242 $tag 0 EOF" > "$FAKE/locks"
ui_lock_kill
if no_kill; then report 0 "wrong ruid"; else report 1 "wrong ruid" "$(cat "$KILLLOG")"; fi

reset_case
printf "pid=1\n" > "$LOCK"
tag=$(ui_dev_tag "$LOCK")
setup_pid 4242 /usr/bin/pf1007-ui 1007 0 1 9
printf "%s\n" "1: FLOCK ADVISORY WRITE 4242 $tag 0 EOF" > "$FAKE/locks"
ui_lock_kill
if killed 4242; then report 0 "ruid match euid differs"; else report 1 "ruid match euid differs" "$(cat "$KILLLOG")"; fi

reset_case
printf "pid=50\n" > "$LOCK"
tag=$(ui_dev_tag "$LOCK")
setup_pid 50 /usr/bin/pf1007-ui 1007 1007 1 3
setup_pid 60 /usr/bin/pf1007-ui 1007 1007 1 4
printf "%s\n" \
  "1: FLOCK ADVISORY WRITE 50 $tag 0 EOF" \
  "2: FLOCK ADVISORY WRITE 60 $tag 0 EOF" \
  > "$FAKE/locks"
ui_child=60
ui_lock_kill
if killed 60 && ! killed 50; then report 0 "prefer ui_child"; else report 1 "prefer ui_child" "$(cat "$KILLLOG")"; fi

reset_case
printf "pid=1\n" > "$LOCK"
tag=$(ui_dev_tag "$LOCK")
setup_pid 88 /usr/bin/pf1007-ui 1007 1007 1 3
setup_pid 4242 /usr/bin/pf1007-ui 1007 1007 50 15
setup_pid 50 /bin/su 1007 1007 77 15
setup_pid 77 /bin/su 0 0 1 4
printf "%s\n" \
  "1: FLOCK ADVISORY WRITE 88 $tag 0 EOF" \
  "2: FLOCK ADVISORY WRITE 4242 $tag 0 EOF" \
  > "$FAKE/locks"
ui_child=77
ui_lock_kill
if killed 4242 && ! killed 88; then report 0 "prefer descendant"; else report 1 "prefer descendant" "$(cat "$KILLLOG")"; fi

reset_case
printf "pid=1\n" > "$LOCK"
tag=$(ui_dev_tag "$LOCK")
setup_pid 70 /usr/bin/pf1007-ui 1007 1007 1 7
setup_pid 71 /usr/bin/pf1007-ui 1007 1007 1 42
setup_pid 80 /bin/su 0 0 1 42
printf "%s\n" \
  "1: FLOCK ADVISORY WRITE 70 $tag 0 EOF" \
  "2: FLOCK ADVISORY WRITE 71 $tag 0 EOF" \
  > "$FAKE/locks"
ui_child=80
ui_lock_kill
if killed 71 && ! killed 70; then report 0 "prefer pgrp"; else report 1 "prefer pgrp" "$(cat "$KILLLOG")"; fi

reset_case
printf "pid=1\n" > "$LOCK"
tag=$(ui_dev_tag "$LOCK")
setup_pid 4242 /usr/bin/pf1007-ui 1007 1007 1 9
printf "%s\n" "1: FLOCK ADVISORY WRITE 4242 $tag 0 EOF" > "$FAKE/locks"
ui_child=99999
ui_lock_kill
if killed 4242; then report 0 "kill when ui_child is someone else"; else report 1 "kill when ui_child is someone else" "$(cat "$KILLLOG")"; fi

reset_case
rm -f "$LOCK"
ln -s /tmp/ui-lock-not-followed "$LOCK"
setup_pid 4242 /usr/bin/pf1007-ui 1007 1007 1 9
printf "%s\n" "1: FLOCK ADVISORY WRITE 4242 00:01:1 0 EOF" > "$FAKE/locks"
ui_lock_kill
if no_kill; then report 0 "symlink lock"; else report 1 "symlink lock" "$(cat "$KILLLOG")"; fi

reset_case
printf "pid=1\n" > "$LOCK"
tag=$(ui_dev_tag "$LOCK")
setup_pid 4242 /usr/bin/pf1007-ui 1007 1007 1 9
printf "%s\n" "1: FLOCK ADVISORY WRITE 4242 $tag 0 EOF" > "$FAKE/locks"
(
  n=0
  readlink() {
    n=$((n + 1))
    if [ "$n" -le 2 ]; then
      echo /usr/bin/pf1007-ui
      return 0
    fi
    echo /bin/wrong
    return 0
  }
  ui_lock_kill
)
if no_kill; then report 0 "re-verify before kill"; else report 1 "re-verify before kill" "$(cat "$KILLLOG")"; fi

reset_case
UP=1000.10
printf "beat=1\nmono_ms=1\nboot_ms=1000000\n" > "$HB"
ui_born=0
if ui_beat_stale; then report 1 "fresh boot_ms ignores mono_ms"; else report 0 "fresh boot_ms ignores mono_ms"; fi

reset_case
UP=1000
printf "beat=1\nmono_ms=1\nboot_ms=970000\n" > "$HB"
ui_born=0
if ui_beat_stale; then report 1 "boot gap 30"; else report 0 "boot gap 30"; fi

reset_case
UP=1000
printf "beat=1\nmono_ms=1\nboot_ms=969000\n" > "$HB"
ui_born=0
if ui_beat_stale; then report 0 "boot gap 31"; else report 1 "boot gap 31"; fi

reset_case
UP=1000
rm -f "$HB"
ui_born=940
if ui_beat_stale; then report 1 "missing age 60"; else report 0 "missing age 60"; fi

reset_case
UP=1000
rm -f "$HB"
ui_born=881
if ui_beat_stale; then report 1 "missing age 119"; else report 0 "missing age 119"; fi

reset_case
UP=1000
rm -f "$HB"
ui_born=880
if ui_beat_stale; then report 0 "missing age 120"; else report 1 "missing age 120"; fi

reset_case
UP=1000
printf "beat=1\nmono_ms=1\n" > "$HB"
ui_born=940
if ui_beat_stale; then report 1 "no boot_ms age 60"; else report 0 "no boot_ms age 60"; fi

reset_case
UP=1000
printf "beat=1\nmono_ms=1\n" > "$HB"
ui_born=880
if ui_beat_stale; then report 0 "no boot_ms age 120"; else report 1 "no boot_ms age 120"; fi

echo "SUMMARY $pass $fail"
[ "$fail" -eq 0 ]
' _ "$FAKE_SH" "$FAKE" "$LOCK" "$HB" "$KILLLOG" "$LOG"
rc=$?
if [ "$rc" -eq 0 ]; then
  report 0 "kernel holder and heartbeat helpers"
else
  report 1 "kernel holder and heartbeat helpers"
fi

echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
