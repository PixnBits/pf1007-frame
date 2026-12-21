#!/bin/sh
# PKCS#11 sign.sh checks. Throwaway keys stay in this temp dir.
# The mock path always runs. SoftHSM2 runs when the module is usable.
# This test does not talk to a YubiKey.
set -eu
unset SOURCE_DATE_EPOCH OPENSSL_CONF PKCS11_PROVIDER_MODULE
unset PF_SIGN_PIN PF_SIGN_PASS PF_SIGN_PKCS11_MODULE PF_SIGN_PKCS11_SIGN_HELPER
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
SIGN=${PF_SIGN_SH:-$ROOT/tools/release/sign.sh}
VERIFY=$ROOT/out/bin/pf1007-update-verify
saved_tmpdir=${TMPDIR-}
T=$(mktemp -d -p "${TMPDIR:-/tmp}" sign-pkcs11.XXXXXX)
pf_tmp_register "$T"
export TMPDIR=$T
saved_xdg=${XDG_RUNTIME_DIR-}
trap 'rm -rf "$T" ${XDG_RT:+"$XDG_RT"}; if [ -n "${saved_xdg:-}" ]; then export XDG_RUNTIME_DIR="$saved_xdg"; else unset XDG_RUNTIME_DIR; fi; if [ -n "${saved_tmpdir:-}" ]; then export TMPDIR="$saved_tmpdir"; else unset TMPDIR; fi; pf_tmp_shutdown' EXIT
if [ "$(stat -f -c %T "$T" 2>/dev/null || printf '%s' no)" = tmpfs ]; then
    XDG_RT=$T/xdg-runtime
    mkdir -m 700 "$XDG_RT"
else
    if [ "$(stat -f -c %T /dev/shm 2>/dev/null || printf '%s' no)" != tmpfs ]; then
        echo "no tmpfs for a private XDG_RUNTIME_DIR" >&2
        exit 1
    fi
    XDG_RT=$(mktemp -d -p /dev/shm pf-sign-rt.XXXXXX)
    chmod 700 "$XDG_RT"
fi
export XDG_RUNTIME_DIR=$XDG_RT

case "$T" in
    "$ROOT"|"$ROOT"/*)
        echo "temp dir is inside the repository" >&2
        exit 1
        ;;
esac

if grep -E 'genpkey|ecparam|genrsa' "$SIGN"; then
    echo "sign.sh must not generate a key" >&2
    exit 1
fi
if [ ! -x "$VERIFY" ]; then
    echo "build out/bin/pf1007-update-verify first" >&2
    exit 1
fi

# pkcs11-provider reads the PIN file and logs in. A user PIN longer than
# 32 bytes makes `openssl storeutl` exit 0 and list no keys. softhsm2-util
# still accepts that PIN for init and import, so the failure looks like a
# missing URI. Keep both test PINs at most 32 bytes.
PIN=$(python3 -c 'import secrets; print("t"+secrets.token_hex(12))')
SO_PIN=$(python3 -c 'import secrets; print("s"+secrets.token_hex(12))')

N=FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
HALF=7FFFFFFF800000007FFFFFFFFFFFFFFFDE737D56D38BCF4279DCE5617E3192A8

assert_low_s_der() {
    _sig=$1
    _parse=$(openssl asn1parse -inform DER -in "$_sig") || {
        echo "signature is not DER" >&2
        exit 1
    }
    _ints=$(printf '%s\n' "$_parse" | awk '
        /prim: *INTEGER/ {
            line = $0
            sub(/^.*:/, "", line)
            gsub(/[^0-9A-Fa-f]/, "", line)
            if (line != "") print toupper(line)
        }')
    _s=$(printf '%s\n' "$_ints" | sed -n '2p')
    _n=$(printf '%s\n' "$_ints" | grep -c .)
    if [ "$_n" -ne 2 ] || [ -z "$_s" ]; then
        echo "signature is not one ECDSA sequence" >&2
        exit 1
    fi
    _hi=$(BC_LINE_LENGTH=0 bc << EOF
ibase=16
$_s > $HALF
EOF
)
    if [ "$_hi" = 1 ]; then
        echo "signature S is high" >&2
        exit 1
    fi
    _sz=$(wc -c < "$_sig" | tr -d '[:space:]')
    if [ "$_sz" -lt 1 ] || [ "$_sz" -gt 80 ]; then
        echo "signature length $_sz is outside 1..80" >&2
        exit 1
    fi
}

no_pin_leak() {
    _file=$1
    if [ -f "$_file" ] && grep -F -q -- "$PIN" "$_file"; then
        echo "PIN leaked into command output" >&2
        rm -f "$_file"
        exit 1
    fi
    if [ -f "$_file" ] && grep -F -q -- "$SO_PIN" "$_file"; then
        echo "PIN leaked into command output" >&2
        rm -f "$_file"
        exit 1
    fi
    rm -f "$_file"
}

openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$T/key.pem"
openssl pkey -in "$T/key.pem" -pubout -out "$T/pub.pem"
printf 'z\n' > "$T/zImage"
printf 'd\n' > "$T/dtb"
printf 'i\n' > "$T/uInitrd"

cat > "$T/raw-sign" << 'EOF'
#!/bin/sh
# Test helper: write raw high-S r||s (32 + 32) for MSG to SIG.
set -eu
msg=$1
sig=$2
if [ -z "${PF_TEST_KEY:-}" ]; then
    echo "PF_TEST_KEY is required" >&2
    exit 1
fi
N=FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
HALF=7FFFFFFF800000007FFFFFFFFFFFFFFFDE737D56D38BCF4279DCE5617E3192A8
pad32() {
    h=$(printf '%s' "$1" | tr 'a-f' 'A-F' | tr -cd '0-9A-F')
    while [ "${#h}" -gt 2 ]; do
        case "$h" in
            00*) h=${h#00} ;;
            *) break ;;
        esac
    done
    while [ "${#h}" -lt 64 ]; do
        h=00$h
    done
    if [ "${#h}" -ne 64 ]; then
        echo "integer does not fit in 32 bytes" >&2
        exit 1
    fi
    printf '%s' "$h"
}
try=0
while [ "$try" -lt 8 ]; do
    der=$(mktemp)
    openssl dgst -sha256 -sign "$PF_TEST_KEY" -out "$der" "$msg"
    parse=$(openssl asn1parse -inform DER -in "$der")
    ints=$(printf '%s\n' "$parse" | awk '
        /prim: *INTEGER/ {
            line = $0
            sub(/^.*:/, "", line)
            gsub(/[^0-9A-Fa-f]/, "", line)
            if (line != "") print toupper(line)
        }')
    rm -f "$der"
    r=$(printf '%s\n' "$ints" | sed -n '1p')
    s=$(printf '%s\n' "$ints" | sed -n '2p')
    r=$(pad32 "$r")
    s=$(pad32 "$s")
    hi=$(BC_LINE_LENGTH=0 bc << END
ibase=16
$s > $HALF
END
)
    if [ "$hi" != 1 ]; then
        s=$(BC_LINE_LENGTH=0 bc << END
obase=16
ibase=16
$N - $s
END
)
        s=$(printf '%s' "$s" | tr -d '[:space:]\\')
        s=$(pad32 "$s")
    fi
    case "$r" in
        30*)
            try=$((try + 1))
            continue
            ;;
    esac
    python3 -c 'import sys; sys.stdout.buffer.write(bytes.fromhex(sys.argv[1]))' "$r$s" > "$sig"
    exit 0
done
echo "could not build a raw signature" >&2
exit 1
EOF
chmod 755 "$T/raw-sign"

export PF_TEST_KEY=$T/key.pem
printf 'normalize-me\n' > "$T/norm.msg"
"$T/raw-sign" "$T/norm.msg" "$T/norm.raw"
raw_sz=$(wc -c < "$T/norm.raw" | tr -d '[:space:]')
if [ "$raw_sz" -ne 64 ]; then
    echo "helper did not write 64 bytes" >&2
    exit 1
fi
"$SIGN" --normalize-sig "$T/norm.raw" "$T/norm.der"
openssl dgst -sha256 -verify "$T/pub.pem" -signature "$T/norm.der" "$T/norm.msg" >/dev/null
assert_low_s_der "$T/norm.der"

# A real DER signature stays DER and still verifies.
openssl dgst -sha256 -sign "$T/key.pem" -out "$T/norm-der-in.sig" "$T/norm.msg"
"$SIGN" --normalize-sig "$T/norm-der-in.sig" "$T/norm-der-out.sig"
openssl dgst -sha256 -verify "$T/pub.pem" -signature "$T/norm-der-out.sig" "$T/norm.msg" >/dev/null
assert_low_s_der "$T/norm-der-out.sig"

# A 64-byte well-formed DER sequence is not treated as raw r||s.
python3 - << PY
from pathlib import Path
r = bytes([0x01]) + b"\x11" * 28
s = bytes([0x02]) + b"\x22" * 28
body = b"\x02\x1d" + r + b"\x02\x1d" + s
der = b"\x30" + bytes([len(body)]) + body
assert len(der) == 64
Path("$T/sig64.der").write_bytes(der)
PY
"$SIGN" --normalize-sig "$T/sig64.der" "$T/sig64.out"
if ! cmp -s "$T/sig64.der" "$T/sig64.out"; then
    echo "64-byte DER was not kept as DER" >&2
    exit 1
fi

if "$SIGN" --normalize-sig "$T/zImage" "$T/bad-norm.out"; then
    echo "short non-DER signature was accepted" >&2
    exit 1
fi

manifest_args="--version 1.2.3 --build 2 --min-from 1 --issued-at 1700000000 \
    --zimage $T/zImage --dtb $T/dtb --initrd $T/uInitrd"

if env PF_SIGN_PIN="$PIN" PF_SIGN_PKCS11_SIGN_HELPER="$T/raw-sign" \
    "$SIGN" --pkcs11 'pkcs11:object=mock;type=private' --pub "$ROOT/image/update/update-pub.pem" \
    --module /dev/null $manifest_args --out "$T/repo-pub" >"$T/repo.out" 2>"$T/repo.err"; then
    echo "a public key inside the repository was accepted" >&2
    exit 1
fi
if ! grep -q 'repository' "$T/repo.err"; then
    echo "repository public key was not refused" >&2
    exit 1
fi
no_pin_leak "$T/repo.err"
no_pin_leak "$T/repo.out"

if env PF_SIGN_PIN="$PIN" \
    "$SIGN" --key "$T/key.pem" --pkcs11 'pkcs11:object=mock;type=private' \
    --pub "$T/pub.pem" --module /dev/null $manifest_args --out "$T/mixed" \
    >"$T/mixed.out" 2>"$T/mixed.err"; then
    echo "mixed --key and --pkcs11 was accepted" >&2
    exit 1
fi
no_pin_leak "$T/mixed.err"
no_pin_leak "$T/mixed.out"

if env -u PF_SIGN_PIN PF_SIGN_PKCS11_SIGN_HELPER="$T/raw-sign" \
    "$SIGN" --pkcs11 'pkcs11:object=mock;type=private' --pub "$T/pub.pem" \
    --module /dev/null $manifest_args --out "$T/nopin" >"$T/nopin.out" 2>"$T/nopin.err"; then
    echo "missing PF_SIGN_PIN was accepted" >&2
    exit 1
fi
if ! grep -q 'PF_SIGN_PIN' "$T/nopin.err"; then
    echo "missing PIN error was not clear" >&2
    exit 1
fi
rm -f "$T/nopin.out" "$T/nopin.err"

# Marker-only helper. A refused URI must exit before this file exists.
cat > "$T/marker-sign" << 'EOF'
#!/bin/sh
set -eu
: > "${PF_SIGN_CHILD_MARKER:?}"
exit 0
EOF
chmod 755 "$T/marker-sign"

uri_fail=0
expect_pin_uri_refused() {
    _label=$1
    _uri=$2
    rm -f "$T/child-marker"
    if env PF_SIGN_PIN="$PIN" \
        PF_SIGN_PKCS11_SIGN_HELPER="$T/marker-sign" \
        PF_SIGN_CHILD_MARKER="$T/child-marker" \
        "$SIGN" --pkcs11 "$_uri" --pub "$T/pub.pem" \
        --module /dev/null $manifest_args --out "$T/pinuri" \
        >"$T/pinuri.out" 2>"$T/pinuri.err"; then
        echo "$_label was accepted" >&2
        uri_fail=1
    fi
    if [ -e "$T/child-marker" ]; then
        echo "$_label started a child" >&2
        uri_fail=1
    fi
    if grep -F -q -- nope "$T/pinuri.err" 2>/dev/null \
        || grep -F -q -- nope "$T/pinuri.out" 2>/dev/null; then
        echo "URI secret was echoed" >&2
        uri_fail=1
    fi
    no_pin_leak "$T/pinuri.err"
    no_pin_leak "$T/pinuri.out"
    unset _uri _label
}

# Names, not values. nope is the stand-in secret and must not be echoed.
expect_pin_uri_refused "literal pin-value" \
    'pkcs11:pin-value=nope;type=private'
expect_pin_uri_refused "literal pin-source" \
    'pkcs11:pin-source=nope;type=private'
expect_pin_uri_refused "query pin-source" \
    'pkcs11:type=private?pin-source=nope'
expect_pin_uri_refused "encoded pin-value hyphen" \
    'pkcs11:pin%2Dvalue=nope;type=private'
expect_pin_uri_refused "encoded pin-value hyphen lower" \
    'pkcs11:pin%2dvalue=nope;type=private'
expect_pin_uri_refused "encoded pin-source lead" \
    'pkcs11:%70in-source=nope;type=private'
expect_pin_uri_refused "encoded pin-value lead" \
    'pkcs11:%70in-value=nope'
expect_pin_uri_refused "mixed PIN-VALUE" \
    'pkcs11:PIN-VALUE=nope;type=private'
expect_pin_uri_refused "mixed Pin-Source" \
    'pkcs11:Pin-Source=nope;type=private'
expect_pin_uri_refused "encoded mixed PIN-VALUE" \
    'pkcs11:%50in-%56ALUE=nope;type=private'
expect_pin_uri_refused "encoded mixed Pin-Source" \
    'pkcs11:Pin-%53ource=nope'
expect_pin_uri_refused "query encoded pin-value" \
    'pkcs11:object=mock;type=private?pin%2Dvalue=nope'
expect_pin_uri_refused "fully encoded pin-source" \
    'pkcs11:%70%69%6E-%73%6F%75%72%63%65=nope'
expect_pin_uri_refused "trailing percent" \
    'pkcs11:token%=nope'
expect_pin_uri_refused "truncated percent" \
    'pkcs11:id%2=nope'
expect_pin_uri_refused "non-hex percent" \
    'pkcs11:%ZZ=nope'
expect_pin_uri_refused "non-hex percent digit" \
    'pkcs11:zz%2G=nope'
expect_pin_uri_refused "percent-encoded NUL truncates the name" \
    'pkcs11:pin-value%00extra=nope'
if [ "$uri_fail" -ne 0 ]; then
    echo "PKCS#11 URI guard failed" >&2
    exit 1
fi

# A value that only spells those names is not itself an attribute name.
# A broken percent sequence in a value is not a name either.
expect_pin_uri_allowed() {
    _label=$1
    _uri=$2
    rm -f "$T/child-marker"
    env PF_SIGN_PIN="$PIN" \
        PF_SIGN_PKCS11_SIGN_HELPER="$T/marker-sign" \
        PF_SIGN_CHILD_MARKER="$T/child-marker" \
        "$SIGN" --pkcs11 "$_uri" --pub "$T/pub.pem" \
        --module /dev/null $manifest_args --out "$T/pinok" \
        >"$T/pinok.out" 2>"$T/pinok.err" || true
    if [ ! -e "$T/child-marker" ]; then
        echo "$_label did not start a child" >&2
        uri_fail=1
    fi
    if grep -F -q -- nope "$T/pinok.err" 2>/dev/null \
        || grep -F -q -- nope "$T/pinok.out" 2>/dev/null; then
        echo "URI secret was echoed" >&2
        uri_fail=1
    fi
    no_pin_leak "$T/pinok.err"
    no_pin_leak "$T/pinok.out"
    rm -f "$T/child-marker"
    unset _uri _label
}
expect_pin_uri_allowed "value contains pin-value" \
    'pkcs11:object=pin-value;type=private'
expect_pin_uri_allowed "value contains pin-source" \
    'pkcs11:object=pin-source;type=private?vendor=pin-value'
expect_pin_uri_allowed "malformed percent in value" \
    'pkcs11:object=%;type=private'
if [ "$uri_fail" -ne 0 ]; then
    echo "PKCS#11 URI guard failed" >&2
    exit 1
fi
echo "test_sign_pkcs11: uri guard ok"

if env PF_SIGN_PIN="$PIN" \
    "$SIGN" --pkcs11 'pkcs11:object=mock;type=private' --pub "$T/pub.pem" \
    --module "$T/no-such-module" $manifest_args --out "$T/nomod" \
    >"$T/nomod.out" 2>"$T/nomod.err"; then
    echo "missing PKCS#11 module was accepted" >&2
    exit 1
fi
if ! grep -q 'module not found' "$T/nomod.err"; then
    echo "missing module error was not clear" >&2
    exit 1
fi
no_pin_leak "$T/nomod.err"
no_pin_leak "$T/nomod.out"

# Stale pf-sign.<dead-pid> is removed on the next sign. A non-pid name stays.
CANARY=pf-sign-stale-canary-not-the-live-pin
dead=
_i=0
while [ "$_i" -lt 40 ]; do
    _cand=$(sh -c 'echo $$')
    case "$_cand" in
        ''|*[!0-9]*|1) ;;
        *)
            if ! kill -0 "$_cand" 2>/dev/null && [ ! -d "/proc/$_cand" ]; then
                dead=$_cand
                break
            fi
            ;;
    esac
    _i=$((_i + 1))
done
if [ -z "$dead" ]; then
    echo "could not find a dead pid for the stale-dir test" >&2
    exit 1
fi
mkdir -m 700 "$XDG_RUNTIME_DIR/pf-sign.$dead"
printf '%s\n' "$CANARY" > "$XDG_RUNTIME_DIR/pf-sign.$dead/pin"
chmod 600 "$XDG_RUNTIME_DIR/pf-sign.$dead/pin"
printf '%s\n' "pkcs11-module-token-pin = $CANARY" > "$XDG_RUNTIME_DIR/pf-sign.$dead/conf"
chmod 600 "$XDG_RUNTIME_DIR/pf-sign.$dead/conf"
mkdir -m 700 "$XDG_RUNTIME_DIR/pf-sign.notdigits"
printf 'keep\n' > "$XDG_RUNTIME_DIR/pf-sign.notdigits/marker"

cat > "$T/probe-sign" << 'EOF'
#!/bin/sh
# While sign.sh is inside the helper, the PIN name is already unlinked.
# Record only whether PF_SIGN_PIN is in this process environment. Never
# write or print the PIN value.
set -eu
rt=${XDG_RUNTIME_DIR:?}
marker=${PF_PIN_ENV_MARKER:?}
# /proc/self/environ reports size 0, so tr stops before reading it.
# Ask the interpreter whether this process inherited the name.
pin_in_env=0
if python3 -c 'import os, sys; sys.exit(0 if "PF_SIGN_PIN" in os.environ else 1)'; then
    pin_in_env=1
fi
if [ "$pin_in_env" -eq 1 ]; then
    printf 'present\n' > "$marker"
    echo "PF_SIGN_PIN is present in the helper environment" >&2
    exit 1
fi
printf 'absent\n' > "$marker"
# argv and /proc/self/cmdline must not carry the PIN. Do not print it.
if [ -n "${PF_PIN_CHECK_FILE:-}" ] && [ -r "$PF_PIN_CHECK_FILE" ]; then
    pin_check=$(tr -d '\n' < "$PF_PIN_CHECK_FILE")
    if [ -n "$pin_check" ]; then
        for _arg in "$@"; do
            case "$_arg" in
                *"$pin_check"*)
                    echo "PIN appeared on helper argv" >&2
                    exit 1
                    ;;
            esac
        done
        if tr '\0' '\n' < /proc/self/cmdline | grep -F -q -- "$pin_check"; then
            echo "PIN appeared on helper cmdline" >&2
            exit 1
        fi
    fi
    unset pin_check
fi
for d in "$rt"/pf-sign.*; do
    [ -d "$d" ] || continue
    base=${d##*/}
    pid=${base#pf-sign.}
    case "$pid" in
        ''|*[!0-9]*) continue ;;
    esac
    if find "$d" -type f | grep -q .; then
        echo "named file still visible under a pf-sign pid directory" >&2
        exit 1
    fi
done
ok=0
for fd in /proc/$PPID/fd/*; do
    target=$(readlink "$fd" 2>/dev/null || true)
    case $target in
        *pf-sign.*' (deleted)')
            ok=1
            ;;
    esac
done
if [ "$ok" -ne 1 ]; then
    echo "parent has no unlinked pf-sign fd" >&2
    ls -l /proc/$PPID/fd >&2 || true
    exit 1
fi
exec "$PF_PROBE_RAW" "$@"
EOF
chmod 755 "$T/probe-sign"

printf '%s\n' "$PIN" > "$T/pin-check"
chmod 600 "$T/pin-check"
if ! env PF_SIGN_PIN="$PIN" PF_SIGN_PKCS11_SIGN_HELPER="$T/probe-sign" \
    PF_PROBE_RAW="$T/raw-sign" \
    PF_PIN_ENV_MARKER="$T/pin-env-marker" \
    PF_PIN_CHECK_FILE="$T/pin-check" \
    "$SIGN" --pkcs11 'pkcs11:object=mock;type=private' --pub "$T/pub.pem" \
    --module /dev/null $manifest_args --out "$T/mock" >"$T/mock.out" 2>"$T/mock.err"; then
    rm -f "$T/pin-check"
    pin_env=
    if [ -f "$T/pin-env-marker" ]; then
        pin_env=$(tr -d '[:space:]' < "$T/pin-env-marker")
    fi
    if [ "$pin_env" = present ]; then
        echo "PF_SIGN_PIN is present in the helper environment" >&2
        exit 1
    fi
    echo "mock sign failed" >&2
    sed -e "s/${PIN}/PIN/g" "$T/mock.err" >&2 || true
    exit 1
fi
pin_env=
if [ -f "$T/pin-env-marker" ]; then
    pin_env=$(tr -d '[:space:]' < "$T/pin-env-marker")
fi
case "$pin_env" in
    absent) ;;
    present)
        echo "PF_SIGN_PIN was present in the helper environment" >&2
        exit 1
        ;;
    *)
        echo "PF_SIGN_PIN environment marker was not absent" >&2
        exit 1
        ;;
esac
rm -f "$T/pin-check"
no_pin_leak "$T/mock.err"
no_pin_leak "$T/mock.out"
assert_low_s_der "$T/mock/update-manifest.a.sig"
assert_low_s_der "$T/mock/update-manifest.b.sig"
got=$("$VERIFY" "$T/pub.pem" "$T/mock/update-manifest.txt" "$T/mock/update-manifest.b.sig" b 1 0 0)
if [ "$got" != OK ]; then
    echo "mock verifier returned $got for slot b" >&2
    exit 1
fi
got=$("$VERIFY" "$T/pub.pem" "$T/mock/update-manifest.txt" "$T/mock/update-manifest.a.sig" a 1 0 0)
if [ "$got" != OK ]; then
    echo "mock verifier returned $got for slot a" >&2
    exit 1
fi
echo "test_sign_pkcs11: mock ok"
if [ -d "$XDG_RUNTIME_DIR/pf-sign.$dead" ]; then
    echo "stale pf-sign directory was not removed" >&2
    exit 1
fi
if [ ! -f "$XDG_RUNTIME_DIR/pf-sign.notdigits/marker" ]; then
    echo "unrelated pf-sign name was removed" >&2
    exit 1
fi
if grep -R -F -q -- "$CANARY" "$XDG_RUNTIME_DIR"; then
    echo "stale canary remains under XDG_RUNTIME_DIR" >&2
    exit 1
fi
for _left in "$XDG_RUNTIME_DIR"/pf-sign.*; do
    [ -e "$_left" ] || continue
    _base=${_left##*/}
    case "$_base" in
        pf-sign.notdigits) continue ;;
    esac
    echo "pf-sign directory remains after mock sign: $_base" >&2
    exit 1
done
if grep -R -F -q -- "$PIN" "$T"; then
    echo "PIN leaked into the temp dir after the mock path" >&2
    exit 1
fi
if grep -R -F -q -- "$PIN" "$XDG_RUNTIME_DIR"; then
    echo "PIN leaked into XDG_RUNTIME_DIR after the mock path" >&2
    exit 1
fi

if ! command -v softhsm2-util >/dev/null 2>&1 \
    || [ ! -f /usr/lib/softhsm/libsofthsm2.so ] \
    || [ ! -f /usr/lib/x86_64-linux-gnu/ossl-modules/pkcs11.so ]; then
    echo "test_sign_pkcs11: softhsm skipped"
    exit 0
fi

mkdir -p "$T/tokens"
cat > "$T/softhsm2.conf" << EOF
directories.tokendir = $T/tokens
objectstore.backend = file
log.level = ERROR
EOF
export SOFTHSM2_CONF=$T/softhsm2.conf
if ! softhsm2-util --init-token --free --label pf1007test \
    --so-pin "$SO_PIN" --pin "$PIN" >"$T/hsm-init.out" 2>"$T/hsm-init.err"; then
    echo "softhsm init failed" >&2
    exit 1
fi
rm -f "$T/hsm-init.out" "$T/hsm-init.err"
openssl pkcs8 -topk8 -nocrypt -in "$T/key.pem" -out "$T/key.pk8"
if ! softhsm2-util --import "$T/key.pk8" --token pf1007test \
    --label primary --id 01 --pin "$PIN" >"$T/hsm-imp.out" 2>"$T/hsm-imp.err"; then
    echo "softhsm import failed" >&2
    exit 1
fi
rm -f "$T/hsm-imp.out" "$T/hsm-imp.err" "$T/key.pk8"

pinfile=$T/pinfile
printf '%s\n' "$PIN" > "$pinfile"
chmod 600 "$pinfile"
conf=$T/ossl.cnf
cat > "$conf" << EOF
openssl_conf = openssl_init
[openssl_init]
providers = provider_sect
[provider_sect]
default = default_sect
pkcs11 = pkcs11_sect
[default_sect]
activate = 1
[pkcs11_sect]
module = /usr/lib/x86_64-linux-gnu/ossl-modules/pkcs11.so
pkcs11-module-path = /usr/lib/softhsm/libsofthsm2.so
pkcs11-module-token-pin = file:$pinfile
pkcs11-module-quirks = no-deinit
activate = 1
EOF
chmod 600 "$conf"
if ! PKCS11_PROVIDER_MODULE=/usr/lib/softhsm/libsofthsm2.so OPENSSL_CONF="$conf" \
    openssl storeutl -keys -text 'pkcs11:' >"$T/uris.txt" 2>"$T/uris.err"; then
    echo "storeutl failed" >&2
    exit 1
fi
URI=$(awk '
    /URI pkcs11:/ && /type=private/ {
        line = $0
        sub(/^.*URI /, "", line)
        print line
        exit
    }
' "$T/uris.txt")
if [ -z "$URI" ]; then
    _ubytes=$(wc -c < "$T/uris.txt" | tr -d '[:space:]')
    echo "could not find a private key URI (storeutl wrote ${_ubytes} bytes)" >&2
    exit 1
fi
case "$URI" in
    *pin-value*|*pin-source*)
        echo "discovered URI contains a PIN attribute" >&2
        exit 1
        ;;
esac
rm -f "$pinfile" "$conf" "$T/uris.txt" "$T/uris.err"

if ! env PF_SIGN_PIN="$PIN" \
    "$SIGN" --pkcs11 "$URI" --pub "$T/pub.pem" \
    --module /usr/lib/softhsm/libsofthsm2.so \
    $manifest_args --out "$T/hsm" >"$T/hsm.out" 2>"$T/hsm.err"; then
    echo "softhsm sign failed" >&2
    sed -e "s/${PIN}/PIN/g" -e "s/${SO_PIN}/PIN/g" "$T/hsm.err" >&2 || true
    exit 1
fi
no_pin_leak "$T/hsm.err"
no_pin_leak "$T/hsm.out"
assert_low_s_der "$T/hsm/update-manifest.a.sig"
assert_low_s_der "$T/hsm/update-manifest.b.sig"
got=$("$VERIFY" "$T/pub.pem" "$T/hsm/update-manifest.txt" "$T/hsm/update-manifest.b.sig" b 1 0 0)
if [ "$got" != OK ]; then
    echo "softhsm verifier returned $got for slot b" >&2
    exit 1
fi
got=$("$VERIFY" "$T/pub.pem" "$T/hsm/update-manifest.txt" "$T/hsm/update-manifest.a.sig" a 1 0 0)
if [ "$got" != OK ]; then
    echo "softhsm verifier returned $got for slot a" >&2
    exit 1
fi
cp "$T/hsm/update-manifest.txt" "$T/hsm-tampered.txt"
printf 'x' >> "$T/hsm-tampered.txt"
got=$("$VERIFY" "$T/pub.pem" "$T/hsm-tampered.txt" "$T/hsm/update-manifest.b.sig" b 1 0 0 || true)
if [ "$got" != BADSIG ]; then
    echo "tampered softhsm manifest returned $got" >&2
    exit 1
fi

openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$T/other.pem"
openssl pkey -in "$T/other.pem" -pubout -out "$T/other.pub"
cat "$T/other.pub" "$T/pub.pem" > "$T/trust.pem"
if ! env PF_SIGN_PIN="$PIN" \
    "$SIGN" --keyset-sign --pkcs11 "$URI" --pub "$T/pub.pem" \
    --module /usr/lib/softhsm/libsofthsm2.so \
    --keyset 2 --pub1 "$T/other.pub" --pub2 "$T/pub.pem" \
    --out "$T/ks" >"$T/ks.out" 2>"$T/ks.err"; then
    echo "softhsm key-set sign failed" >&2
    sed -e "s/${PIN}/PIN/g" -e "s/${SO_PIN}/PIN/g" "$T/ks.err" >&2 || true
    exit 1
fi
no_pin_leak "$T/ks.err"
no_pin_leak "$T/ks.out"
assert_low_s_der "$T/ks/update-keyset.sig"
got=$("$VERIFY" --keyset "$T/trust.pem" "$T/ks/update-keyset.txt" "$T/ks/update-keyset.sig")
if [ "$got" != OK ]; then
    echo "softhsm key-set verifier returned $got" >&2
    exit 1
fi

if grep -R -F -q --exclude-dir=tokens -- "$PIN" "$T"; then
    echo "PIN leaked into the temp dir" >&2
    exit 1
fi
if grep -R -F -q -- "$PIN" "$XDG_RUNTIME_DIR"; then
    echo "PIN leaked into XDG_RUNTIME_DIR" >&2
    exit 1
fi
echo "test_sign_pkcs11: softhsm ok"
