# shellcheck shell=sh
# Shared fixtures for the file-backed eMMC install tests.
# Source after ROOT is set. Never opens a real block device.
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

emmc_fail() {
    printf '%s\n' "emmc: $*" >&2
    if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then
        printf '%s\n' '--- log ---' >&2
        cat "$PF_LOG" >&2 || true
    fi
    if [ -n "${T:-}" ] && [ -f "$T/apply.err" ]; then
        printf '%s\n' '--- apply.err ---' >&2
        cat "$T/apply.err" >&2 || true
    fi
    if [ -n "${PF_SCREEN:-}" ] && [ -f "$PF_SCREEN" ]; then
        printf '%s\n' '--- screen ---' >&2
        cat "$PF_SCREEN" >&2 || true
    fi
    exit 1
}

emmc_source() {
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/common.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/sanitize.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/markers.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/identify.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/layout.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/backup.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/verify.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/report.sh"
    export PF_LIB=$ROOT/image/installer/lib
    export PF_TGT=$ROOT/image/installer/targets
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/targets/install.sh"
    export PF_WORK=$PF_WORK_DIR
}

emmc_fill() {
    _ef_path=$1
    _ef_byte=$2
    _ef_len=$3
    python3 -c 'import sys
p, b, n = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
open(p, "wb").write(bytes([b]) * n)
' "$_ef_path" "$_ef_byte" "$_ef_len"
}

# Test-only verification record. Production ignores PF_SD_ENV_VERIFIED
# unless PF_INSTALLER_TEST=1. This file is not the committed
# image/installer/lib/sd-env.verified and is not the one-shot flag.
emmc_sd_env_record() {
    _rec_dest=$1
    _rec_cfg=${2:-$ROOT/image/installer/lib/sd-fw_env.config}
    python3 - "$_rec_cfg" "$_rec_dest" << 'PY'
import sys
cfg, dest = sys.argv[1], sys.argv[2]
name = None
size = None
for line in open(cfg):
    s = line.split("#", 1)[0].strip()
    if not s:
        continue
    parts = s.split()
    if len(parts) < 3:
        sys.exit(1)
    name = parts[0]
    size = str(int(parts[2], 0))
    break
if not name or not size:
    sys.exit(1)
with open(dest, "w") as fh:
    fh.write("name=%s\nsize=%s\ncrc=ok\nmeasured_by=owner\n" % (name, size))
PY
}

emmc_prepare() {
    installer_build
    installer_setup
    export PF_WORK=$PF_WORK_DIR
    # Live user area is the backup. raw_bytes is that size. Stock signature.
    rm -f "$T/emmc.img"
    truncate -s 536870912 "$T/emmc.img"
    printf '\125\252' | dd of="$T/emmc.img" bs=1 seek=510 conv=notrunc status=none
    printf 'eGON.BT0' | dd of="$T/emmc.img" bs=1 seek=8196 conv=notrunc status=none
    printf '%s\n' 1048576 > "$T/sys/block/mmcblk2/size"
    # Debugfs text: 512 bytes, 1024 hex chars, and a newline.
    awk 'BEGIN { for (i = 0; i < 512; i++) printf "00"; printf "\n" }' > "$T/ext_csd.bin"

    gzip -c -n "$T/emmc.img" > "$T/p3/emmc-user.img.gz"
    _raw_sha=$(sha256sum "$T/emmc.img" | awk '{ print $1 }')
    _raw_bytes=$(stat -c %s "$T/emmc.img")
    gzip -c -n "$T/boot0.bin" > "$T/p3/boot0.bin.gz"
    gzip -c -n "$T/boot1.bin" > "$T/p3/boot1.bin.gz"
    cp "$T/ext_csd.bin" "$T/p3/ext_csd.bin"
    # Decompressed boot0 matches this sysfs size (sectors).
    printf '%s\n' "$(($(stat -c %s "$T/boot0.bin") / 512))" \
        > "$T/sys/block/mmcblk2boot0/size"

    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/common.sh"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/verify.sh"
    unset PF_GZ_SHA PF_GZ_BYTES PF_GZ_HASHED_MTIME
    # The backup writer reads the live card name when the node is known.
    export PF_EMMC_NAME=mmcblk2
    pf_manifest_lines "$_raw_sha" "$_raw_bytes" > "$T/p3/MANIFEST.txt"
    sha256sum "$T/p3/MANIFEST.txt" | awk '{ print $1 }' > "$T/p1/firstboot/backup.done"

    emmc_fill "$T/boot0.bin" 165 262144
    emmc_fill "$T/boot1.bin" 90 65536
    printf 'install\n' > "$T/p1/firstboot/decision"
    # Test mode accepts this marker, or PF_BROM_SD_FIRST. Production does
    # not. A production caller that needs proof plants cmdline, sysfs, and
    # the p1 mount with pf_boot_proof_plant.
    printf 'sd-before-emmc\n' > "$T/p1/firstboot/brom-sd-first"

    mkdir -p "$T/p1/firmware" "$T/p1/install"
    printf 'fw-a\n' > "$T/p1/firmware/fw-a.bin"
    printf 'fw-b\n' > "$T/p1/firmware/fw-b.bin"
    {
        sha256sum "$T/p1/firmware/fw-a.bin" | awk '{ print $1 "  fw-a.bin" }'
        sha256sum "$T/p1/firmware/fw-b.bin" | awk '{ print $1 "  fw-b.bin" }'
    } > "$T/p1/firstboot/firmware.done"

    printf 'zimage-fixture\n' > "$T/p1/zImage"
    printf 'dtb-fixture\n' > "$T/p1/sun8i-a33-pf1007-emmc.dtb"
    printf 'uinitrd-fixture\n' > "$T/p1/uInitrd"
    # SD p1/boot.scr is the one-shot script. The eMMC script is a separate file.
    cp "$ROOT/image/boot/boot.cmd" "$T/p1/boot.scr"
    cp "$ROOT/image/boot/boot-emmc.cmd" "$T/p1/boot-emmc.scr"
    printf '0\n' > "$T/p1/VERSION"
    python3 -c 'import sys
p = sys.argv[1]
b = bytearray(65536)
b[0:4] = b"SPL\x00"
b[4:12] = b"eGON.BT0"
for i in range(12, 65536):
    b[i] = i & 0xff
open(p, "wb").write(b)
' "$T/p1/u-boot-emmc.bin"
    "$ROOT/image/pin-boot0.sh" "$T/p1/u-boot-emmc.bin" "$T/p1/boot0.sha256"
    # Separate from p1/boot0.sha256 so a swapped payload pin is not the anchor.
    cp "$T/p1/boot0.sha256" "$T/boot0.external.pin"
    export PF_BOOT0_PIN=$T/boot0.external.pin
    PF_BOOT0_ARM_PIN=$(od -An -tx1 "$T/boot0.external.pin" | tr -d ' \n\t' | tr 'A-F' 'a-f')
    export PF_BOOT0_ARM_PIN

    EMMC_SHA=$(sha256sum "$T/emmc.img" | awk '{ print $1 }')
    export EMMC_SHA
    export PF_EMMC_DEV=$PF_EMMC_NODE
    export PF_BOOT0_DEV=$PF_BOOT0_NODE
    export PF_BOOT1_DEV=$PF_BOOT1_NODE
    export PF_EMMC_NAME=mmcblk2
    export PF_SD_NAME=mmcblk0
    export PF_SD_DEV=$PF_SD_NODE
    export PF_EMMC_BOOT0=uboot
    export PF_BROM_SD_FIRST=1
    export PF_EMMC_BOOT0_SIM=$ROOT/tests/emmc/boot0-sim.sh
    export PF_EMMC_BOOT0_SIM_MARK=$T/boot0-sim.ran
    export PF_INSTALLER_DECISION=install
    printf 'PF_EMMC_TARGET=install\nPF_EMMC_BOOT0=uboot\nPF_DEV_CONSOLE=0\n' > "$PF_BUILDINFO"
    if [ -f "$ROOT/image/installer/pf-ofd-dd.c" ]; then
        gcc -O2 -o "$T/pf-ofd-dd" "$ROOT/image/installer/pf-ofd-dd.c"
        export PF_OFD_DD=$T/pf-ofd-dd
    fi
    emmc_sd_env_record "$T/sd-env.verified"
    export PF_SD_ENV_VERIFIED="$T/sd-env.verified"
    : > "$PF_LOG"
    : > "$PF_SCREEN"
    rm -f "$T/boot0-sim.ran"
}

emmc_apply() {
    emmc_source
    (
        target_apply
    ) >"$T/apply.out" 2>"$T/apply.err"
}

emmc_sha_now() {
    sha256sum "$T/emmc.img" | awk '{ print $1 }'
}

emmc_has_egon() {
    _mag=$(dd if="$T/emmc.img" bs=1 skip=8196 count=8 2>/dev/null || true)
    [ "$_mag" = "eGON.BT0" ]
}

# Structural checks. Offsets are the contract values, not the writer's variables.
emmc_assert_layout() {
    _mode=${1:-uboot}
    python3 - "$T/emmc.img" "$T/p1/u-boot-emmc.bin" << 'PY'
import struct, sys, zlib
img = open(sys.argv[1], "rb").read(16 * 1024 * 1024)
uboot = open(sys.argv[2], "rb").read()
if img[440:444] != bytes([0x7e, 0x00, 0xf1, 0x50]):
    sys.exit("disk id %s" % img[440:444].hex())
if img[510:512] != b"\x55\xaa":
    sys.exit("no 55aa")
def part(n):
    e = img[446 + 16 * n:446 + 16 * n + 16]
    return e[0], e[4], struct.unpack_from("<II", e, 8)
b0, t0, (s0, n0) = part(0)
b1, t1, (s1, n1) = part(1)
disk = len(open(sys.argv[1], "rb").read()) // 512
if (b0, t0, s0, n0) != (0, 0x83, 32768, 524288):
    sys.exit("p1 %s %s %s %s" % (b0, t0, s0, n0))
if (b1, t1, s1) != (0, 0x83, 557056):
    sys.exit("p2 %s %s %s" % (b1, t1, s1))
if n1 != disk - 557056:
    sys.exit("p2 size %s want %s" % (n1, disk - 557056))
if img[8192:8192 + len(uboot)] != uboot:
    sys.exit("uboot mismatch")
if uboot[4:12] != b"eGON.BT0":
    sys.exit("fixture has no eGON")
# Zeros: 512..8192, after the image until the env, and after the env pair.
end = 8192 + len(uboot)
if end > 0xF0000:
    sys.exit("uboot overlaps env")
if any(img[512:8192]):
    sys.exit("gap before uboot")
if any(img[end:0xF0000]):
    sys.exit("gap before env")
if any(img[0x100000:]):
    sys.exit("tail of head")
env_size = 0x8000
data_len = env_size - 5
for off in (0xF0000, 0xF8000):
    blk = img[off:off + env_size]
    crc = struct.unpack_from("<I", blk, 0)[0]
    flags = blk[4]
    body = blk[5:]
    if flags != 1:
        sys.exit("flags %s at %s" % (flags, hex(off)))
    if zlib.crc32(body) & 0xFFFFFFFF != crc:
        sys.exit("crc at %s" % hex(off))
    if body[data_len:] != b"":
        sys.exit("body length")
    text = body.split(b"\x00\x00", 1)[0]
    pairs = {}
    for rec in text.split(b"\x00"):
        if not rec:
            continue
        k, v = rec.split(b"=", 1)
        pairs[k.decode()] = v.decode()
    for banned in ("bootcmd", "bootargs", "preboot"):
        if banned in pairs:
            sys.exit("stored %s" % banned)
    if pairs.get("boot_slot") != "a":
        sys.exit("boot_slot")
    if pairs.get("bootcount") != "0":
        sys.exit("bootcount")
    if pairs.get("bootlimit") != "3":
        sys.exit("bootlimit")
    if pairs.get("upgrade_available") != "0":
        sys.exit("upgrade_available")
    alt = pairs.get("altbootcmd", "")
    if "setenv boot_slot" not in alt or "saveenv" not in alt:
        sys.exit("altbootcmd")
print("head-ok")
PY
    _p1=$T/check-p1.img
    _p2=$T/check-p2.img
    dd if="$T/emmc.img" of="$_p1" bs=512 skip=32768 count=524288 status=none
    _disk_secs=$(($(stat -c %s "$T/emmc.img") / 512))
    _p2_secs=$((_disk_secs - 557056))
    dd if="$T/emmc.img" of="$_p2" bs=512 skip=557056 count="$_p2_secs" status=none
    tune2fs -l "$_p1" | grep -q 'volume name:[[:space:]]*PFBOOT' || emmc_fail "p1 label"
    tune2fs -l "$_p2" | grep -q 'volume name:[[:space:]]*PFDATA' || emmc_fail "p2 label"
    _dump=$T/dump
    rm -rf "$_dump"
    mkdir -p "$_dump"
    _f=
    for _f in \
        slot-a/zImage slot-a/sun8i-a33-pf1007-emmc.dtb slot-a/uInitrd \
        slot-a/SHA256SUMS slot-a/COMPLETE \
        slot-b/zImage slot-b/sun8i-a33-pf1007-emmc.dtb slot-b/uInitrd \
        slot-b/SHA256SUMS slot-b/COMPLETE \
        boot.scr VERSION uInitrd.prev firmware/fw-a.bin firmware/fw-b.bin
    do
        mkdir -p "$_dump/$(dirname "$_f")"
        debugfs -R "dump $_f $_dump/$_f" "$_p1" >/dev/null || emmc_fail "dump $_f"
    done
    # p2 seed lives on the data filesystem.
    debugfs -R "dump config/.keep $_dump/p2-config.keep" "$_p2" >/dev/null || emmc_fail "p2 config"
    debugfs -R "dump photos/.keep $_dump/p2-photos.keep" "$_p2" >/dev/null || emmc_fail "p2 photos"
    if debugfs -R "ls -p /" "$_p2" 2>/dev/null | grep -q 'wifi.conf'; then
        emmc_fail "p2 has wifi.conf"
    fi
    cmp "$T/p1/zImage" "$_dump/slot-a/zImage" || emmc_fail "slot-a zImage"
    cmp "$T/p1/zImage" "$_dump/slot-b/zImage" || emmc_fail "slot-b zImage"
    cmp "$T/p1/sun8i-a33-pf1007-emmc.dtb" "$_dump/slot-a/sun8i-a33-pf1007-emmc.dtb" || emmc_fail "slot-a dtb"
    cmp "$T/p1/sun8i-a33-pf1007-emmc.dtb" "$_dump/slot-b/sun8i-a33-pf1007-emmc.dtb" || emmc_fail "slot-b dtb"
    cmp "$T/p1/uInitrd" "$_dump/slot-a/uInitrd" || emmc_fail "slot-a uInitrd"
    cmp "$T/p1/uInitrd" "$_dump/slot-b/uInitrd" || emmc_fail "slot-b uInitrd"
    cmp "$T/p1/uInitrd" "$_dump/uInitrd.prev" || emmc_fail "uInitrd.prev"
    if grep -q 'mmc write' "$_dump/boot.scr"; then
        emmc_fail "eMMC boot.scr contains mmc write"
    fi
    if grep -q 'mmc dev' "$_dump/boot.scr"; then
        emmc_fail "eMMC boot.scr contains mmc dev"
    fi
    if cmp -s "$T/p1/boot.scr" "$_dump/boot.scr"; then
        emmc_fail "eMMC boot.scr is the SD script"
    fi
    grep -q 'boot_slot' "$_dump/boot.scr" || emmc_fail "eMMC boot.scr has no boot_slot"
    grep -q 'altbootcmd' "$_dump/boot.scr" || emmc_fail "eMMC boot.scr has no altbootcmd"
    grep -q '/slot-${boot_slot}/' "$_dump/boot.scr" || emmc_fail "eMMC boot.scr has no slot path"
    cmp "$T/p1/boot-emmc.scr" "$_dump/boot.scr" || emmc_fail "boot.scr is not boot-emmc.scr"
    cmp "$T/p1/VERSION" "$_dump/VERSION" || emmc_fail "VERSION"
    cmp "$T/p1/firmware/fw-a.bin" "$_dump/firmware/fw-a.bin" || emmc_fail "fw-a"
    cmp "$T/p1/firmware/fw-b.bin" "$_dump/firmware/fw-b.bin" || emmc_fail "fw-b"
    printf 'ok\n' | cmp - "$_dump/slot-a/COMPLETE" || emmc_fail "COMPLETE"
    _slot=$T/slot-check
    rm -rf "$_slot"
    mkdir -p "$_slot"
    cp "$_dump/slot-a/zImage" "$_dump/slot-a/sun8i-a33-pf1007-emmc.dtb" \
        "$_dump/slot-a/uInitrd" "$_dump/slot-a/COMPLETE" "$_slot/"
    (cd "$_slot" && sha256sum zImage sun8i-a33-pf1007-emmc.dtb uInitrd COMPLETE) \
        | cmp - "$_dump/slot-a/SHA256SUMS" || emmc_fail "slot-a SHA256SUMS"
    if [ "$_mode" = uboot ]; then
        python3 -c 'import sys
img=open(sys.argv[1],"rb").read()
b0=open(sys.argv[2],"rb").read()
if b0[:len(img)] != img or any(b0[len(img):]):
    sys.exit("boot0")
' "$T/p1/u-boot-emmc.bin" "$T/boot0.bin" || emmc_fail "boot0 image"
        [ -f "$T/boot0-sim.ran" ] || emmc_fail "boot0 sim did not run"
    else
        python3 -c 'import sys
b=open(sys.argv[1],"rb").read()
if any(x != 0xA5 for x in b):
    sys.exit("boot0 changed")
' "$T/boot0.bin" || emmc_fail "skip wrote boot0"
        [ ! -f "$T/boot0-sim.ran" ] || emmc_fail "skip called boot0 sim"
    fi
    python3 -c 'import sys
b=open(sys.argv[1],"rb").read()
if any(x != 0x5A for x in b):
    sys.exit("boot1")
' "$T/boot1.bin" || emmc_fail "boot1 changed"
    [ -f "$T/p1/firstboot/install.done" ] || emmc_fail "install.done missing"
    grep -q 'Remove the card to start from internal storage.' "$PF_SCREEN" "$PF_LOG" \
        || emmc_fail "remove-card screen"
    [ -f "$T/p1/install/head16m.img" ] || emmc_fail "staged head missing"
    [ -f "$T/p1/install/boot0.bin" ] || emmc_fail "staged boot0 missing"
    [ ! -e "$T/p1/install/pfboot.ext4.img" ] || emmc_fail "pfboot staged on p1"
    [ ! -e "$T/p1/install/pfdata.ext4.img" ] || emmc_fail "pfdata staged on p1"
    [ -f "$PF_WORK/pfboot.ext4.img" ] || emmc_fail "work pfboot missing"
    [ -f "$PF_WORK/pfdata.ext4.img" ] || emmc_fail "work pfdata missing"
    _big=$(find "$T/p1/install" -type f -size +17825792c | head -1 || true)
    [ -z "$_big" ] || emmc_fail "p1 install has $_big"
    [ -f "$T/p1/install/SHA256SUMS" ] || emmc_fail "staged sums missing"
    cmp "$T/p1/u-boot-emmc.bin" "$T/p1/install/boot0.bin" || emmc_fail "staged boot0 bytes"
    [ -f "$T/p1/install/boot0.sha256" ] || emmc_fail "staged boot0.sha256 missing"
    python3 -c 'import hashlib, sys
digest = hashlib.sha256(open(sys.argv[1], "rb").read()).digest()
got = open(sys.argv[2], "rb").read()
if got != digest or len(got) != 32:
    sys.exit("boot0.sha256")
' "$T/p1/install/boot0.bin" "$T/p1/install/boot0.sha256" || emmc_fail "staged boot0.sha256"
    cmp "$T/p1/boot0.sha256" "$T/p1/install/boot0.sha256" || emmc_fail "staged boot0 pin"
    dd if="$T/emmc.img" of="$T/head-read.img" bs=1M count=16 status=none
    cmp "$T/p1/install/head16m.img" "$T/head-read.img" || emmc_fail "head readback"
    [ -f "$T/p1/install/work-images.sha256" ] || emmc_fail "work image sums missing"
    _wb=$(sha256sum "$PF_WORK/pfboot.ext4.img" | awk '{ print $1 }')
    _wd=$(sha256sum "$PF_WORK/pfdata.ext4.img" | awk '{ print $1 }')
    _rb=$(awk '$2=="pfboot.ext4.img" { print $1; exit }' "$T/p1/install/work-images.sha256")
    _rd=$(awk '$2=="pfdata.ext4.img" { print $1; exit }' "$T/p1/install/work-images.sha256")
    if [ "$_wb" != "$_rb" ] || [ "$_wd" != "$_rd" ]; then
        emmc_fail "work image sums"
    fi
    _id=$T/p1/firstboot/install.identity
    if [ ! -f "$_id" ] || [ -L "$_id" ]; then
        emmc_fail "identity marker missing"
    fi
    _want=$(sha256sum "$T/p3/ext_csd.bin" | awk '{ print $1 }')
    _got=$(awk -F= '$1=="ext_csd_sha256" { print $2; exit }' "$_id")
    if [ "$_got" != "$_want" ]; then
        emmc_fail "identity marker hash"
    fi
    _cid=$(tr -d '\n\r' < "$T/sys/block/mmcblk2/device/cid")
    _ser=$(tr -d '\n\r' < "$T/sys/block/mmcblk2/device/serial" | tr 'ABCDEFX' 'abcdefx')
    _mc=$(awk -F= '$1=="cid" { print $2; exit }' "$_id")
    _ms=$(awk -F= '$1=="serial" { print $2; exit }' "$_id" | tr 'ABCDEFX' 'abcdefx')
    if [ "$_mc" != "$_cid" ] || [ "$_ms" != "$_ser" ]; then
        emmc_fail "identity marker device"
    fi
}

# Refuse rm -rf of anything that is not a child of the temp root.
_pf_boot_proof_root_ok() {
    _bp_root=$1
    [ -n "$_bp_root" ] || return 1
    case $_bp_root in
        *..*|*/|*//*|/) return 1 ;;
    esac
    case $_bp_root in
        /tmp/*|"${TMPDIR:-/tmp}"/*) return 0 ;;
    esac
    return 1
}

# Runtime SD-boot proof fixtures. Strings only. Does not open /dev.
# PF_P1 must already be the mountpoint the mounts file should name.
# Args: root [bootdev] [script] [type] [host] [mounted|other|absent]
pf_boot_proof_plant() {
    _bp_root=$1
    _bp_bootdev=${2:-0}
    _bp_script=${3:-mmc:0}
    _bp_type=${4:-SD}
    _bp_host=${5:-1c0f000.mmc}
    _bp_how=${6:-mounted}
    if [ -z "${PF_P1:-}" ]; then
        printf '%s\n' "pf_boot_proof_plant: PF_P1 is unset" >&2
        return 1
    fi
    if ! _pf_boot_proof_root_ok "$_bp_root"; then
        printf '%s\n' "pf_boot_proof_plant: refuse root" >&2
        return 1
    fi
    rm -rf "$_bp_root"
    _bp_sys=$_bp_root/sys
    _bp_proc=$_bp_root/proc
    _bp_card=$_bp_sys/devices/platform/soc/$_bp_host/mmc_host/mmc0/mmc0:aaaa
    mkdir -p "$_bp_card" "$_bp_sys/block/mmcblk0" "$_bp_proc"
    ln -sfn ../../devices/platform/soc/"$_bp_host"/mmc_host/mmc0/mmc0:aaaa \
        "$_bp_sys/block/mmcblk0/device"
    printf '%s\n' "$_bp_type" > "$_bp_card/type"
    printf '%s\n' "loglevel=4 pf_uboot_bootdev=${_bp_bootdev} pf_uboot_script=${_bp_script}" \
        > "$_bp_proc/cmdline"
    PF_SD_NAME=mmcblk0
    PF_SD_DEV=/dev/$PF_SD_NAME
    PF_EMMC_NAME=mmcblk2
    export PF_SD_NAME PF_SD_DEV PF_EMMC_NAME
    export PF_PROC=$_bp_proc PF_SYSFS=$_bp_sys
    case $_bp_how in
        mounted)
            printf '%s %s ext4 rw 0 0\n' "${PF_SD_DEV}p1" "$PF_P1" \
                > "$_bp_proc/mounts"
            ;;
        other)
            printf '%s %s ext4 rw 0 0\n' "/dev/mmcblk9p1" "$PF_P1" \
                > "$_bp_proc/mounts"
            ;;
        absent)
            printf '%s\n' "proc /proc proc rw 0 0" > "$_bp_proc/mounts"
            ;;
        *)
            printf '%s\n' "pf_boot_proof_plant: bad mount mode" >&2
            return 1
            ;;
    esac
    return 0
}

# Cmdline, sysfs, and mounts that do not satisfy the runtime proof.
pf_boot_proof_none() {
    _bp_root=$1
    if ! _pf_boot_proof_root_ok "$_bp_root"; then
        printf '%s\n' "pf_boot_proof_none: refuse root" >&2
        return 1
    fi
    rm -rf "$_bp_root"
    mkdir -p "$_bp_root/proc" "$_bp_root/sys/block"
    printf '%s\n' "loglevel=4" > "$_bp_root/proc/cmdline"
    printf '%s\n' "proc /proc proc rw 0 0" > "$_bp_root/proc/mounts"
    PF_SD_NAME=mmcblk0
    PF_SD_DEV=/dev/$PF_SD_NAME
    PF_EMMC_NAME=mmcblk2
    export PF_SD_NAME PF_SD_DEV PF_EMMC_NAME
    export PF_PROC=$_bp_root/proc PF_SYSFS=$_bp_root/sys
}
