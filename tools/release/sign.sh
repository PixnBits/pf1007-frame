#!/bin/sh
# Build a pf1007 update manifest from three files and sign those exact bytes.
# This script does not create a key. A key path inside this repository is refused.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)

usage() {
    echo "usage: sign.sh --key KEY --version X.Y.Z --build N --min-from N --zimage PATH --dtb PATH --initrd PATH --out DIR [--sde N]" >&2
    exit 2
}

key=
version=
build=
min_from=
zimage=
dtb=
initrd=
out=
sde=

while [ $# -gt 0 ]; do
    case "$1" in
        --key) key=${2:?}; shift 2 ;;
        --version) version=${2:?}; shift 2 ;;
        --build) build=${2:?}; shift 2 ;;
        --min-from) min_from=${2:?}; shift 2 ;;
        --zimage) zimage=${2:?}; shift 2 ;;
        --dtb) dtb=${2:?}; shift 2 ;;
        --initrd) initrd=${2:?}; shift 2 ;;
        --out) out=${2:?}; shift 2 ;;
        --sde) sde=${2:?}; shift 2 ;;
        *) usage ;;
    esac
done

if [ -z "$key" ] || [ -z "$version" ] || [ -z "$build" ] || [ -z "$min_from" ] \
    || [ -z "$zimage" ] || [ -z "$dtb" ] || [ -z "$initrd" ] || [ -z "$out" ]; then
    usage
fi

pf_sign_version() {
    _v=$1
    _n=${#_v}
    if [ "$_n" -lt 1 ] || [ "$_n" -gt 32 ]; then
        return 1
    fi
    case "$_v" in
        *[!0-9.]*|.*|*.|*..*) return 1 ;;
    esac
    return 0
}

pf_sign_u32() {
    _v=$1
    _min=$2
    _n=${#_v}
    case "$_v" in
        ""|*[!0-9]*) return 1 ;;
    esac
    case "$_v" in
        0*)
            if [ "$_v" != 0 ]; then
                return 1
            fi
            ;;
    esac
    if [ "$_n" -gt 10 ]; then
        return 1
    fi
    if [ "$_n" -eq 10 ]; then
        _first=$(printf '%s\n%s\n' "$_v" 4294967295 | LC_ALL=C sort | head -n 1)
        if [ "$_first" != "$_v" ]; then
            return 1
        fi
    fi
    if [ "$_min" -eq 1 ] && [ "$_v" = 0 ]; then
        return 1
    fi
    return 0
}

if ! pf_sign_version "$version"; then
    echo "bad version" >&2
    exit 1
fi
if ! pf_sign_u32 "$build" 1; then
    echo "bad build" >&2
    exit 1
fi
if ! pf_sign_u32 "$min_from" 0; then
    echo "bad min-from" >&2
    exit 1
fi
if [ -n "$sde" ]; then
    case "$sde" in
        ""|*[!0-9]*) echo "bad sde" >&2; exit 1 ;;
    esac
    case "$sde" in
        0*)
            if [ "$sde" != 0 ]; then
                echo "bad sde" >&2
                exit 1
            fi
            ;;
    esac
fi

root_real=$(readlink -f "$ROOT")
case "$key" in
    "$ROOT"|"$ROOT"/*|"$root_real"|"$root_real"/*)
        echo "refusing a key path inside the repository" >&2
        exit 1
        ;;
esac
if [ ! -f "$key" ]; then
    echo "key is not a regular file" >&2
    exit 1
fi
key_real=$(readlink -f "$key")
case "$key_real" in
    "$ROOT"|"$ROOT"/*|"$root_real"|"$root_real"/*)
        echo "refusing a key path inside the repository" >&2
        exit 1
        ;;
esac

pf_sign_file() {
    _path=$1
    _sz=$(wc -c < "$_path" | tr -d ' ')
    if [ "$_sz" -lt 1 ] || [ "$_sz" -gt 50331648 ]; then
        echo "size out of range: $_path" >&2
        exit 1
    fi
    _hex=$(sha256sum "$_path" | awk '{print $1}')
    printf '%s %s\n' "$_hex" "$_sz"
}

z_meta=$(pf_sign_file "$zimage")
d_meta=$(pf_sign_file "$dtb")
i_meta=$(pf_sign_file "$initrd")
z_hex=${z_meta%% *}
z_sz=${z_meta##* }
d_hex=${d_meta%% *}
d_sz=${d_meta##* }
i_hex=${i_meta%% *}
i_sz=${i_meta##* }
total=$((z_sz + d_sz + i_sz))
if [ "$total" -gt 100663296 ]; then
    echo "files exceed 96 MiB" >&2
    exit 1
fi

mkdir -p "$out"
man=$out/update-manifest.txt
sig=$out/update-manifest.sig
{
    printf '%s\n' "pf1007-update=1"
    printf '%s\n' "board=pf1007"
    printf '%s\n' "version=$version"
    printf '%s\n' "build=$build"
    if [ -n "$sde" ]; then
        printf '%s\n' "sde=$sde"
    fi
    printf '%s\n' "min_from=$min_from"
    printf '%s\n' "tag=v$version"
    printf '%s\n' "file zImage $z_hex $z_sz pf1007-b${build}-zImage"
    printf '%s\n' "file sun8i-a33-pf1007-emmc.dtb $d_hex $d_sz pf1007-b${build}-sun8i-a33-pf1007-emmc.dtb"
    printf '%s\n' "file uInitrd $i_hex $i_sz pf1007-b${build}-uInitrd"
} > "$man"

openssl dgst -sha256 -sign "$key_real" -out "$sig" "$man"
sig_sz=$(wc -c < "$sig" | tr -d ' ')
if [ "$sig_sz" -lt 1 ] || [ "$sig_sz" -gt 80 ]; then
    echo "signature length $sig_sz is outside 1..80" >&2
    rm -f "$sig"
    exit 1
fi
echo "signed $man"
