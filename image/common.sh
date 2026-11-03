#!/bin/sh
# Shared setup for the PF1007 image build. Source this; do not execute it.
# Callers set ROOT to the repository root first.
set -eu

: "${ROOT:?ROOT is not set}"
cd "$ROOT"

# Release builds ship no vendor firmware. Unset means 1. Any other value is refused.
case "${PF_NO_FIRMWARE:-1}" in
    1) PF_NO_FIRMWARE=1 ;;
    *)
        echo "PF_NO_FIRMWARE=1 is the only mode" >&2
        exit 1
        ;;
esac
export PF_NO_FIRMWARE

# USB serial root shell. Unset means 0. The generated init has no getty then.
case "${PF_DEV_CONSOLE:-0}" in
    0|1) PF_DEV_CONSOLE=${PF_DEV_CONSOLE:-0} ;;
    *)
        echo "PF_DEV_CONSOLE must be 0 or 1" >&2
        exit 1
        ;;
esac
export PF_DEV_CONSOLE

# Touch controller. The committed fragment says =y. m is the #63 module build.
case "${PF_SILEAD:-y}" in
    y|m) PF_SILEAD=${PF_SILEAD:-y} ;;
    *)
        echo "PF_SILEAD must be y or m" >&2
        exit 1
        ;;
esac
export PF_SILEAD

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

PF_SRC_CACHE=${PF_SRC_CACHE:-$ROOT/out/src-cache}
PF_GEN_OUT=${PF_GEN_OUT:-$ROOT/out/image}
export PF_SRC_CACHE PF_GEN_OUT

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
        -e PF_NO_FIRMWARE="$PF_NO_FIRMWARE" \
        -e PF_DEV_CONSOLE="$PF_DEV_CONSOLE" \
        -e PF_SILEAD="$PF_SILEAD" \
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
    sum=$(awk -v n="$name" '$1 == n { print $3; exit }' "$ROOT/image/sources.lock")
    url=$(awk -v n="$name" '$1 == n { print $2; exit }' "$ROOT/image/sources.lock")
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
    if [ "$got" != "$sum" ]; then
        echo "sha256 mismatch for cached $name" >&2
        rm -f "$tarball"
        exit 1
    fi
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

# Refuse vendor firmware filenames anywhere under $1 (a directory of build outputs).
# The only exception is the two out-of-tree modules at
# $ROOT/out/image/modules/aic8800_{bsp,fdrv}.ko. A copy anywhere else is refused.
image_assert_no_firmware() {
    root=$1
    bad=$(mktemp)
    find "$root" -type f \( \
        -name '*.fw' -o -name '*8800*' -o -name '*aic_userconfig*' -o -name 'fmacfw*' \
        \) -print > "$bad" 2>/dev/null || true
    find "$root" -type f -name '*.bin' -path '*/firmware/*' -print >> "$bad" 2>/dev/null || true
    find "$root" -type f -path '*/silead/*' -print >> "$bad" 2>/dev/null || true
    filtered=$(mktemp)
    while IFS= read -r f; do
        [ -n "$f" ] || continue
        case "$f" in
            "$ROOT/out/image/modules/aic8800_bsp.ko"|"$ROOT/out/image/modules/aic8800_fdrv.ko")
                continue
                ;;
        esac
        printf '%s\n' "$f" >> "$filtered"
    done < "$bad"
    rm -f "$bad"
    if [ -s "$filtered" ]; then
        echo "firmware file in $root" >&2
        cat "$filtered" >&2
        rm -f "$filtered"
        exit 1
    fi
    rm -f "$filtered"
}

# Print cpio-list lines that install firmware or the upstream driver tree.
# The two AIC8800 modules are allowed. Returns 1 when anything else matches.
image_cpio_forbidden_lines() {
    list=$1
    tmp=$(mktemp)
    grep -E '\.fw|aic_userconfig|fmacfw|/silead/|/fw/|driver_fw/fw|third_party/aic8800' \
        "$list" > "$tmp" || true
    grep -E '8800|\.ko( |$)' "$list" | grep -v -E \
        '^file /lib/modules/aic8800_(bsp|fdrv)\.ko ([^ ]*/)?modules/aic8800_(bsp|fdrv)\.ko 644 0 0$' \
        >> "$tmp" || true
    if [ -s "$tmp" ]; then
        cat "$tmp" >&2
        rm -f "$tmp"
        return 1
    fi
    rm -f "$tmp"
    return 0
}
