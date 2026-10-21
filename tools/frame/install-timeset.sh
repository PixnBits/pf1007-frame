#!/bin/sh
# Install pf1007-timeset and /var/lib/pf1007 for PF1007 Frame.
# Exits 1 when group pf1007 does not exist. Does not create the group.
# Does not continue after that failure. --check only tests that the group exists.
# A helper path may follow the flags. The default is the build-tree helper.
set -eu
if ! getent group pf1007 >/dev/null 2>&1; then
    echo "pf1007-timeset: group pf1007 is missing. Create group pf1007, then run this script." >&2
    exit 1
fi
if [ "${1:-}" = "--check" ]; then
    exit 0
fi
helper=${1:-out/frame/lib/pf1007/pf1007-timeset}
if [ ! -f "$helper" ]; then
    echo "pf1007-timeset: helper not found at $helper" >&2
    exit 1
fi
install -d -o root -g root -m 0755 /usr/lib/pf1007
install -d -o root -g pf1007 -m 0750 /var/lib/pf1007
install -o root -g pf1007 -m 4750 "$helper" /usr/lib/pf1007/pf1007-timeset
chown root:pf1007 /usr/lib/pf1007/pf1007-timeset
chmod 4750 /usr/lib/pf1007/pf1007-timeset
[ -u /usr/lib/pf1007/pf1007-timeset ] || exit 1
