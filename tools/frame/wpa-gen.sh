#!/bin/sh
# wpa-gen.sh <wifi.conf> <out.conf>: build the RAM wpa_supplicant config from the UI's creds file (line 1 "v=1", then
# blocks "network" / ssid_hex= / key_mgmt= / psk=). Root only. Never prints an input value.
# Input: must not be a symlink; opened once on fd 3 and checked on that fd: regular file, uid 1007, mode 0600, <= 8 KiB,
#   and the opened path must be the given path itself. At most 8 KiB is read. A missing file is 0 networks, exit 0.
#   An existing file is 0 networks, exit 0, only when its bytes are exactly "v=1" or "v=1\n" (awk counts both as NR==1).
#   Any other first line is input refused (exit 1): zero-byte (NR==0), blank, "v=1\r", "v=2", " v=1".
#   A "v=1" file with no network line and any other bytes ("v=1\n\n" is NR==2, "v=1\njunk") is also exit 1.
# Blocks: emitted only if ssid_hex ^([0-9a-f]{2}){1,32}$, key_mgmt NONE (no psk) or WPA-PSK with psk ^[0-9a-f]{64}$,
#   and no other/unknown/duplicate line. Skips are logged as "wpa-gen skip block <n> <reason>" (reason words only).
#   A bad first line is not a skip, even when later lines look like blocks.
# chosen=: at most one line per block, value exactly "1". A second chosen line in the
#   block is "duplicate or missing key". Any other value is "bad chosen" (the value is not logged).
#   At most one block in the file may be chosen=1. A second chosen block refuses the input
#   (exit 1, reason duplicate-chosen) and does not emit. A chosen block is emitted with
#   priority=2. Every other block is priority=1. No chosen block: every block is priority=1.
#   priority= in the input is still an unknown line and skips that block. The output priority
#   is written by this script, never copied from the input.
# Output: dir must be a real dir owned by root with no group/other write; written via mktemp, chmod 600, sync.
#   The owner/mode check covers only the immediate parent directory of $OUT, not its ancestors.
#   Directory check first, then mv -fT, so a directory or a symlink to one that appears after the check is never written into.
#   A directory at $OUT, or a symlink to one, is exit 2; mv renames over a symlink to a file, never through it.
# Exit 2 paths (usage, output dir, mktemp, write, or a directory at $OUT) never replace $OUT.
# Exit: 0 written; 1 input refused (a trusted $OUT is kept, otherwise a header-only config is written);
#   2 output refused or write failed; 3 written, some blocks skipped.
# A trusted $OUT is an lstat (stat -c, no -L): regular file, not a symlink, owner $DIR_UID,
#   (mode & 077) == 0, (mode & 07000) == 0, and link count 1. Anything else is replaced by the header-only config.
set -eu
PATH=/usr/sbin:/usr/bin:/sbin:/bin; export PATH; umask 077; LC_ALL=C; export LC_ALL
PASSWD=/etc/passwd; WANT_USER=pf1007; DIR_UID=0; MAX=8192
# The creds owner is the pf1007 user's uid from passwd; 1007 only if the lookup finds nothing; non-numeric is refused below.
WANT_UID=$(awk -F: -v u="$WANT_USER" '$1 == u { print $3; exit }' "$PASSWD" 2>/dev/null) || WANT_UID=""; [ -n "$WANT_UID" ] || WANT_UID=1007
[ "$#" -eq 2 ] || { echo "wpa-gen: usage" >&2; exit 2; }
IN=$1; OUT=$2; D=$(dirname -- "$OUT"); TMP=""
cleanup() { [ -n "$TMP" ] && rm -f -- "$TMP"; return 0; }; trap cleanup EXIT; trap 'exit 2' HUP INT TERM
[ -d "$D" ] && [ ! -L "$D" ] || { echo "wpa-gen: output dir refused (missing or symlink)" >&2; exit 2; }
st=$(stat -c '%u %a' -- "$D") || exit 2; set -- $st; dm=$(( 0$2 ))
[ "$1" = "$DIR_UID" ] && [ $(( dm & 022 )) -eq 0 ] || { echo "wpa-gen: output dir refused (owner/mode)" >&2; exit 2; }
# header (no update_config line: this wpa_supplicant is built without config write and rejects that key, so it never rewrites the file); country=US: regulatory domain for the US-sold frame (channels 1-11, US power limits). Must match "iw reg set US".
header() { printf '%s\n' "ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007" "country=US" "ap_scan=1"; }
TMP=$(mktemp "$OUT.XXXXXX") || { echo "wpa-gen: mktemp failed" >&2; exit 2; }
publish() { [ ! -d "$OUT" ] || { echo "wpa-gen: write failed" >&2; exit 2; }; chmod 600 -- "$TMP" && sync && mv -fT -- "$TMP" "$OUT" || { echo "wpa-gen: write failed" >&2; exit 2; }; TMP=""; }
# Trusted $OUT (lstat: regular file, owner $DIR_UID, no group/other access, no setuid/setgid/sticky, nlink 1) stays.
# Anything else is replaced, or exit 2 if the path is a directory or mv cannot. A hard link is replaced: rename
# changes only this directory entry, so the other link's bytes stay.
refuse() { rsn=$1; keep=0
  if ost=$(stat -c '%f %u %a %h' -- "$OUT" 2>/dev/null); then
    IFS=' ' read -r rf_f rf_u rf_a rf_h <<EOF
$ost
EOF
    # %a is octal and may be 4 digits when a special bit is set. The leading 0 parses it as octal.
    rf_t=$(( 0x$rf_f & 0xF000 )); rf_m=$(( 0$rf_a ))
    if [ "$rf_t" -eq $(( 0x8000 )) ] && [ "$rf_u" = "$DIR_UID" ] && [ $(( rf_m & 077 )) -eq 0 ] && [ $(( rf_m & 07000 )) -eq 0 ] && [ "$rf_h" = 1 ]; then keep=1; fi
  fi
  if [ "$keep" = 1 ]; then echo "wpa-gen: input refused ($rsn); previous config kept" >&2; rm -f -- "$TMP" || true; TMP=""; exit 1; fi
  # -d follows a symlink, so a symlink to a directory is exit 2 and is not written through.
  if [ -d "$OUT" ]; then echo "wpa-gen: write failed" >&2; exit 2; fi
  echo "wpa-gen: input refused ($rsn); header-only config" >&2; header > "$TMP" || exit 2; publish; exit 1; }
if [ ! -e "$IN" ] && [ ! -L "$IN" ]; then header > "$TMP" || exit 2; publish; echo "wpa-gen: 0 network(s), no creds file"; exit 0; fi
case "$WANT_UID" in ''|*[!0-9]*) refuse uid-lookup;; esac
[ ! -L "$IN" ] || refuse symlink
[ -f "$IN" ] && [ ! -L "$IN" ] || refuse not-regular
# Opened read-write so a FIFO swapped in after the check cannot block the open (O_RDWR on a FIFO never waits);
# the fd checks below are the real gate and refuse it before any read.
command exec 3<> "$IN" || refuse open
real=$(readlink /proc/self/fd/3) || refuse fdpath
wd=$(realpath "$(dirname -- "$IN")") || refuse path; want="$wd/$(basename -- "$IN")"
[ "$real" = "$want" ] || refuse path-changed
st=$(stat -L -c '%f %u %a %s' /proc/self/fd/3) || refuse stat; set -- $st; [ "$#" -eq 4 ] || refuse stat
[ $(( 0x$1 & 0xF000 )) -eq $(( 0x8000 )) ] || refuse not-regular
[ "$2" = "$WANT_UID" ] || refuse owner
[ "$3" = "600" ] || refuse mode
[ "$4" -le "$MAX" ] || refuse size
rc=0
{ header; head -c "$MAX" <&3 | awk '
    function reset() { have = 0; bad = ""; ssid = ""; km = ""; psk = ""; ch = ""; ns = 0; nk = 0; np = 0; nc = 0 }
    function skipb(r) { skip++; print "wpa-gen skip block " n " " r > "/dev/stderr"; reset() }
    function remember() {
      if (!have) return
      if (bad != "") { skipb(bad); return }
      if (ns != 1 || nk != 1 || np > 1 || nc > 1) { skipb("duplicate or missing key"); return }
      if (ssid !~ /^([0-9a-f][0-9a-f])+$/ || length(ssid) > 64) { skipb("bad ssid_hex"); return }
      if (km == "NONE") { if (np) { skipb("psk with NONE"); return } }
      else if (km == "WPA-PSK") { if (np != 1 || psk !~ /^[0-9a-f]+$/ || length(psk) != 64) { skipb("psk not 64 lowercase hex"); return } }
      else { skipb("bad key_mgmt"); return }
      if (nc == 1 && ch != "1") { skipb("bad chosen"); return }
      good++
      ss_a[good] = ssid; km_a[good] = km; psk_a[good] = psk; ch_a[good] = (nc == 1 ? 1 : 0)
      if (nc == 1) chosen_n++
      reset() }
    BEGIN { reset(); skip = 0; good = 0; n = 0; hdr = 0; sawnet = 0; chosen_n = 0 }
    NR == 1 { if ($0 == "v=1") { hdr = 1; next }; exit }
    $0 == "network" { sawnet = 1; remember(); n++; have = 1; next }
    !have { next }
    /^ssid_hex=/ { ns++; ssid = substr($0, 10); next }
    /^key_mgmt=/ { nk++; km = substr($0, 10); next }
    /^psk=/ { np++; psk = substr($0, 5); next }
    /^chosen=/ { nc++; ch = substr($0, 8); next }
    { if (bad == "") bad = "unknown or malformed line" }
    END {
      remember()
      if (!hdr || (!sawnet && NR != 1)) { print "#wpa-gen-refuse header"; exit }
      if (chosen_n > 1) { print "#wpa-gen-refuse duplicate-chosen"; exit }
      for (i = 1; i <= good; i++) {
        print "network={"
        print "\tssid=" ss_a[i]
        print "\tkey_mgmt=" km_a[i]
        if (km_a[i] == "WPA-PSK") print "\tpsk=" psk_a[i]
        if (ch_a[i]) print "\tpriority=2"; else print "\tpriority=1"
        print "}"
      }
      print "#wpa-gen " good " " skip
    }'; } > "$TMP" || { echo "wpa-gen: generate failed" >&2; exit 2; }
if grep -qxF '#wpa-gen-refuse header' "$TMP"; then refuse bad-header; fi
if grep -qxF '#wpa-gen-refuse duplicate-chosen' "$TMP"; then refuse duplicate-chosen; fi
publish
exec 3<&-
set -- $(sed -n 's/^#wpa-gen //p' "$OUT")
echo "wpa-gen: ${1:-0} network(s), ${2:-0} skipped"
[ "${2:-0}" -eq 0 ] || rc=3
exit "$rc"
