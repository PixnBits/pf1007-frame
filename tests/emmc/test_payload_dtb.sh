#!/bin/sh
# The eMMC payload DTB name is sun8i-a33-pf1007-emmc.dtb. The build must
# compile, stage, and pack that exact file. emmcE may still be built.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"

DTB=sun8i-a33-pf1007-emmc.dtb
DTBE=sun8i-a33-pf1007-emmcE.dtb

fail() {
    printf '%s\n' "test_payload_dtb: $*" >&2
    exit 1
}

gaps=0
note() {
    printf '%s\n' "test_payload_dtb: $*" >&2
    gaps=1
}

# A. Static contract
grep -F -q "$DTB" "$ROOT/image/kernel/patches/dts-makefile.patch" || \
    fail "dts-makefile.patch does not list $DTB"
if grep -F -q "$DTBE" "$ROOT/image/kernel/patches/dts-makefile.patch"; then
    :
fi

if ! grep -F "$DTB" "$ROOT/image/kbuild-inner.sh" | grep -q '/src/out/image/'; then
    fail "kbuild-inner.sh does not copy $DTB to /src/out/image/"
fi

grep -F -q "out/image/$DTB" "$ROOT/image/kbuild.sh" || \
    fail "kbuild.sh does not require out/image/$DTB"

if ! awk '
    /for f in zImage/ { grab = 1 }
    grab { print }
    grab && /; do/ { grab = 0 }
' "$ROOT/image/pack-boot.sh" | grep -F -q "$DTB"
then
    fail "pack-boot.sh BIN inputs do not require $DTB"
fi
grep -F -q "\$OUT/p1/$DTB" "$ROOT/image/pack-boot.sh" || \
    fail "pack-boot.sh does not copy $DTB to p1"
grep -F -q "pf_populate_chmod 0644 \"\$OUT/p1/$DTB\"" "$ROOT/image/pack-boot.sh" || \
    fail "pack-boot.sh does not chmod 0644 p1/$DTB"

grep -F -q "$DTB" "$ROOT/image/emmc-payload.sh" || \
    fail "emmc-payload.sh does not require $DTB"
if grep -F -q "$DTBE" "$ROOT/image/emmc-payload.sh"; then
    fail "emmc-payload.sh requires $DTBE"
fi

# B. pack-boot output
work=$(mktemp -d "${TMPDIR:-/tmp}/payload-dtb.XXXXXX")
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
pipe=$work/root
make_script_root "$pipe"
write_fake_docker "$work/bin" "$work/docker.log" "$pipe"
PATH="$work/bin:$PATH"
export PATH

write_list() {
    mkdir -p "$pipe/out/image/initramfs"
    printf '%s\n' \
        'file /lib/firmware/regulatory.db out/image/regulatory.db 644 0 0' \
        'file /lib/firmware/regulatory.db.p7s out/image/regulatory.db.p7s 644 0 0' \
        > "$pipe/out/image/initramfs/list.txt"
    printf 'db\n' > "$pipe/out/image/regulatory.db"
    printf 'p7s\n' > "$pipe/out/image/regulatory.db.p7s"
    printf 'PF_NO_FIRMWARE=1\nPF_DEV_CONSOLE=0\nPF_BUILD_SHA=x\nSOURCE_DATE_EPOCH=0\n' \
        > "$pipe/out/image/initramfs/pf1007-build"
}

write_bins() {
    mkdir -p "$pipe/out/image"
    for _f in zImage sun8i-a33-pf1007-blindAM.dtb \
        sun8i-a33-pf1007-installer-ro.dtb \
        u-boot-sunxi-with-spl.bin fel-sdboot.sunxi; do
        printf 'bin-%s\n' "$_f" > "$pipe/out/image/$_f"
    done
}

mkdir -p "$work/ui-src"
printf 'ok\n' > "$work/ui-src/hello.txt"
make_uinitrd "$work/ui-src" "$work/uinitrd.master"

run_pack() {
    env -u PF_FIRMWARE_DIR -u PF_DEV_CONSOLE -u PF_DEV_CONSOLE_CONFIRM \
        -u PF_FIRMWARE_CONFIRM -u PF_RESOLVE_CHECK_ONLY -u PF_PACK_CHECK_ONLY \
        -u PF_GEN_REL \
        PF_NO_FIRMWARE=1 PF_GEN_OUT="$pipe/out/image" \
        "$pipe/image/pack-boot.sh"
}

write_list
write_bins
cp "$work/uinitrd.master" "$pipe/out/image/uInitrd"
printf 'dtb-emmc\n' > "$pipe/out/image/$DTB"
rm -rf "$pipe/out/image/p1"
set +e
run_pack >"$work/pack-ok.out" 2>"$work/pack-ok.err"
pack_ok_rc=$?
set -e
if [ "$pack_ok_rc" -ne 0 ]; then
    cat "$work/pack-ok.err" >&2
    fail "pack-boot failed with $DTB in BIN"
fi
if [ ! -f "$pipe/out/image/p1/$DTB" ]; then
    fail "pack-boot did not write p1/$DTB"
fi
if [ ! -f "$pipe/out/image/p1/boot-emmc.scr" ]; then
    note "pack-boot did not stage p1/boot-emmc.scr"
elif [ "$(stat -c '%a' "$pipe/out/image/p1/boot-emmc.scr")" != 644 ]; then
    note "p1/boot-emmc.scr mode $(stat -c '%a' "$pipe/out/image/p1/boot-emmc.scr") want 644"
fi
if [ ! -f "$pipe/out/image/boot-emmc.scr" ]; then
    note "pack-boot did not write OUT/boot-emmc.scr"
fi
cmp -s "$pipe/out/image/$DTB" "$pipe/out/image/p1/$DTB" || \
    fail "p1/$DTB content does not match BIN"
_mode=$(stat -c '%a' "$pipe/out/image/p1/$DTB")
if [ "$_mode" != 644 ]; then
    fail "p1/$DTB mode $_mode want 644"
fi

rm -rf "$pipe/out/image/p1"
rm -f "$pipe/out/image/$DTB"
write_list
write_bins
cp "$work/uinitrd.master" "$pipe/out/image/uInitrd"
set +e
run_pack >"$work/pack-miss.out" 2>"$work/pack-miss.err"
pack_miss_rc=$?
set -e
if [ "$pack_miss_rc" -eq 0 ]; then
    fail "pack-boot succeeded without BIN $DTB"
fi
if [ -f "$pipe/out/image/p1/SHA256SUMS" ] && [ ! -f "$pipe/out/image/p1/$DTB" ]; then
    fail "pack-boot left a successful p1 payload missing $DTB"
fi

# C. emmc-payload.sh
src=$work/payload-src
dest=$work/payload-dest
mkdir -p "$src/firmware"
for _f in zImage uInitrd VERSION u-boot-emmc.bin; do
    printf 'p-%s\n' "$_f" > "$src/$_f"
done
# SD boot.scr is the one-shot. The eMMC script is boot-emmc.scr.
printf 'mmc write\n' > "$src/boot.scr"
printf 'boot_slot\naltbootcmd\n/slot-${boot_slot}/\n' > "$src/boot-emmc.scr"
printf 'fw\n' > "$src/firmware/a.bin"
rm -rf "$dest"
set +e
PF_EMMC_PAYLOAD_DIR=$src PF_EMMC_PAYLOAD_OUT=$dest \
    "$ROOT/image/emmc-payload.sh" >"$work/pay-miss.out" 2>"$work/pay-miss.err"
pay_miss_rc=$?
set -e
if [ "$pay_miss_rc" -eq 0 ]; then
    fail "emmc-payload.sh staged without $DTB"
fi
if grep -q 'emmc-payload: staged' "$work/pay-miss.out" "$work/pay-miss.err"; then
    fail "emmc-payload.sh pretended to stage without $DTB"
fi
if [ -f "$dest/$DTB" ]; then
    fail "emmc-payload.sh wrote $DTB without a source"
fi

printf 'dtb-emmc\n' > "$src/$DTB"
"$ROOT/image/pin-boot0.sh" "$src/u-boot-emmc.bin" "$work/ext.pin"
rm -rf "$dest"
PF_BOOT0_PIN=$work/ext.pin PF_EMMC_PAYLOAD_DIR=$src PF_EMMC_PAYLOAD_OUT=$dest \
    "$ROOT/image/emmc-payload.sh" >"$work/pay-ok.out" 2>"$work/pay-ok.err" || \
    fail "emmc-payload.sh failed with $DTB present"
grep -q 'emmc-payload: staged' "$work/pay-ok.out" || \
    fail "emmc-payload.sh did not report staged"
cmp -s "$src/$DTB" "$dest/$DTB" || fail "payload dest $DTB mismatch"
cmp -s "$src/boot-emmc.scr" "$dest/boot.scr" || \
    note "payload dest/boot.scr is not boot-emmc.scr"
if cmp -s "$src/boot.scr" "$dest/boot.scr"; then
    note "payload copied the SD boot.scr"
fi
if grep -q 'mmc write' "$dest/boot.scr"; then
    note "payload boot.scr contains mmc write"
fi
if [ "$(stat -c '%s' "$dest/boot0.sha256" 2>/dev/null || echo 0)" != 32 ]; then
    fail "good payload boot0.sha256 is not 32 bytes"
fi
python3 - "$src/u-boot-emmc.bin" "$dest/u-boot-emmc.bin" "$dest/boot0.sha256" << 'PY' || \
    fail "good payload boot0 pin is not sha256 of SRC and DEST"
import hashlib, sys
src, dest, pin_path = sys.argv[1:]
pin = open(pin_path, "rb").read()

def digest(path):
    return hashlib.sha256(open(path, "rb").read()).digest()

if len(pin) != 32 or pin != digest(src) or pin != digest(dest):
    sys.exit(1)
PY
cmp -s "$src/u-boot-emmc.bin" "$dest/u-boot-emmc.bin" || \
    fail "good payload DEST u-boot-emmc.bin differs from SRC"

# boot.scr alone is not a substitute for boot-emmc.scr.
rm -f "$src/boot-emmc.scr"
rm -rf "$dest"
set +e
PF_EMMC_PAYLOAD_DIR=$src PF_EMMC_PAYLOAD_OUT=$dest \
    "$ROOT/image/emmc-payload.sh" >"$work/pay-noscr.out" 2>"$work/pay-noscr.err"
pay_noscr_rc=$?
set -e
if [ "$pay_noscr_rc" -eq 0 ]; then
    note "emmc-payload.sh staged without boot-emmc.scr"
fi
if [ -f "$dest/boot.scr" ] && cmp -s "$src/boot.scr" "$dest/boot.scr"; then
    note "emmc-payload.sh copied SD boot.scr when boot-emmc.scr was missing"
fi

# A cp that corrupts only DEST/u-boot-emmc.bin must not mint a self-pin.
badcp=$work/badcp
baddest=$work/payload-dest-bad
mkdir -p "$badcp"
cat > "$badcp/cp" << 'EOF'
#!/bin/sh
set -eu
/bin/cp "$@"
last=
for a in "$@"; do
    last=$a
done
case ${last##*/} in
    u-boot-emmc.bin)
        printf 'X' >> "$last"
        ;;
esac
EOF
chmod 755 "$badcp/cp"
printf 'boot_slot\naltbootcmd\n/slot-${boot_slot}/\n' > "$src/boot-emmc.scr"
rm -rf "$baddest"
set +e
PATH="$badcp:$PATH" PF_BOOT0_PIN=$work/ext.pin \
    PF_EMMC_PAYLOAD_DIR=$src PF_EMMC_PAYLOAD_OUT=$baddest \
    "$ROOT/image/emmc-payload.sh" >"$work/pay-bad.out" 2>"$work/pay-bad.err"
pay_bad_rc=$?
set -e
bad_pin=0
if [ -f "$baddest/boot0.sha256" ] && [ -f "$baddest/u-boot-emmc.bin" ]; then
    if python3 - "$src/u-boot-emmc.bin" "$baddest/u-boot-emmc.bin" "$baddest/boot0.sha256" << 'PY'
import hashlib, sys
src, dest, pin_path = sys.argv[1:]
pin = open(pin_path, "rb").read()
d_src = hashlib.sha256(open(src, "rb").read()).digest()
d_dest = hashlib.sha256(open(dest, "rb").read()).digest()
sys.exit(0 if pin == d_dest and pin != d_src else 1)
PY
    then
        bad_pin=1
    fi
fi
if [ "$pay_bad_rc" -eq 0 ] || [ "$bad_pin" -eq 1 ] || \
    grep -q 'emmc-payload: staged' "$work/pay-bad.out" "$work/pay-bad.err"
then
    printf '%s\n' "---- pay-bad stdout ----" >&2
    cat "$work/pay-bad.out" >&2
    printf '%s\n' "---- pay-bad stderr ----" >&2
    cat "$work/pay-bad.err" >&2
    fail "corrupted DEST u-boot-emmc.bin was pinned as staged (rc=$pay_bad_rc bad_pin=$bad_pin)"
fi
rm -rf "$dest"
set +e
env -u PF_BOOT0_PIN PF_EMMC_PAYLOAD_DIR=$src PF_EMMC_PAYLOAD_OUT=$dest \
    "$ROOT/image/emmc-payload.sh" >"$work/pay-nopin.out" 2>"$work/pay-nopin.err"
pay_nopin_rc=$?
set -e
if [ "$pay_nopin_rc" -eq 0 ] || \
    grep -q 'emmc-payload: staged' "$work/pay-nopin.out" "$work/pay-nopin.err"
then
    fail "emmc-payload.sh staged with no external pin"
fi
if grep -F 'pin-boot0.sh' "$ROOT/image/emmc-payload.sh"; then
    fail "emmc-payload.sh mints a pin with pin-boot0.sh"
fi

if [ "$gaps" -ne 0 ]; then
    fail "boot-emmc.scr was not staged onto the eMMC boot script"
fi
echo "test_payload_dtb ok"
