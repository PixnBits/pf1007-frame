#!/bin/sh
# Shared setup for the PF1007 image build. Source this; do not execute it.
# Callers set ROOT to the repository root first.
set -eu

: "${ROOT:?ROOT is not set}"
ROOT=$(realpath -m "$ROOT")
cd "$ROOT"
# shellcheck disable=SC1091
. "$ROOT/image/gates.sh"
# shellcheck disable=SC1091
. "$ROOT/image/modes.sh"

pf_strip_slashes() {
    _ps=$1
    while [ "$_ps" != / ] && [ "$_ps" != "${_ps%/}" ]; do
        _ps=${_ps%/}
    done
    printf '%s\n' "$_ps"
}

pf_canon() {
    realpath -m "$1"
}

pf_refuse_symlink() {
    _rs=$(pf_strip_slashes "$1")
    if [ -L "$_rs" ]; then
        echo "refuse symlink $_rs" >&2
        exit 1
    fi
}

# Release builds ship no vendor firmware. Unset means 1. Any other value is refused.
# PF_FIRMWARE_DIR selects a dev build and cannot be combined with an explicit
# PF_NO_FIRMWARE. The shell value stays 1 so the existing gates still run.
# BUILDINFO records 0 only for that dev build. Dev mode does not export
# PF_NO_FIRMWARE; a nested script that re-sources this file must not see it.
# mutation-anchor: fw-mode-exclusive
if [ -n "${PF_FIRMWARE_DIR:-}" ] && [ "${PF_NO_FIRMWARE+x}" = x ]; then
    echo "PF_FIRMWARE_DIR and PF_NO_FIRMWARE cannot be set together" >&2
    exit 1
fi
# mutation-anchor: fw-mode-exclusive-end
if [ -n "${PF_FIRMWARE_DIR:-}" ]; then
    # mutation-anchor: fw-confirm
    if [ "${PF_FIRMWARE_CONFIRM:-}" != 1 ]; then
        echo "pass PF_FIRMWARE_DIR on the make command line" >&2
        exit 1
    fi
    # mutation-anchor: fw-confirm-end
    case "$PF_FIRMWARE_DIR" in
        /*) ;;
        *)
            echo "PF_FIRMWARE_DIR must be an absolute path" >&2
            exit 1
            ;;
    esac
    PF_NO_FIRMWARE=1
    # mutation-anchor: fw-no-firmware-noexport
    # not exported in dev mode
    # mutation-anchor: fw-no-firmware-noexport-end
else
    case "${PF_NO_FIRMWARE:-1}" in
        1) PF_NO_FIRMWARE=1 ;;
        *)
            echo "PF_NO_FIRMWARE=1 is the only mode" >&2
            exit 1
            ;;
    esac
    export PF_NO_FIRMWARE
fi

# USB serial root shell. Unset means 0. The generated init has no getty then.
# 1 is accepted only with PF_DEV_CONSOLE_CONFIRM=1. The Makefile sets that
# when the flag is on the make command line. An environment-only 1 is refused.
case "${PF_DEV_CONSOLE:-0}" in
    0) PF_DEV_CONSOLE=0 ;;
    1)
        PF_DEV_CONSOLE=1
        if [ "${PF_DEV_CONSOLE_CONFIRM:-}" != 1 ]; then
            echo "pass PF_DEV_CONSOLE=1 on the make command line" >&2
            exit 1
        fi
        ;;
    *)
        echo "PF_DEV_CONSOLE must be 0 or 1" >&2
        exit 1
        ;;
esac
export PF_DEV_CONSOLE

# Touch controller. The committed fragment says =m so first-boot can insmod
# after firmware is extracted.
case "${PF_SILEAD:-m}" in
    y|m) PF_SILEAD=${PF_SILEAD:-m} ;;
    *)
        echo "PF_SILEAD must be y or m" >&2
        exit 1
        ;;
esac
export PF_SILEAD

# eMMC target name recorded in BUILDINFO. wipe is owned by #64.
case "${PF_EMMC_TARGET:-install}" in
    install|wipe|none) PF_EMMC_TARGET=${PF_EMMC_TARGET:-install} ;;
    *)
        echo "PF_EMMC_TARGET must be install, wipe, or none" >&2
        exit 1
        ;;
esac
export PF_EMMC_TARGET

# Hardware boot0 mode recorded in BUILDINFO. linux is not a value.
# An empty setting is the default, uboot.
case "${PF_EMMC_BOOT0:-uboot}" in
    uboot|skip) PF_EMMC_BOOT0=${PF_EMMC_BOOT0:-uboot} ;;
    *)
        echo "PF_EMMC_BOOT0 must be uboot or skip" >&2
        exit 1
        ;;
esac
export PF_EMMC_BOOT0

if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
    :
else
    SOURCE_DATE_EPOCH=$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || echo 0)
fi
export SOURCE_DATE_EPOCH

if [ -n "${PF_BUILD_SHA:-}" ]; then
    :
else
    PF_BUILD_SHA=$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo unknown)
fi
export PF_BUILD_SHA

# Decimal build stamped into /etc/pf1007-build. 0 means unnumbered: updates refuse.
if [ -n "${PF_BUILD_NUM:-}" ]; then
    :
else
    PF_BUILD_NUM=0
fi
case "$PF_BUILD_NUM" in
    ""|*[!0-9]*)
        echo "PF_BUILD_NUM must be a decimal integer" >&2
        exit 1
        ;;
esac
case "$PF_BUILD_NUM" in
    0*)
        if [ "$PF_BUILD_NUM" != 0 ]; then
            echo "PF_BUILD_NUM must be a decimal integer" >&2
            exit 1
        fi
        ;;
esac
_pf_build_len=${#PF_BUILD_NUM}
if [ "$_pf_build_len" -gt 10 ]; then
    echo "PF_BUILD_NUM must be a decimal integer" >&2
    exit 1
fi
if [ "$_pf_build_len" -eq 10 ]; then
    _pf_build_first=$(printf '%s\n%s\n' "$PF_BUILD_NUM" 4294967295 | LC_ALL=C sort | head -n 1)
    if [ "$_pf_build_first" != "$PF_BUILD_NUM" ]; then
        echo "PF_BUILD_NUM must be a decimal integer" >&2
        exit 1
    fi
fi
unset _pf_build_len _pf_build_first
export PF_BUILD_NUM

# Product version stamped next to PF_BUILD_NUM. A release sign must use this
# string. Digits and dots only: 2 to 4 components, no leading zero.
PF_VERSION_STAMP=1.0.0
PF_VERSION=${PF_VERSION:-$PF_VERSION_STAMP}
_pf_ver=$PF_VERSION
case "$_pf_ver" in
    ""|.*|*.|*..*|*[!0-9.]*)
        echo "PF_VERSION must be a dotted version" >&2
        exit 1
        ;;
esac
case "$_pf_ver" in
    *.*) ;;
    *)
        echo "PF_VERSION must be a dotted version" >&2
        exit 1
        ;;
esac
_pf_rest=$_pf_ver
_pf_ncomp=0
while [ -n "$_pf_rest" ]; do
    _pf_comp=${_pf_rest%%.*}
    case "$_pf_rest" in
        *.*) _pf_rest=${_pf_rest#*.} ;;
        *) _pf_rest= ;;
    esac
    _pf_ncomp=$((_pf_ncomp + 1))
    if [ "$_pf_ncomp" -gt 4 ]; then
        echo "PF_VERSION must be a dotted version" >&2
        exit 1
    fi
    case "$_pf_comp" in
        ""|*[!0-9]*)
            echo "PF_VERSION must be a dotted version" >&2
            exit 1
            ;;
        0*)
            if [ "$_pf_comp" != 0 ]; then
                echo "PF_VERSION must be a dotted version" >&2
                exit 1
            fi
            ;;
    esac
done
unset _pf_ver _pf_rest _pf_comp _pf_ncomp
export PF_VERSION

PF_SRC_CACHE=${PF_SRC_CACHE:-$ROOT/out/src-cache}
# Release files stay in out/image. A dev-console build uses a sibling directory
# so its init, uInitrd, and SD image cannot replace the release artifacts.
# A dev firmware build uses out/image-devfw, or out/image-devconsole-devfw when
# the dev console is also on. Callers may set PF_GEN_OUT (tests use a temp directory).
pf_gen_caller_set=0
if [ -n "${PF_GEN_OUT:-}" ]; then
    pf_gen_caller_set=1
fi
# mutation-anchor: devfw-gen-out
if [ "$pf_gen_caller_set" = 0 ] && [ -n "${PF_FIRMWARE_DIR:-}" ]; then
    if [ "$PF_DEV_CONSOLE" = 1 ]; then
        PF_GEN_OUT=$ROOT/out/image-devconsole-devfw
    else
        PF_GEN_OUT=$ROOT/out/image-devfw
    fi
fi
# mutation-anchor: devfw-gen-out-end
if [ -n "${PF_GEN_OUT:-}" ]; then
    :
elif [ "$PF_DEV_CONSOLE" = 1 ]; then
    PF_GEN_OUT=$ROOT/out/image-devconsole
else
    PF_GEN_OUT=$ROOT/out/image
fi
PF_GEN_REQUESTED=$(pf_strip_slashes "$PF_GEN_OUT")
# mutation-anchor: symlink-gen-out
pf_refuse_symlink "$PF_GEN_REQUESTED"
# mutation-anchor: symlink-gen-out-end
# mutation-anchor: symlink-root-out
pf_refuse_symlink "$ROOT/out"
# mutation-anchor: symlink-root-out-end
# mutation-anchor: symlink-out-image
pf_refuse_symlink "$ROOT/out/image"
# mutation-anchor: symlink-out-image-end
# mutation-anchor: symlink-out-devconsole
pf_refuse_symlink "$ROOT/out/image-devconsole"
# mutation-anchor: symlink-out-devconsole-end
# mutation-anchor: symlink-out-devfw
pf_refuse_symlink "$ROOT/out/image-devfw"
# mutation-anchor: symlink-out-devfw-end
# mutation-anchor: symlink-out-devconsole-devfw
pf_refuse_symlink "$ROOT/out/image-devconsole-devfw"
# mutation-anchor: symlink-out-devconsole-devfw-end
PF_GEN_OUT=$(pf_canon "$PF_GEN_REQUESTED")
case "$PF_GEN_OUT" in
    "$ROOT" | "$ROOT"/*)
        _gr=${PF_GEN_OUT#"$ROOT"}
        _gr=${_gr#/}
        if [ -n "$_gr" ]; then
            PF_GEN_OUT=$ROOT/$_gr
        else
            PF_GEN_OUT=$ROOT
        fi
        ;;
esac
_pf_canon_image=$(pf_canon "$ROOT/out/image")
_pf_canon_devconsole=$(pf_canon "$ROOT/out/image-devconsole")
_pf_canon_devfw=$(pf_canon "$ROOT/out/image-devfw")
_pf_canon_devconsole_devfw=$(pf_canon "$ROOT/out/image-devconsole-devfw")
# Resolved-output refusals. A test sets PF_RESOLVE_CHECK_ONLY=1 to run only
# these checks and return. The hook does not write.
pf_apply_resolved_out() {
    # mutation-anchor: resolve-devfw-image
    if [ -n "${PF_FIRMWARE_DIR:-}" ] && [ "$PF_GEN_OUT" = "$_pf_canon_image" ]; then
        echo "dev firmware build must not resolve to out/image" >&2
        exit 1
    fi
    # mutation-anchor: resolve-devfw-image-end
    # mutation-anchor: resolve-devfw-devconsole
    if [ -n "${PF_FIRMWARE_DIR:-}" ] && [ "$PF_GEN_OUT" = "$_pf_canon_devconsole" ]; then
        echo "dev firmware build must not resolve to out/image-devconsole" >&2
        exit 1
    fi
    # mutation-anchor: resolve-devfw-devconsole-end
    # mutation-anchor: resolve-release-devfw
    if [ -z "${PF_FIRMWARE_DIR:-}" ] && [ "$PF_GEN_OUT" = "$_pf_canon_devfw" ]; then
        echo "release build must not resolve to out/image-devfw" >&2
        exit 1
    fi
    # mutation-anchor: resolve-release-devfw-end
    # mutation-anchor: resolve-release-devconsole-devfw
    if [ -z "${PF_FIRMWARE_DIR:-}" ] && [ "$PF_GEN_OUT" = "$_pf_canon_devconsole_devfw" ]; then
        echo "release build must not resolve to out/image-devconsole-devfw" >&2
        exit 1
    fi
    # mutation-anchor: resolve-release-devconsole-devfw-end
}
if [ "${PF_RESOLVE_CHECK_ONLY:-}" = 1 ]; then
    pf_apply_resolved_out
    return 0
fi
# mutation-anchor: gen-out-devconsole-image
if [ "$PF_DEV_CONSOLE" = 1 ] && [ "$PF_GEN_OUT" = "$ROOT/out/image" ]; then
    echo "dev console build must not write out/image" >&2
    exit 1
fi
# mutation-anchor: gen-out-devconsole-image-end
# mutation-anchor: gen-out-release-devconsole
if [ "$PF_DEV_CONSOLE" != 1 ] && [ "$PF_GEN_OUT" = "$ROOT/out/image-devconsole" ]; then
    echo "release build must not write out/image-devconsole" >&2
    exit 1
fi
# mutation-anchor: gen-out-release-devconsole-end
# mutation-anchor: gen-out-devfw-image
if [ -n "${PF_FIRMWARE_DIR:-}" ] && [ "$PF_GEN_OUT" = "$ROOT/out/image" ]; then
    echo "dev firmware build must not write out/image" >&2
    exit 1
fi
# mutation-anchor: gen-out-devfw-image-end
# mutation-anchor: gen-out-devfw-devconsole
if [ -n "${PF_FIRMWARE_DIR:-}" ] && [ "$PF_GEN_OUT" = "$ROOT/out/image-devconsole" ]; then
    echo "dev firmware build must not write out/image-devconsole" >&2
    exit 1
fi
# mutation-anchor: gen-out-devfw-devconsole-end
# mutation-anchor: gen-out-release-devfw
if [ -z "${PF_FIRMWARE_DIR:-}" ] && [ "$PF_GEN_OUT" = "$ROOT/out/image-devfw" ]; then
    echo "release build must not write out/image-devfw" >&2
    exit 1
fi
# mutation-anchor: gen-out-release-devfw-end
# mutation-anchor: gen-out-release-devconsole-devfw
if [ -z "${PF_FIRMWARE_DIR:-}" ] && [ "$PF_GEN_OUT" = "$ROOT/out/image-devconsole-devfw" ]; then
    echo "release build must not write out/image-devconsole-devfw" >&2
    exit 1
fi
# mutation-anchor: gen-out-release-devconsole-devfw-end
pf_apply_resolved_out
case "$PF_GEN_OUT" in
    "$ROOT"/*) PF_GEN_REL=${PF_GEN_OUT#"$ROOT"/} ;;
    *) PF_GEN_REL=$PF_GEN_OUT ;;
esac
export PF_SRC_CACHE PF_GEN_OUT PF_GEN_REL

image_dev_console_banner() {
    printf '%s\n' \
        '' \
        '========' \
        'DEV CONSOLE BUILD: root shell on USB serial. Not for release.' \
        '========' \
        '' >&2
}
if [ "$PF_DEV_CONSOLE" = 1 ]; then
    image_dev_console_banner
fi

image_firmware_banner() {
    printf '%s\n' \
        '' \
        '========' \
        'DEV FIRMWARE BUILD: contains vendor firmware. Never publish.' \
        '========' \
        '' >&2
}

# Copy manifest-named files into $1/p1/firmware. No-op unless PF_FIRMWARE_DIR
# is set. pack-boot.sh rebuilds p1 from scratch, so it must call this again
# after that rebuild or the SD image drops the files gen.sh already staged.
# $2 optional manifest (default image/firmware.sha256).
image_install_dev_firmware() {
    _idf_out=$1
    _idf_man=${2:-$ROOT/image/firmware.sha256}
    if [ -z "${PF_FIRMWARE_DIR:-}" ]; then
        return 0
    fi
    "$ROOT/tools/fw/check-firmware.sh" "$PF_FIRMWARE_DIR" "$_idf_out/firmware-report.txt"
    _idf_names=$(awk 'NF >= 2 && $1 ~ /^[0-9a-f]{64}$/ && !seen[$2]++ { print $2 }' \
        "$_idf_man")
    for _idf_name in $_idf_names; do
        # mutation-anchor: idf-name-path
        case "$_idf_name" in
            /* | *..*)
                echo "bad firmware name $_idf_name" >&2
                return 1
                ;;
        esac
        # mutation-anchor: idf-name-path-end
        _idf_src=$PF_FIRMWARE_DIR/$_idf_name
        if [ -f "$_idf_src" ]; then
            _idf_dest=$_idf_out/p1/firmware/$_idf_name
            mkdir -p "${_idf_dest%/*}"
            _idf_dir=${_idf_dest%/*}
            while [ "$_idf_dir" != "$_idf_out/p1" ] && [ -n "$_idf_dir" ]; do
                pf_populate_chmod 0755 "$_idf_dir"
                _idf_dir=${_idf_dir%/*}
            done
            cp "$_idf_src" "$_idf_dest"
            pf_populate_chmod 0644 "$_idf_dest"
        fi
    done
}
if [ -n "${PF_FIRMWARE_DIR:-}" ]; then
    image_firmware_banner
fi

KBUILD_BUILD_TIMESTAMP=$(date -u -d "@$SOURCE_DATE_EPOCH" '+%Y-%m-%d %H:%M:%S')
export KBUILD_BUILD_TIMESTAMP
export KBUILD_BUILD_USER=pf1007
export KBUILD_BUILD_HOST=pf1007
# scripts/build-version increments on every relink. A clean tree is #1.
export KBUILD_BUILD_VERSION=1
export USER=pf1007
export LOGNAME=pf1007

IMAGE_DOCKERFILE=$ROOT/docker/image.Dockerfile
IMAGE_TAG=$(cat "$IMAGE_DOCKERFILE" "$ROOT/docker/snapshot.sources" | sha256sum | awk '{print $1}')
IMAGE=pf1007-image-build:$IMAGE_TAG
export IMAGE IMAGE_TAG

# Clock and commit recorded by cached image steps. The kernel stores
# KBUILD_BUILD_TIMESTAMP. U-Boot and BusyBox store that same instant from
# SOURCE_DATE_EPOCH. PF_BUILD_SHA is part of the suffix so a step that
# embeds the commit cannot reuse an older stamp.
image_stamp_suffix() {
    printf '%s %s %s' "$SOURCE_DATE_EPOCH" "$KBUILD_BUILD_TIMESTAMP" "$PF_BUILD_SHA"
}

image_ensure() {
    if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
        docker build -t "$IMAGE" -f "$IMAGE_DOCKERFILE" "$ROOT/docker"
    fi
}

# Compile step. Network is off. The repository is mounted at /src.
image_docker() {
    image_ensure
    docker run --rm --network none -u "$(id -u):$(id -g)" \
        -e SOURCE_DATE_EPOCH="$SOURCE_DATE_EPOCH" \
        -e PF_BUILD_SHA="$PF_BUILD_SHA" \
        -e PF_BUILD_NUM="$PF_BUILD_NUM" \
        -e PF_VERSION="$PF_VERSION" \
        -e PF_NO_FIRMWARE="$PF_NO_FIRMWARE" \
        -e PF_DEV_CONSOLE="$PF_DEV_CONSOLE" \
        -e PF_DEV_CONSOLE_CONFIRM="${PF_DEV_CONSOLE_CONFIRM:-}" \
        -e PF_GEN_REL="$PF_GEN_REL" \
        -e PF_SILEAD="$PF_SILEAD" \
        -e PF_EMMC_TARGET="$PF_EMMC_TARGET" \
        -e PF_EMMC_BOOT0="$PF_EMMC_BOOT0" \
        -e KBUILD_BUILD_TIMESTAMP="$KBUILD_BUILD_TIMESTAMP" \
        -e KBUILD_BUILD_USER="$KBUILD_BUILD_USER" \
        -e KBUILD_BUILD_HOST="$KBUILD_BUILD_HOST" \
        -e KBUILD_BUILD_VERSION="$KBUILD_BUILD_VERSION" \
        -e USER=pf1007 -e LOGNAME=pf1007 \
        -e LC_ALL=C -e TZ=UTC -e HOME=/tmp \
        -e PYTHONHASHSEED=0 -e PYTHONDONTWRITEBYTECODE=1 \
        -v "$ROOT":/src -w /src \
        "$IMAGE" "$@"
}

# Hash file contents in LC_ALL=C path order. One argument per file.
hash_files() {
    _list=$(mktemp)
    printf '%s\n' "$@" | LC_ALL=C sort > "$_list"
    _hash=$(xargs cat < "$_list" | sha256sum | awk '{print $1}')
    rm -f "$_list"
    printf '%s\n' "$_hash"
}

# $1 lock name, $2 destination directory (created, one top-level stripped).
# Extra arguments are files hashed into the extract stamp.
extract_src() {
    name=$1
    dest=$2
    shift 2
    _lock=${PF_SOURCES_LOCK:-$ROOT/image/sources.lock}
    sum=$(awk -v n="$name" '$1 == n { print $3; exit }' "$_lock")
    url=$(awk -v n="$name" '$1 == n { print $2; exit }' "$_lock")
    tarball=$PF_SRC_CACHE/$name
    if [ -z "$sum" ] || [ -z "$url" ]; then
        echo "sources.lock has no entry $name" >&2
        exit 1
    fi
    if [ ! -f "$tarball" ]; then
        echo "missing $tarball (run image/fetch.sh)" >&2
        exit 1
    fi
    got=$(sha256sum "$tarball" | awk '{print $1}')
    # mutation-anchor: extract-sha
    if [ "$got" != "$sum" ]; then
        echo "sha256 mismatch for cached $name" >&2
        rm -f "$tarball"
        exit 1
    fi
    # mutation-anchor: extract-sha-end
    # shellcheck disable=SC2086
    # Local name: callers keep their own stamp variable across this call.
    src_stamp=$(cat "$tarball" "$@" | sha256sum | awk '{print $1}')
    if [ -f "$dest.stamp" ] && [ "$(cat "$dest.stamp")" = "$src_stamp" ] && [ -d "$dest" ]; then
        return 0
    fi
    rm -rf "$dest"
    mkdir -p "$dest"
    case "$url" in
        *.tar.xz) tar -xJf "$tarball" -C "$dest" --strip-components=1 ;;
        *.tar.bz2) tar -xjf "$tarball" -C "$dest" --strip-components=1 ;;
        *.tar.gz | *.tgz) tar -xzf "$tarball" -C "$dest" --strip-components=1 ;;
        *)
            echo "unknown archive suffix $url" >&2
            exit 1
            ;;
    esac
    printf '%s\n' "$src_stamp" > "$dest.stamp"
}

# Dry-run a patch with no fuzz. Fail when patch reports fuzz or an offset.
# $1 source tree, $2 patch file. Set APPLY=1 to apply after a clean dry-run.
apply_patch() {
    src=$1
    pf=$2
    apply=${3:-0}
    log=$(patch -d "$src" -p1 --dry-run -F0 --forward -i "$pf" 2>&1) || {
        printf '%s\n' "$log" >&2
        echo "patch dry-run failed: $pf" >&2
        exit 1
    }
    if printf '%s\n' "$log" | grep -E 'fuzz|offset|[Rr]ejected' >/dev/null; then
        printf '%s\n' "$log" >&2
        echo "patch needs fuzz or offset: $pf" >&2
        exit 1
    fi
    if [ "$apply" = 1 ]; then
        patch -d "$src" -p1 -F0 --forward -i "$pf" >/dev/null
    fi
}
