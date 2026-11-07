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
(
  c=ttyGS0
  i=0
  while [ ! -e /dev/$c ] && [ $i -lt 25 ]; do usleep 200000; i=$((i+1)); done
  if [ -e /dev/$c ]; then
    {
      echo
      echo "PF_EARLY uptime $(cut -d' ' -f1 /proc/uptime)"
      . /usr/lib/pf1007/installer/lib/sanitize.sh
      dmesg | tail -60 | while IFS= read -r line; do pf_sanitize_line "$line"; done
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
sh -n "$OUT/initramfs/init"

list_work=$(mktemp)
sed -e "s|@IMAGE@/initramfs/|${GEN_REL}/initramfs/|g" \
    -e "s|@IMAGE@|${BIN_REL}|g" \
    -e "s|@FRAME@|out/frame|g" \
    "$ROOT/image/initramfs/list.txt.in" > "$list_work"
if [ "$PF_DEV_CONSOLE" = 1 ]; then
    echo '# dev console ttyGS0 getty' >> "$list_work"
fi
grep -v '^$' "$list_work" | LC_ALL=C sort > "$OUT/initramfs/list.txt"
rm -f "$list_work"
# mutation-anchor: gen-cpio-check
if ! image_cpio_forbidden_lines "$OUT/initramfs/list.txt"; then
    echo "firmware path in cpio list" >&2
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
SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH
PF_FIRMWARE=dev-supplied
PF_EMMC_TARGET=$PF_EMMC_TARGET
EOF
else
    cat > "$OUT/initramfs/pf1007-build" << EOF
PF_NO_FIRMWARE=$PF_NO_FIRMWARE
PF_DEV_CONSOLE=$PF_DEV_CONSOLE
PF_BUILD_SHA=$PF_BUILD_SHA
SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH
PF_EMMC_TARGET=$PF_EMMC_TARGET
EOF
    # mutation-anchor: gen-release-manifest
    image_assert_release_manifest "$OUT"
    # mutation-anchor: gen-release-manifest-end
fi
cp -f "$OUT/initramfs/pf1007-build" "$OUT/p1/BUILDINFO"
gen_gates_ok=1
echo "generated $OUT/initramfs/init"
