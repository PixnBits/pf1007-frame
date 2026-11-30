#!/bin/sh
# Production apply (no PF_APPLY_TEST) rejects path overrides before the
# root check. PF_APPLY_MAIN selects the source, so a mutation copy is
# what this script compiles.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
MAIN=${PF_APPLY_MAIN:-$ROOT/tools/update/apply_main.c}
T=$(mktemp -d "${TMPDIR:-/tmp}/apply-prod.XXXXXX")
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT

gcc -std=c11 -Wall -Wextra -Wno-unused-parameter -O2 -D_GNU_SOURCE \
    -DMBEDTLS_CONFIG_FILE=\"$ROOT/tests/pf_mbedtls_srv_config.h\" \
    -I"$ROOT" -I"$ROOT/tools/update" \
    -I"$ROOT/out/mbedtls/testsrv/include" \
    -o "$T/apply" \
    "$MAIN" \
    "$ROOT/tools/update/apply.c" \
    "$ROOT/tools/update/envops.c" \
    "$ROOT/src/update/manifest.c" \
    "$ROOT/src/update/pubkey.c" \
    "$ROOT/src/update/state.c" \
    "$ROOT/out/mbedtls/testsrv/lib/libmbedtls.a" \
    "$ROOT/out/mbedtls/testsrv/lib/libmbedx509.a" \
    "$ROOT/out/mbedtls/testsrv/lib/libmbedcrypto.a" \
    -lm -pthread

expect_usage() {
    set +e
    "$T/apply" "$@" >/dev/null 2>&1
    _rc=$?
    set -e
    if [ "$_rc" != 1 ]; then
        echo "apply $* exited $_rc, want 1" >&2
        exit 1
    fi
}

expect_usage --pubkey "$T/nope"
expect_usage --floor "$T/nope"
expect_usage --p1 "$T/nope"
expect_usage --staged "$T/nope"
expect_usage --build 1
echo "test_apply_prod_flags ok"
