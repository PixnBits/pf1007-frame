#!/bin/sh
# PF1007 standalone boot (pf_standalone), early device build: F1-F12 + Coder constraints 1-4 (docs/pf1007_early_build.md,
# docs/INIT-HOOKS-TODO.md). Root only. The eMMC is opened only by pf_update_boot, and only when the cmdline has pf_slot=.
exec > /tmp/sd.log 2>&1; up() { cut -d' ' -f1 /proc/uptime; }; echo "sd start t=$(up)"
U=pf1007; UID_=1007
for g in /sys/devices/system/cpu/cpufreq/policy*/scaling_governor; do echo performance > $g; done
echo "gov $(cat /sys/devices/system/cpu/cpufreq/policy0/scaling_governor) online $(cat /sys/devices/system/cpu/online)"
# F2: users (RAM /etc; root-owned so only root writes it)
printf 'root:x:0:0:root:/root:/bin/sh\npf1007:x:1007:1007:pf1007 ui:/nonexistent:/bin/false\n' > /etc/passwd
printf 'root:x:0:\npf1007:x:1007:\n' > /etc/group; chmod 644 /etc/passwd /etc/group
mkdir -p /run; mount -t tmpfs -o mode=755,nosuid,nodev run /run; mkdir -p /run/pf1007/wpa /run/wpa_supplicant /run/wpa
chown $U:$U /run/pf1007 /run/pf1007/wpa; chmod 700 /run/pf1007 /run/pf1007/wpa; chmod 700 /run/wpa
# F3: data partition. PF_DATA_DISK is the disk chosen from pf_boot=. Otherwise SD under 1c0f000.mmc.
if [ -n "${PF_DATA_DISK:-}" ]; then
D=$PF_DATA_DISK; echo "sd dev=${D:-none}"
else
D=""; i=0; while [ -z "$D" ] && [ $i -lt 15 ]; do for b in /sys/block/mmcblk*; do [ -e $b/device/type ] || continue
    case "$(readlink -f $b/device)" in *1c0f000.mmc*) [ "$(cat $b/device/type)" = SD ] && D=${b##*/};; esac; done
  [ -z "$D" ] && sleep 1; i=$((i+1)); done; echo "sd dev=${D:-none}"
fi
mkdir -p /data /config /var/lib/pf1007
if [ -n "$D" ] && [ -b /dev/${D}p2 ] && mount -t ext4 -o nosuid,nodev,noexec,noatime /dev/${D}p2 /data; then echo "data=/data (sd p2)"
else echo "data=RAM (p2 missing): settings lost at power-off"; mount -t tmpfs -o mode=755 data /data; fi
mkdir -p /data/config/secrets /data/photos /data/log /data/var/lib/pf1007
[ -e /data/config/photo_dir ] || echo /data/photos > /data/config/photo_dir; [ -e /data/config/prefs.txt ] || printf 'setup_done=1\n' > /data/config/prefs.txt
chown -R $U:$U /data/config /data/photos; chmod 755 /data/config; chmod 700 /data/config/secrets; [ -f /data/config/secrets/wifi.conf ] && chmod 600 /data/config/secrets/wifi.conf
# /var/lib/pf1007 (clock.floor) is a bind of /data/var/lib/pf1007, 0750 root:pf1007 (install.manifest). pf1007-timeset
# walks /, /var, /var/lib, /var/lib/pf1007 with O_NOFOLLOW and needs each root-owned without group/other write.
chown root:root / /var /var/lib /data /data/var /data/var/lib; chmod go-w / /var /var/lib /data /data/var /data/var/lib
chown root:$U /data/var/lib/pf1007; chmod 0750 /data/var/lib/pf1007; chown root:root /data/log; chmod 755 /data/log
mount --bind /data/config /config; [ -L /var/lib/pf1007 ] && rm -f /var/lib/pf1007; mkdir -p /var/lib/pf1007; mount --bind /data/var/lib/pf1007 /var/lib/pf1007
echo "config=/config ($(stat -c '%U %a' /config)) secrets=$(stat -c '%U %a' /config/secrets) varlib=$(stat -c '%U:%G %a' /var/lib/pf1007)"
# PF_UPDATE_GLUE_BEGIN
# eMMC slot apply. No pf_slot means an SD boot: do not mount, apply, or commit.
pf_update_boot() {
  pfub_cl=$(cat /proc/cmdline 2>/dev/null || true)
  pfub_slot=
  for pfub_w in $pfub_cl; do
    case $pfub_w in
      pf_slot=*) pfub_slot=${pfub_w#pf_slot=} ;;
    esac
  done
  if [ -z "$pfub_slot" ]; then
    return 0
  fi
  echo "update slot=$pfub_slot"
  mkdir -p /data/update
  chown $U:$U /data/update
  chmod 0700 /data/update
  rm -rf /data/update/tmp
  mkdir -p /data/update/tmp
  chown $U:$U /data/update/tmp
  chmod 0700 /data/update/tmp
  if [ -f /data/update/staged/INSTALL ] && [ ! -L /data/update/staged/INSTALL ]; then
    pfub_em=
    for pfub_b in /sys/block/mmcblk*; do
      [ -e $pfub_b/device/type ] || continue
      case "$(readlink -f $pfub_b/device)" in
        *1c11000.mmc*)
          if [ "$(cat $pfub_b/device/type)" = MMC ]; then
            pfub_em=${pfub_b##*/}
          fi
          ;;
      esac
    done
    if [ -n "$pfub_em" ]; then
      mkdir -p /run/pf-p1
      if mount -t ext4 -o rw,nosuid,nodev,noexec /dev/${pfub_em}p1 /run/pf-p1; then
        # 120s is well above a healthy apply and bounds a hang on a
        # non-regular file in /data/update. timeout is a busybox applet.
        if timeout 120 /usr/sbin/pf1007-apply; then
          umount /run/pf-p1
          sync; reboot -f
        else
          umount /run/pf-p1
        fi
      fi
    fi
  fi
  /usr/lib/pf1007/pf-update-commit.sh &
}
# PF_UPDATE_GLUE_END
pf_update_boot
# F10: entropy. Kernel CRNG (jitter) plus a persistent seed on /data (root 0600), refreshed each boot.
SEED=/data/var/lib/random-seed; [ -f $SEED ] && cat $SEED > /dev/urandom; head -c 512 /dev/urandom > $SEED.tmp && chmod 600 $SEED.tmp && mv -f $SEED.tmp $SEED
echo "entropy_avail=$(cat /proc/sys/kernel/random/entropy_avail) seed=$( [ -f $SEED ] && echo ok)"
# F4: timeset, per tools/frame/install-timeset.sh (CISO-approved setuid for this SD build: the kernel has no TMPFS_XATTR,
# so no file caps). Group pf1007 must exist; /usr/lib/pf1007 0755 root:root; helper 4750 root:pf1007; verify the setuid bit.
# The helper itself keeps only CAP_SYS_TIME, sets no_new_privs and closes inherited fds; the floor is written only by its
# "floor" verb after the UI's verified TLS handshake. No root SNTP runs here.
T=/usr/lib/pf1007/pf1007-timeset
if ! grep -q "^$U:" /etc/group; then echo "timeset: group $U is missing; not installed"
elif [ -f "$T" ]; then chown root:root /usr/lib/pf1007; chmod 0755 /usr/lib/pf1007; chown root:$U "$T"; chmod 4750 "$T"
  if [ -u "$T" ]; then echo "timeset $(stat -c '%U:%G %a' "$T") setuid ok"; else echo "timeset: setuid bit missing; FAIL"; fi; fi
# F2: devices
i=0; while [ ! -e /dev/fb0 ] && [ $i -lt 20 ]; do sleep 1; i=$((i+1)); done
chgrp $U /dev/fb0 && chmod 660 /dev/fb0
for e in /sys/class/input/event*; do n=$(cat $e/device/name 2>/dev/null); case "$n" in silead_ts|axp20x-pek) chgrp $U /dev/input/${e##*/}; chmod 640 /dev/input/${e##*/}; echo "input ${e##*/} $n";; esac; done
B=/sys/class/backlight/backlight; for f in brightness bl_power; do [ -e $B/$f ] && chgrp $U $B/$f && chmod 664 $B/$f; done
[ -e $B/brightness ] && echo 5 > $B/brightness
# F8: outbound-only policy needs netfilter; this kernel has none (CONFIG_NETFILTER unset), so it is not enforced here.
echo "firewall: none (kernel has no netfilter/nftables)"
# F5/F6/F7: Wi-Fi. AIC8800 driver from our backup, stable local MAC from the SoC SID (read-only devmem).
( W=/tmp/wifi.log; echo "wifi start t=$(up)" > $W; insmod /lib/modules/aic8800_bsp.ko >> $W 2>&1; sleep 3
  SID=""; for o in 0 4 8 12; do SID="$SID$(devmem $((0x01c23800+o)) 32)"; done; MAC=""
  case "$SID" in *[1-9a-fA-F]*) [ "$SID" != 0xFFFFFFFF0xFFFFFFFF0xFFFFFFFF0xFFFFFFFF ] && MAC="02:$(printf %s "$SID" | sha256sum | cut -c1-10 | sed 's/\(..\)/\1:/g; s/:$//')";; esac
  if [ -n "$MAC" ]; then insmod /lib/modules/aic8800_fdrv.ko pf_mac=$MAC >> $W 2>&1; else insmod /lib/modules/aic8800_fdrv.ko >> $W 2>&1; fi
  i=0; while [ ! -e /sys/class/net/wlan0 ] && [ $i -lt 20 ]; do sleep 1; i=$((i+1)); done; echo "wlan0 $( [ -e /sys/class/net/wlan0 ] && cat /sys/class/net/wlan0/address || echo missing) t=$(up)" >> $W
  iw reg set US >> $W 2>&1; ip link set lo up; : > /etc/resolv.conf; chmod 644 /etc/resolv.conf
  C=/run/wpa/wpa.conf; /usr/lib/pf1007/wpa-gen.sh /config/secrets/wifi.conf $C >> $W 2>&1
  WL=/data/log/wpa.log; [ -f $WL ] && [ $(wc -c < $WL) -gt 1048576 ] && mv -f $WL $WL.1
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
  # Boot race: start the action daemon only once the ctrl socket exists (bounded wait above + 10 s more), then catch a
  # CONNECTED that happened before the daemon attached: COMPLETED with no IPv4 on wlan0 -> run the action script once.
  # The daemon writes its pid to $APF (root-only /run/wpa); the watcher below respawns it if it dies.
  # The daemon is started as $WCLI (the frame's wpa_cli: a real binary in /bin, not a busybox applet), so the
  # supervisor below can require that exact exe path.
  AF=/usr/lib/pf1007/wpa-action.sh; APF=/run/wpa/wpa-action.pid; WCLI=/bin/wpa_cli
  NL='
'
  # True if $1 is owned by uid 0 with octal mode digits and no group/other write. The caller checks the type.
  root_nw() {
    am=$(stat -c '%u %a' "$1" 2>/dev/null)
    case "$am" in "0 "[0-7]*) ;; *) return 1 ;; esac
    am=${am#0 }
    case "$am" in *[!0-7]*) return 1 ;; esac
    [ $((0$am & 022)) -eq 0 ]
  }
  # $AF runs as root: only if it is a regular non-symlink file and it and its two parent dirs (/usr/lib/pf1007,
  # /usr/lib: real dirs, not symlinks) are owned by uid 0 with no group/other write. Else logged.
  af_ok() {
    if [ ! -f "$AF" ] || [ -L "$AF" ]; then echo "wpa-action: $AF refused (not a regular file) t=$(up)" >> "$W"; return 1; fi
    if ! root_nw "$AF"; then echo "wpa-action: $AF refused (owner/mode) t=$(up)" >> "$W"; return 1; fi
    ad=${AF%/*}
    for ad in "$ad" "${ad%/*}"; do
      if [ ! -d "$ad" ] || [ -L "$ad" ] || ! root_nw "$ad"; then echo "wpa-action: $AF refused (parent $ad) t=$(up)" >> "$W"; return 1; fi
    done
    return 0
  }
  # True if the wpa_cli status text has the whole line wpa_state=COMPLETED.
  wpa_done() { case "$NL$1$NL" in *"${NL}wpa_state=COMPLETED$NL"*) return 0 ;; esac; return 1; }
  j=0; while [ ! -S /run/wpa_supplicant/wlan0 ] && [ $j -lt 10 ]; do sleep 1; j=$((j+1)); done
  if [ -S /run/wpa_supplicant/wlan0 ] && af_ok; then
    "$WCLI" -p /run/wpa_supplicant -i wlan0 -a "$AF" -P "$APF" -B >> "$W" 2>&1; echo "wpa_cli -a rc=$? t=$(up)" >> "$W"
    sleep 1; WS=$(wpa_cli -p /run/wpa_supplicant -i wlan0 status 2>/dev/null)
    if wpa_done "$WS" && ! ip -4 addr show dev wlan0 2>/dev/null | grep -q 'inet '; then echo "catch-up: COMPLETED, no IPv4; wpa-action CONNECTED t=$(up)" >> "$W"
      "$AF" wlan0 CONNECTED >> "$W" 2>&1; fi
  elif [ -S /run/wpa_supplicant/wlan0 ]; then echo "wpa_cli -a not started (action script refused) t=$(up)" >> "$W"
  else echo "ctrl socket missing after 30 s; wpa_cli -a not started t=$(up)" >> "$W"; fi
    # wpa_cli -a supervision (it runs udhcpc on CONNECTED; nothing else restarts it if it dies while wpa_supplicant
    # lives). Checked every 5 s while the ctrl socket exists. A process counts only if /proc/<pid>/exe is exactly
    # $WCLI, the first Uid: line of /proc/<pid>/status is 0 0 0 0 (real, effective, saved, fs; parsed with read and
    # case only), and its argv has -i wlan0 and -a $AF (no pgrep in this busybox; other
    # wpa_cli, non-root copies or shells naming it do not count).
    # Respawn hold-off 10 s, doubled per respawn up to 80 s, reset once a daemon has lived 60 s.
    AP=; ACK=-5; AL=-100; AB=10
    act_is() {
      case "$1" in ''|*[!0-9]*) return 1 ;; esac
      [ -r "/proc/$1/cmdline" ] || return 1
      [ "$(readlink "/proc/$1/exe" 2>/dev/null)" = "$WCLI" ] || return 1
      au=
      while read -r ak u1 u2 u3 u4 ux; do
        [ "$ak" = Uid: ] || continue
        au="$u1 $u2 $u3 $u4|$ux"
        break
      done 2>/dev/null < "/proc/$1/status"
      [ "$au" = "0 0 0 0|" ] || return 1
      aa=$NL$(tr '\0' '\n' < "/proc/$1/cmdline" 2>/dev/null)$NL
      case "$aa" in *"$NL-i${NL}wlan0$NL"*|*"$NL-iwlan0$NL"*) ;; *) return 1 ;; esac
      case "$aa" in *"$NL-a$NL$AF$NL"*|*"$NL-a$AF$NL"*) return 0 ;; esac
      return 1
    }
    # Cheap check, every 5 s: sets AP to the live daemon's pid from the last one seen, then the pidfile (regular
    # non-symlink file only).
    act_known() {
      act_is "$AP" && return 0
      AP=
      [ -f "$APF" ] && [ ! -L "$APF" ] || return 1
      AP=$(head -c 16 "$APF" 2>/dev/null)
      act_is "$AP" && return 0
      AP=
      return 1
    }
    # Full /proc scan: only right after act_start, or once act_known failed and the respawn hold-off has elapsed.
    act_scan() {
      for ad in /proc/[0-9]*; do
        AP=${ad#/proc/}
        act_is "$AP" && return 0
      done
      AP=
      return 1
    }
    # One generation: a log over 256 KiB (regular non-symlink file) is moved to .1. Run from the 5 s check.
    log_cap() {
      for lf in "$W" /tmp/wpa-action.log; do
        if [ ! -f "$lf" ] || [ -L "$lf" ]; then continue; fi
        lz=$(stat -c %s "$lf" 2>/dev/null)
        case "$lz" in ''|*[!0-9]*) continue ;; esac
        if [ "$lz" -gt 262144 ]; then mv -f "$lf" "$lf.1" && echo "log rotated ${lf##*/} size=$lz t=$(up)" >> "$W"; fi
      done
    }
    # Starts the daemon; then COMPLETED with no IPv4 on wlan0 -> run the action script once (lost lease catch-up).
    act_start() {
      af_ok || { echo "wpa-action respawn skipped t=$(up) holdoff=$AB" >> "$W"; return 0; }
      rm -f "$APF"
      "$WCLI" -p /run/wpa_supplicant -i wlan0 -a "$AF" -P "$APF" -B >> "$W" 2>&1
      ar=$?
      sleep 1
      act_known || act_scan
      echo "wpa-action respawn t=$(up) rc=$ar pid=${AP:-none} holdoff=$AB" >> "$W"
      if wpa_done "$(wpa_cli -p /run/wpa_supplicant -i wlan0 status 2>/dev/null)"; then
        if ! ip -4 addr show dev wlan0 2>/dev/null | grep -q 'inet '; then
          echo "wpa-action catch-up: COMPLETED, no IPv4; CONNECTED t=$(up)" >> "$W"
          "$AF" wlan0 CONNECTED >> "$W" 2>&1
        fi
      fi
    }
    act_check() {
      at=$(up)
      at=${at%.*}
      [ $((at - ACK)) -ge 5 ] || return 0
      ACK=$at
      log_cap
      [ -S "$CTL" ] || return 0
      if act_known; then
        [ $((at - AL)) -ge 60 ] && AB=10
        return 0
      fi
      [ $((at - AL)) -ge "$AB" ] || return 0
      AL=$at
      if act_scan; then
        echo "wpa-action adopted pid=$AP t=$(up)" >> "$W"
        return 0
      fi
      act_start
      AB=$((AB * 2))
      [ "$AB" -le 80 ] || AB=80
    }
  # reapply watcher (no inotifyd in this busybox: poll the mtime once a second). Fixed PATH, quoted vars, and at least
  # 5 s between reconfigures/restarts; a change seen during the hold-off is picked up on the next poll.
  PATH=/usr/sbin:/usr/bin:/sbin:/bin; export PATH
  LC_ALL=C; export LC_ALL
    R=/run/pf1007/wpa-reapply; G=/usr/lib/pf1007/wpa-gen.sh; WC=/config/secrets/wifi.conf; CTL=/run/wpa_supplicant/wlan0
    # Boot creates /run/wpa mode 0700 root. wpa-gen writes this staging file, not $C.
    ST=/run/wpa/wpa.conf.new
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
    # Prints the marker hex, or nothing. Accepted bytes are ssid_hex=<hex>, or
    # those bytes plus one newline. Any byte after the first newline is no marker.
    # R is UI-controlled. The directory is mode 0700 and owned by the UI user, so
    # the marker is untrusted. The mtime stat is not a type check. Accept the
    # marker only when every check below holds. Otherwise log one line to $W
    # that does not contain the marker bytes, and return nothing.
    # lstat (stat without -L) must say a regular file. Also keep test -L. Reject a
    # symlink, directory, FIFO, socket, or device. Owner uid is the UI uid. Size is
    # at most 128 bytes: a larger file is rejected, never truncated and accepted.
    # Check st_size before the read. The read is one pipe under pipefail:
    # timeout 2, then su -s /bin/sh "$WANT_USER", then od -An -v -tx1. The user
    # is that quoted argument. The -c string is the fixed literal. The path is
    # an argument. Neither the user nor the path is interpolated into -c.
    # A failed or missing su is no marker. Reject more than 128 od words.
    # Reject a 00 word. Reject any word after the first 0a, and do not log it.
    # The words before that 0a must be ssid_hex= plus an even run of 2..64
    # lowercase hex digits.
    # Anything else is no marker. After the read, require the same device and
    # inode, still a regular file, the same owner, and size at most 128.
    # A mismatch is a race and is rejected. A FIFO swapped in after the check
    # cannot hang the watcher. If timeout is not on PATH, there is no marker
    # (logged once to stderr and to $W). read_req runs in $(...), so a flag set
    # inside it would not survive. Check timeout once here, and read_req then
    # returns no marker for the watcher's life. The watcher never creates a file
    # for the marker and never writes under /run/pf1007.
    TO_MISSING=
    command -v timeout >/dev/null 2>&1 || { TO_MISSING=1; echo "pf-reapply: timeout missing; marker ignored, reconfiguring" >&2; echo "pf-reapply: timeout missing; marker ignored, reconfiguring" >> "$W"; }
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
    # Sets $ui from $WANT_USER in $PASSWD. No uid fallback. The same name is the
    # su argument. It is never placed inside a -c string.
    lookup_ui() {
      [ -n "$PASSWD" ] || PASSWD=/etc/passwd
      [ -n "$WANT_USER" ] || WANT_USER=pf1007
      ui=$(awk -F: -v u="$WANT_USER" '$1 == u { print $3; exit }' "$PASSWD" 2>/dev/null) || ui=
      case "$ui" in
        ''|*[!0-9]*)
          ui=
          return 1
          ;;
      esac
      return 0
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
      if ! lookup_ui; then
        echo "pf-reapply: UI user not found; marker ignored" >> "$W"
        return 0
      fi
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
        timeout 2 su -s /bin/sh "$WANT_USER" -c 'exec head -c 129 -- "$0"' "$R" | od -An -v -tx1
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
      trail=0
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
        else
          trail=1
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
      if [ "$trail" = 1 ]; then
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
    # 0 networks only from a missing wifi.conf, or a regular non-symlink file owned
    # by the UI user whose bytes are exactly "v=1" or "v=1\n". A zero-byte file, a
    # blank line, the wrong owner, a larger file, or anything else is refused.
    # The bytes are compared as hex. The read is the UI user, same shape as the
    # marker: timeout 2, su "$WANT_USER", fixed -c literal, pipefail, then od.
    wc_empty() {
      [ ! -e "$WC" ] && [ ! -L "$WC" ] && return 0
      [ -f "$WC" ] && [ ! -L "$WC" ] || return 1
      [ -z "$TO_MISSING" ] || return 1
      meta=$(stat -c '%F:%u:%s:%d:%i' "$WC" 2>/dev/null) || return 1
      split_meta "$meta" || return 1
      regular_kind "$kind" || return 1
      lookup_ui || return 1
      [ "$own" = "$ui" ] || return 1
      [ "$sz" -le 8 ] || return 1
      u1=$own
      d1=$dev
      i1=$ino
      s1=$sz
      wb=$(
        set -o pipefail || exit 125
        timeout 2 su -s /bin/sh "$WANT_USER" -c 'exec head -c 8 -- "$0"' "$WC" | od -An -v -tx1
      ) || return 1
      wb=$(printf '%s' "$wb" | tr -d ' \n' | tr 'A-F' 'a-f')
      meta=$(stat -c '%F:%u:%s:%d:%i' "$WC" 2>/dev/null) || return 1
      split_meta "$meta" || return 1
      regular_kind "$kind" || return 1
      [ -f "$WC" ] && [ ! -L "$WC" ] || return 1
      [ "$own" = "$u1" ] && [ "$own" = "$ui" ] || return 1
      [ "$dev" = "$d1" ] && [ "$ino" = "$i1" ] || return 1
      [ "$sz" = "$s1" ] && [ "$sz" -le 8 ] || return 1
      case "$wb" in 763d31|763d310a) return 0 ;; esac
      return 1
    }
    # $ST is a regular file in root-0700 /run/wpa. mv replaces $C. It does not follow a symlink.
    take_st() {
      [ -f "$ST" ] && [ ! -L "$ST" ] || return 1
      mv -fT -- "$ST" "$C"
    }
    drop_st() {
      rm -f -- "$ST"
    }
    while true; do sleep 1; act_check; L1=$(stat -c %y "$R" 2>/dev/null); [ "$L1" = "$L0" ] && continue
      NOW=$(up); NOW=${NOW%.*}; [ $((NOW - LAST)) -ge 5 ] || continue; L0=$L1; LAST=$NOW
      # Explicit reapply reconfigures unless a guard below says not to. Matching file bytes
      # are not a reason to skip: live networks may have been removed or disabled.
      # The previous-file snapshot used only for that compare is not copied.
      echo "reapply t=$(up)" >> "$W"
      # A leftover staging file must not be treated as this run's output.
      rm -f -- "$ST"
      "$G" "$WC" "$ST" >> "$W" 2>&1; GR=$?; echo "wpa-gen rc=$GR" >> "$W"
      # REQ is the marker the UI wrote. LIVE is the associated SSID. Both are lowercase hex or empty.
      # Empty on revert, forget, a psk or key_mgmt change, and a chosen-block change while this
      # SSID is already COMPLETED. No marker (empty, missing file,
      # malformed, NUL, owner is not the UI user, UI user not found, symlink,
      # directory, FIFO, socket, device, larger than 128 bytes, changed while
      # reading, timed-out read, timeout missing, su failed or missing, or any
      # byte after the first newline) => reconfigure.
      # A deleted file changes the mtime stat and reads as no marker, so this attempt reconfigures.
      REQ=$(read_req)
      LIVE=$(read_live)
      # rc=0 and no network= block: wifi.conf holds 0 networks (a revert/forget left just "v=1", or no file) and the
      # staging file is header-only: drop every live network, so a removed (e.g. wrong-key) network stops retrying.
      # The UI never sets a network live (only wifi.conf + wpa-reapply). wifi.conf must pass wc_empty first, else it
      # is treated as refused. network= is counted on $ST, the file wpa-gen just wrote, not on the live $C.
      # rc=1 (input refused) never reconfigures, even with network= present (fail-closed). $C is not replaced.
      # rc=3 with every block skipped: live kept (logged) and $C is not replaced.
      # take_st moves $ST onto $C only on an accept or reconfigure. drop_st deletes it otherwise,
      # so a "live config kept" log leaves the previous $C bytes in place.
      HN=0; [ -f "$ST" ] && [ ! -L "$ST" ] && grep -q '^network=' "$ST" && HN=1
      if [ "$GR" = 2 ]; then drop_st; echo "reapply: wpa-gen rc=2, previous config kept; no reconfigure" >> "$W"
      elif [ -S "$CTL" ] && [ "$GR" = 0 ] && [ "$HN" = 0 ] && wc_empty; then take_st && wpa_empty
      elif [ -S "$CTL" ] && [ "$GR" = 0 ] && [ "$HN" = 0 ]; then drop_st; echo "reapply: wifi.conf invalid; live config kept" >> "$W"
      elif [ -S "$CTL" ] && { [ "$GR" = 1 ] || { [ "$HN" = 0 ] && [ "$GR" = 3 ]; }; }; then drop_st; echo "reapply: wpa-gen rc=$GR; live config kept" >> "$W"
      elif [ -S "$CTL" ] && [ "$HN" = 0 ]; then drop_st; echo "reapply: no usable network; live config kept" >> "$W"
      elif [ -S "$CTL" ] && [ -n "$REQ" ] && [ -n "$LIVE" ] && [ "$REQ" = "$LIVE" ]; then take_st && echo "reapply skip requested-connected t=$(up)" >> "$W"
      elif [ -S "$CTL" ]; then take_st && wpa_cli -p /run/wpa_supplicant -i wlan0 reconfigure >> "$W" 2>&1
      else take_st && wst "$C"; ACK=-5; act_check; fi; done ) &
# F10 (HOOKS.md "Privileged requests"): root watcher for /run/pf1007/priv-request -> /run/pf1007/priv-ack.
# Verbs: reboot, poweroff. rollback is rejected (result=unsupported): this SD layout has no A/B boot slot to set.
# The ack is written in a root-only dir and renamed in (rename never follows a symlink the UI may plant).
# The request file is UI-owned. Read it as that user (timeout 2, su "$WANT_USER", fixed -c
# literal, pipefail). Type, owner, and size are checked before the read. Fail closed.
mkdir -p /run/pf1007-priv; chmod 700 /run/pf1007-priv
( set -f; PL=/data/log/priv.log; RQ=/run/pf1007/priv-request; AK=/run/pf1007/priv-ack; LAST=""
  PASSWD=/etc/passwd; WANT_USER=pf1007; REJ=""
  echo "priv watcher start t=$(up)" >> "$PL"
  ack() { printf 'id=%s\nresult=%s\n' "$1" "$2" > /run/pf1007-priv/ack.tmp; chmod 644 /run/pf1007-priv/ack.tmp; mv -f /run/pf1007-priv/ack.tmp $AK; sync; }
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
  lookup_ui() {
    [ -n "$PASSWD" ] || PASSWD=/etc/passwd
    [ -n "$WANT_USER" ] || WANT_USER=pf1007
    ui=$(awk -F: -v u="$WANT_USER" '$1 == u { print $3; exit }' "$PASSWD" 2>/dev/null) || ui=
    case "$ui" in
      ''|*[!0-9]*) ui=; return 1 ;;
    esac
    return 0
  }
  # One line, no request bytes. The same file is not logged again.
  priv_ignore() {
    sig=$1:${dev:-}:${ino:-}:${sz:-}
    [ "$sig" = "$REJ" ] && return 0
    REJ=$sig
    echo "priv: request ignored ($1)" >> "$PL"
  }
  # Prints the request text, or nothing. A failed check does not ack.
  read_priv() {
    [ -z "${TO_MISSING:-}" ] || return 0
    [ -e "$RQ" ] || [ -L "$RQ" ] || return 0
    meta=$(stat -c '%F:%u:%s:%d:%i' "$RQ" 2>/dev/null) || { priv_ignore stat; return 0; }
    split_meta "$meta" || { priv_ignore stat; return 0; }
    if [ -L "$RQ" ] || ! regular_kind "$kind"; then priv_ignore type; return 0; fi
    [ -f "$RQ" ] && [ ! -L "$RQ" ] || { priv_ignore type; return 0; }
    lookup_ui || { priv_ignore user; return 0; }
    [ "$own" = "$ui" ] || { priv_ignore owner; return 0; }
    [ "$sz" -le 256 ] || { priv_ignore size; return 0; }
    u1=$own; d1=$dev; i1=$ino; s1=$sz
    hex=$(
      set -o pipefail || exit 125
      timeout 2 su -s /bin/sh "$WANT_USER" -c 'exec head -c 256 -- "$0"' "$RQ" | od -An -v -tx1
    )
    rd=$?
    [ "$rd" -eq 0 ] || { priv_ignore read; return 0; }
    hex=$(printf '%s' "$hex" | tr 'A-F' 'a-f')
    meta=$(stat -c '%F:%u:%s:%d:%i' "$RQ" 2>/dev/null) || { priv_ignore race; return 0; }
    split_meta "$meta" || { priv_ignore race; return 0; }
    regular_kind "$kind" || { priv_ignore race; return 0; }
    [ -f "$RQ" ] && [ ! -L "$RQ" ] || { priv_ignore race; return 0; }
    [ "$own" = "$u1" ] && [ "$own" = "$ui" ] || { priv_ignore race; return 0; }
    [ "$dev" = "$d1" ] && [ "$ino" = "$i1" ] || { priv_ignore race; return 0; }
    [ "$sz" = "$s1" ] && [ "$sz" -le 256 ] || { priv_ignore race; return 0; }
    nbyte=0
    oct=
    for w in $hex; do
      case "$w" in
        [0-9a-f][0-9a-f]) ;;
        *) priv_ignore read; return 0 ;;
      esac
      [ "$w" = 00 ] && { priv_ignore nul; return 0; }
      nbyte=$((nbyte + 1))
      [ "$nbyte" -le 256 ] || { priv_ignore size; return 0; }
      o=$(printf '%03o' "$((0x$w))") || { priv_ignore read; return 0; }
      oct="${oct}\\${o}"
    done
    body=$(printf '%b' "$oct" && printf x) || { priv_ignore read; return 0; }
    body=${body%x}
    printf '%s' "$body"
  }
  TO_MISSING=
  command -v timeout >/dev/null 2>&1 || { TO_MISSING=1; echo "priv: timeout missing; request ignored" >> "$PL"; }
  while true; do sleep 1
    B=$(read_priv); ID=""; VB=""
    [ -n "$B" ] || continue
    for l in $B; do case "$l" in id=*) ID=${l#id=};; verb=*) VB=${l#verb=};; esac; done
    case "$ID" in ''|*[!0-9]*) continue;; esac
    [ "$ID" = "$LAST" ] && continue; LAST=$ID
    case "$VB" in
      reboot) echo "priv id=$ID reboot t=$(up)" >> $PL; ack $ID ok; sleep 1; sync; reboot -f;;
      poweroff) echo "priv id=$ID poweroff t=$(up)" >> $PL; ack $ID ok
        kill $(pidof pf1007-ui) 2>/dev/null; sleep 1; sync
        umount /config 2>/dev/null; umount /var/lib/pf1007 2>/dev/null; mount -o remount,ro /data 2>/dev/null; sync; poweroff -f;;
      *) echo "priv id=$ID verb=$VB rejected t=$(up)" >> $PL; ack $ID unsupported;;
    esac
  done ) &
echo "priv watcher pid=$!"
# F9/F11: supervisor. Non-root UI in group pf1007; stderr to /data/log/ui.log (never fb0). Exit 0 does not count;
# 3 failures within 60 s -> sync + reboot -f. Exit 6 (lock busy or lock refused) counts.
# The UI's flock is the lock. A wedged in-process watchdog never returns from a blocking su, so the
# replacement would not start. Before each start, SIGKILL any flock holder whose exe is
# /usr/bin/pf1007-ui and whose real uid is $UID_ (1007), stale or not. That is intended: a fresh
# start must own the lock. While this child has been alive at least 60 s with a stale heartbeat,
# or at least 120 s with a missing heartbeat, the same kill runs again.
# The holder comes from /proc/locks (FLOCK WRITE on this lock inode), not from the pid= line.
# /proc/<pid>/exe must be exactly /usr/bin/pf1007-ui, or that path plus " (deleted)".
# The real uid (first Uid: field) must be $UID_ (1007). Prefer this supervisor's child, a
# descendant, or the same process group when that process also matches. Re-check exe and uid
# immediately before kill -9. Do not follow a symlink lock file. Do not SIGSTOP. There is no
# /proc path override in this script.
# Heartbeat boot_ms is CLOCK_BOOTTIME. Compare whole seconds to /proc/uptime, not milliseconds:
# a 32-bit signed shell overflows at about 24 days. mono_ms stays in the file for older readers.
# A missing heartbeat is not stale until 120 s after this child started. A present boot_ms is
# stale when it is more than 30 s behind uptime. A kill about once a minute does not by itself
# trip the 3-in-60s reboot. A holder that cannot be killed makes the new UI exit 6 within about 3 s.
# PF_UI_LOCK_BEGIN
ui_fit31() {
  local ui_d ui_max ui_i ui_da ui_db ui_j
  ui_d=$1
  ui_max=2147483647
  ui_i=0
  case "$ui_d" in
    ''|*[!0-9]*|0*) return 1 ;;
  esac
  case "$ui_d" in
    ???????????*) return 1 ;;
  esac
  case "$ui_d" in
    ??????????) ;;
    *) return 0 ;;
  esac
  [ "$ui_d" = "$ui_max" ] && return 0
  while [ "$ui_i" -lt 10 ]; do
    ui_da=$ui_d
    ui_db=$ui_max
    ui_j=0
    while [ "$ui_j" -lt "$ui_i" ]; do
      ui_da=${ui_da#?}
      ui_db=${ui_db#?}
      ui_j=$((ui_j + 1))
    done
    ui_da=${ui_da%"${ui_da#?}"}
    ui_db=${ui_db%"${ui_db#?}"}
    if [ "$ui_da" != "$ui_db" ]; then
      [ "$ui_da" -gt "$ui_db" ] && return 1
      return 0
    fi
    ui_i=$((ui_i + 1))
  done
  return 0
}
ui_dev_encode() {
  local ui_dev ui_ino ui_maj ui_min_lo ui_min_hi ui_min
  ui_dev=$1
  ui_ino=$2
  ui_maj=
  ui_min_lo=
  ui_min_hi=
  ui_min=
  ui_fit31 "$ui_dev" || return 1
  case "$ui_ino" in
    ''|*[!0-9]*) return 1 ;;
  esac
  ui_maj=$(( (ui_dev >> 8) & 4095 ))
  ui_min_lo=$(( ui_dev & 255 ))
  ui_min_hi=$(( (ui_dev >> 20) << 8 ))
  ui_min=$(( ui_min_lo | ui_min_hi ))
  printf '%02x:%02x:%s\n' "$ui_maj" "$ui_min" "$ui_ino"
}
ui_dev_tag() {
  local ui_st ui_dev ui_ino
  ui_st=$(stat -c '%d %i' "$1" 2>/dev/null) || return 1
  ui_dev=${ui_st%% *}
  ui_ino=${ui_st#* }
  case "$ui_ino" in
    *' '*) return 1 ;;
  esac
  ui_dev_encode "$ui_dev" "$ui_ino"
}
ui_exe_ok() {
  local ui_exe
  ui_exe=$(readlink "/proc/$1/exe" 2>/dev/null) || return 1
  case "$ui_exe" in
    /usr/bin/pf1007-ui) return 0 ;;
    "/usr/bin/pf1007-ui (deleted)") return 0 ;;
  esac
  return 1
}
ui_uid_ok() {
  local ui_au ui_ak ui_u1 ui_ux
  [ -r "/proc/$1/status" ] || return 1
  while read -r ui_ak ui_u1 ui_ux; do
    [ "$ui_ak" = "Uid:" ] || continue
    ui_au=$ui_u1
    break
  done < "/proc/$1/status"
  [ -n "$ui_au" ] || return 1
  [ "$ui_au" = "$UID_" ]
}
ui_holder_ok() {
  local ui_p
  ui_p=$1
  case "$ui_p" in
    ''|*[!0-9]*|0*) return 1 ;;
  esac
  [ "$ui_p" -gt 1 ] 2>/dev/null || return 1
  ui_exe_ok "$ui_p" || return 1
  ui_uid_ok "$ui_p" || return 1
  return 0
}
# On success, sets ui_pp and ui_pg for the caller. Those two stay global on purpose.
# ui_prefer declares them local so a call from the supervisor does not leak them.
ui_pp_pg() {
  local ui_line ui_rest
  # Clear first. A failed read must not leave the previous pair.
  ui_pp=
  ui_pg=
  [ -r "/proc/$1/stat" ] || return 1
  IFS= read -r ui_line < "/proc/$1/stat" || return 1
  case "$ui_line" in
    *')'*) ;;
    *) return 1 ;;
  esac
  ui_rest=${ui_line##*) }
  ui_rest=${ui_rest# }
  ui_rest=${ui_rest#* }
  ui_pp=${ui_rest%% *}
  ui_rest=${ui_rest#* }
  ui_pg=${ui_rest%% *}
  case "$ui_pp" in
    ''|*[!0-9]*|0*) return 1 ;;
  esac
  case "$ui_pg" in
    ''|*[!0-9]*|0*) return 1 ;;
  esac
  return 0
}
ui_prefer() {
  local ui_p ui_hpp ui_hpg ui_cpg ui_cur ui_i ui_pp ui_pg
  ui_p=$1
  ui_i=0
  case "$ui_child" in
    ''|*[!0-9]*|0*) return 1 ;;
  esac
  [ "$ui_p" = "$ui_child" ] && return 0
  ui_pp_pg "$ui_p" || return 1
  ui_hpp=$ui_pp
  ui_hpg=$ui_pg
  ui_cpg=
  if ui_pp_pg "$ui_child"; then
    ui_cpg=$ui_pg
  fi
  if [ -n "$ui_cpg" ] && [ "$ui_hpg" = "$ui_cpg" ] && [ "$ui_hpg" -gt 1 ] 2>/dev/null; then
    return 0
  fi
  ui_cur=$ui_hpp
  ui_i=0
  while [ "$ui_i" -lt 16 ]; do
    [ "$ui_cur" = "$ui_child" ] && return 0
    case "$ui_cur" in
      ''|0|1|*[!0-9]*|0*) return 1 ;;
    esac
    ui_pp_pg "$ui_cur" || return 1
    ui_cur=$ui_pp
    ui_i=$((ui_i + 1))
  done
  return 1
}
ui_holds() {
  local ui_want ui_tag ui_id ui_typ ui_adv ui_rw ui_pid ui_dev ui_a ui_b ui_c
  ui_want=$1
  ui_tag=$2
  [ -r /proc/locks ] || return 1
  while read -r ui_id ui_typ ui_adv ui_rw ui_pid ui_dev ui_a ui_b ui_c; do
    [ "$ui_typ" = FLOCK ] || continue
    [ "$ui_rw" = WRITE ] || continue
    [ "$ui_dev" = "$ui_tag" ] || continue
    [ "$ui_pid" = "$ui_want" ] && return 0
  done < /proc/locks
  return 1
}
ui_try_kill() {
  # Log only after the hold check and the exe/uid re-check both pass.
  # The holder pid can exit and be reused between the /proc/locks read, these
  # re-checks, and kill -9. Exe, uid, and the lock are checked again immediately
  # before the kill. That narrows the window. A shell cannot close it.
  local ui_p ui_tag
  ui_p=$1
  ui_tag=$2
  ui_holder_ok "$ui_p" || return 1
  ui_holds "$ui_p" "$ui_tag" || return 1
  ui_holder_ok "$ui_p" || return 1
  echo "ui lock: kill stale holder pid=$ui_p t=$(up)" >> "$L"
  kill -9 "$ui_p" 2>/dev/null
  return 0
}
ui_lock_kill() {
  # Before every UI start, not only when the heartbeat is stale. A fresh start
  # must own the lock, so any /usr/bin/pf1007-ui holder with real uid $UID_ is killed.
  local ui_f ui_tag ui_pref ui_other
  local ui_id ui_typ ui_adv ui_rw ui_lpid ui_ldev ui_a ui_b ui_c
  ui_f=/run/pf1007/ui.lock
  [ -L "$ui_f" ] && return 0
  [ -f "$ui_f" ] || return 0
  ui_tag=$(ui_dev_tag "$ui_f") || return 0
  [ -r /proc/locks ] || return 0
  while read -r ui_id ui_typ ui_adv ui_rw ui_lpid ui_ldev ui_a ui_b ui_c; do
    [ "$ui_typ" = FLOCK ] || continue
    [ "$ui_rw" = WRITE ] || continue
    [ "$ui_ldev" = "$ui_tag" ] || continue
    ui_holder_ok "$ui_lpid" || continue
    if ui_prefer "$ui_lpid"; then
      ui_pref=$ui_lpid
      break
    fi
    [ -n "$ui_other" ] || ui_other=$ui_lpid
  done < /proc/locks
  if [ -n "$ui_pref" ]; then
    ui_try_kill "$ui_pref" "$ui_tag" && return 0
  fi
  if [ -n "$ui_other" ]; then
    ui_try_kill "$ui_other" "$ui_tag" || true
  fi
  return 0
}
ui_beat_sec() {
  local ui_hb ui_ms ui_line
  ui_hb=/run/pf1007/pf1007-ui.heartbeat
  ui_ms=
  [ -L "$ui_hb" ] && return 1
  [ -f "$ui_hb" ] || return 1
  while IFS= read -r ui_line; do
    case "$ui_line" in
      boot_ms=[0-9]*) ui_ms=${ui_line#boot_ms=} ;;
    esac
  done < "$ui_hb"
  case "$ui_ms" in
    ''|*[!0-9]*) return 1 ;;
  esac
  case "$ui_ms" in
    ?|??|???) echo 0 ;;
    *) echo "${ui_ms%???}" ;;
  esac
  return 0
}
ui_now_sec() {
  local ui_now
  ui_now=$(up) || return 1
  ui_now=${ui_now%%.*}
  case "$ui_now" in
    ''|*[!0-9]*) return 1 ;;
  esac
  echo "$ui_now"
  return 0
}
ui_beat_stale() {
  local ui_b ui_br ui_now
  ui_b=$(ui_beat_sec)
  ui_br=$?
  ui_now=$(ui_now_sec) || return 1
  if [ "$ui_br" != 0 ]; then
    case "$ui_born" in
      ''|*[!0-9]*) return 1 ;;
    esac
    [ "$ui_now" -ge "$ui_born" ] || return 1
    [ $((ui_now - ui_born)) -ge 120 ]
    return
  fi
  case "$ui_b" in
    ''|*[!0-9]*) return 1 ;;
  esac
  [ "$ui_now" -ge "$ui_b" ] || return 1
  [ $((ui_now - ui_b)) -gt 30 ]
}
# PF_UI_LOCK_END
ui_child_gone() {
  local ui_stf ui_line ui_state
  ui_stf=/proc/$1/stat
  [ -r "$ui_stf" ] || return 0
  IFS= read -r ui_line < "$ui_stf" || return 0
  ui_state=${ui_line##*) }
  ui_state=${ui_state%% *}
  [ "$ui_state" = Z ]
}
# Sets global rc to the waited child's status. The supervisor loop reads rc.
# No other helper assigns rc, t, F1, F2, F3, L, or U.
ui_wait_child() {
  local ui_now
  ui_born=$(up); ui_born=${ui_born%.*}
  case "$ui_born" in
    ''|*[!0-9]*) ui_born=0 ;;
  esac
  while true; do
    if ui_child_gone "$ui_child"; then
      wait "$ui_child"
      rc=$?
      return 0
    fi
    ui_now=$(up); ui_now=${ui_now%.*}
    case "$ui_now" in
      ''|*[!0-9]*) ui_now=$ui_born ;;
    esac
    if [ "$ui_now" -ge "$ui_born" ] && [ $((ui_now - ui_born)) -ge 60 ]; then
      if ui_beat_stale; then ui_lock_kill; fi
    fi
    sleep 1
  done
}
L=/data/log/ui.log; [ -f $L ] && [ $(wc -c < $L) -gt 1048576 ] && mv -f $L $L.1
F1=0; F2=0; F3=0; sleep 1
# $! on the next line is this su. Empty means the launch recorded no pid.
# Do not compare it to an earlier background pid: that pid can be reused by this
# child, and the comparison would skip the wait.
# PF_UI_LOOP_BEGIN
while true; do
  ui_lock_kill
  echo "ui start t=$(up) sha=$(sha256sum /usr/bin/pf1007-ui | cut -c1-16) uid=$U" >> $L
  su -s /bin/sh $U -c 'exec /usr/bin/pf1007-ui --config-dir /config --photo-dir /data/photos' >> $L 2>&1 < /dev/null &
  ui_child=$!
  if [ -z "$ui_child" ]; then rc=1
  else ui_wait_child; fi
  t=$(up); t=${t%.*}; echo "ui exit rc=$rc t=$t" >> $L; sync
  if [ $rc != 0 ]; then F3=$F2; F2=$F1; F1=$t
    if [ $F3 != 0 ] && [ $((F1 - F3)) -le 60 ]; then echo "ui failed 3 times in 60 s: reboot" >> $L; sync; sleep 1; reboot -f; fi; fi
  sleep 1; done
# PF_UI_LOOP_END
