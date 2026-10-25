#!/bin/sh
# Extracted verbatim (reference only, not runnable standalone): wpa_supplicant start/fallback (wst) + reapply watcher of
# PF1007 Frame sdboot/stage2/pf-standalone.sh, lines 51-74, source sha256 00cde2f84fd56d0563869f6a0cd38c209f921a139c7cb04aaeee4427780ff4bc
# Extract mirrors the 2026-10-25 emptyrevert logic and is deliberately behind PF1007 Frame sdboot/stage2/pf-standalone.sh sha256 155dd202c33736320c03bd26fe82c4a05f29a31cd884a620d5ad85ffa962bd0f. That script also has (1) wc_empty: when rc=0 and the generated file has no network= block, the empty reload runs only if wifi.conf is missing or exactly "v=1" or "v=1\n", otherwise "wifi.conf invalid; live config kept"; (2) separate "wpa-gen rc=1; live config kept" and "wpa-gen rc=3; live config kept" lines when the socket exists and there is no network= block; (3) act_check: wpa-action (wpa_cli -a) respawn with backoff, unrelated to wpa-gen. Re-pinning would pull in the act_* respawn code and its stubs (af_ok, root_nw, wpa_done), so that is left for a separate re-pin. The rc=1 skip branch was added per PF1007 Frame's decision (Frame's stage2 wording). Section bytes below (after this 4-line header) sha256 470cda2f77f18a0292c1b7a7925ed7d302028e0be2d4c7730ccb28f41fbc03e8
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
    # 0 saved networks: load the header-only $C wpa-gen just wrote, then check nothing is left to retry. Fail-closed:
    # a reply other than OK, a failed list, or any listed network -> remove_network all (no disconnect: that would
    # block the scan of the next join). list_networks output is not logged.
    NL='
'
    wpa_empty() {
      echo "reapply: 0 saved networks; reconfigure to empty config t=$(up)" >> "$W"
      er=$(wpa_cli -p /run/wpa_supplicant -i wlan0 reconfigure 2>&1)
      echo "reconfigure: $er" >> "$W"
      en=$(wpa_cli -p /run/wpa_supplicant -i wlan0 list_networks 2>/dev/null)
      el=$?
      case "$NL$en" in *"$NL"[0-9]*) el=left ;; esac
      [ "$er" = OK ] && [ "$el" = 0 ] && return 0
      echo "reapply: empty reconfigure not confirmed (list=$el); remove_network all t=$(up)" >> "$W"
      wpa_cli -p /run/wpa_supplicant -i wlan0 remove_network all >> "$W" 2>&1
    }
    while true; do sleep 1; L1=$(stat -c %y "$R" 2>/dev/null); [ "$L1" = "$L0" ] && continue
      NOW=$(up); NOW=${NOW%.*}; [ $((NOW - LAST)) -ge 5 ] || continue; L0=$L1; LAST=$NOW
      echo "reapply t=$(up)" >> "$W"; "$G" "$WC" "$C" >> "$W" 2>&1; GR=$?; echo "wpa-gen rc=$GR" >> "$W"
      # rc=0 and no network= block: wifi.conf holds 0 networks (a revert/forget left just "v=1", or no file) and $C is
      # header-only: drop every live network, so a removed (e.g. wrong-key) network stops retrying. The UI never sets a
      # network live (only wifi.conf + wpa-reapply). rc=1 (input refused): live config kept, no reconfigure, whether or
      # not network= is present. rc=3 with every block skipped: live kept.
      if [ "$GR" = 2 ]; then echo "reapply: wpa-gen rc=2, previous config kept; no reconfigure" >> "$W"
      elif [ -S "$CTL" ] && [ "$GR" = 1 ]; then echo "reapply: wpa-gen rc=1; live config kept" >> "$W"
      elif [ -S "$CTL" ] && [ "$GR" = 0 ] && ! grep -q '^network=' "$C"; then wpa_empty
      elif [ -S "$CTL" ] && ! grep -q '^network=' "$C"; then echo "reapply: no usable network; live config kept" >> "$W"
      elif [ -S "$CTL" ]; then wpa_cli -p /run/wpa_supplicant -i wlan0 reconfigure >> "$W" 2>&1
      else wst "$C"; wpa_cli -p /run/wpa_supplicant -i wlan0 -a /usr/lib/pf1007/wpa-action.sh -B >> "$W" 2>&1; fi; done ) &
