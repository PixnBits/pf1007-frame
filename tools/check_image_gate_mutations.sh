#!/bin/sh
# Copy the tree and delete one gate at a time. A mutation is caught when
# tests/check_image_gates.sh fails. Docker is not used. Not part of make test.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
snap=$(mktemp)
tar -C "$ROOT" --exclude=out --exclude=.git -cf "$snap" .
survived=0

restore_work() {
    work=$(mktemp -d)
    tar -C "$work" -xf "$snap"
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
    set +e
    gates=$("$work/tests/check_image_gates.sh" 2>&1)
    rc=$?
    set -e
    names=$(failing_names "$gates")
    extra=0
    if [ "$mutation" = applet-deny ]; then
        tmp=$(mktemp)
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

rm -f "$snap"
exit "$survived"
