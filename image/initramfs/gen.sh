#!/bin/sh
# Host-side init and cpio list. No Docker. PF_DEV_CONSOLE=1 inserts the USB
# serial shell; the default leaves ttyGS0 and getty out of both outputs.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"

OUT=$PF_GEN_OUT
# mutation-anchor: tree-links-gen
if ! pf_assert_tree_no_links "$OUT"; then
    exit 1
fi
# mutation-anchor: tree-links-gen-end
mkdir -p "$OUT/initramfs" "$OUT/p1"
gen_gates_ok=0
block=
gen_cleanup() {
    rm -f "$block"
    if [ "$gen_gates_ok" != 1 ]; then
        # mutation-anchor: gen-p1-cleanup
        rm -rf "$OUT/p1"
        # mutation-anchor: gen-p1-cleanup-end
    fi
}
trap gen_cleanup EXIT

# Dev init only. BusyBox delivers a trap after the foreground command
# returns, so first-boot is waited on in one-second steps and the two PID1
# hold loops are shortened the same way. Release init is not rewritten.
gen_install_dev_reboot_wait() {
    _rw_init=$1
    _rw_block=$(mktemp)
    cat > "$_rw_block" << 'EOF'
  /usr/lib/pf1007/pf-firstboot.sh &
  _fb=$!
  _rc=1
  # mutation-anchor: dev-reboot-wait
  while true; do
    if [ ! -d "/proc/$_fb" ]; then
      if wait "$_fb"; then _rc=0; else _rc=$?; fi
      break
    fi
    _st=$(awk '/^State:/ { print $2; exit }' "/proc/$_fb/status" 2>/dev/null || true)
    if [ "$_st" = Z ]; then
      if wait "$_fb"; then _rc=0; else _rc=$?; fi
      break
    fi
    sleep 1
  done
  # mutation-anchor: dev-reboot-wait-end
EOF
    _rw_tmp=$(mktemp)
    awk -v block="$_rw_block" '
        $0 == "  # mutation-anchor: firstboot-foreground" {
            print
            while ((getline line < block) > 0) print line
            close(block)
            skip = 1
            next
        }
        skip && $0 == "  # mutation-anchor: firstboot-foreground-end" {
            print
            skip = 0
            next
        }
        skip { next }
        $0 == "  # mutation-anchor: pid1-hold-a" || $0 == "# mutation-anchor: pid1-hold-b" {
            print
            if ((getline) > 0) {
                gsub(/sleep 60/, "sleep 1")
                print
            }
            next
        }
        { print }
    ' "$_rw_init" > "$_rw_tmp"
    mv "$_rw_tmp" "$_rw_init"
    rm -f "$_rw_block"
}

case "$OUT" in
    "$ROOT"/*) IMAGE_REL=${OUT#"$ROOT"/} ;;
    *) IMAGE_REL=$OUT ;;
esac
# Shared binaries stay under out/image. The dev-console init and BUILDINFO
# are the files gen.sh writes, so only those host paths move. Dev firmware
# output is the same: kernel and modules stay in out/image. Any other
# output directory, including the release default, keeps one prefix.
case "$OUT" in
    "$ROOT/out/image-devconsole" | "$ROOT/out/image-devfw" | "$ROOT/out/image-devconsole-devfw")
        BIN_REL=out/image
        GEN_REL=${OUT#"$ROOT"/}
        ;;
    *)
        BIN_REL=$IMAGE_REL
        GEN_REL=$IMAGE_REL
        ;;
esac

template=$ROOT/image/initramfs/init
marker='#@@PF_DEV_CONSOLE@@'
hits=$(grep -x -F -c "$marker" "$template" || true)
if [ "$hits" != 1 ]; then
    echo "init template must contain the console marker once" >&2
    exit 1
fi

block=$(mktemp)
if [ "$PF_DEV_CONSOLE" = 1 ]; then
    # One ttyGS0 and one getty. The shell is dev-only and needs CISO review.
    # Opens go through --nbwrite (O_NONBLOCK). Do not redirect onto the tty.
    cat > "$block" << 'EOF'
# PID1 trap. BusyBox reboot without -f signals PID1 with SIGTERM. The kernel
# drops that signal unless a handler exists. This script is PID1. BusyBox runs
# the trap only after the foreground command returns, so dev init waits for
# first-boot in one-second steps. Release init does not get this trap.
# mutation-anchor: pid1-reboot-trap
trap 'sync; reboot -f' TERM
# mutation-anchor: pid1-reboot-trap-end
(
  c=ttyGS0
  i=0
  while [ ! -e /dev/$c ] && [ $i -lt 25 ]; do usleep 200000; i=$((i+1)); done
  if [ -e /dev/$c ]; then
    {
      echo
      echo "PF_EARLY uptime $(cut -d' ' -f1 /proc/uptime)"
      . /usr/lib/pf1007/installer/lib/sanitize.sh
      pf_dmesg_emit
      echo PF_EARLY_END
    } | /usr/bin/pf1007-installer --nbwrite /dev/$c
  fi
  echo "pf-init: console up at $(cut -d' ' -f1 /proc/uptime)" | /usr/bin/pf1007-installer --nbwrite /dev/kmsg
  while true; do
    if [ -e /dev/$c ]; then
      setsid getty -L 115200 $c vt100 -n -l /bin/sh
    fi
    sleep 1
  done
) &
EOF
    awk -v block="$block" -v marker="$marker" '
        $0 == marker {
            while ((getline line < block) > 0) print line
            close(block)
            next
        }
        { print }
    ' "$template" > "$OUT/initramfs/init"
else
    grep -v -x -F "$marker" "$template" > "$OUT/initramfs/init"
fi
if grep -x -F -q "$marker" "$OUT/initramfs/init"; then
    echo "console marker left in generated init" >&2
    exit 1
fi
if [ "$PF_DEV_CONSOLE" = 1 ]; then
    # mutation-anchor: dev-reboot-rewrite
    gen_install_dev_reboot_wait "$OUT/initramfs/init"
    # mutation-anchor: dev-reboot-rewrite-end
    if ! grep -F -x -q "trap 'sync; reboot -f' TERM" "$OUT/initramfs/init"; then
        echo "dev init missing reboot trap" >&2
        exit 1
    fi
    if ! grep -F -x -q "  /usr/lib/pf1007/pf-firstboot.sh &" "$OUT/initramfs/init"; then
        echo "dev init missing background first-boot" >&2
        exit 1
    fi
elif grep -F -q "trap 'sync; reboot -f' TERM" "$OUT/initramfs/init"; then
    echo "release init gained a reboot trap" >&2
    exit 1
fi
sh -n "$OUT/initramfs/init"

# Fixture pin: hash of the binary in this run. Used when the real-U-Boot
# flag is unset. Production derives the packed pin from the committed file.
image_ship_boot0_pin() {
    _ship_bin=$1
    _ship_pin=$2
    if [ -L "$_ship_bin" ] || [ ! -f "$_ship_bin" ]; then
        echo "boot0 pin: missing u-boot-emmc.bin" >&2
        return 1
    fi
    if ! "$ROOT/image/pin-boot0.sh" "$_ship_bin" "$_ship_pin"; then
        echo "boot0 pin: pin-boot0.sh failed" >&2
        return 1
    fi
    if [ -L "$_ship_pin" ] || [ ! -f "$_ship_pin" ]; then
        echo "boot0 pin: pin missing after pin-boot0.sh" >&2
        return 1
    fi
    _ship_sz=$(stat -c %s "$_ship_pin") || return 1
    if [ "$_ship_sz" -ne 32 ]; then
        echo "boot0 pin: pin is not 32 bytes" >&2
        return 1
    fi
    return 0
}

# Packed /usr/lib/pf1007/boot0.sha256 is the committed pin, decoded to
# 32 raw bytes. The binary must match that pin. Do not hash the binary.
image_ship_committed_boot0_pin() {
    _ship_bin=$1
    _ship_pin=$2
    _committed=$ROOT/image/uboot/boot0.sha256
    # mutation-anchor: boot0-committed-pin
    if [ -L "$_ship_bin" ] || [ ! -f "$_ship_bin" ]; then
        echo "boot0 pin: missing u-boot-emmc.bin" >&2
        return 1
    fi
    if ! "$ROOT/image/uboot/check-boot0-pin.sh" "$_ship_bin" "$_committed" "$_ship_pin"; then
        echo "boot0 pin: committed pin does not match u-boot-emmc.bin" >&2
        return 1
    fi
    # mutation-anchor: boot0-committed-pin-end
    if [ -L "$_ship_pin" ] || [ ! -f "$_ship_pin" ]; then
        echo "boot0 pin: packed pin missing after committed decode" >&2
        return 1
    fi
    _ship_sz=$(stat -c %s "$_ship_pin") || return 1
    if [ "$_ship_sz" -ne 32 ]; then
        echo "boot0 pin: pin is not 32 bytes" >&2
        return 1
    fi
    return 0
}
if [ "${BIN_REL#/}" != "$BIN_REL" ]; then
    _host_image=$BIN_REL
else
    _host_image=$ROOT/$BIN_REL
fi
_boot0_bin=$OUT/u-boot-emmc.bin
if [ -L "$_boot0_bin" ] || [ ! -f "$_boot0_bin" ]; then
    _boot0_bin=$_host_image/u-boot-emmc.bin
fi
# mutation-anchor: boot0-real-uboot
case "${PF_REQUIRE_REAL_UBOOT_EMMC:-}" in
    ''|0)
        if ! image_ship_boot0_pin "$_boot0_bin" "$_host_image/boot0.sha256"; then
            exit 1
        fi
        ;;
    1)
        if ! python3 "$ROOT/image/uboot/check-emmc-spl.py" "$_boot0_bin"; then
            echo "boot0 pin: u-boot-emmc.bin is not a real eMMC U-Boot" >&2
            exit 1
        fi
        if ! image_ship_committed_boot0_pin "$_boot0_bin" "$_host_image/boot0.sha256"; then
            exit 1
        fi
        ;;
    *)
        echo "boot0 pin: PF_REQUIRE_REAL_UBOOT_EMMC must be unset, empty, 0, or 1" >&2
        exit 1
        ;;
esac
# mutation-anchor: boot0-real-uboot-end

# Pack the SD env location record only when that file is a regular file.
# The committed record is image/installer/lib/sd-env.verified. Production
# image builds leave PF_INSTALLER_TEST unset and pack that repo path.
# PF_SD_ENV_RECORD_SRC is a test-only stand-in for the existence check
# and, when it is absolute, for the list source column. The list line
# keeps the repo-relative source path unless that stand-in applies.
image_pack_sd_env_record() {
    _list=$1
    _rec=$ROOT/image/installer/lib/sd-env.verified
    _src=image/installer/lib/sd-env.verified
    # mutation-anchor: sd-env-record-src
    if [ "${PF_INSTALLER_TEST:-}" = 1 ] && [ -n "${PF_SD_ENV_RECORD_SRC:-}" ]; then
        _rec="$PF_SD_ENV_RECORD_SRC"
        case "$PF_SD_ENV_RECORD_SRC" in
            /*) _src="$PF_SD_ENV_RECORD_SRC" ;;
        esac
    fi
    # mutation-anchor: sd-env-record-src-end
    # mutation-anchor: sd-env-pack
    if [ -f "$_rec" ] && [ ! -L "$_rec" ]; then
        printf '%s\n' "file /usr/lib/pf1007/sd-env.verified ${_src} 644 0 0" >> "$_list"
    fi
    # mutation-anchor: sd-env-pack-end
}

list_work=$(mktemp)
sed -e "s|@IMAGE@/initramfs/|${GEN_REL}/initramfs/|g" \
    -e "s|@IMAGE@|${BIN_REL}|g" \
    -e "s|@FRAME@|${PF_FRAME_DIR:-out/frame}|g" \
    "$ROOT/image/initramfs/list.txt.in" > "$list_work"
if [ "$PF_DEV_CONSOLE" = 1 ]; then
    echo '# dev console ttyGS0 getty' >> "$list_work"
    echo "file /usr/bin/pf1007-snd ${PF_FRAME_DIR:-out/frame}/pf1007-snd 755 0 0" >> "$list_work"
    echo "file /usr/bin/pf-hw-test tools/dev/pf-hw-test.sh 755 0 0" >> "$list_work"
fi
image_pack_sd_env_record "$list_work"
grep -v '^$' "$list_work" | LC_ALL=C sort > "$OUT/initramfs/list.txt"
rm -f "$list_work"
# mutation-anchor: gen-cpio-check
if ! image_cpio_forbidden_lines "$OUT/initramfs/list.txt"; then
    echo "firmware path in cpio list" >&2
    exit 1
fi
if ! image_assert_update_cpio_list "$OUT/initramfs/list.txt"; then
    exit 1
fi
# mutation-anchor: gen-cpio-check-end
image_assert_no_firmware_list "$OUT/initramfs/list.txt"

image_install_dev_firmware "$OUT"

if [ -n "${PF_FIRMWARE_DIR:-}" ]; then
    cat > "$OUT/initramfs/pf1007-build" << EOF
PF_NO_FIRMWARE=0
PF_DEV_CONSOLE=$PF_DEV_CONSOLE
PF_BUILD_SHA=$PF_BUILD_SHA
PF_VERSION=$PF_VERSION
PF_BUILD_NUM=$PF_BUILD_NUM
SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH
PF_FIRMWARE=dev-supplied
PF_EMMC_TARGET=$PF_EMMC_TARGET
PF_EMMC_BOOT0=$PF_EMMC_BOOT0
EOF
else
    cat > "$OUT/initramfs/pf1007-build" << EOF
PF_NO_FIRMWARE=$PF_NO_FIRMWARE
PF_DEV_CONSOLE=$PF_DEV_CONSOLE
PF_BUILD_SHA=$PF_BUILD_SHA
PF_VERSION=$PF_VERSION
PF_BUILD_NUM=$PF_BUILD_NUM
SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH
PF_EMMC_TARGET=$PF_EMMC_TARGET
PF_EMMC_BOOT0=$PF_EMMC_BOOT0
EOF
    # mutation-anchor: gen-release-manifest
    image_assert_release_manifest "$OUT"
    # mutation-anchor: gen-release-manifest-end
fi
cp -f "$OUT/initramfs/pf1007-build" "$OUT/p1/BUILDINFO"
gen_gates_ok=1
echo "generated $OUT/initramfs/init"
