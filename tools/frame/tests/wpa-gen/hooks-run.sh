#!/bin/sh
# shellcheck disable=SC2016
# Repo test driver for tools/frame/wpa-gen.sh. (1) run.sh is run from a scratch copy under $TMPDIR (fixtures chmod
# 600 there, since git does not keep 0600). The zero-byte fixture expects exit 1. (2) the docs/HOOKS.md cases in
# hooks-cases/ + hooks-expect.txt are run against a test copy of wpa-gen.sh with WANT_UID/DIR_UID set to this uid
# (same substitution Frame's run.sh uses).
# Per case: exit code, network count, whitelist, exact 3-line header (country=US; no update_config line), exact
# block layout, per-block skip log line, no input values in logs/output. Exit non-zero on any failure.
set -u
PF_TMP_HELPER=$(CDPATH= cd -- "$(dirname "$0")/../../../.." && pwd)/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
H=$(cd "$(dirname "$0")" && pwd); GEN=$H/../../wpa-gen.sh; ME=$(id -u)
T=$(mktemp -d "${TMPDIR:-/tmp}/wpagen.XXXXXX"); trap 'rm -rf "$T"' EXIT
pf_tmp_register "$T"
fail=0; pass=0
# (1) Frame suite
mkdir "$T/frame" && cp "$H/run.sh" "$H/check.sh" "$T/frame/" && cp -r "$H/fixtures" "$T/frame/" && chmod 600 "$T/frame/fixtures/"*
if timeout 120 sh "$T/frame/run.sh" "$GEN" > "$T/frame.log" 2>&1; then fr=ok; else fr=FAIL; fail=$((fail+1)); fi
grep '^FAIL' "$T/frame.log"; echo "frame run.sh: $fr ($(grep '^TOTAL' "$T/frame.log"))"
# (2) HOOKS.md cases
# Test copies: PASSWD -> a generated passwd (pf1007 -> this uid), DIR_UID -> this uid (same substitution as Frame's run.sh).
mkwg() { sed "s#^PASSWD=/etc/passwd; WANT_USER=pf1007; DIR_UID=0;#PASSWD=$1; WANT_USER=pf1007; DIR_UID=$ME;#" "$GEN" > "$2"
  grep -q "^PASSWD=$1; WANT_USER=pf1007; DIR_UID=$ME;" "$2" || { echo "FAIL: cannot make test copy"; exit 1; }; }
printf 'root:x:0:0::/:/bin/sh\npf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$T/passwd-me"
printf 'pf1007:x:abc:1007::/:/bin/false\n' > "$T/passwd-bad"
mkwg "$T/passwd-me" "$T/wg.sh"; mkwg "$T/passwd-bad" "$T/wg-bad.sh"
HDR='ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007
country=US
ap_scan=1'
WL='^(ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007|country=US|ap_scan=1|network=\{|\}|	ssid=([0-9a-f]{2}){1,32}|	key_mgmt=(NONE|WPA-PSK)|	psk=[0-9a-f]{64}|	priority=[12]|#wpa-gen [0-9]+ [0-9]+)$'
P=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef; S=746573742d6e6574
while IFS='|' read -r n rc nets lg; do
  case $n in ''|'#'*) continue;; esac
  d=$(mktemp -d "$T/c.XXXXXX"); chmod 700 "$d"; in=$d/wifi.conf; out=$d/wpa.conf; why=""
  pf_tmp_register "$d"
  [ -f "$H/hooks-cases/$n" ] && { cp "$H/hooks-cases/$n" "$in"; chmod 600 "$in"; }
  timeout 5 sh "$T/wg.sh" "$in" "$out" > "$d/log" 2>&1; r=$?
  [ "$r" = "$rc" ] || why="$why exit=$r/want$rc"
  if [ -f "$out" ]; then
    k=$(grep -c '^network={' "$out"); [ "$k" = "$nets" ] || why="$why networks=$k/want$nets"
    LC_ALL=C grep -qvE "$WL" "$out" && why="$why whitelist"
    [ "$(head -3 "$out")" = "$HDR" ] || why="$why header"
    grep -q update_config "$out" && why="$why update_config"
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
    h01-valid-psk) [ "$(sed -n '4,9p' "$out")" = "$(printf 'network={\n\tssid=%s\n\tkey_mgmt=WPA-PSK\n\tpsk=%s\n\tpriority=1\n}' $S $P)" ] || why="$why layout";;
    h02-valid-none) [ "$(sed -n '4,8p' "$out")" = "$(printf 'network={\n\tssid=6f70656e\n\tkey_mgmt=NONE\n\tpriority=1\n}')" ] || why="$why layout";;
    h42-chosen-second)
      [ "$(awk '/ssid=746573742d6e6574/,/^}/ { if ($0 ~ /priority=/) print }' "$out")" = "$(printf '\tpriority=1')" ] || why="$why layout"
      [ "$(awk '/ssid=6578616d706c652d6775657374/,/^}/ { if ($0 ~ /priority=/) print }' "$out")" = "$(printf '\tpriority=2')" ] || why="$why layout";;
    h43-no-chosen)
      [ "$(grep -c "$(printf '\tpriority=1')" "$out")" = 2 ] || why="$why layout"
      grep -q "$(printf '\tpriority=2')" "$out" && why="$why layout";;
    h31-no-v1-header|h32-no-file|h33-zero-byte|h34-blank-first|h37-v1-extra-blank|h38-v2|h39-v1-cr|h40-v1-space|h41-v1-junk)
      [ "$(cat "$out")" = "$HDR" ] || why="$why not-header-only";;
    h35-v1-nonewline|h36-v1-newline)
      [ "$(tail -n 1 "$out")" = '#wpa-gen 0 0' ] || why="$why summary";;
  esac
  if [ -z "$why" ]; then pass=$((pass+1)); echo "ok   $n exit=$r"; else fail=$((fail+1)); echo "FAIL $n:$why"; fi
done < "$H/hooks-expect.txt"
# Static: the watcher logs wpa-gen's exit status right after the call (non-zero exit is propagated to the log).
# The pinned extract still writes $C. The proposal writes the staging path $ST.
# shellcheck disable=SC2016
pin=$H/../../pf-standalone-reapply.sh
prop=$H/../../pf-standalone.proposed.sh
if grep -qF '"$G" "$WC" "$C" >> "$W" 2>&1; GR=$?; echo "wpa-gen rc=$GR" >> "$W"' "$pin"; then pass=$((pass+1)); echo "ok   watcher-logs-rc ${pin##*/}"
else fail=$((fail+1)); echo "FAIL watcher-logs-rc ${pin##*/}"; fi
if grep -qF '"$G" "$WC" "$ST" >> "$W" 2>&1; GR=$?; echo "wpa-gen rc=$GR" >> "$W"' "$prop"; then pass=$((pass+1)); echo "ok   watcher-logs-rc ${prop##*/}"
else fail=$((fail+1)); echo "FAIL watcher-logs-rc ${prop##*/}"; fi
# Extra cases (CISO): each run is bounded by timeout, so a hang fails instead of blocking make test.
P1=$H/hooks-cases/h01-valid-psk
xc() { # name ok-condition
  if eval "$2"; then pass=$((pass+1)); echo "ok   $1"; else fail=$((fail+1)); echo "FAIL $1"; fi; }
d=$(mktemp -d "$T/x.XXXXXX"); chmod 700 "$d"; mkfifo "$d/wifi.conf"; t0=$(date +%s%N)
pf_tmp_register "$d"
timeout 5 sh "$T/wg.sh" "$d/wifi.conf" "$d/wpa.conf" > "$d/log" 2>&1; r=$?; ms=$(( ($(date +%s%N) - t0) / 1000000 ))
xc "x1-fifo-refused-fast (rc=$r ${ms}ms)" '[ "$r" = 1 ] && [ "$ms" -lt 2000 ] && [ "$(cat "$d/wpa.conf")" = "$HDR" ] && grep -q "not-regular" "$d/log"'
d=$(mktemp -d "$T/x.XXXXXX"); chmod 700 "$d"; cp "$P1" "$d/wifi.conf"; chmod 600 "$d/wifi.conf"; echo PREVIOUS > "$d/wpa.conf"; chmod 770 "$d"
pf_tmp_register "$d"
timeout 5 sh "$T/wg.sh" "$d/wifi.conf" "$d/wpa.conf" > "$d/log" 2>&1; r=$?; chmod 700 "$d"
xc "x2-exit2-keeps-previous-config (rc=$r)" '[ "$r" = 2 ] && [ "$(cat "$d/wpa.conf")" = PREVIOUS ] && [ "$(ls "$d" | wc -l)" = 3 ]'
d=$(mktemp -d "$T/x.XXXXXX"); chmod 700 "$d"; echo PREVIOUS > "$d/wpa.conf"
pf_tmp_register "$d"
timeout 5 sh "$T/wg.sh" "$d/wpa.conf" > "$d/log" 2>&1; r=$?
xc "x3-usage-exit2-keeps-previous (rc=$r)" '[ "$r" = 2 ] && [ "$(cat "$d/wpa.conf")" = PREVIOUS ]'
d=$(mktemp -d "$T/x.XXXXXX"); chmod 700 "$d"; cp "$P1" "$d/wifi.conf"; chmod 600 "$d/wifi.conf"
pf_tmp_register "$d"
timeout 5 sh "$T/wg-bad.sh" "$d/wifi.conf" "$d/wpa.conf" > "$d/log" 2>&1; r=$?
xc "x4-non-numeric-uid-refused (rc=$r)" '[ "$r" = 1 ] && [ "$(cat "$d/wpa.conf")" = "$HDR" ] && grep -q "uid-lookup" "$d/log"'
# Output check self-test: any update_config line (0 or 1) in a generated config is rejected by the whitelist,
# and the valid cases above produced none (checked per case).
for u in update_config=0 update_config=1; do
  printf '%s\n%s\n' "$HDR" "$u" > "$T/uc.conf"
  xc "x5-output-check-rejects-$u" 'LC_ALL=C grep -qvE "$WL" "$T/uc.conf"'
done
# Static: watcher skips reconfigure on wpa-gen exit 2.
# The proposal deletes the staging file before that log line, so the echo is not adjacent.
# shellcheck disable=SC2016
if grep -qF 'if [ "$GR" = 2 ]; then echo "reapply: wpa-gen rc=2, previous config kept; no reconfigure"' "$pin"; then pass=$((pass+1)); echo "ok   watcher-skips-reconfigure-on-2 ${pin##*/}"
else fail=$((fail+1)); echo "FAIL watcher-skips-reconfigure-on-2 ${pin##*/}"; fi
if grep -qF 'if [ "$GR" = 2 ]; then' "$prop" && grep -qF 'reapply: wpa-gen rc=2, previous config kept; no reconfigure' "$prop"; then pass=$((pass+1)); echo "ok   watcher-skips-reconfigure-on-2 ${prop##*/}"
else fail=$((fail+1)); echo "FAIL watcher-skips-reconfigure-on-2 ${prop##*/}"; fi
echo "wpa-gen tests: $pass passed, $fail failed (plus frame run.sh: $fr)"
[ "$fail" = 0 ]
