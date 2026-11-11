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
# 4294967295 would pin the floor so no later build can install.
if [ "$build" = 4294967295 ]; then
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

# P-256 order. A high S is replaced with n-s and re-encoded as minimal DER.
PF_P256_N=FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
PF_P256_HALF=7FFFFFFF800000007FFFFFFFFFFFFFFFDE737D56D38BCF4279DCE5617E3192A8

pf_sign_emit_dec() {
    _o=$(printf '%03o' "$1")
    printf "\\${_o}"
}

pf_sign_emit_hex() {
    _h=$(printf '%s' "$1" | tr 'a-f' 'A-F')
    while [ -n "$_h" ]; do
        _b=${_h%${_h#??}}
        _h=${_h#??}
        pf_sign_emit_dec "$((0x$_b))"
    done
}

# $1 is the integer value in hex, without a DER sign pad. Writes one INTEGER.
pf_sign_encode_int() {
    _h=$(printf '%s' "$1" | tr 'a-f' 'A-F' | tr -cd '0-9A-F')
    if [ -z "$_h" ]; then
        echo "empty integer" >&2
        return 1
    fi
    while [ "${#_h}" -gt 2 ]; do
        case "$_h" in
            00*) _h=${_h#00} ;;
            *) break ;;
        esac
    done
    if [ $((${#_h} % 2)) -eq 1 ]; then
        _h=0$_h
    fi
    _b0=${_h%${_h#??}}
    case "$_b0" in
        8*|9*|A*|B*|C*|D*|E*|F*) _h=00$_h ;;
    esac
    _len=$((${#_h} / 2))
    if [ "$_len" -ge 128 ]; then
        echo "integer too long" >&2
        return 1
    fi
    pf_sign_emit_dec 2
    pf_sign_emit_dec "$_len"
    pf_sign_emit_hex "$_h"
}

# Rewrite the signature as SEQUENCE { INTEGER r, INTEGER s } with low S.
pf_sign_low_s() {
    _sig=$1
    _parse=$(openssl asn1parse -inform DER -in "$_sig") || return 1
    _ints=$(printf '%s\n' "$_parse" | awk '
        /prim: *INTEGER/ {
            line = $0
            sub(/^.*:/, "", line)
            gsub(/[^0-9A-Fa-f]/, "", line)
            if (line != "") print toupper(line)
        }')
    _r=$(printf '%s\n' "$_ints" | sed -n '1p')
    _s=$(printf '%s\n' "$_ints" | sed -n '2p')
    _nlines=$(printf '%s\n' "$_ints" | grep -c .)
    if [ "$_nlines" -ne 2 ] || [ -z "$_r" ] || [ -z "$_s" ]; then
        echo "signature is not one ECDSA sequence" >&2
        return 1
    fi
    _hi=$(BC_LINE_LENGTH=0 bc << EOF
ibase=16
$_s > $PF_P256_HALF
EOF
)
    if [ "$_hi" = 1 ]; then
        _s=$(BC_LINE_LENGTH=0 bc << EOF
obase=16
ibase=16
$PF_P256_N - $_s
EOF
)
        _s=$(printf '%s' "$_s" | tr -d '[:space:]\\')
    fi
    _rder=$(mktemp)
    _sder=$(mktemp)
    _out=$(mktemp)
    if ! pf_sign_encode_int "$_r" > "$_rder"; then
        rm -f "$_rder" "$_sder" "$_out"
        return 1
    fi
    if ! pf_sign_encode_int "$_s" > "$_sder"; then
        rm -f "$_rder" "$_sder" "$_out"
        return 1
    fi
    _clen=$(( $(wc -c < "$_rder" | tr -d ' ') + $(wc -c < "$_sder" | tr -d ' ') ))
    {
        pf_sign_emit_dec 48
        if [ "$_clen" -ge 128 ]; then
            pf_sign_emit_dec 129
        fi
        pf_sign_emit_dec "$_clen"
        cat "$_rder" "$_sder"
    } > "$_out"
    rm -f "$_rder" "$_sder"
    cat "$_out" > "$_sig"
    rm -f "$_out"
}

if [ -n "${PF_SIGN_PASS:-}" ]; then
    openssl dgst -sha256 -sign "$key_real" -passin env:PF_SIGN_PASS -out "$sig" "$man"
else
    openssl dgst -sha256 -sign "$key_real" -out "$sig" "$man"
fi
if ! pf_sign_low_s "$sig"; then
    echo "could not normalise the signature" >&2
    rm -f "$sig"
    exit 1
fi
sig_sz=$(wc -c < "$sig" | tr -d ' ')
if [ "$sig_sz" -lt 1 ] || [ "$sig_sz" -gt 80 ]; then
    echo "signature length $sig_sz is outside 1..80" >&2
    rm -f "$sig"
    exit 1
fi
pub=$(mktemp)
if [ -n "${PF_SIGN_PASS:-}" ]; then
    openssl pkey -in "$key_real" -passin env:PF_SIGN_PASS -pubout -out "$pub"
else
    openssl pkey -in "$key_real" -pubout -out "$pub"
fi
if ! openssl dgst -sha256 -verify "$pub" -signature "$sig" "$man" >/dev/null; then
    echo "signature did not verify" >&2
    rm -f "$sig" "$pub"
    exit 1
fi
rm -f "$pub"
echo "signed $man"
