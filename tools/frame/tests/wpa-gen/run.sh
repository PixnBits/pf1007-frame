#!/bin/sh
# run.sh: test wpa-gen.sh with busybox applets only. Not root, so the test copy swaps WANT_UID/DIR_UID for this uid
# by pointing PASSWD at a generated passwd (pf1007 -> this uid) and DIR_UID at this uid; cases 12/19/20 use other passwd
# files to prove the owner check, the 1007 fallback and the non-numeric refusal. Writes out/ and results.txt.
set -u; T=$(cd "$(dirname "$0")" && pwd); SRC=${1:-$HOME/pf1007/sdboot/stage2/wpa-gen.sh}; ME=$(id -u)
BB=$T/bb; rm -rf "$BB" "$T/out"; mkdir -p "$BB" "$T/out"; for a in $(busybox --list); do ln -s "$(command -v busybox)" "$BB/$a"; done
mk() { sed -e "s#^PATH=[^;]*;#PATH=$BB;#" -e "s#^PASSWD=/etc/passwd; WANT_USER=pf1007; DIR_UID=0;#PASSWD=$1; WANT_USER=pf1007; DIR_UID=$ME;#" "$SRC" > "$2"
  grep -q "^PASSWD=$1;" "$2" || { echo "run.sh: test copy substitution failed" >&2; exit 2; }; }
printf 'root:x:0:0::/:/bin/sh\npf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$T/out/passwd-me"
printf 'root:x:0:0::/:/bin/sh\npf1007:x:1007:1007::/:/bin/false\n' > "$T/out/passwd-1007"
printf 'root:x:0:0::/:/bin/sh\n' > "$T/out/passwd-nouser"; printf 'pf1007:x:10x7:1007::/:/bin/false\n' > "$T/out/passwd-bad"
mk "$T/out/passwd-me" "$T/out/wg-test.sh"; mk "$T/out/passwd-1007" "$T/out/wg-owner.sh"
mk "$T/out/passwd-nouser" "$T/out/wg-nouser.sh"; mk "$T/out/passwd-bad" "$T/out/wg-baduid.sh"
WL='^(ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007|update_config=0|country=US|ap_scan=1|network=\{|\}|	ssid=([0-9a-f]{2}){1,32}|	key_mgmt=(NONE|WPA-PSK)|	psk=[0-9a-f]{64}|#wpa-gen [0-9]+ [0-9]+)$'
P=0; F=0; R=$T/results.txt; echo "wpa-gen.sh $(sha256sum "$SRC" | cut -c1-64) busybox $(busybox | head -1 | cut -d' ' -f2) $(date)" > "$R"
chk() { # name script input expect_rc expect_networks [extra-check-cmd]
  n=$1; o=$(mktemp -d "$T/out/d.XXXXXX"); chmod 700 "$o"; c="$o/wpa.conf"; e=${6:-true}
  msg=$(cd "$o" && eval "${PRE:-:}"; if [ "$2" = timeout1 ]; then timeout 1 busybox sh "$W" "$3" "$c"; else busybox sh "$2" "$3" "$c"; fi 2>&1); rc=$?; nets=none; [ -f "$c" ] && nets=$(grep -c "^network=" "$c"; :)
  bad=0; [ -f "$c" ] && bad=$(LC_ALL=C grep -cvE "$WL" "$c"; :); leak=$(printf "%s" "$msg" | grep -cE "fake|evil|0123456789abcdef|ABCDEF"; :)
  ex=$(o=$o c=$c; eval "$e" && echo ok || echo FAILED)
  if [ "$rc" = "$4" ] && [ "$nets" = "$5" ] && [ "$bad" = 0 ] && [ "$leak" = 0 ] && [ "$ex" = ok ]; then r=PASS; P=$((P+1)); else r=FAIL; F=$((F+1)); fi
  echo "$r $n: rc=$rc/$4 networks=$nets/$5 non_whitelisted=$bad value_leaks=$leak extra=$ex | $(printf '%s' "$msg" | tr '\n' ';')" >> "$R"; PRE=""; }
X=$T/fixtures; W=$T/out/wg-test.sh
chk 01-valid "$W" "$X/01-valid" 0 2
for f in 02-quoted-psk 03-injected-brace 04-extra-key 05-uppercase-hex 06-psk-31 08-duplicate-key 09-control-char 10-bad-keymgmt; do chk $f "$W" "$X/$f" 3 0; done
chk 07-empty "$W" "$X/07-empty" 0 0
ln -sf "$X/01-valid" "$T/out/link.conf"; chk 11-symlink "$W" "$T/out/link.conf" 1 0 '[ "$(grep -c "^update_config=0" "$c")" = 1 ]'
chk 12-wrong-owner "$T/out/wg-owner.sh" "$X/01-valid" 1 0
cp "$X/01-valid" "$T/out/m644"; chmod 644 "$T/out/m644"; chk 14-mode-0644 "$W" "$T/out/m644" 1 0
chk 13-oversize "$W" "$X/13-oversize" 1 0
echo sentinel > "$T/out/sentinel"
PRE='for p in "$PWD/wpa.conf.XXXXXX" "$PWD/wpa.conf.tmp" $(i=1; while [ $i -le 400 ]; do echo "$PWD/wpa.conf.tmp.$i"; i=$((i+1)); done); do ln -s "$T/out/sentinel" "$p"; done'
chk 15-planted-tmp-symlink "$W" "$X/01-valid" 0 2 '[ "$(cat "$T/out/sentinel")" = sentinel ] && [ ! -L "$c" ]'
echo sentinel > "$T/out/sentinel"; PRE='ln -s "$T/out/sentinel" "$PWD/wpa.conf"'
chk 16-output-is-symlink "$W" "$X/01-valid" 0 2 '[ "$(cat "$T/out/sentinel")" = sentinel ] && [ ! -L "$c" ] && [ -f "$c" ]'
PRE='chmod 770 "$PWD"'; chk 17-outdir-group-writable "$W" "$X/01-valid" 2 none
chk 18-missing-creds "$W" "$X/does-not-exist" 0 0
chk 19-no-pf1007-user-fallback-1007 "$T/out/wg-nouser.sh" "$X/01-valid" 1 0
chk 20-non-numeric-uid "$T/out/wg-baduid.sh" "$X/01-valid" 1 0
rm -f "$T/out/fifo"; mkfifo "$T/out/fifo"; t0=$(date +%s%N)
chk 21-fifo "timeout1" "$T/out/fifo" 1 0 '[ $(( ($(date +%s%N) - t0) / 1000000 )) -lt 1000 ]'; rm -f "$T/out/fifo"
# 22: simulate the FIFO swapped in after the -f precheck (precheck line removed in a test copy): the 3<> open must not
# block and the fd check must refuse it within 1 s.
grep -v '^\[ -f "\$IN" \] && \[ ! -L "\$IN" \] || refuse not-regular$' "$T/out/wg-test.sh" > "$T/out/wg-race.sh"
[ "$(wc -l < "$T/out/wg-race.sh")" -lt "$(wc -l < "$T/out/wg-test.sh")" ] || echo "FAIL 22 precheck not removed" >> "$R"
mkfifo "$T/out/fifo"; t0=$(date +%s%N); W0=$W; W=$T/out/wg-race.sh
chk 22-fifo-after-precheck "timeout1" "$T/out/fifo" 1 0 '[ $(( ($(date +%s%N) - t0) / 1000000 )) -lt 1000 ]'; W=$W0; rm -f "$T/out/fifo"
echo "TOTAL pass=$P fail=$F" >> "$R"; cat "$R"; [ "$F" = 0 ]
