#!/bin/sh
# Build a pf1007 update manifest from three files and sign the slot-bound
# message for both slots. This script does not create a key and does not
# read the clock. A private-key path inside this repository is refused.
# --pkcs11 signs through the OpenSSL pkcs11 provider. The PIN is PF_SIGN_PIN
# only. sign.sh writes it on a tmpfs, unlinks the name, passes the inode
# as /proc/self/fd/N, and unsets PF_SIGN_PIN so children do not inherit it.
# It does not leave a named PIN file on persistent disk.
# --normalize-sig rewrites raw r||s or DER to low-S DER. It is a format
# helper, not part of the release ceremony.
# PF_SIGN_PKCS11_SIGN_HELPER, when set, replaces the token openssl sign: helper MSG SIG.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_PKCS11_PROVIDER=/usr/lib/x86_64-linux-gnu/ossl-modules/pkcs11.so

usage() {
    echo "usage: sign.sh --key KEY --version X.Y.Z --build N --min-from N --zimage PATH --dtb PATH --initrd PATH --out DIR [--sde N] [--issued-at N] [--keyset N] [--prev-build N] [--prev-issued-at N]" >&2
    echo "       sign.sh --pkcs11 URI --pub PUB.PEM [--module PATH] --version X.Y.Z --build N --min-from N --zimage PATH --dtb PATH --initrd PATH --out DIR [--sde N] [--issued-at N] [--keyset N] [--prev-build N] [--prev-issued-at N]" >&2
    echo "       sign.sh --keyset-sign --key BACKUP_KEY --keyset N --pub1 PUB.PEM --pub2 PUB.PEM --out DIR" >&2
    echo "       sign.sh --keyset-sign --pkcs11 URI --pub PUB.PEM [--module PATH] --keyset N --pub1 PUB.PEM --pub2 PUB.PEM --out DIR" >&2
    echo "       sign.sh --normalize-sig IN OUT" >&2
    echo "       --key and --pkcs11 are mutually exclusive. --pub is required with --pkcs11." >&2
    echo "       The PKCS#11 PIN is PF_SIGN_PIN. It is not a flag. --module defaults to PF_SIGN_PKCS11_MODULE or /usr/lib/x86_64-linux-gnu/libykcs11.so." >&2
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
pkcs11=
pub_arg=
module=
pub_real=
use_pkcs11=0
norm_in=
norm_out=
pf_pkcs11_pin=
pf_pkcs11_conf=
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
        --keyset-sign)
            if [ "$mode" != manifest ]; then
                usage
            fi
            mode=keyset
            shift
            ;;
        --pkcs11) pkcs11=${2:?}; use_pkcs11=1; shift 2 ;;
        --pub) pub_arg=${2:?}; shift 2 ;;
        --module) module=${2:?}; shift 2 ;;
        --normalize-sig)
            if [ "$mode" != manifest ]; then
                usage
            fi
            if [ $# -lt 3 ]; then
                usage
            fi
            norm_in=$2
            norm_out=$3
            shift 3
            mode=normalize
            ;;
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
    _out=$(mktemp)
    if ! pf_sign_write_seq "$_r" "$_s" "$_out"; then
        rm -f "$_out"
        return 1
    fi
    cat "$_out" > "$_sig"
    rm -f "$_out"
}

# SEQUENCE { INTEGER r, INTEGER s }. r and s are hex magnitudes.
pf_sign_write_seq() {
    _r=$1
    _s=$2
    _dest=$3
    _rder=$(mktemp)
    _sder=$(mktemp)
    if ! pf_sign_encode_int "$_r" > "$_rder"; then
        rm -f "$_rder" "$_sder"
        return 1
    fi
    if ! pf_sign_encode_int "$_s" > "$_sder"; then
        rm -f "$_rder" "$_sder"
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
    } > "$_dest"
    rm -f "$_rder" "$_sder"
}

# One SEQUENCE of two INTEGERs that consumes the whole file.
pf_sign_is_der_seq() {
    _sig=$1
    _parse=$(openssl asn1parse -inform DER -in "$_sig" 2>/dev/null) || return 1
    _sz=$(wc -c < "$_sig" | tr -d '[:space:]')
    printf '%s\n' "$_parse" | awk -v sz="$_sz" '
        BEGIN { seq = 0; ints = 0; other = 0; total = -1 }
        {
            if ($0 ~ /:d=0[ \t]+hl=[0-9]+[ \t]+l=[ \t]*[0-9]+[ \t]+cons:[ \t]+SEQUENCE[ \t]*$/) {
                seq++
                hl = 0
                l = 0
                rest = $0
                if (match(rest, /hl=[0-9]+/)) {
                    hl = substr(rest, RSTART + 3, RLENGTH - 3) + 0
                    sub(/hl=[0-9]+/, "", rest)
                }
                if (match(rest, /l=[ \t]*[0-9]+/)) {
                    lstr = substr(rest, RSTART, RLENGTH)
                    gsub(/[^0-9]/, "", lstr)
                    l = lstr + 0
                }
                total = hl + l
            } else if ($0 ~ /:d=1[ \t]+hl=[0-9]+[ \t]+l=[ \t]*[0-9]+[ \t]+prim:[ \t]+INTEGER/) {
                ints++
            } else {
                other++
            }
        }
        END {
            if (seq == 1 && ints == 2 && other == 0 && total == sz + 0) exit 0
            exit 1
        }
    ' && return 0
    return 1
}

# In-place: 32-byte r followed by 32-byte s, big-endian.
pf_sign_raw_rs_to_der() {
    _sig=$1
    _hex=$(od -An -tx1 "$_sig" | tr -d '[:space:]' | tr 'a-f' 'A-F')
    if [ "${#_hex}" -ne 128 ]; then
        echo "raw signature is not 64 bytes" >&2
        return 1
    fi
    _r=$(printf '%s' "$_hex" | cut -c 1-64)
    _s=$(printf '%s' "$_hex" | cut -c 65-128)
    _der=$(mktemp)
    if ! pf_sign_write_seq "$_r" "$_s" "$_der"; then
        rm -f "$_der"
        return 1
    fi
    cat "$_der" > "$_sig"
    rm -f "$_der"
}

# DER, or exactly 64 bytes of raw r||s, then low-S and the 1..80 cap.
pf_sign_normalize_file() {
    _sig=$1
    if pf_sign_is_der_seq "$_sig"; then
        :
    else
        _sz=$(wc -c < "$_sig" | tr -d '[:space:]')
        if [ "$_sz" != 64 ]; then
            echo "signature is not DER ECDSA or 64-byte raw r||s" >&2
            return 1
        fi
        pf_sign_raw_rs_to_der "$_sig" || return 1
    fi
    pf_sign_low_s "$_sig" || return 1
    _sz=$(wc -c < "$_sig" | tr -d '[:space:]')
    if [ "$_sz" -lt 1 ] || [ "$_sz" -gt 80 ]; then
        echo "signature length $_sz is outside 1..80" >&2
        return 1
    fi
    return 0
}

# Close the PIN and conf descriptors and drop this process's tmpfs directory.
# Safe to run twice. exec redirections do not set close-on-exec; openssl
# inherits fd 8 and fd 9 and reads them through /proc/self/fd/N.
pf_sign_pkcs11_cleanup() {
    exec 8<&- 2>/dev/null || true
    exec 9<&- 2>/dev/null || true
    if [ -n "${pf_pkcs11_runtime:-}" ]; then
        rm -rf "$pf_pkcs11_runtime/pf-sign.$$"
    fi
    pf_pkcs11_runtime=
    pf_pkcs11_pin=
    pf_pkcs11_conf=
}

pf_sign_fstype() {
    _fst=$(stat -f -c %T "$1" 2>/dev/null) || _fst=
    printf '%s\n' "$_fst"
}

# Drop pf-sign.<pid> when <pid> is all digits and the process is gone.
# Leave every other name alone. pf-sign.$$ is removed by the caller even
# though this process is live, so a reused pid cannot keep an old directory.
pf_sign_pkcs11_sweep() {
    _rt=$1
    _uid=$(id -u)
    for _dir in "$_rt"/pf-sign.*; do
        [ -d "$_dir" ] || continue
        _base=${_dir##*/}
        _pid=${_base#pf-sign.}
        case "$_pid" in
            ''|*[!0-9]*)
                continue
                ;;
        esac
        if [ "$_pid" = "$$" ]; then
            continue
        fi
        # kill -0 also fails with EPERM when the pid is live and not ours.
        if kill -0 "$_pid" 2>/dev/null; then
            continue
        fi
        if [ -d "/proc/$_pid" ]; then
            continue
        fi
        _owner=$(stat -c %u "$_dir" 2>/dev/null || true)
        if [ "$_owner" != "$_uid" ]; then
            continue
        fi
        rm -rf "$_dir"
    done
}

# Decode one attribute name into $_pf_decoded. Letters that cannot spell
# pin-value or pin-source become '.'. A %00 ends the name the way a C
# string does. Malformed % returns 1. No child process.
pf_sign_pkcs11_decode_name() {
    _src=$1
    _pf_decoded=
    while [ -n "$_src" ]; do
        _c=${_src%"${_src#?}"}
        _src=${_src#?}
        if [ "$_c" = "%" ]; then
            _h1=${_src%"${_src#?}"}
            if [ -z "$_h1" ]; then
                return 1
            fi
            _src=${_src#?}
            _h2=${_src%"${_src#?}"}
            if [ -z "$_h2" ]; then
                return 1
            fi
            _src=${_src#?}
            case "$_h1$_h2" in
                00)
                    return 0
                    ;;
                41|61) _pf_decoded="${_pf_decoded}a" ;;
                43|63) _pf_decoded="${_pf_decoded}c" ;;
                45|65) _pf_decoded="${_pf_decoded}e" ;;
                49|69) _pf_decoded="${_pf_decoded}i" ;;
                4[cC]|6[cC]) _pf_decoded="${_pf_decoded}l" ;;
                4[eE]|6[eE]) _pf_decoded="${_pf_decoded}n" ;;
                4[fF]|6[fF]) _pf_decoded="${_pf_decoded}o" ;;
                50|70) _pf_decoded="${_pf_decoded}p" ;;
                52|72) _pf_decoded="${_pf_decoded}r" ;;
                53|73) _pf_decoded="${_pf_decoded}s" ;;
                55|75) _pf_decoded="${_pf_decoded}u" ;;
                56|76) _pf_decoded="${_pf_decoded}v" ;;
                2[dD]) _pf_decoded="${_pf_decoded}-" ;;
                *)
                    case "$_h1" in
                        [0-9A-Fa-f]) ;;
                        *) return 1 ;;
                    esac
                    case "$_h2" in
                        [0-9A-Fa-f]) ;;
                        *) return 1 ;;
                    esac
                    _pf_decoded="${_pf_decoded}."
                    ;;
            esac
        else
            case "$_c" in
                A|a) _pf_decoded="${_pf_decoded}a" ;;
                C|c) _pf_decoded="${_pf_decoded}c" ;;
                E|e) _pf_decoded="${_pf_decoded}e" ;;
                I|i) _pf_decoded="${_pf_decoded}i" ;;
                L|l) _pf_decoded="${_pf_decoded}l" ;;
                N|n) _pf_decoded="${_pf_decoded}n" ;;
                O|o) _pf_decoded="${_pf_decoded}o" ;;
                P|p) _pf_decoded="${_pf_decoded}p" ;;
                R|r) _pf_decoded="${_pf_decoded}r" ;;
                S|s) _pf_decoded="${_pf_decoded}s" ;;
                U|u) _pf_decoded="${_pf_decoded}u" ;;
                V|v) _pf_decoded="${_pf_decoded}v" ;;
                -) _pf_decoded="${_pf_decoded}-" ;;
                *) _pf_decoded="${_pf_decoded}." ;;
            esac
        fi
    done
    return 0
}

# Path and query attribute names only. Values are not decoded, so a value
# that merely contains these letters is not a PIN attribute.
pf_sign_pkcs11_refuse_pin_attrs() {
    _body=$1
    case "$_body" in
        [pP][kK][cC][sS]11:*)
            _body=${_body#???????}
            ;;
    esac
    _rest=$_body
    while [ -n "$_rest" ]; do
        _attr=${_rest%%[;&?]*}
        if [ "$_attr" = "$_rest" ]; then
            _rest=
        else
            _rest=${_rest#"$_attr"}
            _rest=${_rest#?}
        fi
        _name=${_attr%%=*}
        if ! pf_sign_pkcs11_decode_name "$_name"; then
            echo "refusing a PKCS#11 URI with malformed percent-encoding" >&2
            exit 1
        fi
        case "$_pf_decoded" in
            pin-value|pin-source)
                echo "refusing a PKCS#11 URI that contains pin-value or pin-source" >&2
                exit 1
                ;;
        esac
    done
    unset _body _rest _attr _name _pf_decoded _src _c _h1 _h2
}

pf_sign_pkcs11_prepare() {
    if [ -z "${PF_SIGN_PIN:-}" ]; then
        echo "PF_SIGN_PIN is required for --pkcs11" >&2
        exit 1
    fi
    case "$PF_SIGN_PIN" in
        *'
'*)
            echo "PF_SIGN_PIN must be a single line" >&2
            exit 1
            ;;
    esac
    case "$pkcs11" in
        *'
'*)
            echo "refusing a PKCS#11 URI that contains a newline" >&2
            exit 1
            ;;
    esac
    pf_sign_pkcs11_refuse_pin_attrs "$pkcs11"
    if [ -z "$module" ]; then
        if [ -n "${PF_SIGN_PKCS11_MODULE:-}" ]; then
            module=$PF_SIGN_PKCS11_MODULE
        else
            module=/usr/lib/x86_64-linux-gnu/libykcs11.so
        fi
    fi
    if [ -z "${PF_SIGN_PKCS11_SIGN_HELPER:-}" ]; then
        if [ ! -f "$module" ]; then
            echo "PKCS#11 module not found: $module" >&2
            exit 1
        fi
        if [ ! -f "$PF_PKCS11_PROVIDER" ]; then
            echo "OpenSSL pkcs11 provider not found: $PF_PKCS11_PROVIDER" >&2
            exit 1
        fi
    fi
    # Stay in this process. A command substitution would swallow exit.
    pf_pkcs11_runtime=
    if [ -n "${XDG_RUNTIME_DIR:-}" ] && [ -d "$XDG_RUNTIME_DIR" ]; then
        if [ "$(pf_sign_fstype "$XDG_RUNTIME_DIR")" = tmpfs ]; then
            pf_pkcs11_runtime=$XDG_RUNTIME_DIR
        fi
    fi
    if [ -z "$pf_pkcs11_runtime" ] && [ -d /dev/shm ]; then
        if [ "$(pf_sign_fstype /dev/shm)" = tmpfs ]; then
            pf_pkcs11_runtime=/dev/shm
        fi
    fi
    if [ -z "$pf_pkcs11_runtime" ]; then
        echo "refusing PKCS#11: no tmpfs runtime directory; the PIN will not be written to persistent disk" >&2
        exit 1
    fi
    if [ ! -d /proc/self/fd ]; then
        echo "refusing PKCS#11: /proc/self/fd is missing; the PIN will not be written to a named file" >&2
        exit 1
    fi
    trap pf_sign_pkcs11_cleanup EXIT
    trap 'pf_sign_pkcs11_cleanup; exit 1' INT TERM
    pf_sign_pkcs11_sweep "$pf_pkcs11_runtime"
    rm -rf "$pf_pkcs11_runtime/pf-sign.$$"
    mkdir -m 700 "$pf_pkcs11_runtime/pf-sign.$$"
    # Mode 0600, then unlink. Until unlink, SIGKILL can leave the name on
    # tmpfs; the next start removes it when the pid is dead. While this
    # process is alive, a local reader of /proc/<pid>/fd/8 can read the PIN.
    # The bytes are not written to persistent disk. Both descriptors stay
    # open for the two manifest slots.
    _pf_umask=$(umask)
    umask 077
    pf_pkcs11_pin=$pf_pkcs11_runtime/pf-sign.$$/pin
    printf '%s\n' "$PF_SIGN_PIN" > "$pf_pkcs11_pin"
    chmod 0600 "$pf_pkcs11_pin"
    exec 8< "$pf_pkcs11_pin"
    rm -f "$pf_pkcs11_pin"
    pf_pkcs11_pin=
    pf_pkcs11_conf=$pf_pkcs11_runtime/pf-sign.$$/conf
    {
        printf '%s\n' \
            'openssl_conf = openssl_init' \
            '[openssl_init]' \
            'providers = provider_sect' \
            '[provider_sect]' \
            'default = default_sect' \
            'pkcs11 = pkcs11_sect' \
            '[default_sect]' \
            'activate = 1' \
            '[pkcs11_sect]' \
            "module = $PF_PKCS11_PROVIDER" \
            "pkcs11-module-path = $module" \
            'pkcs11-module-token-pin = file:/proc/self/fd/8' \
            'pkcs11-module-quirks = no-deinit' \
            'activate = 1'
    } > "$pf_pkcs11_conf"
    chmod 0600 "$pf_pkcs11_conf"
    exec 9< "$pf_pkcs11_conf"
    rm -f "$pf_pkcs11_conf"
    pf_pkcs11_conf=
    umask "$_pf_umask"
    # The PIN now lives only on the unlinked descriptor. Drop the environment
    # copy before the sign helper or openssl is started.
    unset PF_SIGN_PIN
}

# Test seam: helper MSG SIG writes the signature. Not a release feature.
pf_sign_token() {
    _msg=$1
    _sig=$2
    if [ -n "${PF_SIGN_PKCS11_SIGN_HELPER:-}" ]; then
        "$PF_SIGN_PKCS11_SIGN_HELPER" "$_msg" "$_sig" || return 1
    else
        OPENSSL_CONF=/proc/self/fd/9 PKCS11_PROVIDER_MODULE="$module" \
            openssl dgst -sha256 -sign "$pkcs11" -out "$_sig" "$_msg" || return 1
    fi
    pf_sign_normalize_file "$_sig" || return 1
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

pf_sign_message() {
    _msg=$1
    _sig=$2
    if [ "$use_pkcs11" -eq 1 ]; then
        pf_sign_token "$_msg" "$_sig" || return 1
    else
        pf_sign_raw "$_msg" "$_sig" || return 1
    fi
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

pf_sign_use_pkcs11_or_key() {
    if [ "$use_pkcs11" -eq 1 ]; then
        if [ -n "$key" ] || [ -z "$pub_arg" ] || [ -z "$pkcs11" ]; then
            usage
        fi
        pf_sign_refuse_repo_key "$pub_arg"
        pub_real=$key_real
        key_real=
        pf_sign_pkcs11_prepare
    else
        if [ -z "$key" ] || [ -n "$pub_arg" ] || [ -n "$module" ]; then
            usage
        fi
        pf_sign_refuse_repo_key "$key"
    fi
}

if [ "$mode" = normalize ]; then
    if [ -n "$key" ] || [ -n "$version" ] || [ -n "$build" ] || [ -n "$min_from" ] \
        || [ -n "$zimage" ] || [ -n "$dtb" ] || [ -n "$initrd" ] || [ -n "$out" ] \
        || [ -n "$sde" ] || [ -n "$issued" ] || [ -n "$ksline" ] || [ -n "$prev_build" ] \
        || [ -n "$prev_issued" ] || [ -n "$pub1" ] || [ -n "$pub2" ] || [ -n "$pkcs11" ] \
        || [ -n "$pub_arg" ] || [ -n "$module" ] || [ "$use_pkcs11" -eq 1 ]; then
        usage
    fi
    if [ -z "$norm_in" ] || [ -z "$norm_out" ]; then
        usage
    fi
    if [ ! -f "$norm_in" ]; then
        echo "signature is not a regular file" >&2
        exit 1
    fi
    _norm=$(mktemp)
    cat "$norm_in" > "$_norm"
    if ! pf_sign_normalize_file "$_norm"; then
        rm -f "$_norm"
        exit 1
    fi
    cat "$_norm" > "$norm_out"
    rm -f "$_norm"
    exit 0
fi

if [ "$mode" = keyset ]; then
    if [ -n "$version" ] || [ -n "$build" ] || [ -n "$min_from" ] || [ -n "$zimage" ] \
        || [ -n "$dtb" ] || [ -n "$initrd" ] || [ -n "$sde" ] || [ -n "$issued" ] \
        || [ -n "$prev_build" ] || [ -n "$prev_issued" ]; then
        usage
    fi
    if [ "$use_pkcs11" -eq 1 ]; then
        if [ -n "$key" ] || [ -z "$pub_arg" ] || [ -z "$pkcs11" ]; then
            usage
        fi
    elif [ -z "$key" ] || [ -n "$pub_arg" ] || [ -n "$module" ]; then
        usage
    fi
    if [ -z "$ksline" ] || [ -z "$pub1" ] || [ -z "$pub2" ] || [ -z "$out" ]; then
        usage
    fi
    if ! pf_sign_u32 "$ksline" 1 || [ "$ksline" = 4294967295 ]; then
        echo "bad keyset" >&2
        exit 1
    fi
    pf_sign_use_pkcs11_or_key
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
    if ! pf_sign_message "$kmsg" "$ksig"; then
        echo "could not sign the key-set object" >&2
        rm -f "$ksig" "$ktxt" "$kmsg" "$kpub"
        exit 1
    fi
    if [ "$use_pkcs11" -eq 1 ]; then
        cp "$pub_real" "$kpub"
    else
        pf_sign_pub_from_key "$kpub"
    fi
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

if [ "$use_pkcs11" -eq 1 ]; then
    if [ -n "$key" ] || [ -z "$pub_arg" ] || [ -z "$pkcs11" ]; then
        usage
    fi
elif [ -z "$key" ] || [ -n "$pub_arg" ] || [ -n "$module" ]; then
    usage
fi
if [ -z "$version" ] || [ -z "$build" ] || [ -z "$min_from" ] \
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

# A release stamp is compared before any key is opened. Unset PF_SIGN_RELEASE
# leaves ordinary test signs (any dotted --version) on the old path.
if [ "${PF_SIGN_RELEASE:-}" = 1 ]; then
    _stamp=${PF_VERSION:-}
    if [ -z "$_stamp" ]; then
        _stamp=$(sed -n 's/^PF_VERSION_STAMP=//p' "$ROOT/image/common.sh" | head -n 1)
    fi
    if [ -z "$_stamp" ] || [ "$version" != "$_stamp" ]; then
        echo "PF_VERSION does not match --version" >&2
        exit 1
    fi
    unset _stamp
fi

pf_sign_use_pkcs11_or_key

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
if ! pf_sign_message "$msga" "$siga" || ! pf_sign_message "$msgb" "$sigb"; then
    echo "could not sign the manifest" >&2
    rm -f "$siga" "$sigb" "$msga" "$msgb" "$pub"
    exit 1
fi
if [ "$use_pkcs11" -eq 1 ]; then
    cp "$pub_real" "$pub"
else
    pf_sign_pub_from_key "$pub"
fi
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
