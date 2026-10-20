#!/bin/sh
# Extracted verbatim (reference only, not runnable standalone): reapply-watcher section of
# PF1007 Frame sdboot/stage2/pf-standalone.sh, lines 61-72, source sha256 d3d5f6dc67c4a071b66115a236969d33ee0df403cf218808cfd9b15da8adb886
# Section bytes below (after this 4-line header) sha256 90eefac3571810f6faaa418d81d1a4f36f9b130b5d3df4aa5cad4fdb25908f25
  # reapply watcher (no inotifyd in this busybox: poll the mtime once a second). Fixed PATH, quoted vars, and at least
  # 5 s between reconfigures/restarts; a change seen during the hold-off is picked up on the next poll.
  PATH=/usr/sbin:/usr/bin:/sbin:/bin; export PATH
    R=/run/pf1007/wpa-reapply; G=/usr/lib/pf1007/wpa-gen.sh; WC=/config/secrets/wifi.conf; CTL=/run/wpa_supplicant/wlan0
    L0=$(stat -c %y "$R" 2>/dev/null); LAST=-5
    while true; do sleep 1; L1=$(stat -c %y "$R" 2>/dev/null); [ "$L1" = "$L0" ] && continue
      NOW=$(up); NOW=${NOW%.*}; [ $((NOW - LAST)) -ge 5 ] || continue; L0=$L1; LAST=$NOW
      echo "reapply t=$(up)" >> "$W"; "$G" "$WC" "$C" >> "$W" 2>&1; echo "wpa-gen rc=$?" >> "$W"
      # A regenerated config with no usable (64-hex) network would drop the UI's live network: keep the running one.
      if [ -S "$CTL" ] && ! grep -q '^network=' "$C"; then echo "reapply: no usable network; live config kept" >> "$W"
      elif [ -S "$CTL" ]; then wpa_cli -p /run/wpa_supplicant -i wlan0 reconfigure >> "$W" 2>&1
      else wst "$C"; wpa_cli -p /run/wpa_supplicant -i wlan0 -a /usr/lib/pf1007/wpa-action.sh -B >> "$W" 2>&1; fi; done ) &
