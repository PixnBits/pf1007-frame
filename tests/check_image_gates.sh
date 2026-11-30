#!/bin/sh
# Docker-free checks for fetch, extract, and the firmware gate.
# Sources image/common.sh the same way the image scripts do. No network.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
PF_DEV_CONSOLE=0
PF_NO_FIRMWARE=1
export PF_DEV_CONSOLE PF_NO_FIRMWARE
unset PF_DEV_CONSOLE_CONFIRM
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"

failed=0

run_case() {
    name=$1
    shift
    if "$@"; then
        echo "PASS $name"
    else
        echo "FAIL $name"
        failed=1
    fi
}

write_curl() {
    bindir=$1
    log=$2
    body=$3
    mkdir -p "$bindir"
    cat > "$bindir/curl" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> '$log'
out=
while [ \$# -gt 0 ]; do
    case "\$1" in
        -o)
            out=\$2
            shift 2
            ;;
        *)
            shift
            ;;
    esac
done
if [ -n '$body' ] && [ -f '$body' ]; then
    cp '$body' "\$out"
    exit 0
fi
exit 1
EOF
    chmod +x "$bindir/curl"
}

write_git() {
    bindir=$1
    pin=$2
    body=$3
    mkdir -p "$bindir"
    cat > "$bindir/git" << EOF
#!/bin/sh
set -eu
pin='$pin'
body='$body'
cmd=
while [ \$# -gt 0 ]; do
    case "\$1" in
        -C)
            shift
            if [ \$# -eq 0 ]; then
                exit 1
            fi
            shift
            ;;
        -*)
            shift
            ;;
        *)
            cmd=\$1
            break
            ;;
    esac
done
case "\$cmd" in
    rev-parse)
        printf '%s\n' "\$pin"
        exit 0
        ;;
    archive)
        cat "\$body"
        exit 0
        ;;
esac
exit 1
EOF
    chmod +x "$bindir/git"
}

run_fetch() {
    d=$1
    PATH="$d/bin:$PATH" PF_SRC_CACHE="$d/cache" PF_SOURCES_LOCK="$d/lock" \
        PF_DEV_CONSOLE=0 PF_NO_FIRMWARE=1 \
        "$ROOT/image/fetch.sh" >"$d/out" 2>"$d/err"
}

run_fetch_aic() {
    d=$1
    dir=$2
    env -u PF_AIC8800_TARBALL \
        PATH="$d/bin:$PATH" \
        PF_SRC_CACHE="$d/cache" \
        PF_SOURCES_LOCK="$d/lock" \
        PF_AIC8800_DIR="$dir" \
        PF_DEV_CONSOLE=0 \
        PF_NO_FIRMWARE=1 \
        "$ROOT/image/fetch.sh" >"$d/out" 2>"$d/err"
}

aic_pin=0123456789abcdef0123456789abcdef01234567

write_aic_lock() {
    d=$1
    sum=$2
    printf '%s\n' \
        "aic8800-git https://example.invalid/aic8800.git $aic_pin" \
        "aic8800-tar https://example.invalid/aic8800.tar $sum" \
        > "$d/lock"
}

fetch_rejects_tampered_cache() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/cache"
    printf 'tampered' > "$d/cache/demo"
    printf 'expected' > "$d/body"
    sum=$(sha256sum "$d/body" | awk '{print $1}')
    printf '%s\n' "demo https://example.invalid/demo $sum" > "$d/lock"
    : > "$d/curl.log"
    write_curl "$d/bin" "$d/curl.log" ""
    rc=0
    run_fetch "$d" || rc=$?
    if [ "$rc" -eq 0 ] || [ -e "$d/cache/demo" ] || [ -s "$d/curl.log" ]; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

fetch_rejects_tampered_download() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/cache"
    printf 'expected' > "$d/good"
    printf 'wrong' > "$d/body"
    sum=$(sha256sum "$d/good" | awk '{print $1}')
    printf '%s\n' "demo https://example.invalid/demo $sum" > "$d/lock"
    : > "$d/curl.log"
    write_curl "$d/bin" "$d/curl.log" "$d/body"
    rc=0
    run_fetch "$d" || rc=$?
    if [ "$rc" -eq 0 ] || [ -e "$d/cache/demo" ] || [ -e "$d/cache/demo.partial" ]; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

fetch_accepts_good() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/cache"
    printf 'expected' > "$d/body"
    sum=$(sha256sum "$d/body" | awk '{print $1}')
    printf 'archive\n' > "$d/cache/aic8800.tar"
    asum=$(sha256sum "$d/cache/aic8800.tar" | awk '{print $1}')
    pin=0123456789abcdef0123456789abcdef01234567
    printf '%s\n' \
        "demo https://example.invalid/demo $sum" \
        "aic8800-git https://example.invalid/aic8800.git $pin" \
        "aic8800-tar https://example.invalid/aic8800.tar $asum" \
        > "$d/lock"
    : > "$d/curl.log"
    write_curl "$d/bin" "$d/curl.log" "$d/body"
    rc=0
    run_fetch "$d" || rc=$?
    if [ "$rc" -ne 0 ] || [ ! -f "$d/cache/demo" ] || ! cmp -s "$d/cache/demo" "$d/body"; then
        rm -rf "$d"
        return 1
    fi
    if [ ! -s "$d/curl.log" ]; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

fetch_rejects_bad_lock_line() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/cache"
    : > "$d/curl.log"
    write_curl "$d/bin" "$d/curl.log" ""
    sum=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
    printf '%s\n' "demo https://example.invalid/demo $sum extra" > "$d/lock"
    rc=0
    run_fetch "$d" || rc=$?
    if [ "$rc" -eq 0 ] || [ -s "$d/curl.log" ]; then
        rm -rf "$d"
        return 1
    fi
    printf '%s\n' "demo https://example.invalid/demo" > "$d/lock"
    rc=0
    run_fetch "$d" || rc=$?
    if [ "$rc" -eq 0 ] || [ -s "$d/curl.log" ]; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

fetch_rejects_non_https() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/cache"
    printf 'expected' > "$d/body"
    sum=$(sha256sum "$d/body" | awk '{print $1}')
    printf '%s\n' "demo http://example.invalid/demo $sum" > "$d/lock"
    : > "$d/curl.log"
    write_curl "$d/bin" "$d/curl.log" "$d/body"
    rc=0
    run_fetch "$d" || rc=$?
    if [ "$rc" -eq 0 ] || [ -s "$d/curl.log" ] || [ -e "$d/cache/demo" ]; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

fetch_rejects_tampered_aic8800_cache() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/cache"
    printf 'tampered-aic\n' > "$d/cache/aic8800.tar"
    printf 'expected-aic\n' > "$d/good"
    sum=$(sha256sum "$d/good" | awk '{print $1}')
    write_aic_lock "$d" "$sum"
    rc=0
    run_fetch "$d" || rc=$?
    if [ "$rc" -eq 0 ] || ! grep -q 'sha256 mismatch for aic8800.tar' "$d/err"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

fetch_rejects_tampered_aic8800_archive() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/cache" "$d/third_party/aic8800/.git"
    printf 'right-archive\n' > "$d/good"
    printf 'wrong-archive\n' > "$d/body"
    sum=$(sha256sum "$d/good" | awk '{print $1}')
    write_aic_lock "$d" "$sum"
    write_git "$d/bin" "$aic_pin" "$d/body"
    rc=0
    run_fetch_aic "$d" "$d/third_party/aic8800" || rc=$?
    if [ "$rc" -eq 0 ] || ! grep -q 'sha256 mismatch for aic8800.tar' "$d/err"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

fetch_accepts_good_aic8800_archive() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/cache" "$d/third_party/aic8800/.git"
    printf 'right-archive\n' > "$d/body"
    sum=$(sha256sum "$d/body" | awk '{print $1}')
    write_aic_lock "$d" "$sum"
    write_git "$d/bin" "$aic_pin" "$d/body"
    rc=0
    run_fetch_aic "$d" "$d/third_party/aic8800" || rc=$?
    if [ "$rc" -ne 0 ] || [ ! -f "$d/cache/aic8800.tar" ] \
        || ! cmp -s "$d/cache/aic8800.tar" "$d/body"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

make_tar() {
    out=$1
    top=$(mktemp -d)
    pf_tmp_register "$top"
    mkdir -p "$top/payload"
    printf 'hello\n' > "$top/payload/hello.txt"
    tar -C "$top" -czf "$out" payload
    rm -rf "$top"
}

extract_rejects_tampered() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/cache"
    make_tar "$d/cache/sample"
    sum=0000000000000000000000000000000000000000000000000000000000000000
    printf '%s\n' "sample https://example.invalid/sample.tar.gz $sum" > "$d/lock"
    rc=0
    (
        PF_SRC_CACHE=$d/cache
        PF_SOURCES_LOCK=$d/lock
        extract_src sample "$d/extracted"
    ) || rc=$?
    if [ "$rc" -eq 0 ] || [ -e "$d/extracted" ]; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

extract_accepts_good() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/cache"
    make_tar "$d/cache/sample"
    sum=$(sha256sum "$d/cache/sample" | awk '{print $1}')
    printf '%s\n' "sample https://example.invalid/sample.tar.gz $sum" > "$d/lock"
    rc=0
    (
        PF_SRC_CACHE=$d/cache
        PF_SOURCES_LOCK=$d/lock
        extract_src sample "$d/extracted"
    ) || rc=$?
    if [ "$rc" -ne 0 ] || [ ! -f "$d/extracted/hello.txt" ]; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

plant_regdb() {
    root=$1
    mkdir -p "$root/lib/firmware"
    printf 'db\n' > "$root/lib/firmware/regulatory.db"
    printf 'p7s\n' > "$root/lib/firmware/regulatory.db.p7s"
}

must_reject_tree() {
    root=$1
    expect=$2
    if image_assert_no_firmware "$root" "$expect" >/dev/null 2>&1; then
        return 1
    fi
    return 0
}

must_reject_list() {
    list=$1
    if image_assert_no_firmware_list "$list" >/dev/null 2>&1; then
        return 1
    fi
    return 0
}

regdb_list() {
    printf '%s\n' \
        'file /lib/firmware/regulatory.db out/image/regulatory.db 644 0 0' \
        'file /lib/firmware/regulatory.db.p7s out/image/regulatory.db.p7s 644 0 0'
}

firmware_rejects_fw() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/root/boot"
    plant_regdb "$d/root"
    printf 'fw\n' > "$d/root/boot/chip.fw"
    if ! must_reject_tree "$d/root" 1; then
        rm -rf "$d"
        return 1
    fi
    {
        regdb_list
        printf '%s\n' 'file /boot/chip.fw boot/chip.fw 644 0 0'
    } > "$d/list"
    if ! must_reject_list "$d/list"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

firmware_rejects_aic8800() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/root/opt"
    plant_regdb "$d/root"
    printf 'blob\n' > "$d/root/opt/aic8800fw.bin"
    if ! must_reject_tree "$d/root" 1; then
        rm -rf "$d"
        return 1
    fi
    {
        regdb_list
        printf '%s\n' 'file /opt/aic8800fw.bin opt/aic8800fw.bin 644 0 0'
    } > "$d/list"
    if ! must_reject_list "$d/list"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

firmware_rejects_renamed_blob() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    plant_regdb "$d/root"
    printf 'blob\n' > "$d/root/lib/firmware/foo.bin"
    if ! must_reject_tree "$d/root" 1; then
        rm -rf "$d"
        return 1
    fi
    {
        regdb_list
        printf '%s\n' 'file /lib/firmware/foo.bin lib/firmware/foo.bin 644 0 0'
    } > "$d/list"
    if ! must_reject_list "$d/list"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

firmware_rejects_brcm() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    plant_regdb "$d/root"
    mkdir -p "$d/root/lib/firmware/brcm"
    printf 'x\n' > "$d/root/lib/firmware/brcm/x.txt"
    if ! must_reject_tree "$d/root" 1; then
        rm -rf "$d"
        return 1
    fi
    {
        regdb_list
        printf '%s\n' 'file /lib/firmware/brcm/x.txt lib/firmware/brcm/x.txt 644 0 0'
    } > "$d/list"
    if ! must_reject_list "$d/list"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

firmware_rejects_silead() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    plant_regdb "$d/root"
    mkdir -p "$d/root/lib/firmware/silead"
    printf 'blob\n' > "$d/root/lib/firmware/silead/gsl1680.bin"
    if ! must_reject_tree "$d/root" 1; then
        rm -rf "$d"
        return 1
    fi
    {
        regdb_list
        printf '%s\n' 'file /lib/firmware/silead/gsl1680.bin lib/firmware/silead/gsl1680.bin 644 0 0'
    } > "$d/list"
    if ! must_reject_list "$d/list"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

firmware_rejects_missing_dir() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    mkdir -p "$d/root/bin"
    printf 'sh\n' > "$d/root/bin/sh"
    if ! must_reject_tree "$d/root" 1; then
        rm -rf "$d"
        return 1
    fi
    printf '%s\n' 'file /bin/sh bin/sh 755 0 0' > "$d/list"
    if ! must_reject_list "$d/list"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

firmware_accepts_regdb() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    plant_regdb "$d/root"
    if ! image_assert_no_firmware "$d/root" 1; then
        rm -rf "$d"
        return 1
    fi
    regdb_list > "$d/list"
    if ! image_assert_no_firmware_list "$d/list"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

firmware_allows_module() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    plant_regdb "$d/root"
    mkdir -p "$d/root/lib/modules"
    printf 'ko\n' > "$d/root/lib/modules/aic8800_fdrv.ko"
    if ! image_assert_no_firmware "$d/root" 1; then
        rm -rf "$d"
        return 1
    fi
    {
        regdb_list
        printf '%s\n' 'file /lib/modules/aic8800_fdrv.ko lib/modules/aic8800_fdrv.ko 644 0 0'
    } > "$d/list"
    if ! image_assert_no_firmware_list "$d/list"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

cpio_rejects_stray_ko() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    printf '%s\n' 'file /lib/modules/stray.ko out/image/modules/stray.ko 644 0 0' > "$d/list"
    if image_cpio_forbidden_lines "$d/list" >/dev/null 2>&1; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

# SD v2 boot.cmd: load /uInitrd, and /uInitrd.prev only when that load fails.
bootcmd_uinitrd_fallback='if load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd; then echo uInitrd; else load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd.prev; fi'
bootcmd_uinitrd_plain='load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd'

bootcmd_keeps_uinitrd_prev() {
    cmd=${PF_BOOTCMD:-$ROOT/image/boot/boot.cmd}
    # mutation-anchor: uinitrd-prev
    if [ ! -f "$cmd" ]; then
        return 1
    fi
    if ! grep -Fxq "$bootcmd_uinitrd_fallback" "$cmd"; then
        return 1
    fi
    if grep -q '^load .* /uInitrd$' "$cmd"; then
        return 1
    fi
    fb=$(awk -v line="$bootcmd_uinitrd_fallback" '$0 == line { print NR; exit }' "$cmd") || fb=
    bz=$(awk '$1 == "bootz" { print NR; exit }' "$cmd") || bz=
    if [ -z "$fb" ] || [ -z "$bz" ] || [ "$fb" -ge "$bz" ]; then
        return 1
    fi
    # mutation-anchor: uinitrd-prev-end
    return 0
}

bootcmd_rejects_missing_prev() {
    tmp=$(mktemp)
    pf_tmp_register "$tmp"
    if ! awk -v from="$bootcmd_uinitrd_fallback" -v to="$bootcmd_uinitrd_plain" '
        $0 == from { print to; next }
        { print }
    ' "$ROOT/image/boot/boot.cmd" > "$tmp"; then
        rm -f "$tmp"
        return 1
    fi
    if PF_BOOTCMD="$tmp" bootcmd_keeps_uinitrd_prev; then
        rm -f "$tmp"
        return 1
    fi
    rm -f "$tmp"
    return 0
}

console_rejects_2() {
    if PF_DEV_CONSOLE=2 PF_NO_FIRMWARE=1 ROOT="$ROOT" \
        sh -c '. "$ROOT/image/common.sh"' >/dev/null 2>&1; then
        return 1
    fi
    return 0
}

applets_rejects_telnetd() {
    tmp=$(mktemp)
    pf_tmp_register "$tmp"
    sed 's/^# CONFIG_TELNETD is not set$/CONFIG_TELNETD=y/' \
        "$ROOT/image/initramfs/busybox.config" > "$tmp"
    if "$ROOT/tests/check_image_applets.sh" "$tmp" >/dev/null 2>&1; then
        rm -f "$tmp"
        return 1
    fi
    rm -f "$tmp"
    return 0
}

plant_p1() {
    tree=$1
    mkdir -p "$tree/pfboot"
    printf 'z\n' > "$tree/zImage"
    printf 'scr\n' > "$tree/boot.scr"
}

p1_rejects_8800_fw_patch_table() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    plant_p1 "$d"
    printf 'x\n' > "$d/pfboot/fw_patch_table_8800d80_u02.bin"
    if ! must_reject_tree "$d" 0; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

p1_rejects_lmacfw_8800() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    plant_p1 "$d"
    printf 'x\n' > "$d/lmacfw_rf_8800d80_u02.bin"
    if ! must_reject_tree "$d" 0; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

p1_rejects_firmware_bin() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    plant_p1 "$d"
    mkdir -p "$d/firmware"
    printf 'x\n' > "$d/firmware/foo.bin"
    if ! must_reject_tree "$d" 0; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

cpio_rejects_8800_fw_name() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    {
        regdb_list
        printf '%s\n' 'file /usr/share/fw_patch_table_8800d80_u02.bin x 644 0 0'
    } > "$d/list"
    if ! must_reject_list "$d/list"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

cpio_rejects_firmware_bin() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    {
        regdb_list
        printf '%s\n' 'file /opt/vendor/firmware/foo.bin x 644 0 0'
    } > "$d/list"
    if ! must_reject_list "$d/list"; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

p1_allows_modules_and_boot() {
    d=$(mktemp -d "${TMPDIR:-/tmp}/aic8800-root.XXXXXX")
    pf_tmp_register "$d"
    plant_p1 "$d"
    mkdir -p "$d/modules"
    printf 'ko\n' > "$d/modules/aic8800_bsp.ko"
    printf 'ko\n' > "$d/modules/aic8800_fdrv.ko"
    printf 'u\n' > "$d/pfboot/u-boot-sunxi-with-spl.bin"
    printf 'f\n' > "$d/pfboot/fel-sdboot.sunxi"
    if ! image_assert_no_firmware "$d" 0 >/dev/null 2>&1; then
        rm -rf "$d"
        return 1
    fi
    rm -rf "$d"
    return 0
}

cpio_rejects_compressed_ko() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    for ko in stray.ko.xz stray.ko.gz stray.ko.zst aic8800_fdrv.ko.xz; do
        printf '%s\n' "file /lib/modules/$ko out/image/modules/$ko 644 0 0" > "$d/list"
        if image_cpio_forbidden_lines "$d/list" >/dev/null 2>&1; then
            rm -rf "$d"
            return 1
        fi
    done
    rm -rf "$d"
    return 0
}

gen_runs_cpio_check() {
    gen=${PF_GENSH:-$ROOT/image/initramfs/gen.sh}
    if [ ! -f "$gen" ]; then
        return 1
    fi
    awk '
        $0 == "# mutation-anchor: gen-cpio-check" { inside = 1; next }
        $0 == "# mutation-anchor: gen-cpio-check-end" { inside = 0; next }
        inside && index($0, "image_cpio_forbidden_lines") && index($0, "\"$OUT/initramfs/list.txt\"") { call = 1 }
        inside && $0 ~ /(^|[[:space:]])exit 1([[:space:]]|$)/ { ex = 1 }
        END { exit (call && ex) ? 0 : 1 }
    ' "$gen"
}

must_reject_pub() {
    pem=$1
    if image_assert_update_pub_pem "$pem" >/dev/null 2>&1; then
        return 1
    fi
    return 0
}

# Dummy text only. count is the number of fake public blocks.
write_pub_blocks() {
    path=$1
    count=$2
    n=0
    : > "$path"
    while [ "$n" -lt "$count" ]; do
        printf '%s\n' '-----BEGIN PUBLIC KEY-----' 'NOT-A-KEY' '-----END PUBLIC KEY-----' >> "$path"
        n=$((n + 1))
    done
}

upd_pub_accepts_tracked() {
    image_assert_update_pub_pem "$ROOT/image/update/update-pub.pem"
}

upd_pub_rejects_zero_blocks() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    : > "$d/empty.pem"
    printf '%s\n' '# NOT-A-KEY' > "$d/comment.pem"
    ok=0
    if must_reject_pub "$d/empty.pem" && must_reject_pub "$d/comment.pem"; then
        ok=1
    fi
    rm -rf "$d"
    [ "$ok" = 1 ]
}

upd_pub_rejects_one_block() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    write_pub_blocks "$d/pem" 1
    ok=0
    if must_reject_pub "$d/pem"; then
        ok=1
    fi
    rm -rf "$d"
    [ "$ok" = 1 ]
}

upd_pub_rejects_three_blocks() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    write_pub_blocks "$d/pem" 3
    ok=0
    if must_reject_pub "$d/pem"; then
        ok=1
    fi
    rm -rf "$d"
    [ "$ok" = 1 ]
}

upd_pub_rejects_private() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    write_pub_blocks "$d/pem" 2
    printf '%s\n' '-----BEGIN PRIVATE KEY-----' 'NOT-A-KEY' '-----END PRIVATE KEY-----' >> "$d/pem"
    ok=0
    if must_reject_pub "$d/pem"; then
        ok=1
    fi
    rm -rf "$d"
    [ "$ok" = 1 ]
}

# The tracked placeholder fixture is the marker alone, so a block-count
# check refuses it too. The second file has exactly two dummy public blocks
# plus that fixture text, which only the placeholder check refuses.
upd_pub_rejects_placeholder() {
    fixture=$ROOT/tests/update/fixtures/update-pub-placeholder.pem
    d=$(mktemp -d)
    pf_tmp_register "$d"
    write_pub_blocks "$d/pem" 2
    cat "$fixture" >> "$d/pem"
    ok=0
    if must_reject_pub "$fixture" && must_reject_pub "$d/pem"; then
        ok=1
    fi
    rm -rf "$d"
    [ "$ok" = 1 ]
}

upd_pub_list_rejects_zero_blocks() {
    d=$(mktemp -d)
    pf_tmp_register "$d"
    : > "$d/empty.pem"
    cat > "$d/list" << EOF
file /usr/sbin/pf1007-apply bin/pf1007-apply 700 0 0
file /usr/sbin/fw_printenv bin/fw_printenv 755 0 0
file /usr/sbin/fw_setenv bin/fw_printenv 755 0 0
file /etc/fw_env.config image/update/fw_env.config 644 0 0
file /usr/share/pf1007/update-pub.pem $d/empty.pem 644 0 0
file /usr/share/pfboot/boot-emmc.cmd image/boot/boot-emmc.cmd 644 0 0
file /usr/lib/pf1007/pf-update-commit.sh tools/frame/pf-update-commit.sh 755 0 0
EOF
    ok=0
    if ! image_assert_update_cpio_list "$d/list" >/dev/null 2>&1; then
        ok=1
    fi
    rm -rf "$d"
    [ "$ok" = 1 ]
}

run_case fetch_rejects_tampered_cache fetch_rejects_tampered_cache
run_case fetch_rejects_tampered_download fetch_rejects_tampered_download
run_case fetch_accepts_good fetch_accepts_good
run_case fetch_rejects_bad_lock_line fetch_rejects_bad_lock_line
run_case fetch_rejects_non_https fetch_rejects_non_https
run_case extract_rejects_tampered extract_rejects_tampered
run_case extract_accepts_good extract_accepts_good
run_case firmware_rejects_fw firmware_rejects_fw
run_case firmware_rejects_aic8800 firmware_rejects_aic8800
run_case firmware_rejects_renamed_blob firmware_rejects_renamed_blob
run_case firmware_rejects_brcm firmware_rejects_brcm
run_case firmware_rejects_silead firmware_rejects_silead
run_case firmware_rejects_missing_dir firmware_rejects_missing_dir
run_case firmware_accepts_regdb firmware_accepts_regdb
run_case firmware_allows_module firmware_allows_module
run_case cpio_rejects_stray_ko cpio_rejects_stray_ko
run_case bootcmd_keeps_uinitrd_prev bootcmd_keeps_uinitrd_prev
run_case bootcmd_rejects_missing_prev bootcmd_rejects_missing_prev
run_case console_rejects_2 console_rejects_2
run_case applets_rejects_telnetd applets_rejects_telnetd
run_case fetch_rejects_tampered_aic8800_cache fetch_rejects_tampered_aic8800_cache
run_case fetch_rejects_tampered_aic8800_archive fetch_rejects_tampered_aic8800_archive
run_case fetch_accepts_good_aic8800_archive fetch_accepts_good_aic8800_archive
run_case p1_rejects_8800_fw_patch_table p1_rejects_8800_fw_patch_table
run_case p1_rejects_lmacfw_8800 p1_rejects_lmacfw_8800
run_case p1_rejects_firmware_bin p1_rejects_firmware_bin
run_case cpio_rejects_8800_fw_name cpio_rejects_8800_fw_name
run_case cpio_rejects_firmware_bin cpio_rejects_firmware_bin
run_case p1_allows_modules_and_boot p1_allows_modules_and_boot
run_case cpio_rejects_compressed_ko cpio_rejects_compressed_ko
run_case gen_runs_cpio_check gen_runs_cpio_check
run_case upd_pub_accepts_tracked upd_pub_accepts_tracked
run_case upd_pub_rejects_zero_blocks upd_pub_rejects_zero_blocks
run_case upd_pub_rejects_one_block upd_pub_rejects_one_block
run_case upd_pub_rejects_three_blocks upd_pub_rejects_three_blocks
run_case upd_pub_rejects_private upd_pub_rejects_private
run_case upd_pub_rejects_placeholder upd_pub_rejects_placeholder
run_case upd_pub_list_rejects_zero_blocks upd_pub_list_rejects_zero_blocks

exit "$failed"
