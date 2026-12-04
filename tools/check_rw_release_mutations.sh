#!/bin/sh
# One mutant per rel-* anchor in the pure release gate. Each must fail
# tests/kernel/test_rw_release_gate.sh. A sed that does not change the
# header is a harness failure, not a survivor.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
pf_tmp_arm
HDR=$ROOT/image/kernel/pf1007_rw_release.h
GATE=$ROOT/tests/kernel/test_rw_release_gate.sh
if [ ! -f "$HDR" ] || [ ! -f "$GATE" ]; then
    printf '%s\n' "check_rw_release_mutations: missing gate inputs" >&2
    exit 1
fi

ran=0
survived=0

apply_mut() {
    _name=$1
    _repl=$2
    _work=$(mktemp -d)
    pf_tmp_register "$_work"
    mkdir -p "$_work/image/kernel" "$_work/tests/kernel"
    cp "$HDR" "$_work/image/kernel/pf1007_rw_release.h"
    cp "$GATE" "$_work/tests/kernel/test_rw_release_gate.sh"
    chmod 755 "$_work/tests/kernel/test_rw_release_gate.sh"
    sed -i "/mutation-anchor: ${_name} \\*\\//,/mutation-anchor: ${_name}-end \\*\\//c\\
	${_repl}" \
        "$_work/image/kernel/pf1007_rw_release.h"
    if cmp -s "$HDR" "$_work/image/kernel/pf1007_rw_release.h"; then
        printf '%s\n' "check_rw_release_mutations: ${_name} did not change the header" >&2
        exit 1
    fi
    if grep -F -q "mutation-anchor: ${_name} " \
        "$_work/image/kernel/pf1007_rw_release.h"; then
        printf '%s\n' "check_rw_release_mutations: ${_name} anchor remains" >&2
        exit 1
    fi
    set +e
    _out=$("$_work/tests/kernel/test_rw_release_gate.sh" 2>&1)
    _rc=$?
    set -e
    ran=$((ran + 1))
    if [ "$_rc" -ne 0 ]; then
        printf '%s | %s | %s\n' "$_name" test_rw_release_gate.sh caught
    else
        survived=$((survived + 1))
        printf '%s | %s | %s\n' "$_name" test_rw_release_gate.sh survived
        printf '%s\n' "$_out" >&2
    fi
    rm -rf "$_work"
}

apply_mut rel-force-ro '(void)host_force_ro;'
apply_mut rel-main '(void)is_main_area;'
apply_mut rel-capable '(void)capable_admin;'
apply_mut rel-already '(void)already_released;'
apply_mut rel-buf '(void)buf; (void)len;'
apply_mut rel-firstboot '(void)cmdline;'
apply_mut rel-bootdev '(void)cmdline;'
apply_mut rel-script '(void)cmdline;'
apply_mut rel-dashdash '(void)tlen; (void)start;'

header_ran=$ran

# Patch mutants edit a copy of the release patch, then run the wiring test.
# The replacement keeps the leading '+' so the line stays an added line.
PATCH=$ROOT/image/kernel/patches/pf1007-mmc-rw-release.patch
PTEST=$ROOT/tests/kernel/test_rw_release_patch.sh
SERIES=$ROOT/image/kernel/patches/series
KPATCH=$ROOT/image/kbuild-patch.sh
KBUILD=$ROOT/image/kbuild.sh
RO=$ROOT/image/kernel/pf1007-mmc-readonly.patch

apply_patch_mut() {
    _name=$1
    _repl=$2
    _work=$(mktemp -d)
    pf_tmp_register "$_work"
    mkdir -p "$_work/image/kernel/patches" "$_work/tests/kernel"
    cp "$PATCH" "$_work/image/kernel/patches/pf1007-mmc-rw-release.patch"
    cp "$SERIES" "$_work/image/kernel/patches/series"
    cp "$KPATCH" "$_work/image/kbuild-patch.sh"
    cp "$KBUILD" "$_work/image/kbuild.sh"
    cp "$HDR" "$_work/image/kernel/pf1007_rw_release.h"
    cp "$RO" "$_work/image/kernel/pf1007-mmc-readonly.patch"
    cp "$PTEST" "$_work/tests/kernel/test_rw_release_patch.sh"
    chmod 755 "$_work/tests/kernel/test_rw_release_patch.sh"
    _dest=$_work/image/kernel/patches/pf1007-mmc-rw-release.patch
    printf '%s\n' "$_repl" > "$_work/repl.txt"
    {
        printf '/mutation-anchor: %s \\*\\//,/mutation-anchor: %s-end \\*\\//c\\\n' \
            "$_name" "$_name"
        awk 'NR > 1 { print prev "\\" } { prev = $0 } END { print prev }' \
            "$_work/repl.txt"
    } > "$_work/mut.sed"
    sed -i -f "$_work/mut.sed" "$_dest"
    if cmp -s "$PATCH" "$_dest"; then
        printf '%s\n' "check_rw_release_mutations: ${_name} did not change the patch" >&2
        exit 1
    fi
    if grep -F -q "mutation-anchor: ${_name} " "$_dest"; then
        printf '%s\n' "check_rw_release_mutations: ${_name} anchor remains" >&2
        exit 1
    fi
    set +e
    _out=$("$_work/tests/kernel/test_rw_release_patch.sh" 2>&1)
    _rc=$?
    set -e
    ran=$((ran + 1))
    if [ "$_rc" -ne 0 ]; then
        printf '%s | %s | %s\n' "$_name" test_rw_release_patch.sh caught
    else
        survived=$((survived + 1))
        printf '%s | %s | %s\n' "$_name" test_rw_release_patch.sh survived
        printf '%s\n' "$_out" >&2
    fi
    rm -rf "$_work"
}

apply_patch_mut patch-main-only '+	return pf1007_card_force_ro(card) && !atomic_read(&md->pf1007_rw_released);'
apply_patch_mut patch-store-main '+			1,'
apply_patch_mut patch-capable '+			1,'
apply_patch_mut patch-host-arg '+			1,'
apply_patch_mut patch-cmdline-arg '+			NULL,'
apply_patch_mut patch-visible '+	mode |= 0;'
apply_patch_mut patch-cmpxchg '+	if (!ret)
+		atomic_set(&md->pf1007_rw_released, 1);'

# These name the ioctl and power_ro_lock paths. They append one added
# line to the copy. There is no anchor to replace.
append_patch_mut() {
    _name=$1
    _line=$2
    _work=$(mktemp -d)
    pf_tmp_register "$_work"
    mkdir -p "$_work/image/kernel/patches" "$_work/tests/kernel"
    cp "$PATCH" "$_work/image/kernel/patches/pf1007-mmc-rw-release.patch"
    cp "$SERIES" "$_work/image/kernel/patches/series"
    cp "$KPATCH" "$_work/image/kbuild-patch.sh"
    cp "$KBUILD" "$_work/image/kbuild.sh"
    cp "$HDR" "$_work/image/kernel/pf1007_rw_release.h"
    cp "$RO" "$_work/image/kernel/pf1007-mmc-readonly.patch"
    cp "$PTEST" "$_work/tests/kernel/test_rw_release_patch.sh"
    chmod 755 "$_work/tests/kernel/test_rw_release_patch.sh"
    _dest=$_work/image/kernel/patches/pf1007-mmc-rw-release.patch
    printf '%s\n' "$_line" >> "$_dest"
    if cmp -s "$PATCH" "$_dest"; then
        printf '%s\n' "check_rw_release_mutations: ${_name} did not change the patch" >&2
        exit 1
    fi
    set +e
    _out=$("$_work/tests/kernel/test_rw_release_patch.sh" 2>&1)
    _rc=$?
    set -e
    ran=$((ran + 1))
    if [ "$_rc" -ne 0 ]; then
        printf '%s | %s | %s\n' "$_name" test_rw_release_patch.sh caught
    else
        survived=$((survived + 1))
        printf '%s | %s | %s\n' "$_name" test_rw_release_patch.sh survived
        printf '%s\n' "$_out" >&2
    fi
    rm -rf "$_work"
}

append_patch_mut patch-touch-power-ro-lock '+	power_ro_lock;'
append_patch_mut patch-touch-mmc-ioc '+	MMC_IOC_CMD;'

patch_ran=$((ran - header_ran))
printf 'rw-release kernel mutations: %s\n' "$ran"
printf 'header mutants: %s\n' "$header_ran"
printf 'patch mutants: %s\n' "$patch_ran"
printf 'survivors: %s\n' "$survived"
exit "$survived"
