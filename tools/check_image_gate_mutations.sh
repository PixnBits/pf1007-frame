#!/bin/sh
# Copy the tree and delete one gate at a time. A mutation is caught when
# tests/check_image_gates.sh fails. aic8800-defrag-*, aic8800-append-*,
# aic8800-timeout-*, aic8800-take-*, aic8800-amsdu-*, and aic8800-gfp are
# caught when tests/check_aic8800_patches.sh fails. Docker is not used.
# Not part of make test.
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

rm -f "$snap"
exit "$survived"
