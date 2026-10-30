#!/bin/sh
# Hermetic reapply-watcher tests. No network, no root, no real wpa_cli.
# For a watcher-section fragment: rewrite the fixed device paths into a temp sandbox,
# provide fake up/wst/wpa_cli/wpa-gen, touch the reapply file once, and assert.
# Placeholder names only. Nothing here is a real network.
set -u
# __fifo_case re-enters this script under `timeout 10` for the FIFO hang check.
ONLY=${1:-}
H=$(cd "$(dirname "$0")" && pwd)
ME=$(id -u)
PROP=$H/../../pf-standalone.proposed.sh
PIN=$H/../../pf-standalone-reapply.sh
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
  rm -f /tmp/pf-reapply.*
}
trap cleanup EXIT INT TERM

# The stage2 file also has the priv watcher and the UI supervisor.
# Checks and runs use the reapply watcher only: the marker comment
# through the first "done ) &".
watcher_section() {
  src=$1
  dest=$2
  start=$(grep -n '# reapply watcher' "$src" | head -n 1 | cut -d: -f1)
  [ -n "$start" ] || return 1
  end=$(awk -v s="$start" 'NR >= s + 0 && index($0, "done ) &") { print NR; exit }' "$src")
  [ -n "$end" ] || return 1
  sed -n "${start},${end}p" "$src" > "$dest"
}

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

if [ "$ONLY" != __fifo_case ]; then
SEC=$T/watcher.section
watcher_section "$PROP" "$SEC" || { echo "FAIL watcher-section extract"; exit 1; }
if grep -qF 'reapply skip unchanged' "$SEC"; then report 1 proposed-no-unchanged-branch
else report 0 proposed-no-unchanged-branch; fi
if grep -qF 'rm -f "$C.prev"' "$SEC" || grep -qF 'cmp -s "$C.prev"' "$SEC"; then
  report 1 proposed-no-prev-snapshot
else
  report 0 proposed-no-prev-snapshot
fi
if grep -qF 'wpa-gen rc=2, previous config kept; no reconfigure' "$SEC"; then report 0 proposed-keeps-rc2
else report 1 proposed-keeps-rc2; fi
if grep -qF 'no usable network; live config kept' "$SEC"; then report 0 proposed-keeps-no-usable-network
else report 1 proposed-keeps-no-usable-network; fi
if grep -qF 'wc_empty' "$SEC" \
  && grep -qF 'reapply: wifi.conf invalid; live config kept' "$SEC" \
  && grep -qF 'reapply: wpa-gen rc=$GR; live config kept' "$SEC" \
  && grep -qF 'wpa_cli -p /run/wpa_supplicant -i wlan0 reconfigure >> "$W" 2>&1' "$SEC" \
  && ! grep -qF "printf '%s\\n' \"\$er\"" "$SEC"; then
  report 0 proposed-keeps-wc-empty
else
  report 1 proposed-keeps-wc-empty
fi
if grep -qF 'reapply skip requested-connected' "$SEC"; then report 0 proposed-keeps-skip-requested-connected
else report 1 proposed-keeps-skip-requested-connected; fi
if grep -q 'select_network' "$SEC"; then report 1 proposed-no-select-network
else report 0 proposed-no-select-network; fi
# The old skip interpolated the SSID into a fixed-string grep. That matched a longer name.
if grep -qF 'grep -qF "ssid=' "$SEC"; then report 1 proposed-no-ssid-grep
else report 0 proposed-no-ssid-grep; fi
if grep -qF 'reapply skip unchanged' "$CUR"; then report 0 frame-fixture-has-unchanged-branch
else report 1 frame-fixture-has-unchanged-branch; fi
if grep -qF '[ -f "$R" ] && [ ! -L "$R" ]' "$SEC" \
  && ! grep -qF 'timeout 2 head -c 128 "$R"' "$SEC" \
  && ! grep -qF 'timeout 2 head -c 129 "$R"' "$SEC"; then
  report 0 proposed-bounded-marker-read
else
  report 1 proposed-bounded-marker-read
fi
# The -c string is a fixed literal. The user is "$WANT_USER" and the path is
# "$R", both arguments, neither interpolated into -c.
if grep -qF "su -s /bin/sh \"\$WANT_USER\" -c 'exec head -c 129 -- \"\$0\"' \"\$R\"" "$PROP" \
  && ! grep -qF "su -s /bin/sh pf1007 -c" "$PROP"; then
  report 0 proposed-su-c-literal
else
  report 1 proposed-su-c-literal
fi
# No create/append under /run/pf1007. No mktemp and no /tmp path. The only
# file redirection is the "$W" log append. /dev/null and fd dups are not
# files the watcher creates. The priv watcher later in the stage2 file is
# out of scope: it writes priv-ack under /run/pf1007.
audit_why=
if grep -E '(>>|>)[[:space:]]*"\$R"' "$SEC" >/dev/null \
  || grep -E '(>>|>)[[:space:]]*\$R([^A-Za-z0-9_]|$)' "$SEC" >/dev/null; then
  audit_why="$audit_why redir-R"
fi
audit_bad=$(awk '
  /^[[:space:]]*#/ { next }
  index($0, "/run/pf1007/") {
    if (index($0, "R=/run/pf1007/wpa-reapply")) next
    print
  }
' "$SEC")
if [ -n "$audit_bad" ]; then
  audit_why="$audit_why path"
fi
if grep -q 'mktemp' "$SEC"; then
  audit_why="$audit_why mktemp"
fi
if grep -qF '/tmp' "$SEC"; then
  audit_why="$audit_why tmp"
fi
audit_redir=$(awk '
  /^[[:space:]]*#/ { next }
  {
    s = $0
    gsub(/>>[[:space:]]*"\$W"/, "", s)
    gsub(/>&2/, "", s)
    gsub(/2>&1/, "", s)
    gsub(/[0-9]*>\/dev\/null/, "", s)
    if (index(s, ">") != 0) print
  }
' "$SEC")
if [ -n "$audit_redir" ]; then
  audit_why="$audit_why redir"
fi
if [ -n "$audit_why" ]; then
  report 1 watcher-no-run-pf1007-write "$audit_why"
else
  report 0 watcher-no-run-pf1007-write
fi
fi

BIN=$T/bin
mkdir -p "$BIN"
cat > "$BIN/wpa_cli" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$CLI_LOG"
cmd=
expect_id=0
expect_field=0
rmall=0
netid=
field=
for a in "$@"; do
  if [ "$expect_id" = 1 ]; then
    netid=$a
    expect_id=0
    expect_field=1
    continue
  fi
  if [ "$expect_field" = 1 ]; then
    field=$a
    expect_field=0
    continue
  fi
  case $a in
    status|reconfigure|list_networks|remove_network) cmd=$a ;;
    all) [ "$cmd" = remove_network ] && rmall=1 ;;
    get_network|select_network) cmd=$a; expect_id=1 ;;
  esac
done
case $cmd in
  status)
    if [ -n "${STATUS_FILE:-}" ] && [ -f "$STATUS_FILE" ]; then
      cat "$STATUS_FILE"
    fi
    ;;
  reconfigure)
    # Non-empty RECONF_FAIL, or an existing RECONF_FAIL_FILE, replies FAIL.
    if [ -n "${RECONF_FAIL:-}" ] || { [ -n "${RECONF_FAIL_FILE:-}" ] && [ -f "$RECONF_FAIL_FILE" ]; }; then
      printf '%s\n' FAIL
    else
      if [ -n "${NETS_DIR:-}" ]; then
        : > "$NETS_DIR/disabled"
      elif [ -z "${RECONF_STUCK:-}" ] && [ -n "${LIST_FILE:-}" ]; then
        printf '%s\n' 'network id / ssid / bssid / flags' '# list-sentinel' > "$LIST_FILE"
      fi
      printf '%s\n' OK
    fi
    ;;
  list_networks)
    if [ -n "${LIST_FILE:-}" ] && [ -f "$LIST_FILE" ]; then
      cat "$LIST_FILE"
    fi
    ;;
  remove_network)
    if [ "$rmall" = 1 ]; then
      if [ -n "${LIST_FILE:-}" ]; then
        printf '%s\n' 'network id / ssid / bssid / flags' '# list-sentinel' > "$LIST_FILE"
      fi
      printf '%s\n' OK
    fi
    ;;
  get_network)
    # Quoted text or bare hex, as written. No extra quoting.
    if [ "$field" = ssid ] && [ -n "$netid" ] && [ -n "${NETS_DIR:-}" ] && [ -f "$NETS_DIR/$netid" ]; then
      cat "$NETS_DIR/$netid"
    elif [ "$field" = ssid ] && [ -n "$netid" ] && [ -n "${GET_SSID_FILE:-}" ] && [ -f "$GET_SSID_FILE" ]; then
      cat "$GET_SSID_FILE"
    fi
    ;;
  select_network)
    if [ -n "${NETS_DIR:-}" ] && [ -n "$netid" ]; then
      printf '%s\n' "$netid" >> "$NETS_DIR/selected"
      : > "$NETS_DIR/disabled"
      if [ -n "${LIST_FILE:-}" ] && [ -f "$LIST_FILE" ]; then
        while IFS= read -r line || [ -n "$line" ]; do
          case $line in
            [0-9]*)
              lid=${line%%[!0-9]*}
              tail=${line#"$lid"}
              okid=1
              if [ -n "$tail" ]; then
                c=${tail%"${tail#?}"}
                oc=$(printf '%s' "$c" | od -An -tu1)
                oc=$(printf '%s' "$oc" | tr -d ' ')
                case $oc in
                  32|9) ;;
                  *) okid= ;;
                esac
              fi
              if [ -n "$okid" ] && [ "$lid" != "$netid" ]; then
                printf '%s\n' "$lid" >> "$NETS_DIR/disabled"
              fi
              ;;
          esac
        done < "$LIST_FILE"
      fi
    fi
    printf '%s\n' OK
    ;;
esac
exit 0
EOF
cat > "$BIN/wpa-gen" << 'EOF'
#!/bin/sh
if [ -n "${GEN_REAL:-}" ]; then
  exec "$GEN_REAL" "$@"
fi
if [ -n "${2:-}" ] && [ -n "${GEN_BODY:-}" ] && [ -f "$GEN_BODY" ]; then
  cp "$GEN_BODY" "$2"
fi
exit "${GEN_RC:-0}"
EOF
# Watcher PATH puts $BIN first. Provide host coreutils `timeout SECS PROG ARGS`.
host_timeout=$(command -v timeout) || {
  echo "host timeout missing" >&2
  exit 1
}
printf '#!/bin/sh\nexec %s "$@"\n' "$host_timeout" > "$BIN/timeout"
# Stub su: argv is -s /bin/sh <user> -c '<literal>' <path>.
# The user defaults to pf1007. SU_EXPECT_USER overrides it. The read uses
# /usr/bin/head so a poison head on PATH is not the read.
cat > "$BIN/su" << 'EOF'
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
[ -n "$6" ] || exit 1
if [ -n "${SU_FAIL:-}" ]; then
  exit 1
fi
case "$5" in
  'exec head -c 129 -- "$0"') exec /usr/bin/head -c 129 -- "$6" ;;
  'exec head -c 8 -- "$0"') exec /usr/bin/head -c 8 -- "$6" ;;
  *) exit 1 ;;
esac
EOF
chmod 755 "$BIN/wpa_cli" "$BIN/wpa-gen" "$BIN/timeout" "$BIN/su"
# Direct read_req callers inherit this PATH. The watcher section sets its own.
export PATH="$BIN:$PATH"

# Change the mtime stat will report. Host stat may follow a symlink or not.
bump_r() {
  if [ -L "$1" ]; then
    touch -h "$1"
  fi
  touch "$1"
}

# $1 dest  $2 placeholder name (quoted in the generated conf so a network= block exists)
write_net() {
  printf 'network={\n\tssid="%s"\n\tkey_mgmt=NONE\n}\n' "$2" > "$1"
}

# Same encoding the watcher uses for a quoted get_network value.
hex_of() {
  printf '%s' "$1" | od -An -v -tx1 | tr -d ' \n' | tr 'A-F' 'a-f'
}

rewrite() {
  # Run the watcher only. The stage2 file continues with the priv watcher.
  watcher_section "$1" "$SB/section.raw" || return 1
  sed \
    -e "s#/run/pf1007/wpa-reapply#$SB/wpa-reapply#g" \
    -e "s#/usr/lib/pf1007/wpa-gen.sh#$BIN/wpa-gen#g" \
    -e "s#/config/secrets/wifi.conf#$SB/wifi.conf#g" \
    -e "s#/run/wpa_supplicant/wlan0#$SB/wlan0#g" \
    -e "s#/run/wpa/wpa.conf.new#$SB/runwpa/wpa.conf.new#g" \
    -e "s#PATH=/usr/sbin:/usr/bin:/sbin:/bin#PATH=$BIN:/usr/sbin:/usr/bin:/sbin:/bin#g" \
    -e "s#PASSWD=/etc/passwd#PASSWD=$SB/passwd#g" \
    "$SB/section.raw" > "$SB/section.sh"
  if grep -qF '/run/wpa/wpa.conf.new' "$SB/section.raw"; then
    mkdir -p "$SB/runwpa"
    chmod 700 "$SB/runwpa"
    if grep -qF '/run/wpa/wpa.conf.new' "$SB/section.sh"; then
      return 1
    fi
  fi
  leftover=/run/pf1007/wpa-reapply
  if grep -qF "$leftover" "$SB/section.sh" \
    || grep -qF /usr/lib/pf1007/wpa-gen.sh "$SB/section.sh" \
    || grep -qF /config/secrets/wifi.conf "$SB/section.sh" \
    || grep -qF /run/wpa_supplicant/wlan0 "$SB/section.sh" \
    || grep -qF 'PATH=/usr/sbin:/usr/bin:/sbin:/bin' "$SB/section.sh"; then
    return 1
  fi
  if grep -q 'PASSWD=/etc/passwd' "$1"; then
    grep -qF "PASSWD=$SB/passwd" "$SB/section.sh" || return 1
    grep -q 'PASSWD=/etc/passwd' "$SB/section.sh" && return 1
  fi
  grep -qF "$BIN/wpa-gen" "$SB/section.sh" && grep -qF "$SB/wlan0" "$SB/section.sh"
}

# name section mode expect logmark [reapply_bytes|-] [get_network_bytes|-] [conf_ssid] [status_ssid] [rkind]
# mode: drift, link, rc2, changed, nonet, empty-stuck, empty-fail, rc1, rc3, rc1-real, rc1-net, rc1-missing,
#   wc-bad, wc-skip, wc-missing, wc-bare, wc-foreign, rc3-real
# expect: yes (reconfigure) or no
# logmark: wifi.log text that must appear, or "-"
# reapply_bytes: exact wpa-reapply contents, or "-" for an empty file
# get_network_bytes: exact get_network ssid stdout (quoted text or bare hex), or "-"
# conf_ssid / status_ssid: used by mode link. status_ssid is the text ssid= line.
# rkind: file (default), fifo (no writer), symlink (reb is the target's bytes),
# dir, nul (embedded NUL that would be valid hex if stripped), foreign
# (passwd uid is not the file owner; the file is not chowned), nopasswd
# (PASSWD path is missing), or nouser (passwd has no pf1007 entry).
run_case() {
  name=$1
  section=$2
  mode=$3
  expect=$4
  logmark=$5
  reb=${6--}
  getb=${7--}
  unset NETS_DIR
  [ "$logmark" = - ] && logmark=
  SB=$(mktemp -d "$T/c.XXXXXX") || { report 1 "$name" "mktemp"; return; }
  why=
  # Default: pf1007 is this user, so a marker we create is the UI user's.
  printf 'pf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$SB/passwd"
  : > "$SB/wifi.conf"
  : > "$SB/wpa-reapply"
  : > "$SB/cli.log"
  RECONF_FAIL=
  RECONF_FAIL_FILE=
  RECONF_STUCK=
  unset GEN_REAL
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
    link)
      cssid=${8:-netA}
      ssid_text=${9:-$cssid}
      write_net "$SB/old" placeholder-other
      write_net "$SB/gen-body" "$cssid"
      cp "$SB/old" "$SB/wpa.conf"
      cp "$SB/old" "$SB/wpa.conf.prev"
      {
        printf '%s\n' 'wpa_state=COMPLETED' 'id=0'
        printf 'ssid=%s\n' "$ssid_text"
      } > "$SB/status"
      printf '0\t%s\t[CURRENT]\n' "$ssid_text" > "$SB/list_networks"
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
    nonet|empty-stuck|empty-fail|rc1|rc3)
      # wifi.conf is exactly v=1. wpa-gen publishes a header with no network= block.
      write_net "$SB/old" placeholder-other
      printf 'v=1\n' > "$SB/wifi.conf"
      printf '%s\n' 'ap_scan=1' '#wpa-gen 0 0' > "$SB/gen-body"
      cp "$SB/old" "$SB/wpa.conf"
      cp "$SB/old" "$SB/wpa.conf.prev"
      printf '%s\n' 'wpa_state=DISCONNECTED' > "$SB/status"
      printf '%s\n' 'network id / ssid / bssid / flags' '# list-sentinel' '0	placeholder-other	[DISABLED]' > "$SB/list_networks"
      GEN_RC=0
      case $mode in
        empty-stuck) RECONF_STUCK=1 ;;
        empty-fail)
          RECONF_FAIL_FILE=$SB/reconf-fail
          : > "$RECONF_FAIL_FILE"
          ;;
        rc1)
          GEN_RC=1
          printf '%s\n' 'ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007' 'country=US' 'ap_scan=1' > "$SB/gen-body"
          ;;
        rc3) GEN_RC=3 ;;
      esac
      ;;
    rc1-real)
      # Real tools/frame/wpa-gen.sh, zero-byte wifi.conf. Not root, so PASSWD/DIR_UID match this uid
      # (same substitution as the wpa-gen suite). The parser and refuse path are the repo file.
      write_net "$SB/old" placeholder-other
      chmod 600 "$SB/wifi.conf"
      printf '%s\n' 'ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007' 'country=US' 'ap_scan=1' > "$SB/gen-body"
      cp "$SB/old" "$SB/wpa.conf"
      cp "$SB/old" "$SB/wpa.conf.prev"
      # Mode 666 is group/other-writable, so this output is not trusted. refuse replaces it
      # with the header-only config. chmod so this does not depend on the caller's umask.
      # wpa-gen's trusted-keep checks stay in the wpa-gen suite. rc1-net covers a kept
      # network= block; the watcher does not reconfigure on rc=1.
      chmod 666 "$SB/wpa.conf"
      printf '%s\n' 'wpa_state=DISCONNECTED' > "$SB/status"
      printf '%s\n' 'network id / ssid / bssid / flags' '# list-sentinel' '0	placeholder-other	[DISABLED]' > "$SB/list_networks"
      printf 'root:x:0:0::/:/bin/sh\npf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$SB/passwd"
      sed "s#^PASSWD=/etc/passwd; WANT_USER=pf1007; DIR_UID=0;#PASSWD=$SB/passwd; WANT_USER=pf1007; DIR_UID=$ME;#" \
        "$H/../../wpa-gen.sh" > "$SB/wpa-gen-real" || { report 1 "$name" "sed"; return; }
      grep -qF "PASSWD=$SB/passwd; WANT_USER=pf1007; DIR_UID=$ME;" "$SB/wpa-gen-real" \
        || { report 1 "$name" "subst"; return; }
      chmod 700 "$SB/wpa-gen-real"
      GEN_REAL=$SB/wpa-gen-real
      GEN_RC=0
      ;;
    rc1-net)
      # Fake exits 1 and does not write. $C keeps the network= block (trusted previous output).
      write_net "$SB/old" placeholder-other
      cp "$SB/old" "$SB/wpa.conf"
      rm -f "$SB/gen-body"
      printf '%s\n' 'wpa_state=DISCONNECTED' > "$SB/status"
      printf '%s\n' 'network id / ssid / bssid / flags' '# list-sentinel' '0	placeholder-other	[DISABLED]' > "$SB/list_networks"
      GEN_RC=1
      ;;
    rc1-missing)
      # $C is absent before the run. The fake writes nothing, so it stays absent.
      rm -f "$SB/wpa.conf" "$SB/gen-body"
      printf '%s\n' 'wpa_state=DISCONNECTED' > "$SB/status"
      printf '%s\n' 'network id / ssid / bssid / flags' '# list-sentinel' '0	placeholder-other	[DISABLED]' > "$SB/list_networks"
      GEN_RC=1
      ;;
    wc-bad|wc-skip|wc-missing|wc-bare|wc-foreign)
      # Fake returns 0 and writes a header with no network= block. wc_empty decides.
      write_net "$SB/old" placeholder-other
      printf '%s\n' 'ap_scan=1' '#wpa-gen 0 0' > "$SB/gen-body"
      cp "$SB/old" "$SB/wpa.conf"
      cp "$SB/old" "$SB/wpa.conf.prev"
      printf '%s\n' 'wpa_state=DISCONNECTED' > "$SB/status"
      printf '%s\n' 'network id / ssid / bssid / flags' '# list-sentinel' '0	placeholder-other	[DISABLED]' > "$SB/list_networks"
      GEN_RC=0
      case $mode in
        wc-bad) printf 'v=1\n\n' > "$SB/wifi.conf" ;;
        wc-skip) printf 'v=1\nnetwork\nssid_hex=00\nkey_mgmt=NONE\nextra=1\n' > "$SB/wifi.conf" ;;
        wc-missing) rm -f "$SB/wifi.conf" ;;
        wc-bare) printf 'v=1' > "$SB/wifi.conf" ;;
        wc-foreign)
          printf 'v=1' > "$SB/wifi.conf"
          ouid=65534
          [ "$ME" = "$ouid" ] && ouid=65533
          printf 'pf1007:x:%s:%s::/:/bin/false\n' "$ouid" "$ouid" > "$SB/passwd"
          ;;
      esac
      ;;
    rc3-real)
      # Real tools/frame/wpa-gen.sh. The only block has an unknown line, so it exits 3
      # and writes a header with no network= block. ssid_hex is pf1007-lab.
      write_net "$SB/old" placeholder-other
      printf 'v=1\nnetwork\nssid_hex=7066313030372d6c6162\nkey_mgmt=NONE\nextra=1\n' > "$SB/wifi.conf"
      chmod 600 "$SB/wifi.conf"
      printf '%s\n' 'ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007' 'country=US' 'ap_scan=1' '#wpa-gen 0 1' > "$SB/gen-body"
      cp "$SB/old" "$SB/wpa.conf"
      cp "$SB/old" "$SB/wpa.conf.prev"
      chmod 666 "$SB/wpa.conf"
      printf '%s\n' 'wpa_state=DISCONNECTED' > "$SB/status"
      printf '%s\n' 'network id / ssid / bssid / flags' '# list-sentinel' '0	placeholder-other	[DISABLED]' > "$SB/list_networks"
      printf 'root:x:0:0::/:/bin/sh\npf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$SB/passwd"
      sed "s#^PASSWD=/etc/passwd; WANT_USER=pf1007; DIR_UID=0;#PASSWD=$SB/passwd; WANT_USER=pf1007; DIR_UID=$ME;#" \
        "$H/../../wpa-gen.sh" > "$SB/wpa-gen-real" || { report 1 "$name" "sed"; return; }
      grep -qF "PASSWD=$SB/passwd; WANT_USER=pf1007; DIR_UID=$ME;" "$SB/wpa-gen-real" \
        || { report 1 "$name" "subst"; return; }
      chmod 700 "$SB/wpa-gen-real"
      GEN_REAL=$SB/wpa-gen-real
      GEN_RC=0
      ;;
    *)
      report 1 "$name" "bad mode $mode"
      return
      ;;
  esac
  if [ "$reb" != - ]; then
    printf '%s' "$reb" > "$SB/wpa-reapply"
  fi
  rkind=${10:-file}
  case $rkind in
    file) ;;
    fifo)
      rm -f "$SB/wpa-reapply"
      if ! mkfifo "$SB/wpa-reapply"; then
        report 1 "$name" "mkfifo"
        return
      fi
      ;;
    dir)
      rm -f "$SB/wpa-reapply"
      if ! mkdir "$SB/wpa-reapply"; then
        report 1 "$name" "mkdir"
        return
      fi
      ;;
    symlink)
      if ! mv "$SB/wpa-reapply" "$SB/marker-target"; then
        report 1 "$name" "mv"
        return
      fi
      if ! ln -s "$SB/marker-target" "$SB/wpa-reapply"; then
        report 1 "$name" "symlink"
        return
      fi
      ;;
    nul)
      # First two hex digits, a NUL, then the rest. Stripping the NUL yields
      # ssid_hex=<live hex>, which must not be accepted.
      awk -v hex="$ha" 'BEGIN { printf "ssid_hex=%s%c%s\n", substr(hex,1,2), 0, substr(hex,3) }' \
        > "$SB/wpa-reapply" || { report 1 "$name" "nul-write"; return; }
      raw=$(od -An -tx1 -v "$SB/wpa-reapply" | tr -d ' \n')
      case $raw in
        *00*) ;;
        *) report 1 "$name" "no-nul"; return ;;
      esac
      stripped=$(tr -d '\000' < "$SB/wpa-reapply")
      [ "$stripped" = "ssid_hex=$ha" ] || { report 1 "$name" "nul-strip"; return; }
      ;;
    foreign)
      ouid=65534
      [ "$ME" = "$ouid" ] && ouid=65533
      printf 'pf1007:x:%s:%s::/:/bin/false\n' "$ouid" "$ouid" > "$SB/passwd"
      ;;
    nopasswd)
      rm -f "$SB/passwd"
      ;;
    nouser)
      printf 'root:x:0:0::/:/bin/sh\nother:x:65534:65534::/:/bin/false\n' > "$SB/passwd"
      ;;
    *)
      report 1 "$name" "bad rkind $rkind"
      return
      ;;
  esac
  unset GET_SSID_FILE
  if [ "$getb" != - ]; then
    printf '%s' "$getb" > "$SB/get_ssid"
    GET_SSID_FILE=$SB/get_ssid
    export GET_SSID_FILE
  fi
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
    # act_check is the wpa-action supervisor, defined outside this extract.
    echo 'act_check() { :; }'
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
  export CLI_LOG STATUS_FILE LIST_FILE GEN_BODY GEN_RC RECONF_FAIL RECONF_FAIL_FILE RECONF_STUCK
  if [ -n "${GEN_REAL:-}" ]; then export GEN_REAL; fi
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
  # stat may follow a symlink or report the link itself. Bump both so either
  # sample changes. A FIFO is not opened: touch only updates its mtime.
  sleep 1
  bump_r "$SB/wpa-reapply"
  i=0
  while [ "$i" -lt 8 ]; do
    if [ -f "$SB/wifi.log" ] && grep -q 'wpa-gen rc=' "$SB/wifi.log"; then
      break
    fi
    if [ "$i" -eq 2 ]; then
      bump_r "$SB/wpa-reapply"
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
  case $mode in
    rc2) want_rc=2 ;;
    rc1|rc1-real|rc1-net|rc1-missing) want_rc=1 ;;
    rc3|rc3-real) want_rc=3 ;;
  esac
  if ! [ -f "$SB/wifi.log" ] || ! grep -q "wpa-gen rc=$want_rc" "$SB/wifi.log"; then
    why="$why rc"
  fi
  # Proposed keep-live branches delete the staging file. $C stays the bytes from before.
  # The pinned extract still lets wpa-gen write $C, so those runs compare to gen-body.
  kept_before=0
  case $mode in
    rc1|rc2|rc3|rc1-real|rc3-real|wc-bad|wc-skip|wc-foreign)
      if [ "$section" = "$PROP" ]; then
        kept_before=1
      fi
      ;;
  esac
  case $mode in
    rc1-net)
      if ! cmp -s "$SB/wpa.conf" "$SB/old"; then
        why="$why conf-changed"
      fi
      if ! grep -q '^network=' "$SB/wpa.conf"; then
        why="$why no-network"
      fi
      ;;
    rc1-missing)
      if [ -e "$SB/wpa.conf" ]; then
        why="$why conf-created"
      fi
      ;;
    *)
      if [ "$kept_before" = 1 ]; then
        if ! cmp -s "$SB/wpa.conf" "$SB/old"; then
          why="$why conf-changed"
        fi
      elif ! cmp -s "$SB/wpa.conf" "$SB/gen-body"; then
        why="$why gen-write"
      fi
      ;;
  esac
  if [ "$section" = "$PROP" ] && [ -e "$SB/runwpa/wpa.conf.new" ]; then
    why="$why staging-left"
  fi
  if grep -q ' status' "$SB/section.sh" && ! grep -q 'status' "$SB/cli.log"; then
    why="$why no-status"
  fi
  if [ "$mode" = link ] && ! grep -q 'get_network 0 ssid' "$SB/cli.log"; then
    why="$why no-get-network"
  fi
  if grep -q 'select_network' "$SB/cli.log"; then
    why="$why select"
  fi
  if [ "$expect" = yes ]; then
    grep -q 'reconfigure' "$SB/cli.log" || why="$why no-reconfigure"
    if grep -qF 'reapply skip requested-connected' "$SB/wifi.log"; then
      why="$why unexpected-skip"
    fi
  else
    if grep -q 'reconfigure' "$SB/cli.log"; then
      why="$why reconfigure"
    fi
  fi
  if [ -n "$logmark" ] && ! grep -qF "$logmark" "$SB/wifi.log"; then
    why="$why marker"
  fi
  if [ "$mode" = drift ] && grep -qF 'placeholder-ssid' "$SB/list_networks"; then
    why="$why list-has-ssid"
  fi
  live=0
  if [ -f "$SB/list_networks" ]; then
    live=$(grep -c '^[0-9]' "$SB/list_networks" || true)
  fi
  case $mode in
    nonet|empty-stuck|empty-fail|rc1|rc1-real|rc1-net|rc1-missing|rc3|rc3-real|rc2|wc-bad|wc-skip|wc-foreign|wc-missing|wc-bare)
      if grep -q 'disconnect' "$SB/cli.log" || grep -q 'disconnect' "$SB/wifi.log"; then
        why="$why disconnect"
      fi
      if grep -qF 'list-sentinel' "$SB/wifi.log" || grep -qF 'placeholder-other' "$SB/wifi.log"; then
        why="$why list-logged"
      fi
      ;;
  esac
  case $mode in
    nonet|wc-missing|wc-bare)
      grep -q 'list_networks' "$SB/cli.log" || why="$why no-list"
      if grep -q 'remove_network' "$SB/cli.log"; then
        why="$why remove"
      fi
      grep -qF 'reconfigure: OK' "$SB/wifi.log" || why="$why reply"
      [ "$live" = 0 ] || why="$why live=$live"
      case $mode in
        nonet) [ "$(cat "$SB/wifi.conf")" = "$(printf 'v=1\n')" ] || why="$why wifi-conf" ;;
        wc-bare) [ "$(cat "$SB/wifi.conf")" = "v=1" ] || why="$why wifi-conf" ;;
        wc-missing) [ ! -e "$SB/wifi.conf" ] && [ ! -L "$SB/wifi.conf" ] || why="$why wifi-conf" ;;
      esac
      ;;
    wc-bad|wc-skip|wc-foreign)
      if grep -qF '0 saved networks' "$SB/wifi.log"; then
        why="$why emptied"
      fi
      if grep -qF 'no usable network; live config kept' "$SB/wifi.log"; then
        why="$why no-usable"
      fi
      [ "$live" = 1 ] || why="$why live=$live"
      ;;
    empty-stuck)
      grep -q 'list_networks' "$SB/cli.log" || why="$why no-list"
      grep -q 'remove_network all' "$SB/cli.log" || why="$why no-remove"
      grep -qF 'not confirmed' "$SB/wifi.log" || why="$why no-confirm"
      grep -qF 'reconfigure: OK' "$SB/wifi.log" || why="$why reply"
      [ "$live" = 0 ] || why="$why live=$live"
      ;;
    empty-fail)
      grep -q 'list_networks' "$SB/cli.log" || why="$why no-list"
      grep -q 'remove_network all' "$SB/cli.log" || why="$why no-remove"
      grep -qF 'not confirmed' "$SB/wifi.log" || why="$why no-confirm"
      grep -qF 'reconfigure: FAIL' "$SB/wifi.log" || why="$why reply"
      [ "$live" = 0 ] || why="$why live=$live"
      ;;
    rc1|rc1-real|rc1-net|rc1-missing|rc3|rc3-real)
      if grep -q 'reconfigure' "$SB/cli.log" || grep -q 'list_networks' "$SB/cli.log" || grep -q 'remove_network' "$SB/cli.log"; then
        why="$why acted"
      fi
      [ "$live" = 1 ] || why="$why live=$live"
      ;;
    rc2)
      if grep -q 'remove_network' "$SB/cli.log" || grep -q 'list_networks' "$SB/cli.log"; then
        why="$why acted"
      fi
      ;;
  esac
  case $mode in
    rc1|rc1-real|rc1-net|rc1-missing)
      if grep -qF 'no usable network; live config kept' "$SB/wifi.log"; then
        why="$why old-log"
      fi
      ;;
    rc3|rc3-real)
      if grep -qF 'reapply: wpa-gen rc=3; live config kept' "$SB/wifi.log" \
        && grep -qF 'no usable network; live config kept' "$SB/wifi.log"; then
        why="$why both-logs"
      fi
      if [ "$mode" = rc3-real ] && ! grep -qF 'wpa-gen skip block 1 unknown or malformed line' "$SB/wifi.log"; then
        why="$why no-skip"
      fi
      ;;
  esac
  if [ "$mode" = rc1-real ]; then
    [ ! -s "$SB/wifi.conf" ] || why="$why creds-not-empty"
    grep -qF 'input refused (bad-header)' "$SB/wifi.log" || why="$why no-refuse"
  fi
  if [ -n "${WATCH_TMP:-}" ]; then
    left=$(find "$WATCH_TMP" -mindepth 1 -print 2>/dev/null | wc -l | tr -d ' ')
    leak=$(find /tmp -maxdepth 1 -name 'pf-reapply.*' 2>/dev/null | wc -l | tr -d ' ')
    if [ "$left" != 0 ] || [ "$leak" != 0 ]; then
      why="$why temp left=$left leak=$leak"
    fi
  fi
  if [ -n "$why" ]; then
    detail=$(printf '%s\n' "why:$why" '--- wifi.log ---'; cat "$SB/wifi.log" 2>/dev/null; printf '%s\n' '--- cli ---'; cat "$SB/cli.log" 2>/dev/null; printf '%s\n' '--- runner ---'; cat "$SB/runner.out" 2>/dev/null)
    report 1 "$name" "$detail"
  else
    report 0 "$name"
  fi
}

ha=$(hex_of netA)
hb=$(hex_of netB)
h5=$(hex_of 'netA-5G')
case $h5 in
  "$ha"*) ;;
  *) echo "hex prefix sanity failed ($ha vs $h5)" >&2; exit 1 ;;
esac
case $ha in
  *[!0-9a-f]*|'') echo "hex sanity failed" >&2; exit 1 ;;
esac
sp='my "net".*[x]$'
sp2='my "net".*[y]$'
sph=$(hex_of "$sp")
sp2h=$(hex_of "$sp2")
[ "$sph" != "$sp2h" ] || { echo "metachar hex did not change" >&2; exit 1; }
i=0
s32=
while [ "$i" -lt 32 ]; do
  s32=${s32}b
  i=$((i + 1))
done
h32=$(hex_of "$s32")
[ "${#h32}" -eq 64 ] || { echo "32-byte hex len ${#h32}" >&2; exit 1; }
i=0
s33=
while [ "$i" -lt 33 ]; do
  s33=${s33}a
  i=$((i + 1))
done
h33=$(hex_of "$s33")
[ "${#h33}" -eq 66 ] || { echo "33-byte hex len ${#h33}" >&2; exit 1; }
np=$(printf '\001\002\377' | od -An -v -tx1 | tr -d ' \n' | tr 'A-F' 'a-f')
case $np in
  *[!0-9a-f]*|'') echo "nonprintable hex bad ($np)" >&2; exit 1 ;;
esac
uphex=$(printf '%s' "$ha" | tr 'a-f' 'A-F')
[ "$uphex" != "$ha" ] || { echo "uppercase hex unchanged" >&2; exit 1; }

qnet() {
  printf '"%s"\n' "$1"
}
mark() {
  printf 'ssid_hex=%s\n' "$1"
}

if [ "$ONLY" = __fifo_case ]; then
  # No writer. A blocking read of R must not keep this iteration from finishing.
  run_case marker-fifo-reconfigure "$PROP" link yes "marker is not a regular file" - "$(qnet netA)" netA netA fifo
  [ "$fail" -eq 0 ] && [ "$pass" -gt 0 ]
  exit $?
fi

run_case drift-reconfigure "$PROP" drift yes -
run_case connected-skip "$PROP" link no "reapply skip requested-connected" "$(mark "$ha")" "$(qnet netA)" netA netA
run_case marker-other-reconfigure "$PROP" link yes - "$(mark "$hb")" "$(qnet netA)" netA netA
# netA is a substring of netA-5G, and its hex is a prefix. Conf has the longer quoted name.
run_case marker-substring-longer "$PROP" link yes - "$(mark "$h5")" "$(qnet netA)" 'netA-5G' netA
# Live name is the longer one and is the conf SSID; the marker is the shorter name.
run_case marker-substring-shorter "$PROP" link yes - "$(mark "$ha")" "$(qnet 'netA-5G')" 'netA-5G' 'netA-5G'
run_case marker-metachar-skip "$PROP" link no "reapply skip requested-connected" "$(mark "$sph")" "$(qnet "$sp")" netA "$sp"
run_case marker-metachar-differ "$PROP" link yes - "$(mark "$sph")" "$(qnet "$sp2")" netA "$sp2"
run_case marker-bare-hex-skip "$PROP" link no "reapply skip requested-connected" "$(mark "$np")" "$(printf '%s\n' "$np")" netA netA
run_case marker-bare-hex-upper "$PROP" link no "reapply skip requested-connected" "$(mark "$ha")" "$(printf '%s\n' "$uphex")" netA netA
run_case marker-32-skip "$PROP" link no "reapply skip requested-connected" "$(mark "$h32")" "$(qnet "$s32")" netA "$s32"
run_case connected-no-marker "$PROP" link yes - - "$(qnet netA)" netA netA
run_case marker-upper-reconfigure "$PROP" link yes - "$(printf 'ssid_hex=%s\n' "$uphex")" "$(qnet netA)" netA netA
run_case marker-odd-reconfigure "$PROP" link yes - "$(printf 'ssid_hex=%sa\n' "$ha")" "$(qnet netA)" netA netA
run_case marker-junk-reconfigure "$PROP" link yes - "$(printf 'ssid_hex=%s junk\n' "$ha")" "$(qnet netA)" netA netA
run_case marker-over-32 "$PROP" link yes - "$(mark "$h33")" "$(qnet "$s33")" netA "$s33"
pwn=$T/shell-metachar-pwned
rm -f "$pwn"
shell_body=$(printf '%s%s%s\n' 'ssid_hex=$(touch ' "$pwn" ')')
run_case marker-shell-metachar "$PROP" link yes - "$shell_body" "$(qnet netA)" netA netA
if [ -e "$pwn" ]; then report 1 marker-shell-metachar-executed
else report 0 marker-shell-metachar-executed; fi
run_case marker-while-down "$PROP" changed yes - "$(mark "$ha")"
run_case gen-rc2-no-reconfigure "$PROP" rc2 no "wpa-gen rc=2, previous config kept; no reconfigure"
run_case changed-reconfigure "$PROP" changed yes -
for sec in "$PROP" "$PIN"; do
  if [ "$sec" = "$PROP" ]; then tag=proposed; else tag=pinned; fi
  run_case "$tag-empty-revert" "$sec" nonet yes "0 saved networks; reconfigure to empty config"
  run_case "$tag-empty-stuck" "$sec" empty-stuck yes "empty reconfigure not confirmed"
  run_case "$tag-empty-fail" "$sec" empty-fail yes "empty reconfigure not confirmed"
  run_case "$tag-rc1-kept" "$sec" rc1 no "reapply: wpa-gen rc=1; live config kept"
  run_case "$tag-rc1-real-zerobyte" "$sec" rc1-real no "reapply: wpa-gen rc=1; live config kept"
  run_case "$tag-rc1-kept-net" "$sec" rc1-net no "reapply: wpa-gen rc=1; live config kept"
  run_case "$tag-rc1-missing" "$sec" rc1-missing no "reapply: wpa-gen rc=1; live config kept"
  if [ "$sec" = "$PROP" ]; then
    run_case "$tag-rc3-kept" "$sec" rc3 no "reapply: wpa-gen rc=3; live config kept"
  else
    run_case "$tag-rc3-kept" "$sec" rc3 no "no usable network; live config kept"
  fi
  run_case "$tag-rc2-kept" "$sec" rc2 no "wpa-gen rc=2, previous config kept; no reconfigure"
done
run_case proposed-wc-bad "$PROP" wc-bad no "reapply: wifi.conf invalid; live config kept"
run_case proposed-wc-skip "$PROP" wc-skip no "reapply: wifi.conf invalid; live config kept"
run_case proposed-wc-missing "$PROP" wc-missing yes "0 saved networks; reconfigure to empty config"
run_case proposed-wc-bare "$PROP" wc-bare yes "0 saved networks; reconfigure to empty config"
run_case proposed-wc-foreign "$PROP" wc-foreign no "reapply: wifi.conf invalid; live config kept"
run_case proposed-rc3-real "$PROP" rc3-real no "reapply: wpa-gen rc=3; live config kept"
run_case frame-current-reproduces-skip "$CUR" drift no "reapply skip unchanged"
# A followed symlink would skip: the target is a valid marker for the live SSID.
run_case marker-symlink-reconfigure "$PROP" link yes "marker is not a regular file" "$(mark "$ha")" "$(qnet netA)" netA netA symlink
run_case marker-dir-reconfigure "$PROP" link yes "marker is not a regular file" - "$(qnet netA)" netA netA dir
# A strip of the NUL would equal the live hex and skip. The watcher must reconfigure.
run_case marker-nul-reconfigure "$PROP" link yes "marker contains NUL" - "$(qnet netA)" netA netA nul
# passwd names another uid. The marker stays owned by this user. No chown.
run_case marker-foreign-owner "$PROP" link yes "marker owner is not the UI user" "$(mark "$ha")" "$(qnet netA)" netA netA foreign
# A marker owned by this user would skip if the UI uid fell back to that owner.
run_case marker-passwd-missing "$PROP" link yes "pf-reapply: UI user not found; marker ignored" "$(mark "$ha")" "$(qnet netA)" netA netA nopasswd
run_case marker-pf1007-absent "$PROP" link yes "pf-reapply: UI user not found; marker ignored" "$(mark "$ha")" "$(qnet netA)" netA netA nouser
twoline=$(printf 'ssid_hex=%s\nsecond\n.' "$ha")
twoline=${twoline%.}
run_case marker-second-line-reconfigure "$PROP" link yes - "$twoline" "$(qnet netA)" netA netA
trailx=$(printf 'ssid_hex=%s\nx' "$ha")
# $(...) drops trailing newlines. A final dot keeps the blank line, then is removed.
trailnl=$(printf 'ssid_hex=%s\n\n.' "$ha")
trailnl=${trailnl%.}
case $trailnl in
  *"$(printf '\n\n')") ;;
  *) echo "trailnl lost its blank line" >&2; exit 1 ;;
esac
run_case marker-trailing-x "$PROP" link yes - "$trailx" "$(qnet netA)" netA netA
run_case marker-trailing-blank-line "$PROP" link yes - "$trailnl" "$(qnet netA)" netA netA
crlf=$(printf 'ssid_hex=%s\r\n.' "$ha")
crlf=${crlf%.}
run_case marker-crlf-reconfigure "$PROP" link yes - "$crlf" "$(qnet netA)" netA netA
# $(...) strips a trailing newline, so build the newline in the middle of the value.
# Bytes after the first newline are not a marker, even when the file is 128 bytes.
line128=$(printf 'ssid_hex=%s' "$ha")
padn=$((128 - ${#line128} - 1))
[ "$padn" -ge 1 ] || { echo "marker line leaves no pad" >&2; exit 1; }
exact128=$(printf 'ssid_hex=%s\n' "$ha"; awk -v n="$padn" 'BEGIN { for (i = 0; i < n; i++) printf "x" }')
[ "${#exact128}" -eq 128 ] || { echo "exact128 len ${#exact128}" >&2; exit 1; }
over129=${exact128}y
[ "${#over129}" -eq 129 ] || { echo "over129 len ${#over129}" >&2; exit 1; }
run_case marker-exact-128-trailing "$PROP" link yes - "$exact128" "$(qnet netA)" netA netA
run_case marker-oversize-reconfigure "$PROP" link yes "marker is too large" "$over129" "$(qnet netA)" netA netA
SU_FAIL=1
export SU_FAIL
run_case su-fail-marker-ignored "$PROP" link yes "pf-reapply: marker read failed; ignored" "$(mark "$ha")" "$(qnet netA)" netA netA
unset SU_FAIL
# Outer bound: if the watcher blocks on the FIFO, this exits 124 and the case fails.
timeout 10 sh "$0" __fifo_case
rc=$?
if [ "$rc" -eq 124 ]; then
  report 1 marker-fifo-reconfigure "timed out"
elif [ "$rc" -ne 0 ]; then
  fail=$((fail + 1))
else
  pass=$((pass + 1))
fi

# The C client writes the marker. read_req must return that hex, and a matching
# LIVE takes the skip branch. The bytes are not rebuilt in the shell.
c_marker_e2e() {
  root=$(CDPATH= cd "$H/../../../.." && pwd) || { report 1 c-marker-produce "root"; return; }
  bin=$root/out/bin/pf1007-test
  out=$T/cmarker
  marker=$out/run/wpa-reapply
  ssid_file=$out/ssid
  if [ ! -x "$bin" ]; then
    if ! make -C "$root" out/bin/pf1007-test; then
      report 1 c-marker-produce "build"
      return
    fi
  fi
  mkdir -p "$out"
  if ! PF_REAPPLY_MARKER_DIR=$out "$bin"; then
    report 1 c-marker-produce "client"
    return
  fi
  if [ ! -f "$marker" ] || [ ! -f "$ssid_file" ]; then
    report 1 c-marker-produce "missing"
    return
  fi
  ssid=$(cat "$ssid_file")
  want=$(hex_of "$ssid")
  funcs=$T/read_req.sh
  awk '
    /^    hex_ok\(\)/ { on = 1 }
    /^    # Quoted get_network/ { on = 0 }
    on {
      sub(/^    /, "")
      print
    }
  ' "$PROP" > "$funcs"
  if ! sh -n "$funcs"; then
    report 1 c-marker-read-req "funcs"
    return
  fi
  pw=$T/cmarker.passwd
  printf 'pf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$pw"
  got=$(
    R=$marker
    PASSWD=$pw
    WANT_USER=pf1007
    . "$funcs"
    read_req
  )
  if [ "$got" != "$want" ] || [ -z "$got" ]; then
    report 1 c-marker-read-req "got=$got want=$want"
    return
  fi
  report 0 c-marker-read-req
  body=$(cat "$marker")
  expect=$(printf 'ssid_hex=%s\n' "$want")
  if [ "$body" != "$expect" ]; then
    report 1 c-marker-bytes "body differs"
    return
  fi
  report 0 c-marker-bytes
  run_case c-marker-skip "$PROP" link no "reapply skip requested-connected" "$body" "$(qnet "$ssid")" netA "$ssid"
}

# timeout is not on PATH: one log line for the watcher, and read_req (called in $(...)
# like the loop does) returns no marker every time.
timeout_missing_once() {
  funcs=$T/read_req_notimeout.sh
  marker=$T/notimeout-marker
  err=$T/notimeout.err
  empty=$T/notimeout-bin
  msg='pf-reapply: timeout missing; marker ignored, reconfiguring'
  awk '
    /^    hex_ok\(\)/ { on = 1 }
    /^    # Quoted get_network/ { on = 0 }
    on {
      sub(/^    /, "")
      print
    }
  ' "$PROP" > "$funcs"
  if ! sh -n "$funcs"; then
    report 1 timeout-missing-once "funcs"
    return
  fi
  mkdir -p "$empty"
  printf 'ssid_hex=%s\n' "$ha" > "$marker"
  wlog=$T/notimeout.log
  : > "$wlog"
  shbin=$(command -v sh) || {
    report 1 timeout-missing-once "no sh"
    return
  }
  # Absolute sh: an empty PATH must not hide the shell. The child still has that PATH,
  # so command -v timeout fails. The redirect is inside the substitution; a redirect
  # on the assignment is applied too late to catch it. The same line is appended to $W.
  got=$(PATH="$empty" W="$wlog" R="$marker" "$shbin" -c '. "$1"; a=$(read_req); b=$(read_req); printf %s "$a$b"' sh "$funcs" 2>"$err") || true
  n=$(grep -c -F "$msg" "$err" || true)
  nw=$(grep -c -F "$msg" "$wlog" || true)
  if [ "$n" != 1 ] || [ "$nw" != 1 ] || [ -n "$got" ]; then
    report 1 timeout-missing-once "n=$n nw=$nw got=${got:-}"
    return
  fi
  report 0 timeout-missing-once
}
timeout_missing_once
c_marker_e2e

# NETS_DIR keeps list_networks across reconfigure. get_network <id> ssid is $NETS_DIR/<id>.
# Status is DISCONNECTED, so the skip guard does not apply. reconfigure clears disabled.
start_pick() {
  SB=$(mktemp -d "$T/p.XXXXXX") || return 1
  mkdir -p "$SB/nets"
  : > "$SB/nets/disabled"
  : > "$SB/nets/selected"
  : > "$SB/wifi.conf"
  : > "$SB/cli.log"
  write_net "$SB/gen-body" placeholder-ssid
  write_net "$SB/old" placeholder-other
  cp "$SB/old" "$SB/wpa.conf"
  cp "$SB/old" "$SB/wpa.conf.prev"
  printf '%s\n' 'wpa_state=DISCONNECTED' > "$SB/status"
  printf '%s' "$1" > "$SB/wpa-reapply"
  printf '%s' "$2" > "$SB/list_networks"
  GEN_RC=0
  RECONF_FAIL=
  RECONF_FAIL_FILE=
  RECONF_STUCK=
  unset GEN_REAL
  NETS_DIR=$SB/nets
  CLI_LOG=$SB/cli.log
  STATUS_FILE=$SB/status
  LIST_FILE=$SB/list_networks
  GEN_BODY=$SB/gen-body
  export NETS_DIR CLI_LOG STATUS_FILE LIST_FILE GEN_BODY GEN_RC
  if ! python3 -c 'import socket,sys; s=socket.socket(socket.AF_UNIX); s.bind(sys.argv[1])' "$SB/wlan0"; then
    return 1
  fi
  if ! rewrite "$PROP"; then
    return 1
  fi
  {
    echo '#!/bin/sh'
    echo "W=$SB/wifi.log"
    echo "C=$SB/wpa.conf"
    echo "up() { n=\$(cat \"$SB/ticks\" 2>/dev/null || echo 0); n=\$((n + 10)); echo \"\$n\" > \"$SB/ticks\"; echo \"\$n\"; }"
    echo 'wst() { printf "wst %s\n" "$1" >> "$W"; }'
    echo '('
    echo 'act_check() { :; }'
    cat "$SB/section.sh"
    echo "echo \$! > $SB/pid"
  } > "$SB/run.sh"
  sh -n "$SB/run.sh" || return 1
  sh "$SB/run.sh" > "$SB/runner.out" 2>&1 || true
  return 0
}

stop_pick() {
  pid=
  if [ -f "$SB/pid" ]; then
    pid=$(cat "$SB/pid")
    case $pid in
      ''|*[!0-9]*) pid= ;;
      *) PIDS="$PIDS $pid"; kill "$pid" 2>/dev/null ;;
    esac
  fi
}

wait_rc() {
  i=0
  while [ "$i" -lt 8 ]; do
    if [ -f "$SB/wifi.log" ] && [ "$(grep -c 'wpa-gen rc=0' "$SB/wifi.log" || true)" -ge "$1" ]; then
      return 0
    fi
    sleep 1
    i=$((i + 1))
  done
  return 1
}

# A pre-seeded disabled id is cleared by reconfigure. Nothing is selected afterwards.
nothing_stays_disabled() {
  name=nothing-stays-disabled
  guest_hex=$(hex_of 'example-guest')
  list=$(printf 'network id / ssid / bssid / flags\n0\tlab\n1\tguest\n')
  why=
  if ! start_pick "$(mark "$guest_hex")" "$list"; then
    report 1 "$name" "start"
    unset NETS_DIR
    return
  fi
  printf '0\n' > "$SB/nets/disabled"
  sleep 1
  bump_r "$SB/wpa-reapply"
  if ! wait_rc 1; then
    why="rc"
  fi
  sleep 1
  stop_pick
  if [ -s "$SB/nets/disabled" ]; then
    why="$why disabled"
  fi
  if grep -q 'select_network' "$SB/cli.log"; then
    why="$why select"
  fi
  if ! grep -q 'reconfigure' "$SB/cli.log"; then
    why="$why no-reconfigure"
  fi
  unset NETS_DIR
  if [ -n "$why" ]; then
    report 1 "$name" "$why"
    cat "$SB/wifi.log" 2>/dev/null || true
    cat "$SB/cli.log" 2>/dev/null || true
    printf 'disabled:'; cat "$SB/nets/disabled" 2>/dev/null || true
  else
    report 0 "$name"
  fi
}
nothing_stays_disabled

extract_funcs() {
  awk '
    /^    hex_ok\(\)/ { on = 1 }
    /^    # Quoted get_network/ { on = 0 }
    on {
      sub(/^    /, "")
      print
    }
  ' "$PROP" > "$1"
  sh -n "$1"
}

# A full watcher pass reads the marker and writes no temp file.
marker_no_temp_file() {
  td=$T/no-temp-scratch
  rm -rf "$td"
  mkdir -p "$td"
  rm -f /tmp/pf-reapply.*
  had_tmpdir=0
  saved_tmpdir=
  if [ "${TMPDIR+x}" = x ]; then
    had_tmpdir=1
    saved_tmpdir=$TMPDIR
  fi
  TMPDIR=$td
  export TMPDIR
  WATCH_TMP=$td
  export WATCH_TMP
  run_case marker-no-temp-file "$PROP" link no "reapply skip requested-connected" "$(mark "$ha")" "$(qnet netA)" netA netA
  unset WATCH_TMP
  if [ "$had_tmpdir" = 1 ]; then
    TMPDIR=$saved_tmpdir
    export TMPDIR
  else
    unset TMPDIR
  fi
}

# stat says the file is small. The read still returns 129 bytes, so it is not truncated and accepted.
marker_read_129_rejects() {
  name=marker-read-129-rejects
  funcs=$T/funcs-129.sh
  marker=$T/lie-marker
  log=$T/lie.log
  pw=$T/lie.passwd
  bin=$T/lie-bin
  rm -f /tmp/pf-reapply.*
  mkdir -p "$bin"
  printf 'ssid_hex=%s\n' "$ha" > "$marker"
  awk 'BEGIN { for (i = 0; i < 200; i++) printf "x" }' >> "$marker"
  printf 'pf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$pw"
  cat > "$bin/stat" << 'EOF'
#!/bin/sh
real=$(/usr/bin/stat "$@") || exit $?
printf '%s\n' "$real" | awk -F: 'NF >= 5 { OFS = ":"; $(NF-2) = 10; print; next } { print }'
EOF
  chmod 755 "$bin/stat"
  if ! extract_funcs "$funcs"; then
    report 1 "$name" "funcs"
    return
  fi
  got=$(PATH="$bin:$PATH" W=$log R=$marker PASSWD=$pw WANT_USER=pf1007 sh -c '. "$1"; read_req' sh "$funcs") || true
  if [ -n "$got" ] || ! grep -qF 'marker is too large' "$log" || grep -qF "$ha" "$log"; then
    report 1 "$name" "got=${got:-} log=$(cat "$log" 2>/dev/null)"
    return
  fi
  report 0 "$name"
}

# Second lstat reports a different inode. The bytes would otherwise skip.
marker_inode_race() {
  name=marker-inode-race
  funcs=$T/funcs-race.sh
  marker=$T/race-marker
  log=$T/race.log
  pw=$T/race.passwd
  bin=$T/race-bin
  count=$T/race-count
  rm -f /tmp/pf-reapply.*
  mkdir -p "$bin"
  printf 'ssid_hex=%s\n' "$ha" > "$marker"
  printf 'pf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$pw"
  echo 0 > "$count"
  cat > "$bin/stat" << EOF
#!/bin/sh
n=\$(cat "$count" 2>/dev/null || echo 0)
echo \$((n + 1)) > "$count"
real=\$(/usr/bin/stat "\$@") || exit \$?
if [ "\$n" = 0 ]; then
  printf '%s\n' "\$real"
else
  printf '%s\n' "\$real" | awk -F: 'NF >= 5 { OFS = ":"; \$NF = \$NF + 1; print; next } { print }'
fi
EOF
  chmod 755 "$bin/stat"
  if ! extract_funcs "$funcs"; then
    report 1 "$name" "funcs"
    return
  fi
  got=$(PATH="$bin:$PATH" W=$log R=$marker PASSWD=$pw WANT_USER=pf1007 sh -c '. "$1"; read_req' sh "$funcs") || true
  if [ -n "$got" ] || ! grep -qF 'marker changed while reading' "$log" || grep -qF "$ha" "$log"; then
    report 1 "$name" "got=${got:-} log=$(cat "$log" 2>/dev/null)"
    return
  fi
  report 0 "$name"
}

# The read passes the path as an argument. The stub records su's argv.
su_argv_exact() {
  name=su-argv-exact
  funcs=$T/funcs-suargv.sh
  marker=$T/suargv-marker
  log=$T/suargv.log
  pw=$T/suargv.passwd
  argv=$T/suargv.txt
  rm -f /tmp/pf-reapply.* "$argv"
  printf 'ssid_hex=%s\n' "$ha" > "$marker"
  printf 'pf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$pw"
  if ! extract_funcs "$funcs"; then
    report 1 "$name" "funcs"
    return
  fi
  got=$(PATH="$BIN:$PATH" SU_ARGV_FILE="$argv" W="$log" R="$marker" PASSWD="$pw" WANT_USER=pf1007 \
    sh -c '. "$1"; read_req' sh "$funcs") || true
  want=$(printf '%s\n' -s /bin/sh pf1007 -c 'exec head -c 129 -- "$0"' "$marker")
  got_argv=$(cat "$argv" 2>/dev/null || true)
  if [ "$got" != "$ha" ] || [ "$got_argv" != "$want" ]; then
    report 1 "$name" "got=${got:-} argv=${got_argv:-}"
    return
  fi
  report 0 "$name"
}

# No su on PATH. timeout is present, so this is not the timeout-missing line.
su_missing_marker_ignored() {
  name=su-missing-marker-ignored
  funcs=$T/funcs-nosu.sh
  marker=$T/nosu-marker
  log=$T/nosu.log
  err=$T/nosu.err
  pw=$T/nosu.passwd
  farm=$T/nosu-bin
  msg='pf-reapply: marker read failed; ignored'
  rm -f /tmp/pf-reapply.*
  mkdir -p "$farm"
  for d in /usr/sbin /usr/bin /sbin /bin; do
    [ -d "$d" ] || continue
    for f in "$d"/*; do
      [ -x "$f" ] || continue
      b=${f##*/}
      [ "$b" = su ] && continue
      [ -e "$farm/$b" ] && continue
      ln -s "$f" "$farm/$b" || {
        report 1 "$name" "ln $b"
        return
      }
    done
  done
  if [ -e "$farm/su" ] || [ ! -x "$farm/timeout" ]; then
    report 1 "$name" "farm"
    return
  fi
  printf 'ssid_hex=%s\n' "$ha" > "$marker"
  printf 'pf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$pw"
  if ! extract_funcs "$funcs"; then
    report 1 "$name" "funcs"
    return
  fi
  shbin=$(command -v sh) || {
    report 1 "$name" "no sh"
    return
  }
  got=$(PATH="$farm" W="$log" R="$marker" PASSWD="$pw" WANT_USER=pf1007 \
    "$shbin" -c '. "$1"; read_req' sh "$funcs" 2>"$err") || true
  if [ -n "$got" ] || ! grep -qF "$msg" "$log" || grep -qF 'timeout missing' "$log"; then
    report 1 "$name" "got=${got:-} log=$(cat "$log" 2>/dev/null)"
    return
  fi
  report 0 "$name"
}

# Bytes after the first newline are not a marker, even when the first line is valid.
marker_bytes_after_newline() {
  name=marker-bytes-after-newline-ignored
  funcs=$T/funcs-trail.sh
  marker=$T/trail-marker
  log=$T/trail.log
  pw=$T/trail.passwd
  rm -f /tmp/pf-reapply.*
  printf 'ssid_hex=%s\nx' "$ha" > "$marker"
  printf 'pf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$pw"
  if ! extract_funcs "$funcs"; then
    report 1 "$name" "funcs"
    return
  fi
  : > "$log"
  got=$(PATH="$BIN:$PATH" W="$log" R="$marker" PASSWD="$pw" WANT_USER=pf1007 \
    sh -c '. "$1"; read_req' sh "$funcs") || true
  if [ -n "$got" ]; then
    report 1 "$name" "got=$got"
    return
  fi
  report 0 "$name"
}

# su's user argument is $WANT_USER, not the literal pf1007.
su_uses_want_user() {
  name=su-uses-want-user
  funcs=$T/funcs-wantuser.sh
  marker=$T/wantuser-marker
  log=$T/wantuser.log
  pw=$T/wantuser.passwd
  argv=$T/wantuser-argv.txt
  rm -f /tmp/pf-reapply.* "$argv"
  printf 'ssid_hex=%s\n' "$ha" > "$marker"
  printf 'frameui:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$pw"
  if ! extract_funcs "$funcs"; then
    report 1 "$name" "funcs"
    return
  fi
  got=$(PATH="$BIN:$PATH" SU_ARGV_FILE="$argv" SU_EXPECT_USER=frameui W="$log" R="$marker" \
    PASSWD="$pw" WANT_USER=frameui sh -c '. "$1"; read_req' sh "$funcs") || true
  want=$(printf '%s\n' -s /bin/sh frameui -c 'exec head -c 129 -- "$0"' "$marker")
  got_argv=$(cat "$argv" 2>/dev/null || true)
  if [ "$got" != "$ha" ] || [ "$got_argv" != "$want" ]; then
    report 1 "$name" "got=${got:-} argv=${got_argv:-}"
    return
  fi
  report 0 "$name"
}

# wc_empty reads wifi.conf through su. A root head on PATH must not be the read.
wc_reads_as_ui_user() {
  name=wc-reads-as-ui-user
  poison=$T/wc-poison.log
  argv=$T/wc-argv.txt
  rm -f "$poison" "$argv" "$BIN/head"
  : > "$poison"
  # The harness uses head -n. A direct read of wifi.conf is head -c.
  cat > "$BIN/head" << EOF
#!/bin/sh
case "\${1:-}" in
  -n) exec /usr/bin/head "\$@" ;;
esac
echo direct >> "$poison"
exit 1
EOF
  chmod 755 "$BIN/head"
  SU_ARGV_FILE=$argv
  export SU_ARGV_FILE
  unset SU_EXPECT_USER
  run_case "$name" "$PROP" wc-bare yes "0 saved networks; reconfigure to empty config"
  unset SU_ARGV_FILE
  rm -f "$BIN/head"
  if [ -s "$poison" ]; then
    report 1 "$name-no-root-head" "head was invoked directly"
    return
  fi
  report 0 "$name-no-root-head"
  if ! grep -qF 'exec head -c 8 -- "$0"' "$argv"; then
    report 1 "$name-su-argv" "argv=$(cat "$argv" 2>/dev/null)"
    return
  fi
  if ! grep -qxF pf1007 "$argv"; then
    report 1 "$name-su-argv" "user missing"
    return
  fi
  report 0 "$name-su-argv"
}

marker_no_temp_file
marker_read_129_rejects
marker_inode_race
su_argv_exact
su_missing_marker_ignored
marker_bytes_after_newline
su_uses_want_user
wc_reads_as_ui_user

# Pinned base behaviours. The test does not run git show: a shallow clone has no 69fa3ed.
base_watcher_drift() {
  name=base-watcher-drift
  fix=$H/base-watcher.behaviours
  want_sha=36243fd7eb076b0c195012a74303d244231bdcc64e6ee49e74d05d8e2c1b9b0c
  want_keep=45
  why=
  header=$(sed -n '1p' "$fix")
  [ "$header" = "# base-sha256: $want_sha" ] || why="header"
  nkeep=0
  nchg=0
  while IFS= read -r line || [ -n "$line" ]; do
    case $line in
      ''|'#'*) continue ;;
    esac
    kind=$(printf '%s\n' "$line" | cut -f1)
    case $kind in
      K)
        nkeep=$((nkeep + 1))
        text=$(printf '%s\n' "$line" | cut -f2-)
        if ! grep -qF "$text" "$PROP"; then
          why="$why missing:$text"
        fi
        ;;
      C)
        nchg=$((nchg + 1))
        old=$(printf '%s\n' "$line" | cut -f2)
        new=$(printf '%s\n' "$line" | cut -f3-)
        if grep -qF "$old" "$PROP"; then
          why="$why old:$old"
        fi
        if ! grep -qF "$new" "$PROP"; then
          why="$why new:$new"
        fi
        ;;
      *)
        why="$why kind:$kind"
        ;;
    esac
  done < "$fix"
  [ "$nkeep" = "$want_keep" ] || why="$why keep=$nkeep"
  [ "$nchg" -gt 0 ] || why="$why no-chg"
  if [ -n "$why" ]; then
    report 1 "$name" "$why"
  else
    report 0 "$name"
  fi
}

# UI wifi.conf for a typed join, through the install-set wpa-gen, and through the pinned Frame file.
chosen_install_e2e() {
  name=chosen-install-e2e
  root=$(CDPATH= cd "$H/../../../.." && pwd) || { report 1 "$name" "root"; return; }
  bin=$root/out/bin/pf1007-test
  out=$T/chosen-ui
  pin=$H/../wpa-gen/frame-current.sh
  pin_sha=af49b041d037e6f954bed0b9e880eb2c8097446d88e53799db18c0829575e22a
  got_sha=$(sha256sum "$pin" | cut -c1-64)
  if [ "$got_sha" != "$pin_sha" ]; then
    report 1 "$name" "pin-sha"
    return
  fi
  if [ ! -x "$bin" ]; then
    if ! make -C "$root" out/bin/pf1007-test; then
      report 1 "$name" "build"
      return
    fi
  fi
  mkdir -p "$out"
  if ! PF_REAPPLY_MARKER_DIR=$out "$bin"; then
    report 1 "$name" "client"
    return
  fi
  creds=$out/cfg/secrets/wifi.conf
  if [ ! -f "$creds" ] || [ -L "$creds" ]; then
    report 1 "$name" "missing"
    return
  fi
  if ! grep -qxF 'chosen=1' "$creds"; then
    report 1 "$name" "no-chosen"
    return
  fi
  [ "$(stat -c '%a' "$creds")" = 600 ] || { report 1 "$name" "mode"; return; }
  parse=$T/chosen-parse
  mkdir -p "$parse"
  awk '
    $0 == "network" { n++ }
    /^ssid_hex=/ { s = substr($0, 10) }
    /^key_mgmt=/ { k = substr($0, 10) }
    /^psk=/ { p = substr($0, 5) }
    $0 == "chosen=1" { c++ }
    END {
      printf "%s\n", s > (d "/ssid")
      printf "%s\n", k > (d "/km")
      printf "%s\n", p > (d "/psk")
      printf "%s\n", n + 0 > (d "/nnet")
      printf "%s\n", c + 0 > (d "/nch")
    }
  ' d="$parse" "$creds" || { report 1 "$name" "parse"; return; }
  ssid=$(cat "$parse/ssid")
  km=$(cat "$parse/km")
  psk=$(cat "$parse/psk")
  nnet=$(cat "$parse/nnet")
  nch=$(cat "$parse/nch")
  case $ssid in
    *[!0-9a-f]*|'') report 1 "$name" "ssid-hex"; return ;;
  esac
  [ "$km" = WPA-PSK ] || { report 1 "$name" "km"; return; }
  [ "$nnet" = 1 ] && [ "$nch" = 1 ] || { report 1 "$name" "blocks"; return; }
  printf '%s' "$psk" | grep -qxE '^[0-9a-f]{64}$' || { report 1 "$name" "psk-shape"; return; }
  pw=$parse/passwd
  printf 'root:x:0:0::/:/bin/sh\npf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$pw"
  mkgen() {
    sed "s#^PASSWD=/etc/passwd; WANT_USER=pf1007; DIR_UID=0;#PASSWD=$pw; WANT_USER=pf1007; DIR_UID=$ME;#" "$1" > "$2" \
      && grep -qF "PASSWD=$pw; WANT_USER=pf1007; DIR_UID=$ME;" "$2"
  }
  newg=$parse/wpa-gen-new
  oldg=$parse/wpa-gen-old
  if ! mkgen "$H/../../wpa-gen.sh" "$newg" || ! mkgen "$pin" "$oldg"; then
    report 1 "$name" "subst"
    return
  fi
  chmod 700 "$newg" "$oldg"
  nd=$parse/new-out
  od=$parse/old-out
  mkdir -m 700 "$nd" "$od"
  new_err=$parse/new.err
  old_err=$parse/old.err
  sh "$newg" "$creds" "$nd/wpa.conf" > "$parse/new.out" 2>"$new_err"
  nrc=$?
  expect=$parse/expect
  {
    printf '%s\n' 'ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007' 'country=US' 'ap_scan=1'
    printf '%s\n' 'network={'
    printf '\tssid=%s\n' "$ssid"
    printf '\tkey_mgmt=%s\n' "$km"
    printf '\tpsk=%s\n' "$psk"
    printf '\tpriority=2\n'
    printf '%s\n' '}'
    printf '%s\n' '#wpa-gen 1 0'
  } > "$expect"
  nnets=0
  p2=0
  p1=0
  chout=0
  if [ -f "$nd/wpa.conf" ]; then
    nnets=$(grep -c '^network=' "$nd/wpa.conf" || true)
    p2=$(grep -c '^	priority=2$' "$nd/wpa.conf" || true)
    p1=$(grep -c '^	priority=1$' "$nd/wpa.conf" || true)
    chout=$(grep -c 'chosen=' "$nd/wpa.conf" || true)
  fi
  if [ "$nrc" != 0 ] || ! cmp -s "$nd/wpa.conf" "$expect" || [ "$nnets" != 1 ] || [ "$p2" != 1 ] || [ "$p1" != 0 ] || [ "$chout" != 0 ]; then
    report 1 "$name" "new rc=$nrc networks=$nnets priority2=$p2 priority1=$p1 chosen=$chout"
    return
  fi
  sh "$oldg" "$creds" "$od/wpa.conf" > "$parse/old.out" 2>"$old_err"
  orc=$?
  onets=0
  if [ -f "$od/wpa.conf" ]; then
    onets=$(grep -c '^network=' "$od/wpa.conf" || true)
  fi
  want_err=$(printf '%s\n' 'wpa-gen skip block 1 unknown or malformed line')
  got_err=$(cat "$old_err")
  if [ "$orc" != 3 ] || [ "$onets" != 0 ] || [ "$got_err" != "$want_err" ]; then
    report 1 "$name" "old rc=$orc networks=$onets"
    return
  fi
  report 0 "$name"
}

base_watcher_drift
chosen_install_e2e

echo "reapply tests: $pass passed, $fail failed"
[ "$fail" -eq 0 ] && [ "$pass" -gt 0 ]
