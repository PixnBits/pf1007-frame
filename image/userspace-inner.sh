#!/bin/sh
# Static busybox, libnl, iw, wpa_supplicant, wpa_cli, and debugfs.
set -eu
cd /src
umask 022
export SOURCE_DATE_EPOCH
CC=arm-linux-gnueabihf-gcc
STRIP=arm-linux-gnueabihf-strip
READELF=arm-linux-gnueabihf-readelf
CFLAGS="-Os -ffile-prefix-map=/src=. -fdebug-prefix-map=/src=. -frandom-seed=pf1007 -fno-record-gcc-switches"
LDFLAGS_MAP="-Wl,--build-id=none"
SYSROOT=/src/out/build/libnl-sysroot
mkdir -p /src/out/image /src/out/build

echo "pf-ofd-dd"
"$CC" $CFLAGS -static $LDFLAGS_MAP -o /src/out/build/pf-ofd-dd \
    /src/image/installer/pf-ofd-dd.c
"$STRIP" -o /src/out/image/pf-ofd-dd /src/out/build/pf-ofd-dd
rm -f /src/out/build/pf-ofd-dd
if "$READELF" -d /src/out/image/pf-ofd-dd | grep -q NEEDED; then
    echo "pf-ofd-dd is not static" >&2
    exit 1
fi

echo "busybox"
BO=/src/out/build/busybox
rm -rf "$BO"
mkdir -p "$BO"
cp /src/image/initramfs/busybox.config "$BO/.config"
yes "" | make -C /src/out/src/busybox O="$BO" CROSS_COMPILE=arm-linux-gnueabihf- oldconfig
python3 - << 'PY'
from pathlib import Path
def lines(path):
    out = []
    for line in Path(path).read_text().splitlines():
        if line.startswith("CONFIG_") or (line.startswith("# CONFIG_") and line.endswith(" is not set")):
            out.append(line)
    return out
a = lines("/src/image/initramfs/busybox.config")
b = lines("/src/out/build/busybox/.config")
if a != b:
    import sys
    sa, sb = set(a), set(b)
    print("busybox oldconfig changed the committed config", file=sys.stderr)
    for line in sorted(sa - sb):
        print(" only committed", line, file=sys.stderr)
    for line in sorted(sb - sa):
        print(" only built", line, file=sys.stderr)
    sys.exit(1)
PY
make -C /src/out/src/busybox O="$BO" CROSS_COMPILE=arm-linux-gnueabihf- -j"$(nproc)" busybox
"$STRIP" -o /src/out/image/busybox "$BO/busybox"
if "$READELF" -d /src/out/image/busybox | grep -q NEEDED; then
    echo "busybox is not static" >&2
    "$READELF" -d /src/out/image/busybox >&2
    exit 1
fi

echo "libnl"
cd /src/out/src/libnl
# A previous in-tree configure must not leak into this sysroot.
make distclean >/dev/null 2>&1 || true
env CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS_MAP" \
    ./configure --host=arm-linux-gnueabihf --prefix=/usr --libdir=/usr/lib \
    --disable-shared --enable-static --disable-cli --disable-debug
make -j"$(nproc)"
rm -rf "$SYSROOT"
make DESTDIR="$SYSROOT" install
pcdir=$(find "$SYSROOT" -name 'libnl-3.0.pc' -printf '%h\n' | head -1)
if [ -z "$pcdir" ]; then
    echo "libnl pkg-config file missing" >&2
    find "$SYSROOT" -type f | head -50 >&2
    exit 1
fi

echo "iw"
cd /src/out/src/iw
make clean >/dev/null 2>&1 || true
env CC="$CC" PKG_CONFIG="pkg-config --static" PKG_CONFIG_SYSROOT_DIR="$SYSROOT" \
    PKG_CONFIG_PATH="$pcdir" CFLAGS="$CFLAGS" LDFLAGS="-static $LDFLAGS_MAP" \
    make -j"$(nproc)"
"$STRIP" -o /src/out/image/iw iw
if "$READELF" -d /src/out/image/iw | grep -q NEEDED; then
    echo "iw is not static" >&2
    exit 1
fi

echo "wpa_supplicant"
cd /src/out/src/wpa/wpa_supplicant
cp /src/image/wifi/wpa_supplicant.config .config
make clean >/dev/null 2>&1 || true
env CC="$CC" \
    EXTRA_CFLAGS="-I$SYSROOT/usr/include/libnl3 $CFLAGS" \
    LDFLAGS="-static -L$SYSROOT/usr/lib $LDFLAGS_MAP" \
    LIBS="-lnl-genl-3 -lnl-3 -lpthread -lm" \
    make -j"$(nproc)" wpa_supplicant wpa_cli
"$STRIP" -o /src/out/image/wpa_supplicant wpa_supplicant
"$STRIP" -o /src/out/image/wpa_cli wpa_cli
for b in wpa_supplicant wpa_cli; do
    if "$READELF" -d "/src/out/image/$b" | grep -q NEEDED; then
        echo "$b is not static" >&2
        exit 1
    fi
done

echo "debugfs"
EO=/src/out/build/e2fsprogs
rm -rf "$EO"
mkdir -p "$EO"
cd "$EO"
# Cross: BUILD_CC compiles subst/mk_cmds on the docker host. CC is the
# armhf toolchain. Only debugfs.static is linked; e2fsck and friends stay off.
env CC="$CC" BUILD_CC=gcc \
    CFLAGS="$CFLAGS" \
    LDFLAGS="-static $LDFLAGS_MAP" \
    /src/out/src/e2fsprogs/configure \
    --build=x86_64-linux-gnu --host=arm-linux-gnueabihf \
    --enable-libuuid --enable-libblkid \
    --disable-nls --disable-tls --disable-uuidd --disable-tdb \
    --disable-imager --disable-resizer --disable-defrag --disable-fuse2fs \
    --disable-fsck --disable-elf-shlibs --disable-backtrace \
    --disable-e2initrd-helper
make -j"$(nproc)" libs
make -C debugfs debugfs.static
"$STRIP" -o /src/out/image/debugfs debugfs/debugfs.static
if "$READELF" -d /src/out/image/debugfs | grep -q NEEDED; then
    echo "debugfs is not static" >&2
    "$READELF" -d /src/out/image/debugfs >&2
    exit 1
fi

echo "mke2fs"
make -C misc mke2fs.static
"$STRIP" -o /src/out/image/pf-mke2fs misc/mke2fs.static
if "$READELF" -d /src/out/image/pf-mke2fs | grep -q NEEDED; then
    echo "pf-mke2fs is not static" >&2
    "$READELF" -d /src/out/image/pf-mke2fs >&2
    exit 1
fi
echo "userspace outputs ready"
