#!/bin/sh
# Copy the tree and delete one gate at a time. A mutation is caught when
# tests/check_image_gates.sh fails. aic8800-defrag-*, aic8800-append-*,
# aic8800-timeout-*, aic8800-take-*, aic8800-amsdu-*, and aic8800-gfp are
# caught when tests/check_aic8800_patches.sh fails. Docker is not used.
# Not part of make test.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
snap=$(mktemp)
pf_tmp_register "$snap"
tar -C "$ROOT" --exclude=out --exclude=.git -cf "$snap" .
survived=0

restore_work() {
    work=$(mktemp -d)
    pf_tmp_register "$work"
    tar -C "$work" -xf "$snap"
    # Keep the directory for the caller. A failure before this line still
    # removes it when the subshell exits.
    pf_tmp_handoff "$work"
    printf '%s\n' "$work"
}

failing_names() {
    printf '%s\n' "$1" | sed -n 's/^FAIL //p' | tr '\n' ',' | sed 's/,$//'
}

report() {
    mutation=$1
    names=$2
    result=$3
    if [ -z "$names" ]; then
        names='-'
    fi
    printf '%s | %s | %s\n' "$mutation" "$names" "$result"
    if [ "$result" != caught ]; then
        survived=1
    fi
}

# $1 mutation id, $2 work tree. The mutation is already applied.
one() {
    mutation=$1
    work=$2
    case "$mutation" in
        aic8800-defrag*|aic8800-append-*|aic8800-timeout-*|aic8800-take-*|aic8800-amsdu-*|aic8800-gfp)
            set +e
            gates=$(PF_AIC8800_REPO="$ROOT/third_party/aic8800" \
                "$work/tests/check_aic8800_patches.sh" 2>&1)
            rc=$?
            set -e
            if [ "$rc" -ne 0 ]; then
                report "$mutation" aic8800-patches caught
            else
                report "$mutation" aic8800-patches survived
                printf '%s\n' "$gates" >&2
            fi
            rm -rf "$work"
            return
            ;;
    esac
    set +e
    gates=$("$work/tests/check_image_gates.sh" 2>&1)
    rc=$?
    set -e
    names=$(failing_names "$gates")
    extra=0
    if [ "$mutation" = applet-deny ]; then
        tmp=$(mktemp)
        pf_tmp_register "$tmp"
        sed 's/^# CONFIG_TELNETD is not set$/CONFIG_TELNETD=y/' \
            "$work/image/initramfs/busybox.config" > "$tmp"
        set +e
        "$work/tests/check_image_applets.sh" "$tmp" >/dev/null 2>&1
        extra=$?
        set -e
        rm -f "$tmp"
        if [ "$extra" -ne 0 ]; then
            if [ -n "$names" ]; then
                names="$names,applets-deny"
            else
                names=applets-deny
            fi
        fi
    fi
    if [ "$rc" -ne 0 ] || [ "$extra" -ne 0 ]; then
        report "$mutation" "$names" caught
    else
        report "$mutation" "$names" survived
        printf '%s\n' "$gates" >&2
    fi
    rm -rf "$work"
}

neuter_exit() {
    sed -i "/# mutation-anchor: $2\$/,/# mutation-anchor: $2-end\$/s/exit 1/:/" "$1"
}

run_fw() {
    mutation=$1
    work=$2
    script=$3
    set +e
    out=$("$work/tests/fw/$script" 2>&1)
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

printf '%s\n' 'mutation | failing test name(s) | result'

work=$(restore_work)
sed -i '/# mutation-anchor: fetch-cached-sha$/,/# mutation-anchor: fetch-cached-sha-end$/d' \
    "$work/image/fetch.sh"
one fetch-cached-sha "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: fetch-download-sha$/,/# mutation-anchor: fetch-download-sha-end$/d' \
    "$work/image/fetch.sh"
one fetch-download-sha "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: extract-sha$/,/# mutation-anchor: extract-sha-end$/d' \
    "$work/image/common.sh"
one extract-sha "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: no-firmware$/,/# mutation-anchor: no-firmware-end$/c\
    return 0' "$work/image/gates.sh"
one no-firmware "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: applet-deny$/,/# mutation-anchor: applet-deny-end$/d' \
    "$work/tests/check_image_applets.sh"
one applet-deny "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: fetch-https$/,/# mutation-anchor: fetch-https-end$/d' \
    "$work/image/fetch.sh"
one fetch-https "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: cpio-forbidden$/,/# mutation-anchor: cpio-forbidden-end$/c\
    return 0' "$work/image/gates.sh"
one cpio-forbidden "$work"

work=$(restore_work)
# This mutation edits boot.cmd. The anchors mark the gate; they are not the edit.
awk '
    $0 == "if load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd; then echo uInitrd; else load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd.prev; fi" {
        print "load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd"
        next
    }
    { print }
' "$work/image/boot/boot.cmd" > "$work/image/boot/boot.cmd.tmp"
mv "$work/image/boot/boot.cmd.tmp" "$work/image/boot/boot.cmd"
one uinitrd-prev "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: fw-8800-name$/,/# mutation-anchor: fw-8800-name-end$/d' \
    "$work/image/gates.sh"
one fw-8800-name "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: fw-firmware-bin$/,/# mutation-anchor: fw-firmware-bin-end$/d' \
    "$work/image/gates.sh"
one fw-firmware-bin "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: gen-cpio-check$/,/# mutation-anchor: gen-cpio-check-end$/d' \
    "$work/image/initramfs/gen.sh"
one gen-cpio-check "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: aic8800-cached-sha$/,/# mutation-anchor: aic8800-cached-sha-end$/d' \
    "$work/image/fetch.sh"
one aic8800-cached-sha "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: aic8800-archive-sha$/,/# mutation-anchor: aic8800-archive-sha-end$/d' \
    "$work/image/fetch.sh"
one aic8800-archive-sha "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: release-manifest-name$/,/# mutation-anchor: release-manifest-name-end$/d' \
    "$work/image/gates.sh"
run_fw release-manifest-name "$work" test_release_has_no_firmware.sh

work=$(restore_work)
sed -i '/# mutation-anchor: release-manifest-hash$/,/# mutation-anchor: release-manifest-hash-end$/d' \
    "$work/image/gates.sh"
run_fw release-manifest-hash "$work" test_release_has_no_firmware.sh

work=$(restore_work)
sed -i '/# mutation-anchor: fw-mode-exclusive$/,/# mutation-anchor: fw-mode-exclusive-end$/d' \
    "$work/image/common.sh" "$work/Makefile"
run_fw fw-mode-exclusive "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: devfw-gen-out$/,/# mutation-anchor: devfw-gen-out-end$/d' \
    "$work/image/common.sh" "$work/Makefile"
run_fw devfw-gen-out "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: fw-no-firmware-noexport$/,/# mutation-anchor: fw-no-firmware-noexport-end$/c\
    export PF_NO_FIRMWARE' "$work/image/common.sh"
run_fw fw-no-firmware-noexport "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: fw-confirm$/,/# mutation-anchor: fw-confirm-end$/d' \
    "$work/image/common.sh"
run_fw fw-confirm "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: fw-dir-cmdline$/,/# mutation-anchor: fw-dir-cmdline-end$/d' \
    "$work/Makefile"
run_fw fw-dir-cmdline "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: fw-confirm-make$/,/# mutation-anchor: fw-confirm-make-end$/d' \
    "$work/Makefile"
run_fw fw-confirm-make "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: gen-out-devfw-image$/,/# mutation-anchor: gen-out-devfw-image-end$/d' \
    "$work/image/common.sh"
run_fw gen-out-devfw-image "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: gen-out-devfw-devconsole$/,/# mutation-anchor: gen-out-devfw-devconsole-end$/d' \
    "$work/image/common.sh"
run_fw gen-out-devfw-devconsole "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: gen-out-release-devfw$/,/# mutation-anchor: gen-out-release-devfw-end$/d' \
    "$work/image/common.sh"
run_fw gen-out-release-devfw "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: gen-out-release-devconsole-devfw$/,/# mutation-anchor: gen-out-release-devconsole-devfw-end$/d' \
    "$work/image/common.sh"
run_fw gen-out-release-devconsole-devfw "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: gen-out-devconsole-image$/,/# mutation-anchor: gen-out-devconsole-image-end$/d' \
    "$work/image/common.sh"
run_fw gen-out-devconsole-image "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: gen-out-release-devconsole$/,/# mutation-anchor: gen-out-release-devconsole-end$/d' \
    "$work/image/common.sh"
run_fw gen-out-release-devconsole "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: symlink-gen-out$/,/# mutation-anchor: symlink-gen-out-end$/d' \
    "$work/image/common.sh"
run_fw symlink-gen-out "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: symlink-root-out$/,/# mutation-anchor: symlink-root-out-end$/d' \
    "$work/image/common.sh"
run_fw symlink-root-out "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: symlink-out-image$/,/# mutation-anchor: symlink-out-image-end$/d' \
    "$work/image/common.sh"
run_fw symlink-out-image "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: symlink-out-devconsole$/,/# mutation-anchor: symlink-out-devconsole-end$/d' \
    "$work/image/common.sh"
run_fw symlink-out-devconsole "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: symlink-out-devfw$/,/# mutation-anchor: symlink-out-devfw-end$/d' \
    "$work/image/common.sh"
run_fw symlink-out-devfw "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: symlink-out-devconsole-devfw$/,/# mutation-anchor: symlink-out-devconsole-devfw-end$/d' \
    "$work/image/common.sh"
run_fw symlink-out-devconsole-devfw "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: resolve-devfw-image$/,/# mutation-anchor: resolve-devfw-image-end$/d' \
    "$work/image/common.sh"
run_fw resolve-devfw-image "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: resolve-devfw-devconsole$/,/# mutation-anchor: resolve-devfw-devconsole-end$/d' \
    "$work/image/common.sh"
run_fw resolve-devfw-devconsole "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: resolve-release-devfw$/,/# mutation-anchor: resolve-release-devfw-end$/d' \
    "$work/image/common.sh"
run_fw resolve-release-devfw "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: resolve-release-devconsole-devfw$/,/# mutation-anchor: resolve-release-devconsole-devfw-end$/d' \
    "$work/image/common.sh"
run_fw resolve-release-devconsole-devfw "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: fw-dev-exempt-root$/,/# mutation-anchor: fw-dev-exempt-root-end$/d' \
    "$work/image/gates.sh"
run_fw fw-dev-exempt-root "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: fw-dev-exempt-p1$/,/# mutation-anchor: fw-dev-exempt-p1-end$/d' \
    "$work/image/gates.sh"
run_fw fw-dev-exempt-p1 "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: idf-name-path$/,/# mutation-anchor: idf-name-path-end$/d' \
    "$work/image/common.sh"
run_fw idf-name-path "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: pack-other$/,/# mutation-anchor: pack-other-end$/d' \
    "$work/image/initramfs/pack.sh"
run_fw pack-other "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: pack-image-dev$/,/# mutation-anchor: pack-image-dev-end$/d' \
    "$work/image/initramfs/pack.sh"
run_fw pack-image-dev "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: pack-devconsole$/,/# mutation-anchor: pack-devconsole-end$/d' \
    "$work/image/initramfs/pack.sh"
run_fw pack-devconsole "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: pack-devfw$/,/# mutation-anchor: pack-devfw-end$/d' \
    "$work/image/initramfs/pack.sh"
run_fw pack-devfw "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: pack-devconsole-devfw$/,/# mutation-anchor: pack-devconsole-devfw-end$/d' \
    "$work/image/initramfs/pack.sh"
run_fw pack-devconsole-devfw "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mk-sd-devconsole-image$/,/# mutation-anchor: mk-sd-devconsole-image-end$/d' \
    "$work/image/mk-sd-image.sh"
run_fw mk-sd-devconsole-image "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mk-sd-release-devconsole$/,/# mutation-anchor: mk-sd-release-devconsole-end$/d' \
    "$work/image/mk-sd-image.sh"
run_fw mk-sd-release-devconsole "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mk-sd-devfw-image$/,/# mutation-anchor: mk-sd-devfw-image-end$/d' \
    "$work/image/mk-sd-image.sh"
run_fw mk-sd-devfw-image "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mk-sd-release-devfw$/,/# mutation-anchor: mk-sd-release-devfw-end$/d' \
    "$work/image/mk-sd-image.sh"
run_fw mk-sd-release-devfw "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mk-sd-release-devconsole-devfw$/,/# mutation-anchor: mk-sd-release-devconsole-devfw-end$/d' \
    "$work/image/mk-sd-image.sh"
run_fw mk-sd-release-devconsole-devfw "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mk-sd-inner-rel-gen$/,/# mutation-anchor: mk-sd-inner-rel-gen-end$/d' \
    "$work/image/mk-sd-image.sh"
run_fw mk-sd-inner-rel-gen "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: gen-release-manifest$/,/# mutation-anchor: gen-release-manifest-end$/d' \
    "$work/image/initramfs/gen.sh"
run_fw gen-release-manifest "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: pack-boot-manifest-out$/,/# mutation-anchor: pack-boot-manifest-out-end$/d' \
    "$work/image/pack-boot.sh"
run_fw pack-boot-manifest-out "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: pack-boot-manifest-bin$/,/# mutation-anchor: pack-boot-manifest-bin-end$/d' \
    "$work/image/pack-boot.sh"
run_fw pack-boot-manifest-bin "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: pack-boot-uinitrd-out$/,/# mutation-anchor: pack-boot-uinitrd-out-end$/d' \
    "$work/image/pack-boot.sh"
run_fw pack-boot-uinitrd-out "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: pack-boot-uinitrd-p1$/,/# mutation-anchor: pack-boot-uinitrd-p1-end$/d' \
    "$work/image/pack-boot.sh"
run_fw pack-boot-uinitrd-p1 "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: gen-p1-cleanup$/,/# mutation-anchor: gen-p1-cleanup-end$/d' \
    "$work/image/initramfs/gen.sh"
run_fw gen-p1-cleanup "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: pack-p1-cleanup$/,/# mutation-anchor: pack-p1-cleanup-end$/d' \
    "$work/image/pack-boot.sh"
run_fw pack-p1-cleanup "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: pack-bin-p1-cleanup$/,/# mutation-anchor: pack-bin-p1-cleanup-end$/d' \
    "$work/image/pack-boot.sh"
run_fw pack-bin-p1-cleanup "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mk-sd-release-gates$/,/# mutation-anchor: mk-sd-release-gates-end$/d' \
    "$work/image/mk-sd-image.sh"
run_fw mk-sd-release-gates "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mk-sd-p1-firmware$/,/# mutation-anchor: mk-sd-p1-firmware-end$/d' \
    "$work/image/mk-sd-image.sh"
run_fw mk-sd-p1-firmware "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: release-manifest-list-source$/,/# mutation-anchor: release-manifest-list-source-end$/d' \
    "$work/image/gates.sh"
run_fw release-manifest-list-source "$work" test_release_has_no_firmware.sh

work=$(restore_work)
sed -i '/^file \/usr\/bin\/fwtool /d' "$work/image/initramfs/list.txt.in"
run_fw list-no-fwtool "$work" test_release_has_no_firmware.sh

work=$(restore_work)
sed -i '/# mutation-anchor: fw-open-nofollow$/,/# mutation-anchor: fw-open-nofollow-end$/c\
    fd = open(path, O_RDONLY);' "$work/tools/fw/fwutil.c"
run_fw fw-open-nofollow "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: fw-open-isreg$/,/# mutation-anchor: fw-open-isreg-end$/c\
    if (fstat(fd, \&st) != 0 || st.st_size < 0) {' "$work/tools/fw/fwutil.c"
run_fw fw-open-isreg "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: gsl-open-excl$/,/# mutation-anchor: gsl-open-excl-end$/c\
        fd = open(out_path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);' \
    "$work/tools/fw/extract_gsl.c"
run_fw gsl-open-excl "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-dev-path$/,/# mutation-anchor: extract-dev-path-end$/d' \
    "$work/tools/dev/extract-firmware.sh"
run_fw extract-dev-path "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-dev-type$/,/# mutation-anchor: extract-dev-type-end$/d' \
    "$work/tools/dev/extract-firmware.sh"
run_fw extract-dev-type "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-debugfs-c$/,/# mutation-anchor: extract-debugfs-c-end$/c\
        debugfs -R "$1" "$2"' "$work/tools/dev/extract-firmware.sh"
run_fw extract-debugfs-c "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-src-out$/,/# mutation-anchor: extract-src-out-end$/d' \
    "$work/tools/dev/extract-firmware.sh"
run_fw extract-src-out "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-gen$/,/# mutation-anchor: tree-links-gen-end$/d' \
    "$work/image/initramfs/gen.sh"
run_fw tree-links-gen "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-pack-before$/,/# mutation-anchor: tree-links-pack-before-end$/d' \
    "$work/image/pack-boot.sh"
run_fw tree-links-pack-before "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-pack-after$/,/# mutation-anchor: tree-links-pack-after-end$/d' \
    "$work/image/pack-boot.sh"
run_fw tree-links-pack-after "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-mksd-outer$/,/# mutation-anchor: tree-links-mksd-outer-end$/d' \
    "$work/image/mk-sd-image.sh"
run_fw tree-links-mksd-outer "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-mksd-inner$/,/# mutation-anchor: tree-links-mksd-inner-end$/d' \
    "$work/image/mk-sd-image.sh"
run_fw tree-links-mksd-inner "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-gate-nofw$/,/# mutation-anchor: tree-links-gate-nofw-end$/d' \
    "$work/image/gates.sh"
run_fw tree-links-gate-nofw "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-gate-manifest$/,/# mutation-anchor: tree-links-gate-manifest-end$/d' \
    "$work/image/gates.sh"
run_fw tree-links-gate-manifest "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-p1$/,/# mutation-anchor: tree-links-p1-end$/d' \
    "$work/image/gates.sh"
run_fw tree-links-p1 "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-initramfs$/,/# mutation-anchor: tree-links-initramfs-end$/d' \
    "$work/image/gates.sh"
run_fw tree-links-initramfs "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-sdp2$/,/# mutation-anchor: tree-links-sdp2-end$/d' \
    "$work/image/gates.sh"
run_fw tree-links-sdp2 "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-sdwork$/,/# mutation-anchor: tree-links-sdwork-end$/d' \
    "$work/image/gates.sh"
run_fw tree-links-sdwork "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-find-p1$/,/# mutation-anchor: tree-links-find-p1-end$/d' \
    "$work/image/gates.sh"
run_fw tree-links-find-p1 "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: tree-links-find-sdp2$/,/# mutation-anchor: tree-links-find-sdp2-end$/d' \
    "$work/image/gates.sh"
run_fw tree-links-find-sdp2 "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mksd-dev-dir-equal$/,/# mutation-anchor: mksd-dev-dir-equal-end$/d' \
    "$work/image/gates.sh"
run_fw mksd-dev-dir-equal "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mksd-dev-prefix$/,/# mutation-anchor: mksd-dev-prefix-end$/d' \
    "$work/image/gates.sh"
run_fw mksd-dev-prefix "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mksd-target-raw$/,/# mutation-anchor: mksd-target-raw-end$/d' \
    "$work/image/mk-sd-image.sh"
run_fw mksd-target-raw "$work" test_release_pipeline.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-outdir-link$/,/# mutation-anchor: extract-outdir-link-end$/d' \
    "$work/tools/dev/extract-firmware.sh"
run_fw extract-outdir-link "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-silead-link$/,/# mutation-anchor: extract-silead-link-end$/d' \
    "$work/tools/dev/extract-firmware.sh"
run_fw extract-silead-link "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-place-tmp$/,/# mutation-anchor: extract-place-tmp-end$/s/mv -f/cp -f/' \
    "$work/tools/dev/extract-firmware.sh"
run_fw extract-place-tmp "$work" test_dev_extract.sh

work=$(restore_work)
neuter_exit "$work/image/initramfs/pack.sh" pack-image-dev
run_fw pack-image-dev-inplace "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/initramfs/pack.sh" pack-devconsole
run_fw pack-devconsole-inplace "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/initramfs/pack.sh" pack-devfw
run_fw pack-devfw-inplace "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/initramfs/pack.sh" pack-devconsole-devfw
run_fw pack-devconsole-devfw-inplace "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/common.sh" resolve-devfw-image
run_fw resolve-devfw-image-inplace "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/common.sh" resolve-devfw-devconsole
run_fw resolve-devfw-devconsole-inplace "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/common.sh" resolve-release-devfw
run_fw resolve-release-devfw-inplace "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/common.sh" resolve-release-devconsole-devfw
run_fw resolve-release-devconsole-devfw-inplace "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/mk-sd-image.sh" mk-sd-inner-rel-gen
run_fw mk-sd-inner-rel-gen-inplace "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/pack-boot.sh" pack-boot-uinitrd-out
run_fw pack-boot-uinitrd-out-inplace "$work" test_release_pipeline.sh

work=$(restore_work)
neuter_exit "$work/image/pack-boot.sh" pack-boot-uinitrd-p1
run_fw pack-boot-uinitrd-p1-inplace "$work" test_release_pipeline.sh

work=$(restore_work)
neuter_exit "$work/image/initramfs/pack.sh" pack-image-dev
neuter_exit "$work/image/common.sh" gen-out-devconsole-image
neuter_exit "$work/image/common.sh" gen-out-devfw-image
run_fw pack-image-dev-pair "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/initramfs/pack.sh" pack-devconsole
neuter_exit "$work/image/common.sh" gen-out-release-devconsole
neuter_exit "$work/image/common.sh" gen-out-devfw-devconsole
run_fw pack-devconsole-pair "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/initramfs/pack.sh" pack-devfw
neuter_exit "$work/image/common.sh" gen-out-release-devfw
run_fw pack-devfw-pair "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/initramfs/pack.sh" pack-devconsole-devfw
neuter_exit "$work/image/common.sh" gen-out-release-devconsole-devfw
run_fw pack-devconsole-devfw-pair "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/common.sh" resolve-devfw-image
neuter_exit "$work/image/common.sh" gen-out-devfw-image
run_fw resolve-devfw-image-pair "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/common.sh" resolve-devfw-devconsole
neuter_exit "$work/image/common.sh" gen-out-devfw-devconsole
run_fw resolve-devfw-devconsole-pair "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/common.sh" resolve-release-devfw
neuter_exit "$work/image/common.sh" gen-out-release-devfw
run_fw resolve-release-devfw-pair "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/common.sh" resolve-release-devconsole-devfw
neuter_exit "$work/image/common.sh" gen-out-release-devconsole-devfw
run_fw resolve-release-devconsole-devfw-pair "$work" test_firmware_modes.sh

work=$(restore_work)
neuter_exit "$work/image/pack-boot.sh" pack-boot-uinitrd-out
neuter_exit "$work/image/pack-boot.sh" pack-boot-uinitrd-p1
run_fw pack-boot-uinitrd-pair "$work" test_release_pipeline.sh

work=$(restore_work)
neuter_exit "$work/image/mk-sd-image.sh" mk-sd-inner-rel-gen
neuter_exit "$work/image/initramfs/pack-inner.sh" pack-inner-rel-gen
run_fw mk-sd-inner-rel-gen-pair "$work" test_firmware_modes.sh

work=$(restore_work)
sed -i '/^0014-bound-rx-reassembly-room.patch$/d' \
    "$work/image/patches/aic8800/series"
one aic8800-defrag-series "$work"

work=$(restore_work)
sed -i 's/^+	return n <= room;$/+	return true;/' \
    "$work/image/patches/aic8800/0014-bound-rx-reassembly-room.patch"
one aic8800-defrag-fits "$work"

tab=$(printf '\t')
t6="${tab}${tab}${tab}${tab}${tab}${tab}"
p0015=image/patches/aic8800/0015-rx-defrag-ownership-and-amsdu-bounds.patch

work=$(restore_work)
sed -i 's/^+'"${tab}"'u32 n = skb->len - (pull_len - 8);$/+'"${tab}"'u32 n = 0;/' \
    "$work/$p0015"
one aic8800-append-len "$work"

work=$(restore_work)
sed -i 's/^+'"${tab}${tab}"'return false;$/+'"${tab}${tab}"';/' \
    "$work/$p0015"
one aic8800-append-return "$work"

work=$(restore_work)
sed -i 's/^+'"${tab}"'if (list_empty(\&defrag_ctrl->list)) {$/+'"${tab}"'if (0) {/' \
    "$work/$p0015"
one aic8800-timeout-owner "$work"

work=$(restore_work)
sed -i 's/^+'"${tab}"'del_timer_sync(\&d->defrag_timer);$/+'"${tab}"'del_timer(\&d->defrag_timer);/' \
    "$work/$p0015"
one aic8800-take-sync "$work"

work=$(restore_work)
sed -i 's/^+            if (sublen < 8 || (u32)sublen + 14 > skb->len) {$/+            if (sublen < 0 || (u32)sublen + 14 > skb->len) {/' \
    "$work/$p0015"
one aic8800-amsdu-minlen "$work"

work=$(restore_work)
sed -i 's/^+            if (!skb_pull(skb, min_t(u32, len_alligned, skb->len))) break;$/+            skb_pull(skb, len_alligned);/' \
    "$work/$p0015"
one aic8800-amsdu-pull "$work"

work=$(restore_work)
sed -i 's/^+'"${t6}"'defrag_info = kzalloc(sizeof(struct defrag_ctrl_info), GFP_ATOMIC);$/+'"${t6}"'defrag_info = kzalloc(sizeof(struct defrag_ctrl_info), GFP_KERNEL);/' \
    "$work/$p0015"
one aic8800-gfp "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: mbr-clamp-tail$/,/# mutation-anchor: mbr-clamp-tail-end$/d' \
    "$work/tools/fw/mbr.c"
run_fw mbr-clamp-tail "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mbr-start-past-eof$/,/# mutation-anchor: mbr-start-past-eof-end$/d' \
    "$work/tools/fw/mbr.c"
run_fw mbr-start-past-eof "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: ext4-past-eof$/,/# mutation-anchor: ext4-past-eof-end$/d' \
    "$work/tools/fw/ext4.c"
run_fw ext4-past-eof "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: ext4-size-bound$/,/# mutation-anchor: ext4-size-bound-end$/d' \
    "$work/tools/fw/ext4.c"
run_fw ext4-size-bound "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-ext4-label$/,/# mutation-anchor: extract-ext4-label-end$/d' \
    "$work/tools/dev/extract-firmware.sh"
run_fw extract-ext4-label "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: fat-outside-part$/,/# mutation-anchor: fat-outside-part-end$/d' \
    "$work/tools/fw/fat.c"
run_fw fat-outside-part "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: bootpkg-magic$/,/# mutation-anchor: bootpkg-magic-end$/d' \
    "$work/tools/fw/bootpkg.c"
run_fw bootpkg-magic "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: bootpkg-align$/,/# mutation-anchor: bootpkg-align-end$/d' \
    "$work/tools/fw/bootpkg.c"
run_fw bootpkg-align "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: bootpkg-length$/,/# mutation-anchor: bootpkg-length-end$/d' \
    "$work/tools/fw/bootpkg.c"
run_fw bootpkg-length "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: bootpkg-overlap$/,/# mutation-anchor: bootpkg-overlap-end$/d' \
    "$work/tools/fw/bootpkg.c"
run_fw bootpkg-overlap "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: bootpkg-uboot-length$/,/# mutation-anchor: bootpkg-uboot-length-end$/d' \
    "$work/tools/fw/bootpkg.c"
run_fw bootpkg-uboot-length "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: bootpkg-checksum$/,/# mutation-anchor: bootpkg-checksum-end$/d' \
    "$work/tools/fw/bootpkg.c"
run_fw bootpkg-checksum "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: bootpkg-script$/,/# mutation-anchor: bootpkg-script-end$/d' \
    "$work/tools/fw/bootpkg.c"
run_fw bootpkg-script "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-debugfs-offset$/,/# mutation-anchor: extract-debugfs-offset-end$/d' \
    "$work/tools/dev/extract-firmware.sh"
run_fw extract-debugfs-offset "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mbr-data-overlap$/,/# mutation-anchor: mbr-data-overlap-end$/d' \
    "$work/tools/fw/mbr.c"
run_fw mbr-data-overlap "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mbr-ebr-overlap$/,/# mutation-anchor: mbr-ebr-overlap-end$/d' \
    "$work/tools/fw/mbr.c"
run_fw mbr-ebr-overlap "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mbr-ebr-chain$/,/# mutation-anchor: mbr-ebr-chain-end$/d' \
    "$work/tools/fw/mbr.c"
run_fw mbr-ebr-chain "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: ext4-block-bound$/,/# mutation-anchor: ext4-block-bound-end$/d' \
    "$work/tools/fw/ext4map.c"
run_fw ext4-block-bound "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: ext4-file-cap$/,/# mutation-anchor: ext4-file-cap-end$/d' \
    "$work/tools/fw/ext4map.c"
run_fw ext4-file-cap "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: ext4-regular$/,/# mutation-anchor: ext4-regular-end$/d' \
    "$work/tools/fw/ext4map.c"
run_fw ext4-regular "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-unknown-hash$/,/# mutation-anchor: extract-unknown-hash-end$/d' \
    "$work/tools/dev/extract-firmware.sh"
run_fw extract-unknown-hash "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-allow-unknown$/,/# mutation-anchor: extract-allow-unknown-end$/d' \
    "$work/tools/dev/extract-firmware.sh"
run_fw extract-allow-unknown "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: extract-debugfs-quote$/,/# mutation-anchor: extract-debugfs-quote-end$/d' \
    "$work/tools/dev/extract-firmware.sh"
run_fw extract-debugfs-quote "$work" test_dev_extract.sh

work=$(restore_work)
sed -i '/# mutation-anchor: mbr-lba0$/,/# mutation-anchor: mbr-lba0-end$/d' \
    "$work/tools/fw/mbr.c"
run_fw mbr-lba0 "$work" test_fwtool.sh

work=$(restore_work)
sed -i '/# mutation-anchor: populate-file-mode$/,/# mutation-anchor: populate-file-mode-end$/d' \
    "$work/image/modes.sh"
run_fw populate-file-mode "$work" test_image_modes.sh

work=$(restore_work)
sed -i '/# mutation-anchor: upd-pub-two-blocks$/,/# mutation-anchor: upd-pub-two-blocks-end$/d' \
    "$work/image/gates.sh"
one upd-pub-two-blocks "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: upd-pub-no-private$/,/# mutation-anchor: upd-pub-no-private-end$/d' \
    "$work/image/gates.sh"
one upd-pub-no-private "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: upd-pub-no-placeholder$/,/# mutation-anchor: upd-pub-no-placeholder-end$/d' \
    "$work/image/gates.sh"
one upd-pub-no-placeholder "$work"

work=$(restore_work)
sed -i '/# mutation-anchor: upd-pub-list-call$/,/# mutation-anchor: upd-pub-list-call-end$/d' \
    "$work/image/gates.sh"
one upd-pub-list-call "$work"

work=$(restore_work)
sed -i '\|file /usr/lib/pf1007/installer/lib/sd-fw_env.config |d' \
    "$work/image/initramfs/list.txt.in"
set +e
"$work/tests/check_image_arming.sh" >/dev/null 2>"$work/arming.err"
rc=$?
set -e
if [ "$rc" -ne 0 ]; then
    report "config not packed" check_image_arming caught
else
    report "config not packed" check_image_arming survived
    cat "$work/arming.err" >&2 || true
fi
rm -rf "$work"

work=$(restore_work)
printf '\npython3 -c "print(1)"\n' >> "$work/image/installer/lib/emmc-write.sh"
set +e
"$work/tests/check_image_arming.sh" >/dev/null 2>"$work/arming.err"
rc=$?
set -e
if [ "$rc" -ne 0 ]; then
    report "python3 reintroduced" check_image_arming caught
else
    report "python3 reintroduced" check_image_arming survived
    cat "$work/arming.err" >&2 || true
fi
rm -rf "$work"

rm -f "$snap"
exit "$survived"
