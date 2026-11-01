# Unmodified reapply watcher from PF1007 Frame sdboot/stage2/pf-standalone.sh
# lines 77-95. Source sha256 34a5d85b53d6b89c5cac6b13bf831fc7f86b1269c0f964d1dea2f3eb8329b5ae
# Fixture for the drift bug: identical wpa.conf takes the unchanged-file branch.
  # reapply watcher (no inotifyd in this busybox: poll the mtime once a second). Fixed PATH, quoted vars, and at least
  # 5 s between reconfigures/restarts; a change seen during the hold-off is picked up on the next poll.
  PATH=/usr/sbin:/usr/bin:/sbin:/bin; export PATH
    R=/run/pf1007/wpa-reapply; G=/usr/lib/pf1007/wpa-gen.sh; WC=/config/secrets/wifi.conf; CTL=/run/wpa_supplicant/wlan0
    L0=$(stat -c %y "$R" 2>/dev/null); LAST=-5
    while true; do sleep 1; L1=$(stat -c %y "$R" 2>/dev/null); [ "$L1" = "$L0" ] && continue
      NOW=$(up); NOW=${NOW%.*}; [ $((NOW - LAST)) -ge 5 ] || continue; L0=$L1; LAST=$NOW
      echo "reapply t=$(up)" >> "$W"; rm -f "$C.prev"; [ -f "$C" ] && cp -p "$C" "$C.prev"
      "$G" "$WC" "$C" >> "$W" 2>&1; GR=$?; echo "wpa-gen rc=$GR" >> "$W"
      # Skip a reconfigure that would deauth (reason=3 locally_generated) a link that is already right.
      ST=""; SS=""; [ -S "$CTL" ] && ST=$(wpa_cli -p /run/wpa_supplicant -i wlan0 status 2>/dev/null)
      case "$ST" in *wpa_state=COMPLETED*) SS=$(printf '%s\n' "$ST" | sed -n 's/^ssid=//p' | head -n 1);; esac
      # A regenerated config with no usable (64-hex) network would drop the UI's live network: keep the running one.
      if [ "$GR" = 2 ]; then echo "reapply: wpa-gen rc=2, previous config kept; no reconfigure" >> "$W"
      elif [ -S "$CTL" ] && ! grep -q '^network=' "$C"; then echo "reapply: no usable network; live config kept" >> "$W"
      elif [ -S "$CTL" ] && [ -f "$C.prev" ] && cmp -s "$C.prev" "$C"; then echo "reapply skip unchanged t=$(up)" >> "$W"
      elif [ -S "$CTL" ] && [ -n "$SS" ] && grep -qF "ssid=\"$SS\"" "$C"; then echo "reapply skip connected t=$(up)" >> "$W"
      elif [ -S "$CTL" ]; then wpa_cli -p /run/wpa_supplicant -i wlan0 reconfigure >> "$W" 2>&1
      else wst "$C"; wpa_cli -p /run/wpa_supplicant -i wlan0 -a /usr/lib/pf1007/wpa-action.sh -B >> "$W" 2>&1; fi; done ) &
