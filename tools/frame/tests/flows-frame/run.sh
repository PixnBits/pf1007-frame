#!/bin/sh
# Config checks for tools/frame/flows-frame/run.sh.
# Stubs record a marker line if the runner invokes them. Paths stay under $TMPDIR.
# Nothing here is named /tmp/pf1007-*. No device, no secrets.
set -u

: "${TMPDIR:=/tmp}"
H=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd) || exit 1
ROOT=$(CDPATH='' cd -- "$H/../../../.." && pwd) || exit 1
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
RUN=$ROOT/tools/frame/flows-frame/run.sh
[ -f "$RUN" ] || { echo "missing $RUN" >&2; exit 1; }

D=$(mktemp -d "$TMPDIR/flowsframe-cfg.XXXXXX") || exit 1
pf_tmp_register "$D"
trap 'rm -rf "$D"' EXIT
MARKER=$D/marker

# python3: run.sh starts pfsh with python3, and realap by direct exec.
printf '%s\n' \
  '#!/usr/bin/env python3' \
  "p = open('$MARKER', 'a')" \
  'p.write("invoked\n")' \
  'p.close()' > "$D/pfsh" || exit 1
cp "$D/pfsh" "$D/realap" || exit 1
chmod 755 "$D/pfsh" "$D/realap" || exit 1

pass=0
fail=0

write_cfg() {
  _home=$1
  _realap=$2
  cat > "$D/cfg" << EOF
PF_FLOWS_PF_DIR="$D/pfdir"
PF_FLOWS_HELPER_DIR="$D/helper"
PF_FLOWS_PFSH="$D/pfsh"
PF_FLOWS_FBSPLIT="$D/fbsplit.py"
PF_FLOWS_SERIAL="$D/serial"
PF_FLOWS_LOG_ROOT="$D/logroot"
TAG="cfgtest"
LOG="$D/log"
REPO="$D/repo"
REALAP="$_realap"
PF_FLOWS_LAB_SSID="pf1007-lab"
PF_FLOWS_LAB_CON="pf1007-lab-ap"
PF_FLOWS_REALAP_SH="$D/realap"
PF_FLOWS_REALAP_CONF="$D/realap.conf"
PF_FLOWS_HOME_SSID="$_home"
PF_FLOWS_SYNO_CONF="$D/syno.conf"
PF_FLOWS_FR_RUN="$D/fr-run"
PF_FLOWS_FR_HOOKC="$D/hookc"
PF_FLOWS_FR_UI="$D/ui-dev"
PF_FLOWS_FR_CFG="$D/pfcfg"
PF_FLOWS_FR_DEVLOG="$D/dev.log"
PF_FLOWS_FR_WPA_CTRL="$D/wpa-ctrl"
PF_FLOWS_FR_IFACE="wlan0"
PF_FLOWS_FR_CONFIG="$D/fr-config"
PF_FLOWS_FR_PHOTOS="$D/photos"
PF_FLOWS_FR_WPAGEN="$D/wpa-gen-lab.sh"
EOF
}

# Drop ambient PF_FLOWS_* / REALAP so only this file supplies them.
invoke() {
  rm -f "$MARKER"
  env -i PATH="$PATH" HOME="$D" LC_ALL=C \
    "$RUN" --config "$D/cfg" "$@" >"$D/out" 2>"$D/err"
}

ok() {
  pass=$((pass + 1))
  printf '%s\n' "ok   $1"
}

bad() {
  fail=$((fail + 1))
  if [ "$#" -ge 2 ]; then
    printf '%s\n' "FAIL $1: $2"
  else
    printf '%s\n' "FAIL $1"
  fi
}

# Equal SSIDs, normal run (no --print-config): pf_die before any stub runs.
check_equal() {
  _label=$1
  _realap=$2
  why=""
  write_cfg pf1007-lab "$_realap" || why="cfg"
  if [ -z "$why" ]; then
    invoke
    rc=$?
    [ "$rc" = 2 ] || why="$why exit=$rc"
    grep -qF 'PF_FLOWS_HOME_SSID must differ from PF_FLOWS_LAB_SSID' "$D/err" || why="$why no-message"
    [ ! -e "$MARKER" ] || why="$why marker"
  fi
  if [ -z "$why" ]; then
    ok "$_label"
  else
    bad "$_label" "$why"
  fi
}

# Past validation. --print-config exits 0 and does not invoke the stubs.
check_print() {
  _label=$1
  _home=$2
  _want=$3
  why=""
  write_cfg "$_home" 0 || why="cfg"
  if [ -z "$why" ]; then
    invoke --print-config
    rc=$?
    [ "$rc" = 0 ] || why="$why exit=$rc"
    if grep -qF 'must differ' "$D/err" || grep -qF 'must differ' "$D/out"; then
      why="$why must-differ"
    fi
    grep -qxF "$_want" "$D/out" || why="$why want-line"
    grep -qxF "PF_FLOWS_PFSH=$D/pfsh" "$D/out" || why="$why pfsh"
    grep -qxF "PF_FLOWS_REALAP_SH=$D/realap" "$D/out" || why="$why realap"
    [ ! -e "$MARKER" ] || why="$why marker"
  fi
  if [ -z "$why" ]; then
    ok "$_label"
  else
    bad "$_label" "$why"
  fi
}

check_equal "a equal SSID REALAP=1" 1
check_equal "a equal SSID REALAP=0" 0
check_print "b differ SSID --print-config" fake-home-net "PF_FLOWS_HOME_SSID=fake-home-net"
check_print "c empty HOME_SSID --print-config" "" "PF_FLOWS_HOME_SSID="

printf '%s\n' "flows-frame config tests: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
