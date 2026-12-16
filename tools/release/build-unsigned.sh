#!/bin/sh
# Build the unsigned pf1007 release asset set. CI and the maintainer
# desktop run this same script. It does not sign and does not read a key.
set -eu
# dash and bash both support pipefail; keep the script POSIX otherwise.
# shellcheck disable=SC3040
set -o pipefail
ROOT=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
umask 022

usage() {
    echo "usage: build-unsigned.sh [--version X.Y.Z] [--build N] [--out DIR] [--dry-run]" >&2
    echo "       defaults: --version 1.0.0 --build 1 --out out/release-unsigned" >&2
    exit 2
}

version=1.0.0
build=1
out=$ROOT/out/release-unsigned
dry=0

while [ $# -gt 0 ]; do
    case "$1" in
        --version)
            [ $# -ge 2 ] || usage
            version=$2
            shift 2
            ;;
        --build)
            [ $# -ge 2 ] || usage
            build=$2
            shift 2
            ;;
        --out)
            [ $# -ge 2 ] || usage
            out=$2
            shift 2
            ;;
        --dry-run)
            dry=1
            shift
            ;;
        -h|--help)
            usage
            ;;
        *)
            usage
            ;;
    esac
done

if [ -n "${PF_DEV_CONSOLE+x}" ]; then
    echo "PF_DEV_CONSOLE must be unset for a release build" >&2
    exit 1
fi
if [ -n "${PF_DEV_CONSOLE_CONFIRM+x}" ]; then
    echo "PF_DEV_CONSOLE must be unset for a release build" >&2
    exit 1
fi
if [ -n "${PF_FIRMWARE_DIR+x}" ]; then
    echo "refusing vendor firmware: PF_FIRMWARE_DIR is set" >&2
    exit 1
fi
if [ -n "${PF_FIRMWARE_CONFIRM+x}" ]; then
    echo "refusing vendor firmware: PF_FIRMWARE_CONFIRM is set" >&2
    exit 1
fi
if [ -n "${PF_NO_FIRMWARE+x}" ] && [ "$PF_NO_FIRMWARE" != 1 ]; then
    echo "PF_NO_FIRMWARE=1 is the only mode" >&2
    exit 1
fi

pf_rel_version() {
    _v=$1
    case "$_v" in
        ""|.*|*.|*..*|*[!0-9.]*) return 1 ;;
    esac
    case "$_v" in
        *.*) ;;
        *) return 1 ;;
    esac
    _rest=$_v
    _ncomp=0
    while [ -n "$_rest" ]; do
        _comp=${_rest%%.*}
        case "$_rest" in
            *.*) _rest=${_rest#*.} ;;
            *) _rest= ;;
        esac
        _ncomp=$((_ncomp + 1))
        if [ "$_ncomp" -gt 4 ]; then
            return 1
        fi
        case "$_comp" in
            ""|*[!0-9]*) return 1 ;;
            0*)
                if [ "$_comp" != 0 ]; then
                    return 1
                fi
                ;;
        esac
    done
    if [ "$_ncomp" -lt 2 ]; then
        return 1
    fi
    return 0
}

pf_rel_build() {
    _v=$1
    _n=${#_v}
    case "$_v" in
        ""|*[!0-9]*) return 1 ;;
    esac
    case "$_v" in
        0*)
            return 1
            ;;
    esac
    if [ "$_n" -gt 10 ]; then
        return 1
    fi
    if [ "$_v" = 4294967295 ]; then
        return 1
    fi
    if [ "$_n" -eq 10 ]; then
        _last=$(printf '%s\n%s\n' "$_v" 4294967294 | LC_ALL=C sort | awk 'END { print }')
        if [ "$_last" != 4294967294 ]; then
            return 1
        fi
    fi
    return 0
}

if ! pf_rel_version "$version"; then
    echo "version must be a dotted version" >&2
    exit 1
fi
if ! pf_rel_build "$build"; then
    echo "build must be a decimal integer from 1 through 4294967294" >&2
    exit 1
fi

out=$(realpath -m "$out")
if [ "$out" = / ] || [ "$out" = "$ROOT" ]; then
    echo "refusing --out $out" >&2
    exit 1
fi

echo "version=$version"
echo "build=$build"
echo "out=$out"
if [ -n "${PF_SRC_CACHE+x}" ]; then
    echo "PF_SRC_CACHE=$PF_SRC_CACHE"
else
    echo "PF_SRC_CACHE=$ROOT/out/src-cache"
fi

if [ "$dry" = 1 ]; then
    exit 0
fi

export PF_NO_FIRMWARE=1
export PF_VERSION="$version"
export PF_BUILD_NUM="$build"

env -u PF_DEV_CONSOLE -u PF_DEV_CONSOLE_CONFIRM -u PF_FIRMWARE_DIR \
    -u PF_FIRMWARE_CONFIRM -u PF_GEN_OUT -u PF_GEN_REL \
    PF_NO_FIRMWARE=1 PF_VERSION="$version" PF_BUILD_NUM="$build" \
    make -C "$ROOT" image-sd

img=$ROOT/out/image
for f in pf1007-sd.img zImage sun8i-a33-pf1007-emmc.dtb uInitrd; do
    if [ ! -f "$img/$f" ]; then
        echo "missing $img/$f" >&2
        exit 1
    fi
    if [ -L "$img/$f" ]; then
        echo "refuse symlink $img/$f" >&2
        exit 1
    fi
done

rm -rf "$out"
mkdir -p "$out"
cp -f "$img/pf1007-sd.img" "$out/pf1007-sd.img"
cp -f "$img/zImage" "$out/zImage"
cp -f "$img/sun8i-a33-pf1007-emmc.dtb" "$out/sun8i-a33-pf1007-emmc.dtb"
cp -f "$img/uInitrd" "$out/uInitrd"
chmod 0644 "$out/pf1007-sd.img" "$out/zImage" \
    "$out/sun8i-a33-pf1007-emmc.dtb" "$out/uInitrd"
(
    cd "$out"
    sha256sum pf1007-sd.img zImage sun8i-a33-pf1007-emmc.dtb uInitrd > SHA256SUMS
)
chmod 0644 "$out/SHA256SUMS"
echo "unsigned assets in $out"
