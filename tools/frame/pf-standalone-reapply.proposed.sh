# Proposed reapply watcher for PF1007 Frame. Section fragment, not a standalone script.
# Source file: sdboot/stage2/pf-standalone.sh
# Source sha256: 34a5d85b53d6b89c5cac6b13bf831fc7f86b1269c0f964d1dea2f3eb8329b5ae
# Source lines: 77-95
# An explicit reapply (the UI touched wpa-reapply) reconfigures when the control
# socket exists and the guards below allow it. The device watcher skipped reconfigure when
# the regenerated file matched the previous bytes, so a live network removed or disabled at
# runtime never reloaded and Connect did not associate. That branch and the previous-file
# snapshot that only fed the compare are removed here.
# rc=0 with no network= block reloads the empty config (remove_network all if not confirmed).
# rc=1 (input refused): live config kept, no reconfigure, whether or not network= is present.
# rc=3 (every block skipped) with no network= block still keeps the live config.
# rc=2 unchanged.
# Skip reconfigure only when the requested network is the one already associated.
# wifi.conf has no requested-SSID field (file order, no priority). The UI writes the
# marker: exactly one line ssid_hex=<lowercase hex of 1..32 SSID octets>, or empty.
# Empty on revert_join (failed join, timeout, cancel, wrong-password restore), on
# forget, and when a connect changes the psk or key_mgmt of an existing entry for
# that SSID. The watcher reads at most 128 bytes. It skips only when that hex equals
# the hex of the SSID associated with wpa_state=COMPLETED. No marker, a malformed
# marker, or a different SSID reconfigures. Deleting the file is a change (stat
# yields nothing) and reads as no marker, so the watcher reconfigures. The file is
# written by the unprivileged UI and read by root: the bytes are never evaluated
# and never used as a pattern. Equality is exact string compare.
# When reconfigure replies OK and the marker is non-empty, select_network the live
# id whose SSID decodes to that hex. Other networks stay disabled until the next
# reconfigure (an empty marker is the failed-join revert, and it reloads every
# network enabled) or a reboot. They are not enabled here: equal priority would
# roam back to the stronger AP, and this loop does not know when the address and
# the clock are done. A priority field in wpa-gen is not used: the marker would
# have to enter wpa-gen, and the priority would stay in wpa.conf.
  # reapply watcher (no inotifyd in this busybox: poll the mtime once a second). Fixed PATH, quoted vars, and at least
  # 5 s between reconfigures/restarts; a change seen during the hold-off is picked up on the next poll.
  PATH=/usr/sbin:/usr/bin:/sbin:/bin; export PATH
  LC_ALL=C; export LC_ALL
    R=/run/pf1007/wpa-reapply; G=/usr/lib/pf1007/wpa-gen.sh; WC=/config/secrets/wifi.conf; CTL=/run/wpa_supplicant/wlan0
    L0=$(stat -c %y "$R" 2>/dev/null); LAST=-5
    # 1..32 bytes of lowercase hex. The argument is data; the class below is a fixed pattern.
    hex_ok() {
      h=$1
      n=${#h}
      [ "$n" -ge 2 ] && [ "$n" -le 64 ] && [ $((n % 2)) -eq 0 ] || return 1
      rest=$h
      while [ -n "$rest" ]; do
        c=${rest%"${rest#?}"}
        case "$c" in
          [0-9]|[a-f]) ;;
          *) return 1 ;;
        esac
        rest=${rest#?}
      done
      return 0
    }
    # Prints the marker hex, or nothing. Anything but one strict line is no marker.
    # R is UI-controlled and this loop reads it as root. The mtime stat is not a
    # type check. Re-check that R is a non-symlink regular file immediately before
    # the read. A FIFO swapped in after that check cannot hang the watcher: the
    # read is bounded, and any failure or timeout is no marker, so this attempt
    # reconfigures. If timeout is not on PATH, there is no marker (logged once above).
    # read_req runs in $(...), so a flag set inside it would not survive. Check timeout
    # once here, log once, and read_req then returns no marker for the watcher's life.
    TO_MISSING=
    command -v timeout >/dev/null 2>&1 || { TO_MISSING=1; echo "pf-reapply: timeout missing; marker ignored, reconfiguring" >&2; }
    read_req() {
      [ -z "$TO_MISSING" ] || return 0
      [ -f "$R" ] && [ ! -L "$R" ] || return 0
      chunk=$(timeout 2 head -c 128 "$R" 2>/dev/null) || return 0
      line=$(printf '%s' "$chunk" | head -n 1 || true)
      case "$line" in
        ssid_hex=*) ;;
        *) return 0 ;;
      esac
      reqh=${line#ssid_hex=}
      hex_ok "$reqh" || return 0
      printf '%s' "$reqh"
    }
    # Quoted get_network value -> bytes between one leading and one trailing quote, hex-encoded.
    # Bare hex -> lowercased. Escape sequences are not interpreted. Else prints nothing.
    live_hex() {
      s=$1
      [ -n "$s" ] || return 0
      fl=${s%"${s#?}"}
      ll=${s#"${s%?}"}
      if [ "$fl" = '"' ] && [ "$ll" = '"' ]; then
        inner=${s#\"}
        inner=${inner%\"}
        [ -n "$inner" ] && [ "${#inner}" -le 32 ] || return 0
        hx=$(printf '%s' "$inner" | od -An -v -tx1 | tr -d ' \n' | tr 'A-F' 'a-f')
        hex_ok "$hx" || return 0
        printf '%s' "$hx"
        return 0
      fi
      hx=$(printf '%s' "$s" | tr 'A-F' 'a-f')
      hex_ok "$hx" || return 0
      printf '%s' "$hx"
    }
    # Prints the associated SSID as lowercase hex, or nothing unless COMPLETED with a numeric id.
    read_live() {
      [ -S "$CTL" ] || return 0
      st=$(wpa_cli -p /run/wpa_supplicant -i wlan0 status 2>/dev/null || true)
      comp=0
      nid=
      rest=$st
      nl='
'
      while [ -n "$rest" ]; do
        case "$rest" in
          *"$nl"*)
            line=${rest%%"$nl"*}
            rest=${rest#*"$nl"}
            ;;
          *)
            line=$rest
            rest=
            ;;
        esac
        case "$line" in
          wpa_state=COMPLETED) comp=1 ;;
          id=*)
            if [ -z "$nid" ]; then
              v=${line#id=}
              case "$v" in
                ''|*[!0-9]*) ;;
                *) nid=$v ;;
              esac
            fi
            ;;
        esac
      done
      [ "$comp" = 1 ] && [ -n "$nid" ] || return 0
      gs=$(wpa_cli -p /run/wpa_supplicant -i wlan0 get_network "$nid" ssid 2>/dev/null || true)
      live_hex "$gs"
    }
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
    # REQ is lowercase hex. Pick the decimal id whose get_network ssid decodes to it.
    # A quoted value is the bytes between one leading and one trailing quote (live_hex).
    # The id must be digits, then end or whitespace: 0abc and x0 are not ids.
    # The marker is data, compared with exact string equality, never a pattern, never eval.
    # Log the id only. select_network disables the others; do not enable_network them.
    select_req() {
      list=$(wpa_cli -p /run/wpa_supplicant -i wlan0 list_networks 2>/dev/null) || list=
      rest=$list
      while [ -n "$rest" ]; do
        case "$rest" in
          *"$NL"*)
            line=${rest%%"$NL"*}
            rest=${rest#*"$NL"}
            ;;
          *)
            line=$rest
            rest=
            ;;
        esac
        id=
        case "$line" in
          [0-9]*)
            id=${line%%[!0-9]*}
            tail=${line#"$id"}
            if [ -n "$tail" ]; then
              c=${tail%"${tail#?}"}
              oc=$(printf '%s' "$c" | od -An -tu1)
              oc=$(printf '%s' "$oc" | tr -d ' ')
              case "$oc" in
                32|9) ;;
                *) id= ;;
              esac
            fi
            ;;
        esac
        [ -n "$id" ] || continue
        gs=$(wpa_cli -p /run/wpa_supplicant -i wlan0 get_network "$id" ssid 2>/dev/null || true)
        hx=$(live_hex "$gs")
        [ "$hx" = "$REQ" ] || continue
        echo "reapply select id=$id t=$(up)" >> "$W"
        wpa_cli -p /run/wpa_supplicant -i wlan0 select_network "$id" >> "$W" 2>&1
        return 0
      done
      echo "reapply select: no match t=$(up)" >> "$W"
      return 0
    }
    while true; do sleep 1; L1=$(stat -c %y "$R" 2>/dev/null); [ "$L1" = "$L0" ] && continue
      NOW=$(up); NOW=${NOW%.*}; [ $((NOW - LAST)) -ge 5 ] || continue; L0=$L1; LAST=$NOW
      # Explicit reapply reconfigures unless a guard below says not to. Matching file bytes
      # are not a reason to skip: live networks may have been removed or disabled.
      # The previous-file snapshot used only for that compare is not copied.
      echo "reapply t=$(up)" >> "$W"
      "$G" "$WC" "$C" >> "$W" 2>&1; GR=$?; echo "wpa-gen rc=$GR" >> "$W"
      # REQ is the marker the UI wrote. LIVE is the associated SSID. Both are lowercase hex or empty.
      # Empty on revert, forget, and a psk or key_mgmt change. No marker (empty, missing file,
      # malformed, symlink, directory, FIFO, timed-out read, or timeout missing) => reconfigure.
      # A deleted file changes the mtime stat and reads as no marker, so this attempt reconfigures.
      REQ=$(read_req)
      LIVE=$(read_live)
      # rc=0 and no network= block: wifi.conf holds 0 networks (a revert/forget left just "v=1", or no file) and $C is
      # header-only: drop every live network, so a removed (e.g. wrong-key) network stops retrying. The UI never sets a
      # network live (only wifi.conf + wpa-reapply). rc=1 (input refused): live config kept, no reconfigure, whether or
      # not network= is present. rc=3 with every block skipped: live kept.
      if [ "$GR" = 2 ]; then echo "reapply: wpa-gen rc=2, previous config kept; no reconfigure" >> "$W"
      elif [ -S "$CTL" ] && [ "$GR" = 1 ]; then echo "reapply: wpa-gen rc=1; live config kept" >> "$W"
      elif [ -S "$CTL" ] && [ "$GR" = 0 ] && ! grep -q '^network=' "$C"; then wpa_empty
      elif [ -S "$CTL" ] && ! grep -q '^network=' "$C"; then echo "reapply: no usable network; live config kept" >> "$W"
      elif [ -S "$CTL" ] && [ -n "$REQ" ] && [ -n "$LIVE" ] && [ "$REQ" = "$LIVE" ]; then echo "reapply skip requested-connected t=$(up)" >> "$W"
      elif [ -S "$CTL" ]; then
        er=$(wpa_cli -p /run/wpa_supplicant -i wlan0 reconfigure 2>&1)
        printf '%s\n' "$er" >> "$W"
        if [ "$er" = OK ] && [ -n "$REQ" ]; then select_req; fi
      else wst "$C"; wpa_cli -p /run/wpa_supplicant -i wlan0 -a /usr/lib/pf1007/wpa-action.sh -B >> "$W" 2>&1; fi; done ) &
