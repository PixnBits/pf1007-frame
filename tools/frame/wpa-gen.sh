#!/bin/sh
# wpa-gen.sh <wifi.conf> <out.conf>: build the RAM wpa_supplicant config (no update_config) from the UI's 0600 creds file
# (format: line 1 "v=1", then blocks "network" / ssid_hex= / key_mgmt= / psk=). Every block is validated; a block is
# emitted only if: ssid_hex ^([0-9a-f]{2}){1,32}$, key_mgmt NONE (no psk) or WPA-PSK (psk ^[0-9a-f]{64}$), no other,
# unknown, duplicate or malformed line (any '}', '{', quote, control char fails the anchored checks). Anything else is
# skipped. Only the validated hex fields are written; input values are never printed. Output 0600 root, atomic.
IN=$1; OUT=$2; T=$OUT.tmp.$$; umask 077
{ echo "ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007"; echo "country=US"; echo "ap_scan=1"
  if [ -f "$IN" ]; then LC_ALL=C awk '
    function reset() { have = 0; bad = 0; ssid = ""; km = ""; psk = ""; ns = 0; nk = 0; np = 0 }
    function flush() {
      if (!have) return
      ok = !bad && ns == 1 && nk == 1 && ssid ~ /^([0-9a-f][0-9a-f])+$/ && length(ssid) >= 2 && length(ssid) <= 64
      if (ok && km == "NONE") ok = (np == 0)
      else if (ok && km == "WPA-PSK") ok = (np == 1 && psk ~ /^[0-9a-f]+$/ && length(psk) == 64)
      else ok = 0
      if (!ok) { skip++; reset(); return }
      print "network={"; print "\tssid=" ssid; print "\tkey_mgmt=" km; if (km == "WPA-PSK") print "\tpsk=" psk; print "}"
      good++; reset() }
    BEGIN { reset(); skip = 0; good = 0; hdr = 0 }
    NR == 1 { if ($0 == "v=1") { hdr = 1; next } else exit }
    $0 == "network" { flush(); have = 1; next }
    !have { next }
    /^ssid_hex=/ { ns++; ssid = substr($0, 10); next }
    /^key_mgmt=/ { nk++; km = substr($0, 10); next }
    /^psk=/ { np++; psk = substr($0, 5); next }
    { bad = 1 }
    END { flush(); print "# skipped " skip }' "$IN"; fi; } > $T && chmod 600 $T && mv -f $T $OUT
echo "wpa-gen: $(grep -c '^network=' $OUT) network(s), $(sed -n 's/^# skipped //p' $OUT | head -1 | grep . || echo 0) skipped from ${IN}"
