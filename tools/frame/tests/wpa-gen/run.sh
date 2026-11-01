#!/bin/sh
# run.sh: test wpa-gen.sh with busybox applets only. Not root, so the test copy swaps WANT_UID/DIR_UID for this uid
# by pointing PASSWD at a generated passwd (pf1007 -> this uid) and DIR_UID at this uid; cases 12/19/20 use other passwd
# files to prove the owner check, the 1007 fallback and the non-numeric refusal. Writes out/; bb/ and results.txt go in a
# mktemp dir under $TMPDIR (default /tmp), removed on exit.
set -u; T=$(cd "$(dirname "$0")" && pwd); SRC=${1:-$HOME/pf1007/sdboot/stage2/wpa-gen.sh}; ME=$(id -u)
WK=$(mktemp -d "${TMPDIR:-/tmp}/wpagen-bb.XXXXXX") || exit 2; trap 'rm -rf "$WK"' EXIT; trap 'exit 2' HUP INT TERM
BB=$WK/bb; rm -rf "$T/out"; mkdir -p "$BB" "$T/out"; for a in $(busybox --list); do ln -s "$(command -v busybox)" "$BB/$a"; done
mk() { sed -e "s#^PATH=[^;]*;#PATH=$BB;#" -e "s#^PASSWD=/etc/passwd; WANT_USER=pf1007; DIR_UID=0;#PASSWD=$1; WANT_USER=pf1007; DIR_UID=$ME;#" "$SRC" > "$2"
  grep -q "^PASSWD=$1;" "$2" || { echo "run.sh: test copy substitution failed" >&2; exit 2; }; }
printf 'root:x:0:0::/:/bin/sh\npf1007:x:%s:%s::/:/bin/false\n' "$ME" "$ME" > "$T/out/passwd-me"
printf 'root:x:0:0::/:/bin/sh\npf1007:x:1007:1007::/:/bin/false\n' > "$T/out/passwd-1007"
printf 'root:x:0:0::/:/bin/sh\n' > "$T/out/passwd-nouser"; printf 'pf1007:x:10x7:1007::/:/bin/false\n' > "$T/out/passwd-bad"
mk "$T/out/passwd-me" "$T/out/wg-test.sh"; mk "$T/out/passwd-1007" "$T/out/wg-owner.sh"
mk "$T/out/passwd-nouser" "$T/out/wg-nouser.sh"; mk "$T/out/passwd-bad" "$T/out/wg-baduid.sh"
WL='^(ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007|country=US|ap_scan=1|network=\{|\}|	ssid=([0-9a-f]{2}){1,32}|	key_mgmt=(NONE|WPA-PSK)|	psk=[0-9a-f]{64}|	priority=[12]|#wpa-gen [0-9]+ [0-9]+)$'
HO='[ "$(wc -l < "$c")" -eq 3 ] && [ "$(grep -c "^#wpa-gen" "$c")" = 0 ]'
Z0='[ "$(tail -n 1 "$c")" = "#wpa-gen 0 0" ]'
P=0; F=0; R=$WK/results.txt; echo "wpa-gen.sh $(sha256sum "$SRC" | cut -c1-64) busybox $(busybox | head -1 | cut -d' ' -f2) $(date)" > "$R"
chk() { # name script input expect_rc expect_networks [extra-check-cmd]
  n=$1; o=$(mktemp -d "$T/out/d.XXXXXX"); chmod 700 "$o"; c="$o/wpa.conf"; e=${6:-true}
  msg=$(cd "$o" && eval "${PRE:-:}"; if [ "$2" = timeout1 ]; then timeout 1 busybox sh "$W" "$3" "$c"; else busybox sh "$2" "$3" "$c"; fi 2>&1); rc=$?; nets=none; [ -f "$c" ] && nets=$(grep -c "^network=" "$c"; :)
  bad=0; [ -f "$c" ] && bad=$(LC_ALL=C grep -cvE "$WL" "$c"; :); leak=$(printf "%s" "$msg" | grep -cE "fake|evil|0123456789abcdef|ABCDEF"; :)
  printf '%s\n' "$msg" > "$o/msg"
  ex=$(o=$o c=$c; eval "$e" && echo ok || echo FAILED)
  if [ "$rc" = "$4" ] && [ "$nets" = "$5" ] && [ "$bad" = 0 ] && [ "$leak" = 0 ] && [ "$ex" = ok ]; then r=PASS; P=$((P+1)); else r=FAIL; F=$((F+1)); fi
  echo "$r $n: rc=$rc/$4 networks=$nets/$5 non_whitelisted=$bad value_leaks=$leak extra=$ex | $(printf '%s' "$msg" | tr '\n' ';')" >> "$R"; PRE=""; }
X=$T/fixtures; W=$T/out/wg-test.sh
chk 01-valid "$W" "$X/01-valid" 0 2
for f in 02-quoted-psk 03-injected-brace 04-extra-key 05-uppercase-hex 06-psk-31 08-duplicate-key 09-control-char 10-bad-keymgmt; do chk $f "$W" "$X/$f" 3 0; done
chk 07-empty "$W" "$X/07-empty" 1 0 "$HO"
# Exact header bytes. 07-empty is the zero-byte file. Missing creds stay exit 0 (case 18).
printf '\n' > "$T/out/in-blank"; chmod 600 "$T/out/in-blank"
printf 'v=1' > "$T/out/in-v1"; chmod 600 "$T/out/in-v1"
printf 'v=1\n' > "$T/out/in-v1nl"; chmod 600 "$T/out/in-v1nl"
printf 'v=1\n\n' > "$T/out/in-v1nn"; chmod 600 "$T/out/in-v1nn"
printf 'v=2\n' > "$T/out/in-v2"; chmod 600 "$T/out/in-v2"
printf 'v=1\r' > "$T/out/in-v1cr"; chmod 600 "$T/out/in-v1cr"
printf ' v=1\n' > "$T/out/in-v1sp"; chmod 600 "$T/out/in-v1sp"
printf 'v=1\njunk\n' > "$T/out/in-v1junk"; chmod 600 "$T/out/in-v1junk"
chk 23-blank-first "$W" "$T/out/in-blank" 1 0 "$HO"
chk 24-v1-nonewline "$W" "$T/out/in-v1" 0 0 "$Z0"
chk 25-v1-newline "$W" "$T/out/in-v1nl" 0 0 "$Z0"
chk 26-v1-extra-blank "$W" "$T/out/in-v1nn" 1 0 "$HO"
chk 27-v2 "$W" "$T/out/in-v2" 1 0 "$HO"
chk 28-v1-cr "$W" "$T/out/in-v1cr" 1 0 "$HO"
chk 29-v1-space "$W" "$T/out/in-v1sp" 1 0 "$HO"
chk 30-v1-junk "$W" "$T/out/in-v1junk" 1 0 "$HO"
ln -sf "$X/01-valid" "$T/out/link.conf"; chk 11-symlink "$W" "$T/out/link.conf" 1 0 '[ "$(grep -c "^ctrl_interface=" "$c")" = 1 ]'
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
# refuse and $OUT. 07/11/12/13/14/19/20/21/22/23/26-30 already refuse with $OUT missing and expect a header-only file.
# Trusted bytes are a whitelist config that is not header-only, so a rewrite fails the sha compare.
KEPT='ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007
country=US
ap_scan=1
#wpa-gen 9 9'
LOG_KEEP='grep -qxF "wpa-gen: input refused (bad-header); previous config kept" "$o/msg"'
LOG_NEW='grep -qxF "wpa-gen: input refused (bad-header); header-only config" "$o/msg"'
LOG_WFAIL='grep -qxF "wpa-gen: write failed" "$o/msg"'
: > "$T/out/chown-probe"
if chown 1 "$T/out/chown-probe" 2>/dev/null; then UNOWN=1; echo "note: untrusted-owner case chowns the output to another uid" >> "$R"
else UNOWN=0; echo "note: chown unavailable; untrusted-owner case uses a group/other-writable output (mode 666)" >> "$R"; fi
rm -f "$T/out/chown-probe"
chk 31-refuse-missing-out "$W" "$T/out/in-blank" 1 0 "$HO && $LOG_NEW"
# umask 000 then chmod 600: the fixture is mode 0600 and nlink 1 even when the caller umask is loose.
PRE='umask 000; printf "%s\n" "$KEPT" > "$PWD/wpa.conf"; chmod 600 "$PWD/wpa.conf"; [ "$(stat -c "%a %h" "$PWD/wpa.conf")" = "600 1" ]; sha256sum "$PWD/wpa.conf" | cut -c1-64 > "$T/out/keep.sha"'
chk 32-refuse-keeps-trusted "$W" "$T/out/in-blank" 1 0 '[ "$(stat -c "%a %h" "$c")" = "600 1" ] && [ "$(sha256sum "$c" | cut -c1-64)" = "$(cat "$T/out/keep.sha")" ] && '"$LOG_KEEP"
PRE='printf "%s\n" sentinel > "$T/out/symtarget"; sha256sum "$T/out/symtarget" | cut -c1-64 > "$T/out/sym.sha"; ln -s "$T/out/symtarget" "$PWD/wpa.conf"'
chk 33-refuse-replaces-symlink "$W" "$T/out/in-blank" 1 0 "$HO && [ ! -L \"\$c\" ] && [ -f \"\$c\" ] && [ \"\$(sha256sum \"\$T/out/symtarget\" | cut -c1-64)\" = \"\$(cat \"\$T/out/sym.sha\")\" ] && $LOG_NEW"
if [ "$UNOWN" = 1 ]; then PRE='printf "%s\n" OLDCFG > "$PWD/wpa.conf"; chmod 600 "$PWD/wpa.conf"; chown 1 "$PWD/wpa.conf"'
else PRE='printf "%s\n" OLDCFG > "$PWD/wpa.conf"; chmod 666 "$PWD/wpa.conf"'; fi
chk 34-refuse-replaces-untrusted "$W" "$T/out/in-blank" 1 0 "$HO && ! grep -qxF OLDCFG \"\$c\" && $LOG_NEW"
PRE='printf "%s\n" "$KEPT" > "$PWD/wpa.conf"; chmod 600 "$PWD/wpa.conf"; sha256sum "$PWD/wpa.conf" | cut -c1-64 > "$T/out/was.sha"'
chk 35-valid-replaces-trusted "$W" "$X/01-valid" 0 2 '[ "$(sha256sum "$c" | cut -c1-64)" != "$(cat "$T/out/was.sha")" ] && [ "$(tail -n 1 "$c")" = "#wpa-gen 2 0" ]'
# publish: directory check first, then mv -fT, so a directory or a symlink to one that appears after the check is never written into.
pub=$(grep -F 'publish() {' "$SRC" || true)
case $pub in
  *'[ ! -d "$OUT" ]'*'mv -fT -- "$TMP" "$OUT"'*) echo "PASS publish-mv-fT-after-dir-check" >> "$R"; P=$((P+1));;
  *) echo "FAIL publish-mv-fT-after-dir-check: $pub" >> "$R"; F=$((F+1));;
esac
PRE='mkdir "$PWD/wpa.conf"'
chk 36-refuse-out-is-directory "$W" "$T/out/in-blank" 2 none '[ -d "$c" ] && [ ! -L "$c" ] && [ -z "$(ls -A "$c")" ] && '"$LOG_WFAIL"
# A symlink to a directory at the output path is exit 2. Directory check first, then mv -fT, so a directory or a
# symlink to one that appears after the check is never written into. The link stays and the target is unchanged.
PRE='mkdir "$T/out/victim"; printf "%s\n" sentinel > "$T/out/victim/keep"; ln -s "$T/out/victim" "$PWD/wpa.conf"'
chk 37-refuse-symlink-to-dir "$W" "$T/out/in-blank" 2 none '[ -L "$c" ] && [ "$(cat "$T/out/victim/keep")" = sentinel ] && [ "$(ls "$T/out/victim")" = keep ] && '"$LOG_WFAIL"
PRE='printf "%s\n" OLDCFG > "$PWD/wpa.conf"; chmod 640 "$PWD/wpa.conf"; [ "$(stat -c "%a" "$PWD/wpa.conf")" = 640 ]'
chk 38-refuse-replaces-mode-0640 "$W" "$T/out/in-blank" 1 0 "$HO && ! grep -qxF OLDCFG \"\$c\" && $LOG_NEW"
PRE='printf "%s\n" OLDCFG > "$PWD/wpa.conf"; chmod 604 "$PWD/wpa.conf"; [ "$(stat -c "%a" "$PWD/wpa.conf")" = 604 ]'
chk 39-refuse-replaces-mode-0604 "$W" "$T/out/in-blank" 1 0 "$HO && ! grep -qxF OLDCFG \"\$c\" && $LOG_NEW"
# setuid 4600 if that bit sticks; otherwise setgid 2600 or sticky 1600. Skip only when none of them stick.
: > "$T/out/mode-probe"; SPEC=
try_mode() { chmod "$1" "$T/out/mode-probe" 2>/dev/null && [ "$(stat -c '%a' "$T/out/mode-probe")" = "$1" ]; }
if try_mode 4600; then SPEC=4600; echo "note: special-bit case uses setuid mode 4600" >> "$R"
elif try_mode 2600; then SPEC=2600; echo "note: chmod 4600 did not stick; special-bit case uses setgid mode 2600" >> "$R"
elif try_mode 1600; then SPEC=1600; echo "note: chmod 4600 and 2600 did not stick; special-bit case uses sticky mode 1600" >> "$R"
else echo "note: skip special-bit case; chmod 4600, 2600, and 1600 did not stick" >> "$R"; fi
rm -f "$T/out/mode-probe"
if [ -n "$SPEC" ]; then
  PRE="printf '%s\n' OLDCFG > \"\$PWD/wpa.conf\"; chmod $SPEC \"\$PWD/wpa.conf\"; [ \"\$(stat -c '%a' \"\$PWD/wpa.conf\")\" = $SPEC ]"
  chk "40-refuse-replaces-mode-$SPEC" "$W" "$T/out/in-blank" 1 0 "$HO && ! grep -qxF OLDCFG \"\$c\" && $LOG_NEW"
fi
PRE='printf "%s\n" OLDCFG > "$PWD/wpa.conf"; chmod 600 "$PWD/wpa.conf"; ln "$PWD/wpa.conf" "$T/out/hard-other"; [ "$(stat -c "%a %h" "$PWD/wpa.conf")" = "600 2" ]; sha256sum "$T/out/hard-other" | cut -c1-64 > "$T/out/hard.sha"'
chk 41-refuse-replaces-hardlink "$W" "$T/out/in-blank" 1 0 "$HO && ! grep -qxF OLDCFG \"\$c\" && [ \"\$(stat -c '%i' \"\$c\")\" != \"\$(stat -c '%i' \"$T/out/hard-other\")\" ] && [ \"\$(stat -c '%h' \"$T/out/hard-other\")\" = 1 ] && [ \"\$(sha256sum \"$T/out/hard-other\" | cut -c1-64)\" = \"\$(cat \"$T/out/hard.sha\")\" ] && $LOG_NEW"
echo "TOTAL pass=$P fail=$F" >> "$R"; cat "$R"; [ "$F" = 0 ]
