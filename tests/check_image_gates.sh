#!/bin/sh
# Docker-free checks for fetch, extract, and the firmware gate.
# Sources image/common.sh the same way the image scripts do. No network.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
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

run_fetch() {
    d=$1
    PATH="$d/bin:$PATH" PF_SRC_CACHE="$d/cache" PF_SOURCES_LOCK="$d/lock" \
        PF_DEV_CONSOLE=0 PF_NO_FIRMWARE=1 \
        "$ROOT/image/fetch.sh" >"$d/out" 2>"$d/err"
}

fetch_rejects_tampered_cache() {
    d=$(mktemp -d)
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

make_tar() {
    out=$1
    top=$(mktemp -d)
    mkdir -p "$top/payload"
    printf 'hello\n' > "$top/payload/hello.txt"
    tar -C "$top" -czf "$out" payload
    rm -rf "$top"
}

extract_rejects_tampered() {
    d=$(mktemp -d)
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
    sed 's/^# CONFIG_TELNETD is not set$/CONFIG_TELNETD=y/' \
        "$ROOT/image/initramfs/busybox.config" > "$tmp"
    if "$ROOT/tests/check_image_applets.sh" "$tmp" >/dev/null 2>&1; then
        rm -f "$tmp"
        return 1
    fi
    rm -f "$tmp"
    return 0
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

exit "$failed"
