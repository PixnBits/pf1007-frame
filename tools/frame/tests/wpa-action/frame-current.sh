#!/bin/sh
# wpa_cli -a action script (root). $1 = ifname, $2 = CONNECTED | DISCONNECTED. DHCP is ours (Frame), never the UI's.
S=/usr/share/pf1007/udhcpc.script; L=/tmp/wpa-action.log
case "$2" in
  CONNECTED) echo "$(cut -d' ' -f1 /proc/uptime) CONNECTED $1" >> $L
    killall -q udhcpc; udhcpc -i "$1" -s $S -q -n -t 5 >> $L 2>&1; echo "udhcpc rc=$?" >> $L ;;
  DISCONNECTED) echo "$(cut -d' ' -f1 /proc/uptime) DISCONNECTED $1" >> $L
    killall -q udhcpc; interface="$1" $S deconfig >> $L 2>&1 ;;
esac
exit 0
