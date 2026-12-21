#!/bin/sh
# pf1007l_backup_defconfig must turn on CMD_HASH, SHA256, and HASH_VERIFY.
# The defconfig text is not enough: the generated .config is checked too.
# No network. No U-Boot compile. Fail closed if the pinned archive is absent
# or its sha256 is not the v2025.10 pin.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"
umask 022

WANT_SHA=930c0db37adedb1b7939f6c7099ab8b6209c165b426066cd11e81f830242aac0
PATCH=$ROOT/image/uboot/pf1007l-uboot.patch
PATCH2=$ROOT/image/uboot/pf1007l-v2025.10-no-mmc-hs.patch
CACHE=${PF_SRC_CACHE:-$ROOT/out/src-cache}
ARCHIVE=$CACHE/uboot
WORK=$ROOT/out/build/uboot-defconfig-check
fail=0

note() {
    printf '%s\n' "$*" >&2
    fail=1
}

need_line() {
    _file=$1
    _line=$2
    if ! grep -qx "$_line" "$_file"; then
        note "missing $_line in $_file"
    fi
}

for _sym in CONFIG_CMD_HASH=y CONFIG_SHA256=y CONFIG_HASH_VERIFY=y; do
    if ! grep -qx "+$_sym" "$PATCH"; then
        note "defconfig patch missing +$_sym"
    fi
done
# v2025.10 cmd/Kconfig defaults CMD_MEMORY to y. The patch must not add
# it. Omitting it from the defconfig is allowed; generated .config is
# checked below.
if grep -qx '+CONFIG_CMD_MEMORY=y' "$PATCH"; then
    note "defconfig patch adds +CONFIG_CMD_MEMORY=y"
fi

lock_sha=$(awk '$1=="uboot" { print $3; exit }' "$ROOT/image/sources.lock")
if [ "$lock_sha" != "$WANT_SHA" ]; then
    note "sources.lock uboot sha is not $WANT_SHA"
fi
if [ ! -f "$ARCHIVE" ]; then
    note "missing $ARCHIVE"
    exit 1
fi
got_sha=$(sha256sum "$ARCHIVE" | awk '{ print $1 }')
if [ "$got_sha" != "$WANT_SHA" ]; then
    note "uboot archive sha256 is $got_sha"
    exit 1
fi

stamp=$(cat "$PATCH" "$PATCH2" | sha256sum | awk '{ print $1 }')
src=$WORK/src
o=$WORK/O
if [ ! -f "$WORK/stamp" ] || [ "$(cat "$WORK/stamp")" != "$stamp" ] \
    || [ ! -f "$src/configs/pf1007l_backup_defconfig" ]; then
    rm -rf "$WORK"
    mkdir -p "$src" "$o"
    tar -xjf "$ARCHIVE" -C "$src" --strip-components=1
    apply_one() {
        _pf=$1
        _log=$(patch -d "$src" -p1 --dry-run -F0 --forward -i "$_pf" 2>&1) || {
            printf '%s\n' "$_log" >&2
            note "patch dry-run failed: $_pf"
            exit 1
        }
        if printf '%s\n' "$_log" | grep -E 'fuzz|offset|[Rr]ejected' >/dev/null; then
            printf '%s\n' "$_log" >&2
            note "patch needs fuzz or offset: $_pf"
            exit 1
        fi
        patch -d "$src" -p1 -F0 --forward -i "$_pf" >/dev/null
    }
    apply_one "$PATCH"
    apply_one "$PATCH2"
    printf '%s\n' "$stamp" > "$WORK/stamp"
fi

def=$src/configs/pf1007l_backup_defconfig
if [ ! -f "$def" ]; then
    note "patched tree has no configs/pf1007l_backup_defconfig"
    exit 1
fi
for _sym in CONFIG_CMD_HASH=y CONFIG_SHA256=y CONFIG_HASH_VERIFY=y; do
    need_line "$def" "$_sym"
done
# The patched defconfig may omit CONFIG_CMD_MEMORY. That omission is the
# proof the symbol is not selected here. Do not require the line.
if grep -qx 'CONFIG_CMD_MEMORY=y' "$def"; then
    note "patched defconfig sets CONFIG_CMD_MEMORY=y"
fi

IMAGE_TAG=$(cat "$ROOT/docker/image.Dockerfile" "$ROOT/docker/snapshot.sources" | sha256sum | awk '{ print $1 }')
IMAGE=pf1007-image-build:$IMAGE_TAG
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
    note "image build container missing: $IMAGE"
    exit 1
fi
if ! docker run --rm --network none -u "$(id -u):$(id -g)" \
    -e HOME=/tmp -e LC_ALL=C \
    -v "$ROOT":/src -w /src \
    "$IMAGE" \
    env ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- \
    make -C /src/out/build/uboot-defconfig-check/src \
        O=/src/out/build/uboot-defconfig-check/O \
        pf1007l_backup_defconfig \
    >"$WORK/defconfig.log" 2>&1; then
    cat "$WORK/defconfig.log" >&2
    note "pf1007l_backup_defconfig failed"
    exit 1
fi

cfg=$o/.config
if [ ! -f "$cfg" ]; then
    note "generated .config missing"
    exit 1
fi
for _sym in CONFIG_CMD_HASH=y CONFIG_SHA256=y CONFIG_HASH_VERIFY=y CONFIG_CMD_MEMORY=y; do
    need_line "$cfg" "$_sym"
done
if grep -qx '# CONFIG_CMD_HASH is not set' "$cfg"; then
    note "generated .config has CONFIG_CMD_HASH unset"
fi
if grep -qx '# CONFIG_CMD_MEMORY is not set' "$cfg"; then
    note "generated .config has CONFIG_CMD_MEMORY unset"
fi

# eMMC variant: same pinned source, merge image/uboot/emmc.config, no compile.
emmc_o=$WORK/O-emmc
mkdir -p "$emmc_o"
if ! docker run --rm --network none -u "$(id -u):$(id -g)" \
    -e HOME=/tmp -e LC_ALL=C \
    -v "$ROOT":/src -w /src \
    "$IMAGE" \
    sh -c 'set -eu
export ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
src=/src/out/build/uboot-defconfig-check/src
o=/src/out/build/uboot-defconfig-check/O-emmc
make -C "$src" O="$o" pf1007l_backup_defconfig
"$src/scripts/kconfig/merge_config.sh" -m -O "$o" \
    "$o/.config" /src/image/uboot/emmc.config
make -C "$src" O="$o" olddefconfig
' >"$WORK/emmc-defconfig.log" 2>&1; then
    cat "$WORK/emmc-defconfig.log" >&2
    note "eMMC defconfig merge failed"
    exit 1
fi
if [ ! -f "$emmc_o/.config" ]; then
    note "eMMC generated .config missing"
    exit 1
fi
if ! "$ROOT/image/uboot/check-emmc-config.sh" "$emmc_o/.config"; then
    note "eMMC .config failed check-emmc-config.sh"
fi
if ! python3 "$ROOT/image/uboot/check-spl-mmc2-legacy.py" \
    --patch "$PATCH2" \
    --source "$src/drivers/mmc/sunxi_mmc.c" \
    --config "$cfg" \
    --config "$emmc_o/.config"; then
    note "SPL mmc2 4-bit / no-HS / 26 MHz check failed"
fi

if [ "$fail" -ne 0 ]; then
    exit 1
fi
echo "check_uboot_backup_defconfig ok"
