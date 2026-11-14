#!/bin/sh
# busybox --list is not runnable on x86. Check the committed static config.
# i2ctransfer, iw, wpa_supplicant, and wpa_cli are separate binaries.
# install-timeset.sh also calls getent, which is not a busybox applet and is
# not installed; pf-standalone.sh applies the timeset mode itself.
# Optional argument: config path. Default is the committed file.
# Nothing under image/ or tools/frame calls telnetd, httpd, ftpd, tftpd, tftp,
# inetd, nc, tcpsvd, udpsvd, login, or sulogin. The dev console is getty -n -l
# /bin/sh, so login stays off. su and getty stay on.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cfg=${1:-$ROOT/image/initramfs/busybox.config}
need='CONFIG_STATIC CONFIG_STATIC_LIBGCC CONFIG_USE_BB_PWD_GRP CONFIG_ASH CONFIG_SH_IS_ASH
CONFIG_MOUNT CONFIG_UMOUNT CONFIG_GREP CONFIG_SED CONFIG_AWK CONFIG_CUT CONFIG_TR CONFIG_WC
CONFIG_HEAD CONFIG_FEATURE_FANCY_HEAD CONFIG_TAIL CONFIG_CAT CONFIG_LS CONFIG_MKDIR CONFIG_RM
CONFIG_MV CONFIG_CP CONFIG_LN CONFIG_CHMOD CONFIG_CHOWN CONFIG_CHGRP CONFIG_SLEEP CONFIG_USLEEP
CONFIG_MKTEMP CONFIG_SYNC CONFIG_READLINK CONFIG_FEATURE_READLINK_FOLLOW CONFIG_REALPATH
CONFIG_BASENAME CONFIG_DIRNAME CONFIG_STAT CONFIG_FEATURE_STAT_FORMAT CONFIG_DD CONFIG_OD
CONFIG_ENV CONFIG_PIDOF CONFIG_KILL CONFIG_SU CONFIG_TIMEOUT CONFIG_SHA256SUM CONFIG_GZIP
CONFIG_UNAME CONFIG_DMESG CONFIG_DEVMEM CONFIG_INSMOD CONFIG_IP CONFIG_FEATURE_IP_ADDRESS
CONFIG_FEATURE_IP_LINK CONFIG_FEATURE_IP_ROUTE CONFIG_UDHCPC CONFIG_REBOOT CONFIG_POWEROFF
CONFIG_GETTY CONFIG_SETSID CONFIG_NICE CONFIG_IONICE CONFIG_TOUCH CONFIG_TEST CONFIG_FALSE CONFIG_INSTALL
CONFIG_FDISK CONFIG_MKE2FS CONFIG_WATCHDOG CONFIG_BLOCKDEV CONFIG_ZCAT CONFIG_TEE
CONFIG_MKFIFO CONFIG_FSYNC CONFIG_BLKDISCARD'
# Network servers and login. Each one is off in the committed config.
deny='CONFIG_TELNETD CONFIG_HTTPD CONFIG_FTPD CONFIG_TFTPD CONFIG_INETD
CONFIG_NC_SERVER CONFIG_NC_EXTRA CONFIG_TCPSVD CONFIG_UDPSVD CONFIG_LOGIN
CONFIG_SULOGIN CONFIG_FAKEIDENTD CONFIG_DNSD CONFIG_UDHCPD CONFIG_DHCPRELAY
CONFIG_SSL_CLIENT CONFIG_NTPD_SERVER CONFIG_FEATURE_NTPD_SERVER CONFIG_RSHD
CONFIG_SENDMAIL CONFIG_POPMAILDIR CONFIG_REFORMIME CONFIG_SMEMCAP
CONFIG_FEATURE_TELNETD_STANDALONE CONFIG_FEATURE_HTTPD_CGI'
missing=0
for sym in $need; do
    if ! grep -q "^${sym}=y$" "$cfg"; then
        echo "busybox config missing $sym=y" >&2
        missing=1
    fi
done
# mutation-anchor: applet-deny
for sym in $deny; do
    if grep -q "^${sym}=y$" "$cfg"; then
        echo "busybox config enables $sym" >&2
        missing=1
    fi
done
# mutation-anchor: applet-deny-end
if [ "$missing" != 0 ]; then
    exit 1
fi
# fw_printenv is a real file from U-Boot, not a busybox applet. The cpio list
# installs two copies of that file. This check does not enable an applet.
if grep -q '^CONFIG_.*FW_PRINTENV.*=y$' "$cfg"; then
    echo "busybox config enables an fw_printenv applet" >&2
    exit 1
fi
if ! grep -q '^file /usr/sbin/fw_printenv ' "$ROOT/image/initramfs/list.txt.in"; then
    echo "fw_printenv missing from the cpio list" >&2
    exit 1
fi
if ! grep -q '^file /usr/sbin/fw_setenv @IMAGE@/fw_printenv 755 0 0$' \
    "$ROOT/image/initramfs/list.txt.in"; then
    echo "fw_setenv is not a second copy of fw_printenv" >&2
    exit 1
fi
if ! grep -q '^file /usr/sbin/pf1007-apply .* 700 0 0$' \
    "$ROOT/image/initramfs/list.txt.in"; then
    echo "pf1007-apply is not root-only in the cpio list" >&2
    exit 1
fi
echo "check_image_applets ok"
