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
# wifi.conf may carry chosen=1 on at most one block. wpa-gen writes that block as
# priority=2 and every other block as priority=1, and never writes disabled=1.
# reconfigure loads that file, so every saved network stays enabled. The higher
# priority keeps the association on the chosen network. If that AP disappears,
# wpa_supplicant moves to another enabled saved network.
# The UI writes the marker: exactly one line ssid_hex=<lowercase hex of 1..32
# SSID octets>, or empty. Empty on revert_join (failed join, timeout, cancel,
# wrong-password restore), on forget, when a connect changes the psk or key_mgmt
# of an existing entry for that SSID, and when the chosen block changes while
# this SSID is already COMPLETED. That empty marker is the same path as a key
# change, so this skip does not hide a priority update. A marker that names the
# SSID already COMPLETED, with the chosen block unchanged, still skips: the live
# priorities are already the ones in the file. A marker larger than 128 bytes
# is rejected, not truncated. The read is one pipe of at most 129 bytes
# (timeout, head, od). More than 128 bytes back is a rejection. It skips only
# when that hex equals the hex of the SSID associated with wpa_state=COMPLETED.
# No marker, a malformed marker, a marker that contains a NUL byte, a marker
# not owned by the UI user, a marker that is not a regular file, a marker that
# changes while it is read, a missing or non-numeric UI uid, or a different
# SSID reconfigures. A NUL is a 00 word in the od text. The bytes are not
# stripped and then accepted. The UI uid is the pf1007 uid from PASSWD. If that
# lookup fails, is empty, or is not numeric, the marker is ignored. The uid is
# compared with stat without -L. Deleting
# the file is a change (stat yields nothing) and reads as no marker, so the
# watcher reconfigures. The file is written by the unprivileged UI and read by
# root: the bytes are never evaluated and never used as a pattern. Equality is
# exact string compare. The root watcher never creates a file for the marker
# and never writes under /run/pf1007.
  # reapply watcher (no inotifyd in this busybox: poll the mtime once a second). Fixed PATH, quoted vars, and at least
  # 5 s between reconfigures/restarts; a change seen during the hold-off is picked up on the next poll.
  PATH=/usr/sbin:/usr/bin:/sbin:/bin; export PATH
  LC_ALL=C; export LC_ALL
    R=/run/pf1007/wpa-reapply; G=/usr/lib/pf1007/wpa-gen.sh; WC=/config/secrets/wifi.conf; CTL=/run/wpa_supplicant/wlan0
    PASSWD=/etc/passwd
    WANT_USER=pf1007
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
    # R is UI-controlled and this loop reads it as root. The directory is mode 0700
    # and owned by the UI user, so the marker is untrusted. The mtime stat is not a
    # type check. Accept the marker only when every check below holds. Otherwise
    # log one line to $W that does not contain the marker bytes, and return nothing.
    # lstat (stat without -L) must say a regular file. Also keep test -L. Reject a
    # symlink, directory, FIFO, socket, or device. Owner uid is the UI uid. Size is
    # at most 128 bytes: a larger file is rejected, never truncated and accepted.
    # Check st_size before the read. The read is one pipe: timeout 2 head -c 129
    # into od -An -v -tx1. Root does not create a file for the marker. Reject
    # more than 128 od words. Reject a 00 word. The first line is the words
    # before the first 0a, and it must be ssid_hex= plus an even run of 2..64
    # lowercase hex digits. Anything else is no marker. This repo's frame
    # BusyBox config does not show a nofollow flag on head, and the shell has
    # no portable O_NOFOLLOW, so the read stays on timeout and is checked again:
    # same device and inode, still a regular file, same owner, size at most 128.
    # A mismatch is a race and is rejected. A FIFO swapped in after the check
    # cannot hang the watcher. If timeout is not on PATH, there is no marker
    # (logged once above). read_req runs in $(...), so a flag set inside it would
    # not survive. Check timeout once here, log once, and read_req then returns
    # no marker for the watcher's life. The root watcher never creates a file
    # for the marker and never writes under /run/pf1007.
    TO_MISSING=
    command -v timeout >/dev/null 2>&1 || { TO_MISSING=1; echo "pf-reapply: timeout missing; marker ignored, reconfiguring" >&2; }
    # Last four colon fields are uid, size, device, inode. The type may contain spaces.
    split_meta() {
      m=$1
      ino=${m##*:}
      m=${m%:*}
      dev=${m##*:}
      m=${m%:*}
      sz=${m##*:}
      m=${m%:*}
      own=${m##*:}
      kind=${m%:*}
      case $own in ''|*[!0-9]*) return 1 ;; esac
      case $sz in ''|*[!0-9]*) return 1 ;; esac
      case $dev in ''|*[!0-9]*) return 1 ;; esac
      case $ino in ''|*[!0-9]*) return 1 ;; esac
      return 0
    }
    regular_kind() {
      case $1 in
        "regular file"|"regular empty file") return 0 ;;
        *) return 1 ;;
      esac
    }
    read_req() {
      [ -z "$TO_MISSING" ] || return 0
      meta=$(stat -c '%F:%u:%s:%d:%i' "$R" 2>/dev/null) || return 0
      split_meta "$meta" || {
        echo "pf-reapply: marker is not a regular file; ignored" >> "$W"
        return 0
      }
      if [ -L "$R" ] || ! regular_kind "$kind"; then
        echo "pf-reapply: marker is not a regular file; ignored" >> "$W"
        return 0
      fi
      [ -f "$R" ] && [ ! -L "$R" ] || {
        echo "pf-reapply: marker is not a regular file; ignored" >> "$W"
        return 0
      }
      [ -n "$PASSWD" ] || PASSWD=/etc/passwd
      [ -n "$WANT_USER" ] || WANT_USER=pf1007
      ui=$(awk -F: -v u="$WANT_USER" '$1 == u { print $3; exit }' "$PASSWD" 2>/dev/null) || ui=
      case "$ui" in
        ''|*[!0-9]*)
          echo "pf-reapply: UI user not found; marker ignored" >> "$W"
          return 0
          ;;
      esac
      if [ "$own" != "$ui" ]; then
        echo "pf-reapply: marker owner is not the UI user; ignored" >> "$W"
        return 0
      fi
      if [ "$sz" -gt 128 ]; then
        echo "pf-reapply: marker is too large; ignored" >> "$W"
        return 0
      fi
      u1=$own
      d1=$dev
      i1=$ino
      # One pipe. The od text is counted here. Marker bytes are not a format,
      # not a pattern, and not a file.
      hex=$(
        set -o pipefail || exit 125
        timeout 2 head -c 129 "$R" 2>/dev/null | od -An -v -tx1
      )
      rd=$?
      if [ "$rd" -ne 0 ]; then
        echo "pf-reapply: marker read failed; ignored" >> "$W"
        return 0
      fi
      hex=$(printf '%s' "$hex" | tr 'A-F' 'a-f')
      nbyte=0
      hasnul=0
      fline=
      seen_nl=0
      for w in $hex; do
        case "$w" in
          [0-9a-f][0-9a-f]) ;;
          *)
            echo "pf-reapply: marker read failed; ignored" >> "$W"
            return 0
            ;;
        esac
        nbyte=$((nbyte + 1))
        if [ "$w" = 00 ]; then
          hasnul=1
        fi
        if [ "$seen_nl" = 0 ]; then
          if [ "$w" = 0a ]; then
            seen_nl=1
          else
            fline="$fline $w"
          fi
        fi
      done
      if [ "$nbyte" -gt 128 ]; then
        echo "pf-reapply: marker is too large; ignored" >> "$W"
        return 0
      fi
      if [ "$hasnul" = 1 ]; then
        echo "pf-reapply: marker contains NUL; ignored" >> "$W"
        return 0
      fi
      meta=$(stat -c '%F:%u:%s:%d:%i' "$R" 2>/dev/null) || {
        echo "pf-reapply: marker changed while reading; ignored" >> "$W"
        return 0
      }
      split_meta "$meta" || {
        echo "pf-reapply: marker changed while reading; ignored" >> "$W"
        return 0
      }
      bad=
      regular_kind "$kind" || bad=1
      [ -f "$R" ] && [ ! -L "$R" ] || bad=1
      [ "$own" = "$u1" ] && [ "$own" = "$ui" ] || bad=1
      [ "$dev" = "$d1" ] && [ "$ino" = "$i1" ] || bad=1
      [ "$sz" -le 128 ] || bad=1
      if [ -n "$bad" ]; then
        echo "pf-reapply: marker changed while reading; ignored" >> "$W"
        return 0
      fi
      i=0
      nd=0
      reqh=
      for w in $fline; do
        i=$((i + 1))
        if [ "$i" -le 9 ]; then
          exp=
          case $i in
            1|2) exp=73 ;;
            3) exp=69 ;;
            4) exp=64 ;;
            5) exp=5f ;;
            6) exp=68 ;;
            7) exp=65 ;;
            8) exp=78 ;;
            9) exp=3d ;;
          esac
          [ "$w" = "$exp" ] || return 0
        else
          c=
          case "$w" in
            30) c=0 ;;
            31) c=1 ;;
            32) c=2 ;;
            33) c=3 ;;
            34) c=4 ;;
            35) c=5 ;;
            36) c=6 ;;
            37) c=7 ;;
            38) c=8 ;;
            39) c=9 ;;
            61) c=a ;;
            62) c=b ;;
            63) c=c ;;
            64) c=d ;;
            65) c=e ;;
            66) c=f ;;
            *) return 0 ;;
          esac
          reqh=$reqh$c
          nd=$((nd + 1))
        fi
      done
      [ "$i" -ge 9 ] || return 0
      [ "$nd" -ge 2 ] && [ "$nd" -le 64 ] && [ $((nd % 2)) -eq 0 ] || return 0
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
    while true; do sleep 1; L1=$(stat -c %y "$R" 2>/dev/null); [ "$L1" = "$L0" ] && continue
      NOW=$(up); NOW=${NOW%.*}; [ $((NOW - LAST)) -ge 5 ] || continue; L0=$L1; LAST=$NOW
      # Explicit reapply reconfigures unless a guard below says not to. Matching file bytes
      # are not a reason to skip: live networks may have been removed or disabled.
      # The previous-file snapshot used only for that compare is not copied.
      echo "reapply t=$(up)" >> "$W"
      "$G" "$WC" "$C" >> "$W" 2>&1; GR=$?; echo "wpa-gen rc=$GR" >> "$W"
      # REQ is the marker the UI wrote. LIVE is the associated SSID. Both are lowercase hex or empty.
      # Empty on revert, forget, a psk or key_mgmt change, and a chosen-block change while this
      # SSID is already COMPLETED. No marker (empty, missing file,
      # malformed, NUL, owner is not the UI user, UI user not found, symlink,
      # directory, FIFO, socket, device, larger than 128 bytes, changed while
      # reading, timed-out read, or timeout missing) => reconfigure.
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
      else wst "$C"; wpa_cli -p /run/wpa_supplicant -i wlan0 -a /usr/lib/pf1007/wpa-action.sh -B >> "$W" 2>&1; fi; done ) &
