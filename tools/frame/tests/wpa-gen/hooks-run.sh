#!/bin/sh
# Repo test driver for tools/frame/wpa-gen.sh. The copied Frame files (wpa-gen.sh, run.sh, check.sh, fixtures/) are
# never edited: (1) Frame's own run.sh is run unchanged from a scratch copy under $TMPDIR (fixtures chmod 600 there,
# since git does not keep 0600); (2) the docs/HOOKS.md cases in hooks-cases/ + hooks-expect.txt are run against a
# test copy of wpa-gen.sh with WANT_UID/DIR_UID set to this uid (same substitution Frame's run.sh uses).
# Per case: exit code, network count, whitelist, exact 4-line header (incl. update_config=0, country=US), exact
# block layout, per-block skip log line, no input values in logs/output. Exit non-zero on any failure.
set -u
H=$(cd "$(dirname "$0")" && pwd); GEN=$H/../../wpa-gen.sh; ME=$(id -u)
T=$(mktemp -d "${TMPDIR:-/tmp}/wpagen.XXXXXX"); trap 'rm -rf "$T"' EXIT
fail=0; pass=0
# (1) Frame suite
mkdir "$T/frame" && cp "$H/run.sh" "$H/check.sh" "$T/frame/" && cp -r "$H/fixtures" "$T/frame/" && chmod 600 "$T/frame/fixtures/"*
if sh "$T/frame/run.sh" "$GEN" > "$T/frame.log" 2>&1; then fr=ok; else fr=FAIL; fail=$((fail+1)); fi
grep '^FAIL' "$T/frame.log"; echo "frame run.sh: $fr ($(grep '^TOTAL' "$T/frame.log"))"
# (2) HOOKS.md cases
sed "s/^WANT_UID=1007; DIR_UID=0;/WANT_UID=$ME; DIR_UID=$ME;/" "$GEN" > "$T/wg.sh"
grep -q "^WANT_UID=$ME; DIR_UID=$ME;" "$T/wg.sh" || { echo "FAIL: cannot make test copy"; exit 1; }
HDR='ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007
update_config=0
country=US
ap_scan=1'
WL='^(ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007|update_config=0|country=US|ap_scan=1|network=\{|\}|	ssid=([0-9a-f]{2}){1,32}|	key_mgmt=(NONE|WPA-PSK)|	psk=[0-9a-f]{64}|#wpa-gen [0-9]+ [0-9]+)$'
P=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef; S=746573742d6e6574
while IFS='|' read -r n rc nets lg; do
  case $n in ''|'#'*) continue;; esac
  d=$(mktemp -d "$T/c.XXXXXX"); chmod 700 "$d"; in=$d/wifi.conf; out=$d/wpa.conf; why=""
  [ -f "$H/hooks-cases/$n" ] && { cp "$H/hooks-cases/$n" "$in"; chmod 600 "$in"; }
  sh "$T/wg.sh" "$in" "$out" > "$d/log" 2>&1; r=$?
  [ "$r" = "$rc" ] || why="$why exit=$r/want$rc"
  if [ -f "$out" ]; then
    k=$(grep -c '^network={' "$out"); [ "$k" = "$nets" ] || why="$why networks=$k/want$nets"
    LC_ALL=C grep -qvE "$WL" "$out" && why="$why whitelist"
    [ "$(head -4 "$out")" = "$HDR" ] || why="$why header"
    [ "$(grep -c update_config "$out")" = 1 ] || why="$why update_config"
  else why="$why no-output"; fi
  if [ "$lg" = - ]; then grep -q 'skip block' "$d/log" && why="$why unexpected-skip-log"
  else grep -qxF "$lg" "$d/log" || why="$why skip-log"; fi
  if [ -f "$in" ]; then
    for v in $(sed -n 's/^[a-z_]*=//p' "$in" | tr -c 'A-Za-z0-9\n' '\n' | awk 'length>=4' | sort -u); do
      case $v in NONE|PSK|WPA) continue;; esac  # fixed keywords that appear in reason text
      grep -qF -- "$v" "$d/log" && why="$why log-leak"
      grep -vE '^	(ssid=|psk=)' "$out" | grep -qF -- "$v" && why="$why out-leak"
    done
  fi
  case $n in # exact block layout as written
    h01-valid-psk) [ "$(sed -n '5,9p' "$out")" = "$(printf 'network={\n\tssid=%s\n\tkey_mgmt=WPA-PSK\n\tpsk=%s\n}' $S $P)" ] || why="$why layout";;
    h02-valid-none) [ "$(sed -n '5,8p' "$out")" = "$(printf 'network={\n\tssid=6f70656e\n\tkey_mgmt=NONE\n}')" ] || why="$why layout";;
    h32-no-file) [ "$(cat "$out")" = "$HDR" ] || why="$why not-header-only";;
  esac
  if [ -z "$why" ]; then pass=$((pass+1)); echo "ok   $n exit=$r"; else fail=$((fail+1)); echo "FAIL $n:$why"; fi
done < "$H/hooks-expect.txt"
# Static: the watcher logs wpa-gen's exit status right after the call (non-zero exit is propagated to the log).
# shellcheck disable=SC2016
if grep -qF '"$G" "$WC" "$C" >> "$W" 2>&1; echo "wpa-gen rc=$?" >> "$W"' "$H/../../pf-standalone-reapply.sh"; then pass=$((pass+1)); echo "ok   watcher-logs-rc"
else fail=$((fail+1)); echo "FAIL watcher-logs-rc"; fi
echo "wpa-gen tests: $pass passed, $fail failed (plus frame run.sh: $fr)"
[ "$fail" = 0 ]
