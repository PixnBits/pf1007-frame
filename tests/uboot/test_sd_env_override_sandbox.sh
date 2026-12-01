#!/bin/sh
# In make test. Compiles the pinned U-Boot env/flags.c and env/attr.c
# inside the image build container against image/uboot/sd-env-flags.h.
# A stored bootcmd and a stored preboot (H_EXTERNAL) are rejected and
# the compiled-in value stays. CLI setenv (H_INTERACTIVE) may still set
# an unlisted name. This is not a frame test.
#
# USE_HOSTCC must not be defined at all. -DUSE_HOSTCC=0 still defines
# the macro, so #ifdef USE_HOSTCC is true and env_flags_init /
# env_flags_validate (the target half of include/env_flags.h) disappear.
# CONFIG_REGEX must stay undefined: attr.c uses #if defined(CONFIG_REGEX).
# CONFIG_IS_ENABLED comes from include/linux/kconfig.h so
# #if CONFIG_IS_ENABLED(NET) in env_flags.h is a real preprocessor test.
#
# A missing archive, docker, or image exits 0 only when
# PF_ALLOW_ENV_OVERRIDE_SKIP=1. A compile, link, or harness failure
# always exits non-zero, including when that variable is set.
# Do not source image/common.sh. It exports PF_EMMC_BOOT0.
set -eu
export PYTHONDONTWRITEBYTECODE=1
ROOT=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
CACHE=${PF_SRC_CACHE:-$ROOT/out/src-cache}
ARCHIVE=$CACHE/uboot
WANT_SHA=930c0db37adedb1b7939f6c7099ab8b6209c165b426066cd11e81f830242aac0
HEADER=$ROOT/image/uboot/sd-env-flags.h

fail() {
    printf '%s\n' "test_sd_env_override_sandbox: $*" >&2
    exit 1
}

# Missing archive, docker, or image. Not used for compile or harness errors.
missing_prereq() {
    if [ "${PF_ALLOW_ENV_OVERRIDE_SKIP:-}" = 1 ]; then
        printf 'SKIP %s\n' "$*"
        exit 0
    fi
    fail "missing prerequisite: $* (PF_ALLOW_ENV_OVERRIDE_SKIP=1 allows rc=0)"
}

if [ ! -f "$ROOT/image/uboot/sd.config" ]; then
    fail "missing image/uboot/sd.config"
fi
if ! grep -qx 'CONFIG_ENV_WRITEABLE_LIST=y' "$ROOT/image/uboot/sd.config"; then
    fail "sd.config missing CONFIG_ENV_WRITEABLE_LIST=y"
fi
if ! grep -qx 'CONFIG_ENV_APPEND=y' "$ROOT/image/uboot/sd.config"; then
    fail "sd.config missing CONFIG_ENV_APPEND=y"
fi
if [ ! -f "$HEADER" ] || [ -L "$HEADER" ]; then
    fail "missing image/uboot/sd-env-flags.h"
fi
if ! grep -q 'pf_emmc_boot0:sw' "$HEADER"; then
    fail "sd-env-flags.h missing pf_emmc_boot0:sw"
fi
for _bad in bootcmd preboot bootargs boot_targets; do
    if grep -E -q "(^|[,\"] )${_bad}:" "$HEADER"; then
        fail "sd-env-flags.h lists ${_bad}"
    fi
done

if [ ! -f "$ARCHIVE" ]; then
    missing_prereq "missing $ARCHIVE"
fi
got=$(sha256sum "$ARCHIVE" | awk '{ print $1 }')
if [ "$got" != "$WANT_SHA" ]; then
    fail "uboot archive sha256 is $got"
fi

# Same tag as image/common.sh. Do not source that file.
IMAGE_TAG=$(cat "$ROOT/docker/image.Dockerfile" "$ROOT/docker/snapshot.sources" | sha256sum | awk '{ print $1 }')
IMAGE=pf1007-image-build:$IMAGE_TAG

if ! command -v docker >/dev/null 2>&1; then
    missing_prereq "docker missing"
fi
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
    missing_prereq "image $IMAGE missing"
fi

T=$(mktemp -d "${TMPDIR:-/tmp}/sd-env-sandbox.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

_top=$(tar -tjf "$ARCHIVE" | sed -n '1s#/.*##p')
if [ -z "$_top" ]; then
    fail "could not read archive prefix"
fi
mkdir -p "$T/src" "$T/inc/generated" "$T/out"
if ! tar -xjf "$ARCHIVE" -C "$T/src" --strip-components=1 \
    "$_top/env/flags.c" \
    "$_top/env/attr.c" \
    "$_top/lib/ctype.c" \
    "$_top/lib/linux_string.c" \
    "$_top/include" \
    "$_top/arch/sandbox/include" \
    2>"$T/tar.err"
then
    fail "extract failed: $(tr '\n' ' ' < "$T/tar.err")"
fi

cp "$HEADER" "$T/inc/sd-env-flags.h"

# include/config.h and include/generated/autoconf.h are build products.
# They are not in the pinned archive. linux/kconfig.h includes the second.
cat > "$T/inc/config.h" << 'EOF'
#ifndef CONFIG_H
#define CONFIG_H
#ifdef USE_HOSTCC
#error USE_HOSTCC must not be defined
#endif
#ifdef CONFIG_REGEX
#error CONFIG_REGEX must not be defined
#endif
#ifdef CONFIG_XPL_BUILD
#error CONFIG_XPL_BUILD must not be defined
#endif
#include <linux/kconfig.h>
#if CONFIG_IS_ENABLED(NET) || CONFIG_IS_ENABLED(NET_LWIP)
#error CONFIG_IS_ENABLED(NET) must be 0
#endif
#if !CONFIG_IS_ENABLED(ENV_WRITEABLE_LIST) || !CONFIG_IS_ENABLED(ENV_APPEND)
#error ENV_WRITEABLE_LIST and ENV_APPEND must be on
#endif
#endif
EOF
cat > "$T/inc/generated/autoconf.h" << 'EOF'
#ifndef GENERATED_AUTOCONF_H
#define GENERATED_AUTOCONF_H
#define CONFIG_ENV_WRITEABLE_LIST 1
#define CONFIG_ENV_APPEND 1
/* env_internal.h sizes env_t from this. The flag check does not read it. */
#define CONFIG_ENV_SIZE 0x10000
/* sandbox asm/types.h BITS_PER_LONG, for the compiler that runs the harness. */
#define CONFIG_SANDBOX_BITS_PER_LONG (__SIZEOF_LONG__ * 8)
#endif
EOF
# U-Boot include/malloc.h is dlmalloc and gives free hidden visibility,
# so libc free does not satisfy attr.c. The walk only needs malloc/free.
cat > "$T/inc/malloc.h" << 'EOF'
#ifndef __MALLOC_H__
#define __MALLOC_H__
#include <stddef.h>
void *malloc(size_t size);
void free(void *ptr);
#endif
EOF

cat > "$T/harness.c" << 'EOF'
#include <stdio.h>
#include <string.h>
#include "sd-env-flags.h"
#include <env_flags.h>
#include <search.h>

static int fail_count;

extern void abort(void) __attribute__((noreturn));

static void expect(const char *name, int got, int want)
{
	if (got != want) {
		/* U-Boot stdio.h defines stderr as an int, not a FILE *. */
		printf("FAIL %s got %d want %d\n", name, got, want);
		fail_count++;
	} else {
		printf("ok %s\n", name);
	}
}

/*
 * flags.c references these from on_flags and the change-default overwrite
 * branch. The cases below do not call them. A call is a harness bug.
 */
struct hsearch_data env_htab;

int hsearch_r(struct env_entry item, enum env_action action,
	      struct env_entry **retval, struct hsearch_data *htab, int flag)
{
	(void)item;
	(void)action;
	(void)retval;
	(void)htab;
	(void)flag;
	printf("FAIL hsearch_r called\n");
	abort();
}

int hwalk_r(struct hsearch_data *htab, int (*callback)(struct env_entry *entry))
{
	(void)htab;
	(void)callback;
	printf("FAIL hwalk_r called\n");
	abort();
}

char *env_get_default(const char *name)
{
	printf("FAIL env_get_default called for %s\n", name);
	abort();
}

int main(void)
{
	struct env_entry bootcmd;
	struct env_entry preboot;
	struct env_entry flag;
	struct env_entry args;
	struct env_entry targets;
	struct env_entry slot;
	char compiled[32];
	int r;

	memcpy(compiled, "run distro_bootcmd", 19);
	memset(&bootcmd, 0, sizeof(bootcmd));
	bootcmd.key = "bootcmd";
	bootcmd.data = compiled;
	env_flags_init(&bootcmd);
	r = env_flags_validate(&bootcmd, "evil", env_op_overwrite, H_EXTERNAL);
	expect("stored bootcmd overwrite rejected", r, 1);
	expect("compiled bootcmd unchanged",
	       strcmp(bootcmd.data, "run distro_bootcmd") == 0, 1);
	r = env_flags_validate(&bootcmd, "evil", env_op_delete, H_EXTERNAL);
	expect("stored bootcmd delete rejected", r, 1);
	expect("compiled bootcmd still unchanged",
	       strcmp(bootcmd.data, "run distro_bootcmd") == 0, 1);
	r = env_flags_validate(&bootcmd, "ram", env_op_overwrite, H_INTERACTIVE);
	expect("CLI setenv bootcmd allowed", r, 0);
	r = env_flags_validate(&bootcmd, "ram", env_op_overwrite, H_PROGRAMMATIC);
	expect("env_set bootcmd allowed", r, 0);
	r = env_flags_validate(&bootcmd, "run distro_bootcmd", env_op_overwrite,
			       H_DEFAULT);
	expect("default env bootcmd allowed", r, 0);

	memset(&preboot, 0, sizeof(preboot));
	preboot.key = "preboot";
	preboot.data = 0;
	env_flags_init(&preboot);
	r = env_flags_validate(&preboot, "usb start", env_op_create, H_EXTERNAL);
	expect("stored preboot create rejected", r, 1);
	expect("preboot stayed unset", preboot.data == 0, 1);
	r = env_flags_validate(&preboot, "usb start", env_op_create, H_INTERACTIVE);
	expect("CLI setenv preboot allowed", r, 0);

	memset(&args, 0, sizeof(args));
	args.key = "bootargs";
	args.data = "compiled";
	env_flags_init(&args);
	r = env_flags_validate(&args, "evil", env_op_overwrite, H_EXTERNAL);
	expect("stored bootargs overwrite rejected", r, 1);

	memset(&targets, 0, sizeof(targets));
	targets.key = "boot_targets";
	targets.data = "mmc0";
	env_flags_init(&targets);
	r = env_flags_validate(&targets, "usb", env_op_overwrite, H_EXTERNAL);
	expect("stored boot_targets overwrite rejected", r, 1);

	memset(&slot, 0, sizeof(slot));
	slot.key = "boot_slot";
	slot.data = "a";
	env_flags_init(&slot);
	r = env_flags_validate(&slot, "b", env_op_overwrite, H_EXTERNAL);
	expect("stored boot_slot overwrite rejected", r, 1);

	memset(&flag, 0, sizeof(flag));
	flag.key = "pf_emmc_boot0";
	flag.data = "0";
	env_flags_init(&flag);
	r = env_flags_validate(&flag, "1", env_op_overwrite, H_EXTERNAL);
	expect("stored pf_emmc_boot0 overwrite allowed", r, 0);

	return fail_count ? 1 : 0;
}
EOF

# ctype.c defines _ctype[] for the isdigit/isxdigit macros in flags.c.
# linux_string.c defines strim, which env_attr_walk calls.
cat > "$T/build.sh" << 'EOF'
set -eu
cc=$(command -v gcc || command -v cc || true)
if [ -z "$cc" ]; then
    echo "no gcc or cc in image" >&2
    exit 1
fi
# -fno-builtin: U-Boot stdio.h declares printf, which clashes with gcc builtins.
# -D__KERNEL__: compiler_types.h then defines __printf, __section, __aligned.
# inc is first so the malloc stub and generated/autoconf.h win.
# Do not add -DUSE_HOSTCC or -DCONFIG_REGEX.
set -- -std=gnu11 -Wall -Werror -Os -fno-builtin -D__KERNEL__ \
    -I/work/inc -I/work/src/include -I/work/src/arch/sandbox/include \
    -include /work/inc/config.h \
    -include /work/inc/sd-env-flags.h
"$cc" "$@" -c /work/src/env/flags.c -o /work/out/flags.o
"$cc" "$@" -c /work/src/env/attr.c -o /work/out/attr.o
"$cc" "$@" -c /work/src/lib/ctype.c -o /work/out/ctype.o
"$cc" "$@" -c /work/src/lib/linux_string.c -o /work/out/linux_string.o
"$cc" "$@" \
    /work/harness.c /work/out/flags.o /work/out/attr.o \
    /work/out/ctype.o /work/out/linux_string.o \
    -o /work/out/harness
/work/out/harness
EOF

set +e
docker run --rm --network none -u "$(id -u):$(id -g)" \
    -e HOME=/tmp -e LC_ALL=C -e PYTHONDONTWRITEBYTECODE=1 \
    -v "$T":/work -w /work \
    "$IMAGE" \
    sh /work/build.sh >"$T/run.out" 2>"$T/run.err"
_rc=$?
set -e
if [ ! -x "$T/out/harness" ] || [ "$_rc" -ne 0 ]; then
    cat "$T/run.out" >&2 || true
    cat "$T/run.err" >&2 || true
    fail "harness failed rc=$_rc"
fi
if ! grep -q 'ok stored bootcmd overwrite rejected' "$T/run.out"; then
    cat "$T/run.out" >&2
    fail "missing expected lines"
fi
if ! grep -q 'ok compiled bootcmd unchanged' "$T/run.out"; then
    cat "$T/run.out" >&2
    fail "missing expected lines"
fi
if ! grep -q 'ok stored preboot create rejected' "$T/run.out"; then
    cat "$T/run.out" >&2
    fail "missing expected lines"
fi
if ! grep -q 'ok stored pf_emmc_boot0 overwrite allowed' "$T/run.out"; then
    cat "$T/run.out" >&2
    fail "missing expected lines"
fi
cat "$T/run.out"
echo "test_sd_env_override_sandbox ok"
