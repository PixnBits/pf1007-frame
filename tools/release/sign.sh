#!/bin/sh
# Build a pf1007 update manifest from three files and sign the slot-bound
# message for both slots. This script does not create a key and does not
# read the clock. A private-key path inside this repository is refused.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)

usage() {
    echo "usage: sign.sh --key KEY --version X.Y.Z --build N --min-from N --zimage PATH --dtb PATH --initrd PATH --out DIR [--sde N] [--issued-at N] [--keyset N] [--prev-build N] [--prev-issued-at N]" >&2
    echo "       sign.sh --keyset-sign --key BACKUP_KEY --keyset N --pub1 PUB.PEM --pub2 PUB.PEM --out DIR" >&2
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
issued=
ksline=
prev_build=
prev_issued=
pub1=
pub2=
mode=manifest
key_real=
PF_ISSUED_JUMP_MAX=63072000
PF_ISSUED_CEILING=4102444800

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
        --issued-at) issued=${2:?}; shift 2 ;;
        --keyset) ksline=${2:?}; shift 2 ;;
        --prev-build) prev_build=${2:?}; shift 2 ;;
        --prev-issued-at) prev_issued=${2:?}; shift 2 ;;
        --pub1) pub1=${2:?}; shift 2 ;;
        --pub2) pub2=${2:?}; shift 2 ;;
        --keyset-sign) mode=keyset; shift ;;
        *) usage ;;
    esac
done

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

# Canonical decimal, 0 .. 2^63-1. Length, then C byte order at 19 digits.
pf_sign_issued() {
    _v=$1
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
    if [ "$_n" -gt 19 ] || [ "$_v" = 0 ]; then
        return 1
    fi
    if [ "$_n" -eq 19 ]; then
        _first=$(printf '%s\n%s\n' "$_v" 9223372036854775807 | LC_ALL=C sort | head -n 1)
        if [ "$_first" != "$_v" ]; then
            return 1
        fi
    fi
    return 0
}

pf_sign_refuse_repo_key() {
    _key=$1
    root_real=$(readlink -f "$ROOT")
    case "$_key" in
        "$ROOT"|"$ROOT"/*|"$root_real"|"$root_real"/*)
            echo "refusing a key path inside the repository" >&2
            exit 1
            ;;
    esac
    if [ ! -f "$_key" ]; then
        echo "key is not a regular file" >&2
        exit 1
    fi
    key_real=$(readlink -f "$_key")
    case "$key_real" in
        "$ROOT"|"$ROOT"/*|"$root_real"|"$root_real"/*)
            echo "refusing a key path inside the repository" >&2
            exit 1
            ;;
    esac
}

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

pf_sign_raw() {
    _msg=$1
    _sig=$2
    if [ -n "${PF_SIGN_PASS:-}" ]; then
        openssl dgst -sha256 -sign "$key_real" -passin env:PF_SIGN_PASS -out "$_sig" "$_msg"
    else
        openssl dgst -sha256 -sign "$key_real" -out "$_sig" "$_msg"
    fi
    if ! pf_sign_low_s "$_sig"; then
        return 1
    fi
    _sz=$(wc -c < "$_sig" | tr -d ' ')
    if [ "$_sz" -lt 1 ] || [ "$_sz" -gt 80 ]; then
        echo "signature length $_sz is outside 1..80" >&2
        return 1
    fi
    return 0
}

pf_sign_selfcheck() {
    _pub=$1
    _msg=$2
    _sig=$3
    openssl dgst -sha256 -verify "$_pub" -signature "$_sig" "$_msg" >/dev/null
}

pf_sign_pub_from_key() {
    _dest=$1
    if [ -n "${PF_SIGN_PASS:-}" ]; then
        openssl pkey -in "$key_real" -passin env:PF_SIGN_PASS -pubout -out "$_dest"
    else
        openssl pkey -in "$key_real" -pubout -out "$_dest"
    fi
}

pf_sign_spki_b64() {
    _pem=$1
    _der=$(mktemp)
    openssl pkey -pubin -in "$_pem" -outform DER -out "$_der"
    openssl base64 -A -in "$_der"
    rm -f "$_der"
}

# Longer digit strings are larger. Same length uses C byte order.
pf_sign_greater() {
    _ga=$1
    _gb=$2
    _gla=${#_ga}
    _glb=${#_gb}
    if [ "$_gla" -gt "$_glb" ]; then
        return 0
    fi
    if [ "$_gla" -lt "$_glb" ]; then
        return 1
    fi
    _top=$(printf '%s\n%s\n' "$_ga" "$_gb" | LC_ALL=C sort | tail -n 1)
    [ "$_top" = "$_ga" ] && [ "$_ga" != "$_gb" ]
}

if [ "$mode" = keyset ]; then
    if [ -n "$version" ] || [ -n "$build" ] || [ -n "$min_from" ] || [ -n "$zimage" ] \
        || [ -n "$dtb" ] || [ -n "$initrd" ] || [ -n "$sde" ] || [ -n "$issued" ] \
        || [ -n "$prev_build" ] || [ -n "$prev_issued" ]; then
        usage
    fi
    if [ -z "$key" ] || [ -z "$ksline" ] || [ -z "$pub1" ] || [ -z "$pub2" ] || [ -z "$out" ]; then
        usage
    fi
    if ! pf_sign_u32 "$ksline" 1 || [ "$ksline" = 4294967295 ]; then
        echo "bad keyset" >&2
        exit 1
    fi
    pf_sign_refuse_repo_key "$key"
    b1=$(pf_sign_spki_b64 "$pub1")
    b2=$(pf_sign_spki_b64 "$pub2")
    if [ "$b1" = "$b2" ]; then
        echo "key1 and key2 must be distinct" >&2
        exit 1
    fi
    mkdir -p "$out"
    ktxt=$out/update-keyset.txt
    ksig=$out/update-keyset.sig
    {
        printf '%s\n' "pf1007-keyset-v1"
        printf '%s\n' "keyset=$ksline"
        printf '%s\n' "key1=$b1"
        printf '%s\n' "key2=$b2"
    } > "$ktxt"
    kmsg=$(mktemp)
    kpub=$(mktemp)
    {
        printf '%s\n' "PF1007-KEYSET-V1"
        cat "$ktxt"
    } > "$kmsg"
    if ! pf_sign_raw "$kmsg" "$ksig"; then
        echo "could not sign the key-set object" >&2
        rm -f "$ksig" "$ktxt" "$kmsg" "$kpub"
        exit 1
    fi
    pf_sign_pub_from_key "$kpub"
    if ! pf_sign_selfcheck "$kpub" "$kmsg" "$ksig"; then
        echo "key-set signature did not verify" >&2
        rm -f "$ksig" "$ktxt" "$kmsg" "$kpub"
        exit 1
    fi
    sha256sum "$ktxt" "$ksig"
    rm -f "$kmsg" "$kpub"
    echo "signed $ktxt"
    exit 0
fi

if [ -z "$key" ] || [ -z "$version" ] || [ -z "$build" ] || [ -z "$min_from" ] \
    || [ -z "$zimage" ] || [ -z "$dtb" ] || [ -z "$initrd" ] || [ -z "$out" ] \
    || [ -n "$pub1" ] || [ -n "$pub2" ]; then
    usage
fi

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
    if [ "${#sde}" -gt 10 ]; then
        echo "sde must be at most 10 digits" >&2
        exit 1
    fi
fi
if [ -z "$issued" ]; then
    if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
        issued=$SOURCE_DATE_EPOCH
    else
        echo "issued_at is required" >&2
        exit 1
    fi
fi
if ! pf_sign_issued "$issued"; then
    echo "bad issued_at" >&2
    exit 1
fi
if pf_sign_greater "$issued" "$PF_ISSUED_CEILING"; then
    echo "issued_at is above the year-2100 ceiling" >&2
    exit 1
fi
if [ -n "$prev_issued" ]; then
    if ! pf_sign_issued "$prev_issued" && [ "$prev_issued" != 0 ]; then
        echo "bad prev-issued-at" >&2
        exit 1
    fi
    if [ "$prev_issued" != 0 ]; then
        _cap=$(BC_LINE_LENGTH=0 bc << EOF
$prev_issued + $PF_ISSUED_JUMP_MAX
EOF
)
        _cap=$(printf '%s' "$_cap" | tr -d '[:space:]')
        if pf_sign_greater "$issued" "$_cap"; then
            echo "issued_at jumps more than two years" >&2
            exit 1
        fi
    fi
fi
if [ -n "$ksline" ]; then
    if ! pf_sign_u32 "$ksline" 1 || [ "$ksline" = 4294967295 ]; then
        echo "bad keyset" >&2
        exit 1
    fi
fi
if [ -n "$prev_build" ]; then
    if ! pf_sign_u32 "$prev_build" 0; then
        echo "bad prev-build" >&2
        exit 1
    fi
    _over=$(BC_LINE_LENGTH=0 bc << EOF
$build - $prev_build > 10000
EOF
)
    if [ "$_over" = 1 ]; then
        echo "build jumps more than 10000" >&2
        exit 1
    fi
fi

pf_sign_refuse_repo_key "$key"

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
siga=$out/update-manifest.a.sig
sigb=$out/update-manifest.b.sig
msga=$(mktemp)
msgb=$(mktemp)
pub=$(mktemp)
{
    printf '%s\n' "pf1007-update=1"
    printf '%s\n' "board=pf1007"
    printf '%s\n' "version=$version"
    printf '%s\n' "build=$build"
    printf '%s\n' "issued_at=$issued"
    if [ -n "$sde" ]; then
        printf '%s\n' "sde=$sde"
    fi
    printf '%s\n' "min_from=$min_from"
    printf '%s\n' "tag=v$version"
    if [ -n "$ksline" ]; then
        printf '%s\n' "keyset=$ksline"
    fi
    printf '%s\n' "file zImage $z_hex $z_sz pf1007-b${build}-zImage"
    printf '%s\n' "file sun8i-a33-pf1007-emmc.dtb $d_hex $d_sz pf1007-b${build}-sun8i-a33-pf1007-emmc.dtb"
    printf '%s\n' "file uInitrd $i_hex $i_sz pf1007-b${build}-uInitrd"
} > "$man"
{
    printf '%s\n' "PF1007-UPDATE-V2"
    printf '%s\n' "slot=a"
    cat "$man"
} > "$msga"
{
    printf '%s\n' "PF1007-UPDATE-V2"
    printf '%s\n' "slot=b"
    cat "$man"
} > "$msgb"
if ! pf_sign_raw "$msga" "$siga" || ! pf_sign_raw "$msgb" "$sigb"; then
    echo "could not sign the manifest" >&2
    rm -f "$siga" "$sigb" "$msga" "$msgb" "$pub"
    exit 1
fi
pf_sign_pub_from_key "$pub"
# mutation-anchor: sign-self-verify-slots
if ! pf_sign_selfcheck "$pub" "$msga" "$siga" || ! pf_sign_selfcheck "$pub" "$msgb" "$sigb"; then
    echo "signature did not verify" >&2
    rm -f "$siga" "$sigb" "$pub" "$msga" "$msgb"
    exit 1
fi
# mutation-anchor: sign-self-verify-slots-end
sha256sum "$man" "$siga" "$sigb"
rm -f "$msga" "$msgb" "$pub"
echo "signed $man"
