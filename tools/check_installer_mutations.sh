#!/bin/sh
# Behavioural mutations for first-boot installer guards. Docker-free.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
survived=0

report() {
    printf '%s | %s | %s\n' "$1" "$2" "$3"
    if [ "$3" != caught ]; then
        survived=1
    fi
}

run_one() {
    mutation=$1
    work=$2
    script=$3
    set +e
    out=$(PF_INSTALLER_ROOT="$work/image/installer" \
        "$work/tests/installer/$script" 2>&1)
    rc=$?
    set -e
    if [ "$rc" -ne 0 ]; then
        report "$mutation" "$script" caught
    else
        report "$mutation" "$script" survived
        printf '%s\n' "$out" >&2
    fi
    rm -rf "$work"
}

copy_tree() {
    work=$(mktemp -d)
    mkdir -p "$work/image" "$work/tests" "$work/tools" "$work/src"
    cp -a "$ROOT/image/installer" "$work/image/installer"
    cp -a "$ROOT/tests/installer" "$work/tests/installer"
    cp -a "$ROOT/tests/fw" "$work/tests/fw"
    cp -a "$ROOT/tools/fw" "$work/tools/fw"
    cp -a "$ROOT/src/installer" "$work/src/installer"
    ln -s "$ROOT/image" "$work/image-src"
    # Tests need ROOT to be the copy for installer scripts, but make/fwtool from original.
    # Point ROOT in copied tests by writing a wrapper? tests compute ROOT from script path.
    # Copied tests/installer/*.sh will set ROOT to $work.
    mkdir -p "$work/image/firmware" "$work/image/kernel"
    cp "$ROOT/image/firmware.sha256" "$work/image/firmware.sha256"
    cp -a "$ROOT/Makefile" "$work/Makefile"
    mkdir -p "$work/out"
    ln -s "$ROOT/out/host" "$work/out/host"
    ln -s "$ROOT/out/bin" "$work/out/bin"
    printf '%s\n' "$work"
}

printf '%s\n' 'mutation | failing test name(s) | result'

work=$(copy_tree)
sed -i '/# mutation-anchor: test-refuse-block$/,/# mutation-anchor: test-refuse-block-end$/c\
pf_refuse_node() { return 0; }' \
    "$work/image/installer/lib/common.sh"
run_one test-refuse-block "$work" test_layout.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: real-compatible$/,/# mutation-anchor: real-compatible-end$/s/return 1/return 0/' \
    "$work/image/installer/lib/identify.sh"
run_one real-compatible "$work" test_errors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: emmc-ro-gate$/,/# mutation-anchor: emmc-ro-gate-end$/c\
pf_gate_ro() { return 0; }' \
    "$work/image/installer/lib/identify.sh"
run_one emmc-ro-gate "$work" test_errors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: layout-preconditions$/,/# mutation-anchor: layout-preconditions-end$/c\
pf_layout_ok_release() { return 0; }' \
    "$work/image/installer/lib/layout.sh"
run_one layout-preconditions "$work" test_layout.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: p124-unchanged$/,/# mutation-anchor: p124-unchanged-end$/c\
pf_hash_p124() { printf skip\n; }' \
    "$work/image/installer/lib/layout.sh"
run_one p124-unchanged "$work" test_layout.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: marker-sha$/,/# mutation-anchor: marker-sha-end$/c\
pf_marker_verify_backup() { return 0; }\
pf_marker_verify_firmware() { return 0; }\
pf_marker_write() { cat > "$(pf_marker_dir)/$1"; }' \
    "$work/image/installer/lib/markers.sh"
run_one marker-sha "$work" test_resume.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: pass-hash$/,/# mutation-anchor: pass-hash-end$/c\
pf_verify_backup() { return 0; }' \
    "$work/image/installer/lib/verify.sh"
run_one pass-hash "$work" test_errors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: space-check$/,/# mutation-anchor: space-check-end$/c\
pf_space_check() { return 0; }' \
    "$work/image/installer/lib/space.sh"
run_one space-check "$work" test_errors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: sanitizer-patterns$/,/# mutation-anchor: sanitizer-patterns-end$/c\
pf_sanitize_line() { printf "%s\\n" "$1"; }' \
    "$work/image/installer/lib/sanitize.sh"
run_one sanitizer-patterns "$work" test_sanitize.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: no-wifi-runtime$/,/# mutation-anchor: no-wifi-runtime-end$/c\
pf_wifi_never() { insmod aic8800_fdrv.ko; wpa_supplicant; }' \
    "$work/image/installer/pf-firstboot.sh"
run_one no-wifi "$work" test_no_wifi.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: unknown-hash-continue$/,/# mutation-anchor: unknown-hash-continue-end$/c\
pf_extract() { echo "unknown firmware hash" >&2; exit 1; }' \
    "$work/image/installer/lib/extract.sh"
run_one unknown-hash-continue "$work" test_unknown_hash.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: install-stub-write$/,/# mutation-anchor: install-stub-write-end$/c\
target_apply() { printf written > "${PF_EMMC_DEV:-/tmp/emmc}"; return 0; }' \
    "$work/image/installer/targets/install.sh"
run_one install-stub-write "$work" test_resume.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: sysfs-path$/,/# mutation-anchor: sysfs-path-end$/c\
pf_identify() { PF_SD_DEV=$PF_SD_NODE; PF_EMMC_DEV=$PF_EMMC_NODE; PF_BOOT0_DEV=$PF_BOOT0_NODE; PF_BOOT1_DEV=$PF_BOOT1_NODE; PF_SD_NAME=mmcblk0; PF_EMMC_NAME=mmcblk2; }' \
    "$work/image/installer/lib/identify.sh"
run_one sysfs-path "$work" test_errors.sh

n=$(printf '%s\n' \
    test-refuse-block real-compatible emmc-ro-gate layout-preconditions \
    p124-unchanged marker-sha pass-hash space-check sanitizer-patterns \
    no-wifi unknown-hash-continue install-stub-write sysfs-path | wc -l | tr -d ' ')
printf 'installer mutations: %s\n' "$n"
exit "$survived"
