#!/bin/sh
# Hermetic reapply-watcher tests. No network, no root, no real wpa_cli.
# For a watcher-section fragment: rewrite the fixed device paths into a temp sandbox,
# provide fake up/wst/wpa_cli/wpa-gen, touch the reapply file once, and assert.
# Placeholder names only. Nothing here is a real network.
set -u
H=$(cd "$(dirname "$0")" && pwd)
PROP=$H/../../pf-standalone-reapply.proposed.sh
CUR=$H/frame-current-section.sh
fail=0
pass=0
PIDS=
T=$(mktemp -d "${TMPDIR:-/tmp}/reapply.XXXXXX") || exit 1

cleanup() {
  for p in $PIDS; do
    kill "$p" 2>/dev/null
  done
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

if grep -qF 'reapply skip unchanged' "$PROP"; then report 1 proposed-no-unchanged-branch
else report 0 proposed-no-unchanged-branch; fi
if grep -qF 'rm -f "$C.prev"' "$PROP" || grep -qF 'cmp -s "$C.prev"' "$PROP"; then
  report 1 proposed-no-prev-snapshot
else
  report 0 proposed-no-prev-snapshot
fi
if grep -qF 'wpa-gen rc=2, previous config kept; no reconfigure' "$PROP"; then report 0 proposed-keeps-rc2
else report 1 proposed-keeps-rc2; fi
if grep -qF 'no usable network; live config kept' "$PROP"; then report 0 proposed-keeps-no-usable-network
else report 1 proposed-keeps-no-usable-network; fi
if grep -qF 'reapply skip connected' "$PROP"; then report 0 proposed-keeps-skip-connected
else report 1 proposed-keeps-skip-connected; fi
if grep -qF 'reapply skip unchanged' "$CUR"; then report 0 frame-fixture-has-unchanged-branch
else report 1 frame-fixture-has-unchanged-branch; fi

BIN=$T/bin
mkdir -p "$BIN"
cat > "$BIN/wpa_cli" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$CLI_LOG"
cmd=
for a in "$@"; do
  case $a in
    status|reconfigure|list_networks) cmd=$a ;;
  esac
done
case $cmd in
  status)
    if [ -n "${STATUS_FILE:-}" ] && [ -f "$STATUS_FILE" ]; then
      cat "$STATUS_FILE"
    fi
    ;;
  list_networks)
    if [ -n "${LIST_FILE:-}" ] && [ -f "$LIST_FILE" ]; then
      cat "$LIST_FILE"
    fi
    ;;
esac
exit 0
EOF
cat > "$BIN/wpa-gen" << 'EOF'
#!/bin/sh
if [ -n "${2:-}" ] && [ -n "${GEN_BODY:-}" ] && [ -f "$GEN_BODY" ]; then
  cp "$GEN_BODY" "$2"
fi
exit "${GEN_RC:-0}"
EOF
chmod 755 "$BIN/wpa_cli" "$BIN/wpa-gen"

# $1 dest  $2 placeholder name (quoted in the generated conf, as the watcher matches it)
write_net() {
  printf 'network={\n\tssid="%s"\n\tkey_mgmt=NONE\n}\n' "$2" > "$1"
}

rewrite() {
  sed \
    -e "s#/run/pf1007/wpa-reapply#$SB/wpa-reapply#g" \
    -e "s#/usr/lib/pf1007/wpa-gen.sh#$BIN/wpa-gen#g" \
    -e "s#/config/secrets/wifi.conf#$SB/wifi.conf#g" \
    -e "s#/run/wpa_supplicant/wlan0#$SB/wlan0#g" \
    -e "s#PATH=/usr/sbin:/usr/bin:/sbin:/bin#PATH=$BIN:/usr/sbin:/usr/bin:/sbin:/bin#g" \
    "$1" > "$SB/section.sh"
  leftover=/run/pf1007/wpa-reapply
  if grep -qF "$leftover" "$SB/section.sh" \
    || grep -qF /usr/lib/pf1007/wpa-gen.sh "$SB/section.sh" \
    || grep -qF /config/secrets/wifi.conf "$SB/section.sh" \
    || grep -qF /run/wpa_supplicant/wlan0 "$SB/section.sh" \
    || grep -qF 'PATH=/usr/sbin:/usr/bin:/sbin:/bin' "$SB/section.sh"; then
    return 1
  fi
  grep -qF "$BIN/wpa-gen" "$SB/section.sh" && grep -qF "$SB/wlan0" "$SB/section.sh"
}

# name section mode expect marker
# mode: drift, connected, rc2, changed, nonet
# expect: yes (reconfigure) or no
# marker: wifi.log text that must appear, or "-"
run_case() {
  name=$1
  section=$2
  mode=$3
  expect=$4
  marker=$5
  [ "$marker" = - ] && marker=
  SB=$(mktemp -d "$T/c.XXXXXX") || { report 1 "$name" "mktemp"; return; }
  why=
  : > "$SB/wifi.conf"
  : > "$SB/wpa-reapply"
  : > "$SB/cli.log"
  case $mode in
    drift)
      write_net "$SB/gen-body" placeholder-ssid
      cp "$SB/gen-body" "$SB/wpa.conf"
      cp "$SB/gen-body" "$SB/wpa.conf.prev"
      printf '%s\n' 'wpa_state=DISCONNECTED' > "$SB/status"
      # Live list lacks placeholder-ssid (removed or disabled at runtime).
      printf '%s\n' '0	placeholder-other	[DISABLED]' > "$SB/list_networks"
      GEN_RC=0
      ;;
    connected)
      write_net "$SB/old" placeholder-other
      write_net "$SB/gen-body" placeholder-ssid
      cp "$SB/old" "$SB/wpa.conf"
      cp "$SB/old" "$SB/wpa.conf.prev"
      printf '%s\n' 'wpa_state=COMPLETED' 'ssid=placeholder-ssid' > "$SB/status"
      printf '%s\n' '0	placeholder-ssid	[CURRENT]' > "$SB/list_networks"
      GEN_RC=0
      ;;
    rc2)
      write_net "$SB/old" placeholder-other
      write_net "$SB/gen-body" placeholder-ssid
      cp "$SB/old" "$SB/wpa.conf"
      cp "$SB/old" "$SB/wpa.conf.prev"
      printf '%s\n' 'wpa_state=DISCONNECTED' > "$SB/status"
      printf '%s\n' '0	placeholder-other	[DISABLED]' > "$SB/list_networks"
      GEN_RC=2
      ;;
    changed)
      write_net "$SB/old" placeholder-other
      write_net "$SB/gen-body" placeholder-ssid
      cp "$SB/old" "$SB/wpa.conf"
      cp "$SB/old" "$SB/wpa.conf.prev"
      printf '%s\n' 'wpa_state=DISCONNECTED' > "$SB/status"
      printf '%s\n' '0	placeholder-other	[DISABLED]' > "$SB/list_networks"
      GEN_RC=0
      ;;
    nonet)
      write_net "$SB/old" placeholder-other
      printf '%s\n' '# no network block' 'ap_scan=1' > "$SB/gen-body"
      cp "$SB/old" "$SB/wpa.conf"
      cp "$SB/old" "$SB/wpa.conf.prev"
      printf '%s\n' 'wpa_state=DISCONNECTED' > "$SB/status"
      printf '%s\n' '0	placeholder-other	[DISABLED]' > "$SB/list_networks"
      GEN_RC=0
      ;;
    *)
      report 1 "$name" "bad mode $mode"
      return
      ;;
  esac
  # POSIX sh cannot bind a unix socket. The inode only has to exist for [ -S ].
  if ! python3 -c 'import socket,sys; s=socket.socket(socket.AF_UNIX); s.bind(sys.argv[1])' "$SB/wlan0"; then
    report 1 "$name" "socket"
    return
  fi
  if ! [ -S "$SB/wlan0" ]; then
    report 1 "$name" "ctl is not a socket"
    return
  fi
  if ! rewrite "$section"; then
    report 1 "$name" "path rewrite"
    return
  fi
  {
    echo '#!/bin/sh'
    echo "W=$SB/wifi.log"
    echo "C=$SB/wpa.conf"
    # Monotonic so a second touch still clears the 5 s hold-off if the first was the L0 sample.
    echo "up() { n=\$(cat \"$SB/ticks\" 2>/dev/null || echo 0); n=\$((n + 10)); echo \"\$n\" > \"$SB/ticks\"; echo \"\$n\"; }"
    echo 'wst() { printf "wst %s\n" "$1" >> "$W"; }'
    echo '('
    cat "$SB/section.sh"
    echo "echo \$! > $SB/pid"
  } > "$SB/run.sh"
  if ! sh -n "$SB/run.sh"; then
    report 1 "$name" "syntax"
    return
  fi
  CLI_LOG=$SB/cli.log
  STATUS_FILE=$SB/status
  LIST_FILE=$SB/list_networks
  GEN_BODY=$SB/gen-body
  export CLI_LOG STATUS_FILE LIST_FILE GEN_BODY GEN_RC
  sh "$SB/run.sh" > "$SB/runner.out" 2>&1 || true
  pid=
  if [ -f "$SB/pid" ]; then
    pid=$(cat "$SB/pid")
    case $pid in
      ''|*[!0-9]*) pid= ;;
      *) PIDS="$PIDS $pid" ;;
    esac
  fi
  # L0 is sampled before the loop sleeps. Touch after that sample. A second touch covers
  # a start that sampled the first touch as L0. The wait stays inside ~8 s.
  sleep 1
  touch "$SB/wpa-reapply"
  i=0
  while [ "$i" -lt 8 ]; do
    if [ -f "$SB/wifi.log" ] && grep -q 'wpa-gen rc=' "$SB/wifi.log"; then
      break
    fi
    if [ "$i" -eq 2 ]; then
      touch "$SB/wpa-reapply"
    fi
    sleep 1
    i=$((i + 1))
  done
  # The decision (skip or reconfigure) is the next command after the rc line.
  sleep 1
  if [ -n "$pid" ]; then
    kill "$pid" 2>/dev/null
  fi
  want_rc=0
  [ "$mode" = rc2 ] && want_rc=2
  if ! [ -f "$SB/wifi.log" ] || ! grep -q "wpa-gen rc=$want_rc" "$SB/wifi.log"; then
    why="$why rc"
  fi
  if ! cmp -s "$SB/wpa.conf" "$SB/gen-body"; then
    why="$why gen-write"
  fi
  if ! grep -q 'status' "$SB/cli.log"; then
    why="$why no-status"
  fi
  if [ "$expect" = yes ]; then
    grep -q 'reconfigure' "$SB/cli.log" || why="$why no-reconfigure"
  else
    if grep -q 'reconfigure' "$SB/cli.log"; then
      why="$why reconfigure"
    fi
  fi
  if [ -n "$marker" ] && ! grep -qF "$marker" "$SB/wifi.log"; then
    why="$why marker"
  fi
  if [ "$mode" = drift ] && grep -qF 'placeholder-ssid' "$SB/list_networks"; then
    why="$why list-has-ssid"
  fi
  if [ -n "$why" ]; then
    detail=$(printf '%s\n' "why:$why" '--- wifi.log ---'; cat "$SB/wifi.log" 2>/dev/null; printf '%s\n' '--- cli ---'; cat "$SB/cli.log" 2>/dev/null; printf '%s\n' '--- runner ---'; cat "$SB/runner.out" 2>/dev/null)
    report 1 "$name" "$detail"
  else
    report 0 "$name"
  fi
}

run_case drift-reconfigure "$PROP" drift yes -
run_case connected-skip "$PROP" connected no "reapply skip connected"
run_case gen-rc2-no-reconfigure "$PROP" rc2 no "wpa-gen rc=2, previous config kept; no reconfigure"
run_case changed-reconfigure "$PROP" changed yes -
run_case no-usable-network-kept "$PROP" nonet no "no usable network; live config kept"
run_case frame-current-reproduces-skip "$CUR" drift no "reapply skip unchanged"

echo "reapply tests: $pass passed, $fail failed"
[ "$fail" -eq 0 ] && [ "$pass" -gt 0 ]
