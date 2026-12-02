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

printf 'rw-release kernel mutations: %s\n' "$ran"
printf 'survivors: %s\n' "$survived"
exit "$survived"
