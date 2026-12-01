#!/bin/sh
# Source-reading proof that CONFIG_ENV_WRITEABLE_LIST rejects a stored
# bootcmd (H_EXTERNAL) while CLI setenv (H_INTERACTIVE) still works.
# Reads the pinned U-Boot archive. No compile. No docker. No block device.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
CACHE=${PF_SRC_CACHE:-$ROOT/out/src-cache}
ARCHIVE=$CACHE/uboot
WANT_SHA=930c0db37adedb1b7939f6c7099ab8b6209c165b426066cd11e81f830242aac0

fail() {
    printf '%s\n' "test_emmc_env_flags_source: $*" >&2
    exit 1
}

if [ ! -f "$ARCHIVE" ]; then
    fail "missing $ARCHIVE"
fi
got=$(sha256sum "$ARCHIVE" | awk '{ print $1 }')
if [ "$got" != "$WANT_SHA" ]; then
    fail "uboot archive sha256 is $got"
fi

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-env-src.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

_top=$(tar -tjf "$ARCHIVE" | sed -n '1s#/.*##p')
if [ -z "$_top" ]; then
    fail "could not read archive prefix"
fi
tar -xjf "$ARCHIVE" -C "$T" --strip-components=1 \
    "$_top/env/flags.c" \
    "$_top/env/env.c" \
    "$_top/env/mmc.c" \
    "$_top/env/common.c" \
    "$_top/cmd/nvedit.c" \
    "$_top/lib/hashtable.c" \
    "$_top/include/search.h" \
    "$_top/include/env_flags.h" \
    "$_top/env/Kconfig"

need() {
    _file=$1
    _pat=$2
    if ! grep -E -q "$_pat" "$T/$_file"; then
        fail "missing /$_pat/ in $_file"
    fi
}

need env/flags.c 'if \(CONFIG_IS_ENABLED\(ENV_WRITEABLE_LIST\)\)|ifdef CONFIG_ENV_WRITEABLE_LIST'
need env/flags.c 'if \(flag & H_DEFAULT\)'
need env/flags.c 'return 0;[[:space:]]*/\* Default env is always OK'
need env/flags.c 'if \(\(flag & H_EXTERNAL\) &&'
need env/flags.c '!\(item->flags & ENV_FLAGS_VARACCESS_WRITEABLE\)\)'
need env/env.c 'if \(CONFIG_IS_ENABLED\(ENV_WRITEABLE_LIST\)\)'
need env/env.c 'env_set_default\(NULL, 0\);'
# env_import_redund(..., H_EXTERNAL) is split across two lines in v2025.10.
if ! awk '
    /env_import_redund/ { buf=$0; getline; buf=buf $0; if (buf ~ /H_EXTERNAL/) found=1 }
    END { exit found ? 0 : 1 }
' "$T/env/mmc.c"
then
    fail "mmc.c env_import_redund missing H_EXTERNAL"
fi
need env/mmc.c 'env_import\(buf, 1, H_EXTERNAL\)'
need cmd/nvedit.c 'return env_do_env_set\(flag, argc, argv, H_INTERACTIVE\);'
need env/common.c 'H_PROGRAMMATIC'
need lib/hashtable.c 'flag |= H_NOCLEAR;'
need lib/hashtable.c 'CONFIG_IS_ENABLED\(ENV_APPEND\)'
need include/search.h '#define H_EXTERNAL'
need include/search.h '#define H_INTERACTIVE'
need include/search.h '#define H_DEFAULT'
need env/Kconfig 'config ENV_WRITEABLE_LIST'
need env/Kconfig 'select ENV_APPEND'

# CLI env import is H_NOCLEAR without H_EXTERNAL. Do not treat it as MMC load.
if grep -n 'himport_r' "$T/cmd/nvedit.c" | grep -q H_EXTERNAL; then
    fail "cmd/nvedit.c env import unexpectedly passes H_EXTERNAL"
fi
need cmd/nvedit.c 'himport_r\(&env_htab, ptr, size, sep, del \? 0 : H_NOCLEAR'

# Our static list must not make bootcmd writeable.
if grep -E -q '(^|[,\" ])bootcmd:' "$ROOT/image/uboot/emmc-env-flags.h"; then
    fail "emmc-env-flags.h lists bootcmd"
fi
if ! grep -q 'boot_slot:sw' "$ROOT/image/uboot/emmc-env-flags.h"; then
    fail "emmc-env-flags.h missing boot_slot:sw"
fi

echo "test_emmc_env_flags_source ok"
