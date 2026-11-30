#!/bin/sh
# OPTIONAL. Not in make test. Host-side proof that a stored env cannot
# overwrite bootcmd when CONFIG_ENV_WRITEABLE_LIST is on.
# CLI `env import` is H_NOCLEAR without H_EXTERNAL (cmd/nvedit.c), so this
# compiles env/flags.c from the pinned source with H_EXTERNAL, matching
# env/mmc.c. Skip-clean when docker or the image is missing.
set -eu
export PYTHONDONTWRITEBYTECODE=1
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
CACHE=${PF_SRC_CACHE:-$ROOT/out/src-cache}
ARCHIVE=$CACHE/uboot
WANT_SHA=930c0db37adedb1b7939f6c7099ab8b6209c165b426066cd11e81f830242aac0

skip() {
    printf 'SKIP %s\n' "$*"
    exit 0
}

if [ ! -f "$ARCHIVE" ]; then
    skip "missing $ARCHIVE"
fi
got=$(sha256sum "$ARCHIVE" | awk '{ print $1 }')
if [ "$got" != "$WANT_SHA" ]; then
    skip "uboot archive sha256 is $got"
fi

# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
if ! command -v docker >/dev/null 2>&1; then
    skip "docker missing"
fi
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
    skip "image $IMAGE missing"
fi

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-env-sandbox.XXXXXX")
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

_top=$(tar -tjf "$ARCHIVE" | sed -n '1s#/.*##p')
if [ -z "$_top" ]; then
    skip "could not read archive prefix"
fi
mkdir -p "$T/src"
tar -xjf "$ARCHIVE" -C "$T/src" --strip-components=1 \
    "$_top/env/flags.c" \
    "$_top/env/attr.c" \
    "$_top/include/env_flags.h" \
    "$_top/include/env_attr.h" \
    "$_top/include/env.h" \
    "$_top/include/search.h" \
    "$_top/include/linux/string.h" \
    "$_top/include/linux/kernel.h" \
    "$_top/include/linux/ctype.h" \
    "$_top/include/errno.h" \
    "$_top/include/malloc.h" \
    "$_top/include/stdio.h" \
    "$_top/include/linux/types.h" \
    2>"$T/tar.err" || skip "extract failed: $(tr '\n' ' ' < "$T/tar.err")"

mkdir -p "$T/inc/linux" "$T/out"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/inc/emmc-env-flags.h"
cat > "$T/inc/config.h" << 'EOF'
#ifndef CONFIG_H
#define CONFIG_H
#define CONFIG_ENV_WRITEABLE_LIST 1
#define CONFIG_ENV_APPEND 1
#define CONFIG_IS_ENABLED(opt) ((CONFIG_##opt) + 0)
#define CONFIG_NET 0
#define CONFIG_NET_LWIP 0
#define CONFIG_XPL_BUILD 0
#define CONFIG_REGEX 0
#define CONFIG_ENV_OVERWRITE 0
#define CONFIG_CMD_ENV_FLAGS 0
#endif
EOF
cat > "$T/inc/log.h" << 'EOF'
#define debug(...) do { } while (0)
#define pr_err(...) do { } while (0)
EOF
cat > "$T/inc/vsprintf.h" << 'EOF'
EOF
cat > "$T/inc/slre.h" << 'EOF'
EOF
cat > "$T/inc/linux/linux_string.h" << 'EOF'
#include <string.h>
EOF
cat > "$T/harness.c" << 'EOF'
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "emmc-env-flags.h"
#include <env_flags.h>
#include <search.h>

static int fail_count;

static void expect(const char *name, int got, int want)
{
	if (got != want) {
		fprintf(stderr, "FAIL %s got %d want %d\n", name, got, want);
		fail_count++;
	} else {
		printf("ok %s\n", name);
	}
}

int main(void)
{
	struct env_entry bootcmd;
	struct env_entry slot;
	struct env_entry preboot;
	struct env_entry tryv;
	int r;

	memset(&bootcmd, 0, sizeof(bootcmd));
	bootcmd.key = "bootcmd";
	bootcmd.data = "good";
	env_flags_init(&bootcmd);
	r = env_flags_validate(&bootcmd, "evil", env_op_overwrite, H_EXTERNAL);
	expect("stored bootcmd overwrite rejected", r, 1);
	r = env_flags_validate(&bootcmd, "ram", env_op_overwrite, H_INTERACTIVE);
	expect("CLI setenv bootcmd allowed", r, 0);
	r = env_flags_validate(&bootcmd, "ram", env_op_overwrite, H_PROGRAMMATIC);
	expect("env_set bootcmd allowed", r, 0);
	r = env_flags_validate(&bootcmd, "good", env_op_overwrite, H_DEFAULT);
	expect("default env bootcmd allowed", r, 0);

	memset(&slot, 0, sizeof(slot));
	slot.key = "boot_slot";
	slot.data = "a";
	env_flags_init(&slot);
	r = env_flags_validate(&slot, "b", env_op_overwrite, H_EXTERNAL);
	expect("stored boot_slot overwrite allowed", r, 0);

	memset(&preboot, 0, sizeof(preboot));
	preboot.key = "preboot";
	preboot.data = NULL;
	env_flags_init(&preboot);
	r = env_flags_validate(&preboot, "usb start", env_op_create, H_EXTERNAL);
	expect("stored preboot create rejected", r, 1);
	r = env_flags_validate(&preboot, "usb start", env_op_create, H_INTERACTIVE);
	expect("CLI setenv preboot allowed", r, 0);

	memset(&tryv, 0, sizeof(tryv));
	tryv.key = "pf_try";
	env_flags_init(&tryv);
	r = env_flags_validate(&tryv, "1", env_op_create, H_EXTERNAL);
	expect("stored pf_try create rejected", r, 1);

	return fail_count ? 1 : 0;
}
EOF

# Host gcc inside the image build container. Network stays off.
set +e
docker run --rm --network none -u "$(id -u):$(id -g)" \
    -e HOME=/tmp -e LC_ALL=C -e PYTHONDONTWRITEBYTECODE=1 \
    -v "$T":/work -w /work \
    "$IMAGE" \
    sh -c 'set -eu
cc=$(command -v gcc || command -v cc || true)
if [ -z "$cc" ]; then
    echo "no host cc" >&2
    exit 2
fi
"$cc" -std=gnu11 -Wall -Werror -Os \
    -DUSE_HOSTCC=0 \
    -DCONFIG_ENV_WRITEABLE_LIST=1 \
    -I/work/inc -I/work/src/include \
    -include /work/inc/config.h \
    -include /work/inc/emmc-env-flags.h \
    -c /work/src/env/attr.c -o /work/out/attr.o
"$cc" -std=gnu11 -Wall -Werror -Os \
    -DUSE_HOSTCC=0 \
    -DCONFIG_ENV_WRITEABLE_LIST=1 \
    -I/work/inc -I/work/src/include \
    -include /work/inc/config.h \
    -include /work/inc/emmc-env-flags.h \
    -c /work/src/env/flags.c -o /work/out/flags.o
"$cc" -std=gnu11 -Wall -Werror -Os \
    -I/work/inc -I/work/src/include \
    -include /work/inc/config.h \
    -include /work/inc/emmc-env-flags.h \
    /work/harness.c /work/out/attr.o /work/out/flags.o \
    -o /work/out/harness
/work/out/harness
' >"$T/run.out" 2>"$T/run.err"
_rc=$?
set -e
if [ ! -x "$T/out/harness" ]; then
    skip "host compile of env/flags.c failed rc=$_rc $(tr '\n' ' ' < "$T/run.err" | cut -c1-400)"
fi
if [ "$_rc" -ne 0 ]; then
    cat "$T/run.out" >&2
    cat "$T/run.err" >&2
    printf '%s\n' "test_emmc_env_override_sandbox: harness failed" >&2
    exit 1
fi
if ! grep -q 'ok stored bootcmd overwrite rejected' "$T/run.out"; then
    cat "$T/run.out" >&2
    printf '%s\n' "test_emmc_env_override_sandbox: missing expected lines" >&2
    exit 1
fi
cat "$T/run.out"
echo "test_emmc_env_override_sandbox ok"
