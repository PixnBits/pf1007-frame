#!/bin/sh
# Test driver for tools/frame/wpa-gen.sh (copied verbatim from PF1007 Frame; never edit it here).
# Runs every fixture in fixtures/ (copied) and hooks-cases/ (docs/HOOKS.md wpa-gen cases) and checks:
# exit 0; network count == expected; check.sh whitelist (0 bad lines); exact ctrl_interface first line;
# no update_config line; each emitted block has ssid once, key_mgmt once, psk once iff WPA-PSK;
# no input field value (>=4 bytes) appears in the log (fixture path stripped) or output except validated hex.
# HOOKS.md items the copied script does not implement are printed as DIVERGE (informational, not failures).
set -u
H=$(cd "$(dirname "$0")" && pwd); GEN=$H/../../wpa-gen.sh; T=$(mktemp -d "${TMPDIR:-/tmp}/wpagen-test.XXXXXX")
trap 'rm -rf "$T"' EXIT
pass=0; fail=0
run() { # dir name expected
  in=$1/$2; out=$T/$2.conf; log=$T/$2.log; why=
  sh "$GEN" "$in" "$out" > "$log" 2>&1 || why="$why exit"
  [ -f "$out" ] || { echo "FAIL $2: no output"; fail=$((fail+1)); return; }
  n=$(grep -c '^network={' "$out"); [ "$n" = "$3" ] || why="$why count=$n/want$3"
  b=$(sh "$H/check.sh" "$out"); [ "$b" = 0 ] || why="$why whitelist=$b"
  [ "$(sed -n 1p "$out")" = "ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007" ] || why="$why ctrl_interface"
  grep -q 'update_config' "$out" && why="$why update_config"
  awk '/^network=\{/{s=k=p=0;m="";next} /^\tssid=/{s++} /^\tkey_mgmt=/{k++;m=$0} /^\tpsk=/{p++}
       /^\}/{if(s!=1||k!=1||p!=(m=="\tkey_mgmt=WPA-PSK"))bad=1} END{exit bad}' "$out" || why="$why keys"
  if [ -f "$in" ]; then
    for v in $(sed -n 's/^[a-z_]*=//p' "$in" | tr -c 'A-Za-z0-9\n' '\n' | awk 'length>=4' | sort -u); do
      sed "s|from $in\$||" "$log" | grep -qF -- "$v" && why="$why log-leak"
      grep -vE '^	(ssid=|psk=)' "$out" | grep -qF -- "$v" && case $v in NONE|PSK|WPA) ;; *) why="$why out-leak";; esac
    done
  fi
  if [ -z "$why" ]; then pass=$((pass+1)); echo "ok   $2 networks=$n"; else fail=$((fail+1)); echo "FAIL $2:$why"; fi
}
while read -r f e; do run "$H/fixtures" "$f" "$e"; done < "$H/fixtures-expect.txt"
while read -r f e; do run "$H/hooks-cases" "$f" "$e"; done < "$H/hooks-expect.txt"
# Spec divergences (HOOKS.md text vs copied script), informational:
o=$T/h26-bad-then-good.conf; l=$T/h26-bad-then-good.log
grep -q '^update_config=0$' "$o" || echo "DIVERGE: HOOKS.md says builder writes update_config=0; script omits the line (supplicant default 0)"
grep -q 'wpa-gen skip block 1 psk' "$l" || echo "DIVERGE: HOOKS.md says log 'wpa-gen skip block <n> <reason>'; script logs only a count ('# skipped N' in output, summary line on stdout)"
grep -q '^ssid=' "$T/h01-valid-psk.conf" || echo "DIVERGE: HOOKS.md block shape is unindented ssid/psk/key_mgmt; script emits tab-indented ssid, key_mgmt, psk (equivalent to wpa_supplicant)"
echo "wpa-gen tests: $pass passed, $fail failed"
[ "$fail" = 0 ]
