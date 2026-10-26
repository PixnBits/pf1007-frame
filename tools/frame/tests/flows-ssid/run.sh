#!/bin/bash
# Exact SSID matching for the flows-frame Wi-Fi guard. No device and no serial.
# RUN overrides the script under test (default: this repo's flows-frame/run.sh).
# Each guard run is its own subshell so `exit 3` stays in that case.
# fsh pipes the frame snippet through redact copied from run.sh.
# shellcheck disable=SC2030,SC2031
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
RUN=${RUN:-$HERE/../../flows-frame/run.sh}

pass=0
fail=0
ok() { pass=$((pass + 1)); printf 'ok   %s\n' "$1"; }
bad() { fail=$((fail + 1)); printf 'FAIL %s: %s\n' "$1" "$2"; }
finish() {
  printf 'flows-ssid tests: %s passed, %s failed\n' "$pass" "$fail"
  [ "$fail" -eq 0 ]
}

if [ ! -f "$RUN" ]; then
  bad setup "run.sh not found"
  finish
  exit 1
fi

D=$(mktemp -d "${TMPDIR:-/tmp}/flowsssid.XXXXXX") || exit 1
trap 'rm -rf "$D"' EXIT INT TERM HUP

mkdir -p "$D/bin"
cat > "$D/bin/wpa_cli" << 'EOF'
#!/bin/sh
cmd=
for a in "$@"; do
  case "$a" in
    status|list_networks) cmd=$a;;
  esac
done
case "$cmd" in
  status)
    printf 'wpa_state=%s\n' "${FAKE_STATE:-COMPLETED}"
    if [ -n "${FAKE_SSID+x}" ]; then
      printf 'ssid=%s\n' "$FAKE_SSID"
    fi
    printf '%s\n' 'key_mgmt=WPA2-PSK'
    ;;
  list_networks)
    printf '%s\n' 'network id / ssid / bssid / flags'
    printf '%s\n' '0	one	any	[DISABLED]'
    ;;
  *)
    exit 1
    ;;
esac
EOF
chmod +x "$D/bin/wpa_cli"

grep -m1 '^REDACT_E=' "$RUN" > "$D/redact.sh" || true
grep -m1 '^redact() ' "$RUN" >> "$D/redact.sh" || true
if ! grep -q '^REDACT_E=' "$D/redact.sh" || ! grep -q '^redact() ' "$D/redact.sh"; then
  bad setup "REDACT_E= or redact() missing in $RUN"
  finish
  exit 1
fi
# shellcheck disable=SC1091
source "$D/redact.sh"

_pf_sh='sh'
if command -v dash >/dev/null 2>&1; then
  _pf_sh='dash'
fi
fsh() { PATH="$D/bin:$PATH" "$_pf_sh" -c "$1" | redact; }
log() { :; }

awk '
  /^wsnap\(\) / { p=1 }
  /^# hook 8360bea:/ { p=0 }
  p { print }
' "$RUN" > "$D/span.sh"
grep -m 1 '^  ra_onlab() ' "$RUN" > "$D/ra_onlab.sh" || true

hex_of() {
  printf '%s' "$1" | LC_ALL=C od -An -tx1 | LC_ALL=C tr -d ' \t\n'
}

# Sourced wguard reads LOG, F, and the SSID hex names.
export LOG=$D
export F=Ftest
export PF_FLOWS_LAB_SSID=pf1007-lab
export PF_FLOWS_HOME_SSID=
_pf_lab_hex=$(hex_of "$PF_FLOWS_LAB_SSID")
export _pf_lab_hex
export _pf_home_hex=
unset FAKE_SSID FAKE_STATE || true

if [ "$_pf_lab_hex" != 7066313030372d6c6162 ]; then
  bad setup "lab hex is not 7066313030372d6c6162"
  finish
  exit 1
fi

# shellcheck disable=SC1090,SC1091
source "$D/span.sh"
# shellcheck disable=SC1090,SC1091
if [ -s "$D/ra_onlab.sh" ]; then
  source "$D/ra_onlab.sh"
fi

check_guard() {
  local name=$1 ssid=$2 home=$3 realap=$4 down=$5 rainit=$6 want_rc=$7 want_ra=$8 lab=${9-}
  local out rc ra
  if ! declare -F wguard >/dev/null 2>&1; then
    bad "$name" "wguard not defined"
    return
  fi
  out=$(
    exec 2>"$D/err"
    export REALAP=$realap
    export RA_DOWN=$down
    export RA_ONLAB=$rainit
    export WS0=
    export PF_FLOWS_HOME_SSID=$home
    if [ -n "$home" ]; then
      _pf_home_hex=$(printf '%s' "$home" | LC_ALL=C od -An -tx1 | LC_ALL=C tr -d ' \t\n')
    else
      _pf_home_hex=
    fi
    export _pf_home_hex
    if [ -n "$lab" ]; then
      export PF_FLOWS_LAB_SSID=$lab
      _pf_lab_hex=$(hex_of "$lab")
      export _pf_lab_hex
    fi
    export FAKE_STATE=COMPLETED
    if [ "$ssid" = __UNSET__ ]; then
      unset FAKE_SSID
    else
      export FAKE_SSID="$ssid"
    fi
    wguard "$name"
    printf 'ra=%s\n' "${RA_ONLAB-}"
  )
  rc=$?
  ra=$(printf '%s\n' "$out" | sed -n 's/^ra=//p' | tail -n 1)
  if [ "$rc" != "$want_rc" ]; then
    bad "$name" "exit $rc want $want_rc"
    return
  fi
  if [ "$want_ra" != - ] && [ "${ra:-}" != "$want_ra" ]; then
    bad "$name" "RA_ONLAB=${ra:-empty} want $want_ra"
    return
  fi
  ok "$name"
}

check_onlab() {
  local name=$1 ssid=$2 want=$3 lab=${4-}
  local snap got snap_rc
  if ! declare -F ra_onlab >/dev/null 2>&1; then
    bad "$name" "ra_onlab not defined"
    return
  fi
  if ! declare -F wsnap >/dev/null 2>&1; then
    bad "$name" "wsnap not defined"
    return
  fi
  snap=$(
    exec 2>"$D/err"
    export FAKE_STATE=COMPLETED
    if [ "$ssid" = __UNSET__ ]; then
      unset FAKE_SSID
    else
      export FAKE_SSID="$ssid"
    fi
    wsnap
  )
  snap_rc=$?
  if [ "$snap_rc" != 0 ]; then
    bad "$name" "wsnap exit $snap_rc"
    return
  fi
  if [ -n "$lab" ]; then
    got=$(
      export PF_FLOWS_LAB_SSID=$lab
      _pf_lab_hex=$(hex_of "$lab")
      export _pf_lab_hex
      if ra_onlab "$snap"; then printf '0\n'; else printf '1\n'; fi
    )
  else
    if ra_onlab "$snap"; then got=0; else got=1; fi
  fi
  if [ "$got" = "$want" ]; then
    ok "$name"
  else
    bad "$name" "ra_onlab returned $got want $want"
  fi
}

check_pair() {
  local name=$1 first=$2 second=$3 want_rc=$4
  local out rc
  if ! declare -F wguard >/dev/null 2>&1; then
    bad "$name" "wguard not defined"
    return
  fi
  out=$(
    exec 2>"$D/err"
    export REALAP=0
    export RA_DOWN=0
    export RA_ONLAB=0
    export WS0=
    export PF_FLOWS_HOME_SSID=
    export _pf_home_hex=
    export FAKE_STATE=COMPLETED
    export FAKE_SSID="$first"
    wguard "$name"
    export FAKE_SSID="$second"
    wguard "$name"
    printf 'ra=%s\n' "${RA_ONLAB-}"
  )
  rc=$?
  if [ "$rc" = "$want_rc" ]; then
    ok "$name"
  else
    bad "$name" "exit $rc want $want_rc (${out:-no-output})"
  fi
}

# name, ssid, home, REALAP, RA_DOWN, RA_ONLAB init, want exit, want RA_ONLAB (- skip), optional lab SSID
check_guard A 'pf1007-lab' '' 1 0 0 0 1
check_onlab A-onlab 'pf1007-lab' 0
check_guard B 'pf1007-lab x' '' 1 0 0 3 -
check_onlab B-onlab 'pf1007-lab x' 1
check_guard C 'pf1007-lab x' 'pf1007-lab x' 1 0 0 0 0
check_guard D 'pf1007-lab x' 'pf1007-lab x' 1 0 1 3 -
check_guard E 'pf1007-lab ' '' 1 0 0 3 -
check_onlab E-onlab 'pf1007-lab ' 1
check_guard F 'pf1007-lab ' 'x y' 1 0 0 3 -
check_guard G 'a  b' 'a b' 1 0 0 3 -
check_guard H 'a  b' 'a  b' 1 0 0 0 0
check_guard I 'a b' 'a b' 1 0 0 0 0
check_guard J-none __UNSET__ '' 1 1 0 0 -
check_guard J-other 'pf1007-lab x' '' 1 1 0 3 -
check_pair K-changed 'a  b' 'a b' 3
check_pair K-same 'a  b' 'a  b' 0

if declare -F ws_is >/dev/null 2>&1; then
  upper=$(printf '%s' "$_pf_lab_hex" | tr 'a-f' 'A-F')
  if ws_is lab "wpa_state=COMPLETED ssid_hex=x${upper} nets=1"; then
    ok L
  else
    bad L "ws_is lab on x-prefixed upper-case hex returned nonzero"
  fi
else
  bad L "ws_is not defined"
fi

sed -n "/<<'RA_UNSAVE'/,/^RA_UNSAVE\$/p" "$RUN" | sed '1d;$d' > "$D/unsave-raw.sh"

m_skip() {
  bad M-out "$1"
  bad M-file skipped
  bad M-temp skipped
}

if [ ! -s "$D/unsave-raw.sh" ]; then
  m_skip "RA_UNSAVE body not found"
else
  c_esc=$(printf '%s' "$D/wifi.conf" | sed -e 's/[\\&|]/\\&/g')
  w_esc=$(printf '%s' "$D/wc." | sed -e 's/[\\&|]/\\&/g')
  sed -e "s|/tmp/pfcfg/secrets/wifi.conf|${c_esc}|g" \
      -e "s|/tmp/wc.|${w_esc}|g" \
      "$D/unsave-raw.sh" > "$D/unsave.sh"
  if grep -F '/tmp/pfcfg/secrets/wifi.conf' "$D/unsave.sh" >/dev/null \
    || grep -F '/tmp/wc.' "$D/unsave.sh" >/dev/null; then
    m_skip "temp path rewrite missed"
  else
    cat > "$D/wifi.conf" << 'EOF'
network
ssid_hex=0011
key_mgmt=NONE
network
ssid_hex=7066313030372d6c6162
key_mgmt=WPA-PSK
psk=fake-not-real-0000
network
ssid_hex=7066313030372D6C6162
key_mgmt=WPA-PSK
psk=fake-not-real-0000
EOF
    printf '%s\n' network ssid_hex=0011 key_mgmt=NONE > "$D/expect.conf"
    mout=$(sh "$D/unsave.sh" 2>"$D/unsave.err")
    mrc=$?
    if [ "$mrc" = 0 ] && [ "$mout" = 'UNSAVE nets=1 lab=0' ]; then
      ok M-out
    else
      bad M-out "exit $mrc output '${mout:-empty}'"
    fi
    if cmp -s "$D/wifi.conf" "$D/expect.conf"; then
      ok M-file
    else
      nets=$(grep -c '^network$' "$D/wifi.conf" || true)
      labs=$(grep -ci '^ssid_hex=7066313030372d6c6162$' "$D/wifi.conf" || true)
      bad M-file "networks=${nets:-0} lab=${labs:-0}"
    fi
    left=$(find "$D" -name 'wc.*' -print)
    if [ -z "$left" ]; then
      ok M-temp
    else
      bad M-temp "wc temp file left"
    fi
  fi
fi

# 6-byte and 12-byte SSIDs through the real redact. Lab name/hex stay inside the case subshell.
check_guard R6-lab 'labsix' '' 1 0 0 0 1 'labsix'
check_onlab R6-onlab 'labsix' 0 'labsix'
check_guard R6-other 'labsiy' '' 1 0 0 3 - 'labsix'
check_guard R6-home 'home66' 'home66' 1 0 0 0 0
check_guard R6-home-other 'home67' 'home66' 1 0 0 3 -
check_pair R6-change 'aaaaaa' 'bbbbbb' 3
check_pair R6-same 'aaaaaa' 'aaaaaa' 0
check_guard R12 'labtwelve123' '' 1 0 0 0 1 'labtwelve123'
check_guard R12-other 'labtwelve124' '' 1 0 0 3 - 'labtwelve123'
check_pair R12-change 'abcdefabcdef' 'abcdefabcdeg' 3

if ! declare -F wsnap >/dev/null 2>&1; then
  bad R-snap "wsnap not defined"
else
  snap=$(
    exec 2>"$D/err"
    export FAKE_STATE=COMPLETED
    export FAKE_SSID=aaaaaa
    wsnap
  )
  snap_rc=$?
  if [ "$snap_rc" != 0 ]; then
    bad R-snap "wsnap exit $snap_rc"
  elif [ -z "${snap:-}" ]; then
    bad R-snap "empty snapshot"
  else
    case "$snap" in
      *'<mac>'*) bad R-snap "snapshot contains <mac>";;
      *'ssid_hex=x'*) ok R-snap;;
      *) bad R-snap "snapshot has no x-prefixed ssid_hex";;
    esac
  fi
fi

finish
