#!/bin/sh
# Extracted verbatim (reference only, not runnable standalone): reapply-watcher section of
# PF1007 Frame sdboot/stage2/pf-standalone.sh, lines 61-68, source sha256 70fb3d6413ce31ca38db10ef9e5e416885d634dd674686b9336e6c62ecdd9d3e
# Section bytes below (after this 4-line header) sha256 2f3385407aa03396eb92e5cb71f40f5db4dfaa032ba8a4af2897ff23b716f2a8
  # reapply watcher (no inotifyd in this busybox: poll the mtime once a second)
  R=/run/pf1007/wpa-reapply; L0=$(stat -c %y $R 2>/dev/null)
  while true; do sleep 1; L1=$(stat -c %y $R 2>/dev/null); [ "$L1" = "$L0" ] && continue; L0=$L1
    echo "reapply t=$(up)" >> $W; /usr/lib/pf1007/wpa-gen.sh /config/secrets/wifi.conf $C >> $W 2>&1
    # A regenerated config with no usable (64-hex) network would drop the UI's live network: keep the running one.
    if [ -S /run/wpa_supplicant/wlan0 ] && ! grep -q '^network=' $C; then echo "reapply: no usable network; live config kept" >> $W
    elif [ -S /run/wpa_supplicant/wlan0 ]; then wpa_cli -p /run/wpa_supplicant -i wlan0 reconfigure >> $W 2>&1
    else wst $C; wpa_cli -p /run/wpa_supplicant -i wlan0 -a /usr/lib/pf1007/wpa-action.sh -B >> $W 2>&1; fi; done ) &
