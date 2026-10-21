#!/bin/sh
# Extracted verbatim (reference only, not runnable standalone): wpa_supplicant start/fallback (wst) + reapply watcher of
# PF1007 Frame sdboot/stage2/pf-standalone.sh, lines 51-74, source sha256 00cde2f84fd56d0563869f6a0cd38c209f921a139c7cb04aaeee4427780ff4bc
# Section bytes below (after this 4-line header) sha256 990c350c17f6676676998465b7b123511ef11cb40563b1871df861e73d441390
  # wpa_supplicant output is redacted (psk/passphrase values) before it reaches the log. If it exits (e.g. a bad network
  # block), $C itself is replaced by its header lines only (no networks) and wpa_supplicant is retried on $C, so there is
  # one config file: a later reapply/reconfigure reloads the file wpa-gen writes, and the UI can still set a network live.
  wst() { ( wpa_supplicant -t -i wlan0 -D nl80211 -c "$1" 2>&1 | sed -E "s/(psk|passphrase)([ =:]+)'[^']*'/\\1\\2'<RED>'/g; s/(psk|passphrase)=[^ ]*/\\1=<RED>/g" >> $WL ) & sleep 2; [ -n "$(pidof wpa_supplicant)" ] && return 0
    echo "wpa_supplicant exited on $1; retry with no networks" >> $W; H=$(mktemp "$1.XXXXXX") && grep -vE '^#' "$1" | sed -n '/^network=/q;p' > "$H" && chmod 600 "$H" && mv -f "$H" "$1"
    ( wpa_supplicant -t -i wlan0 -D nl80211 -c "$1" 2>&1 | sed -E "s/(psk|passphrase)([ =:]+)'[^']*'/\\1\\2'<RED>'/g; s/(psk|passphrase)=[^ ]*/\\1=<RED>/g" >> $WL ) & sleep 2; }
  wst $C
  echo "wpa_supplicant pid=$(pidof wpa_supplicant) log=$WL t=$(up)" >> $W
  i=0; while [ ! -S /run/wpa_supplicant/wlan0 ] && [ $i -lt 20 ]; do sleep 1; i=$((i+1)); done
  echo "ctrl $(ls -l /run/wpa_supplicant/wlan0 2>&1)" >> $W
  wpa_cli -p /run/wpa_supplicant -i wlan0 -a /usr/lib/pf1007/wpa-action.sh -B >> $W 2>&1; echo "wpa_cli -a rc=$?" >> $W
  # reapply watcher (no inotifyd in this busybox: poll the mtime once a second). Fixed PATH, quoted vars, and at least
  # 5 s between reconfigures/restarts; a change seen during the hold-off is picked up on the next poll.
  PATH=/usr/sbin:/usr/bin:/sbin:/bin; export PATH
    R=/run/pf1007/wpa-reapply; G=/usr/lib/pf1007/wpa-gen.sh; WC=/config/secrets/wifi.conf; CTL=/run/wpa_supplicant/wlan0
    L0=$(stat -c %y "$R" 2>/dev/null); LAST=-5
    while true; do sleep 1; L1=$(stat -c %y "$R" 2>/dev/null); [ "$L1" = "$L0" ] && continue
      NOW=$(up); NOW=${NOW%.*}; [ $((NOW - LAST)) -ge 5 ] || continue; L0=$L1; LAST=$NOW
      echo "reapply t=$(up)" >> "$W"; "$G" "$WC" "$C" >> "$W" 2>&1; GR=$?; echo "wpa-gen rc=$GR" >> "$W"
      # A regenerated config with no usable (64-hex) network would drop the UI's live network: keep the running one.
      if [ "$GR" = 2 ]; then echo "reapply: wpa-gen rc=2, previous config kept; no reconfigure" >> "$W"
      elif [ -S "$CTL" ] && ! grep -q '^network=' "$C"; then echo "reapply: no usable network; live config kept" >> "$W"
      elif [ -S "$CTL" ]; then wpa_cli -p /run/wpa_supplicant -i wlan0 reconfigure >> "$W" 2>&1
      else wst "$C"; wpa_cli -p /run/wpa_supplicant -i wlan0 -a /usr/lib/pf1007/wpa-action.sh -B >> "$W" 2>&1; fi; done ) &
