#!/bin/sh
# Throwaway P-256 key in this temp dir. tools/release/sign.sh must accept it
# and must refuse a key path inside the repository.
set -eu
unset SOURCE_DATE_EPOCH
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
SIGN=${PF_SIGN_SH:-$ROOT/tools/release/sign.sh}
VERIFY=$ROOT/out/bin/pf1007-update-verify
T=$(mktemp -d "${TMPDIR:-/tmp}/sign-sh.XXXXXX")
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT

if grep -E 'genpkey|ecparam|genrsa' "$SIGN"; then
    echo "sign.sh must not generate a key" >&2
    exit 1
fi
if [ ! -x "$VERIFY" ]; then
    echo "build out/bin/pf1007-update-verify first" >&2
    exit 1
fi

openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$T/key.pem"
openssl pkey -in "$T/key.pem" -pubout -out "$T/pub.pem"
printf 'z\n' > "$T/zImage"
printf 'd\n' > "$T/dtb"
printf 'i\n' > "$T/uInitrd"

if "$SIGN" --key "$ROOT/image/update/update-pub.pem" \
    --version 1.2.3 --build 2 --min-from 1 --issued-at 1700000000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/refused"; then
    echo "a key inside the repository was accepted" >&2
    exit 1
fi

"$SIGN" --key "$T/key.pem" --version 1.2.3 --build 2 --min-from 1 --sde 0 \
    --issued-at 1700000000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/out"
got=$("$VERIFY" "$T/pub.pem" "$T/out/update-manifest.txt" "$T/out/update-manifest.b.sig" b 1 0 0)
if [ "$got" != OK ]; then
    echo "verifier returned $got for slot b" >&2
    exit 1
fi
got=$("$VERIFY" "$T/pub.pem" "$T/out/update-manifest.txt" "$T/out/update-manifest.a.sig" a 1 0 0)
if [ "$got" != OK ]; then
    echo "verifier returned $got for slot a" >&2
    exit 1
fi
got=$("$VERIFY" "$T/pub.pem" "$T/out/update-manifest.txt" "$T/out/update-manifest.a.sig" b 1 0 0 || true)
if [ "$got" != BADSIG ]; then
    echo "wrong slot returned $got" >&2
    exit 1
fi

cp "$T/out/update-manifest.txt" "$T/tampered.txt"
printf 'x' >> "$T/tampered.txt"
got=$("$VERIFY" "$T/pub.pem" "$T/tampered.txt" "$T/out/update-manifest.b.sig" b 1 0 0 || true)
if [ "$got" != BADSIG ]; then
    echo "tampered manifest returned $got" >&2
    exit 1
fi
got=$("$VERIFY" "$T/pub.pem" "$T/out/update-manifest.txt" "$T/out/update-manifest.b.sig" b 2 0 0 || true)
if [ "$got" != OLD ]; then
    echo "equal build returned $got" >&2
    exit 1
fi

if "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 4294967295 --min-from 1 \
    --issued-at 1700000000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/ceiling"; then
    echo "build 4294967295 was signed" >&2
    exit 1
fi
"$SIGN" --key "$T/key.pem" --version 1.2.3 --build 4294967294 --min-from 1 \
    --issued-at 1700000000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/top"
got=$("$VERIFY" "$T/pub.pem" "$T/top/update-manifest.txt" "$T/top/update-manifest.b.sig" b 4294967293 0 0)
if [ "$got" != OK ]; then
    echo "max build returned $got" >&2
    exit 1
fi

if "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 10002 --min-from 1 \
    --issued-at 1700000000 --prev-build 1 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/jump"; then
    echo "build over the jump cap was signed" >&2
    exit 1
fi
"$SIGN" --key "$T/key.pem" --version 1.2.3 --build 10001 --min-from 1 \
    --issued-at 1700000000 --prev-build 1 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/jumpok"
got=$("$VERIFY" "$T/pub.pem" "$T/jumpok/update-manifest.txt" "$T/jumpok/update-manifest.b.sig" b 1 0 0)
if [ "$got" != OK ]; then
    echo "build at the jump cap returned $got" >&2
    exit 1
fi

if env -u SOURCE_DATE_EPOCH "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 5 \
    --min-from 1 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/noissued"; then
    echo "missing issued_at was accepted" >&2
    exit 1
fi
SOURCE_DATE_EPOCH=1700000000 "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 5 \
    --min-from 1 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/epoch"
if ! grep -qx 'issued_at=1700000000' "$T/epoch/update-manifest.txt"; then
    echo "SOURCE_DATE_EPOCH was not used" >&2
    exit 1
fi
SOURCE_DATE_EPOCH=1 "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 6 \
    --min-from 1 --issued-at 1700000000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/flagwins"
if ! grep -qx 'issued_at=1700000000' "$T/flagwins/update-manifest.txt"; then
    echo "--issued-at did not win over SOURCE_DATE_EPOCH" >&2
    exit 1
fi

# Throwaway test passphrase. Not a release secret.
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -aes-256-cbc \
    -pass pass:test-only-pass -out "$T/key-enc.pem"
PF_SIGN_PASS=test-only-pass "$SIGN" --key "$T/key-enc.pem" \
    --version 1.2.3 --build 3 --min-from 1 --issued-at 1700000000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/enc"
openssl pkey -in "$T/key-enc.pem" -passin pass:test-only-pass -pubout -out "$T/enc-pub.pem"
got=$("$VERIFY" "$T/enc-pub.pem" "$T/enc/update-manifest.txt" "$T/enc/update-manifest.b.sig" b 1 0 0)
if [ "$got" != OK ]; then
    echo "encrypted key returned $got" >&2
    exit 1
fi

openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$T/k1.pem"
openssl pkey -in "$T/k1.pem" -pubout -out "$T/k1.pub"
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$T/k2.pem"
openssl pkey -in "$T/k2.pem" -pubout -out "$T/k2.pub"
cat "$T/k1.pub" "$T/pub.pem" > "$T/trust.pem"
"$SIGN" --keyset-sign --key "$T/key.pem" --keyset 2 --pub1 "$T/k1.pub" --pub2 "$T/k2.pub" \
    --out "$T/ks"
got=$("$VERIFY" --keyset "$T/trust.pem" "$T/ks/update-keyset.txt" "$T/ks/update-keyset.sig")
if [ "$got" != OK ]; then
    echo "key-set verifier returned $got" >&2
    exit 1
fi

mkdir -p "$T/bin"
cat > "$T/bin/openssl" << 'EOF'
#!/bin/sh
real=/usr/bin/openssl
for a in "$@"; do
    if [ "$a" = "-verify" ]; then
        exit 1
    fi
done
exec "$real" "$@"
EOF
chmod 755 "$T/bin/openssl"
if PATH="$T/bin:$PATH" "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 4 --min-from 1 \
    --issued-at 1700000000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/badverify"; then
    echo "FAIL sign-self-verify-slots" >&2
    exit 1
fi
if [ -e "$T/badverify/update-manifest.a.sig" ] || [ -e "$T/badverify/update-manifest.b.sig" ]; then
    echo "failed self-verify left a signature" >&2
    exit 1
fi
if PATH="$T/bin:$PATH" "$SIGN" --keyset-sign --key "$T/key.pem" --keyset 3 \
    --pub1 "$T/k1.pub" --pub2 "$T/k2.pub" --out "$T/ksbad"; then
    echo "keyset self-verify accepted a failing openssl" >&2
    exit 1
fi
if [ -e "$T/ksbad/update-keyset.sig" ] || [ -e "$T/ksbad/update-keyset.txt" ]; then
    echo "failed keyset self-verify left an output" >&2
    exit 1
fi

if "$SIGN" --keyset-sign --key "$T/key.pem" --keyset 4 --pub1 "$T/k1.pub" --out "$T/ksone"; then
    echo "keyset-sign without --pub2 was accepted" >&2
    exit 1
fi
if "$SIGN" --keyset-sign --key "$T/key.pem" --keyset 4 --pub1 "$T/k1.pub" --pub2 "$T/k1.pub" \
    --out "$T/kssame"; then
    echo "identical keyset keys were accepted" >&2
    exit 1
fi

"$SIGN" --key "$T/key.pem" --version 1.2.3 --build 8 --min-from 1 \
    --issued-at 1700000000 --prev-issued-at 1636928000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/jumpok-iss"
if "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 8 --min-from 1 \
    --issued-at 1700000001 --prev-issued-at 1636928000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/jumpbad-iss"; then
    echo "issued_at over the two-year cap was signed" >&2
    exit 1
fi
if "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 8 --min-from 1 \
    --issued-at 4102444801 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/ceilbad"; then
    echo "issued_at above the year-2100 ceiling was signed" >&2
    exit 1
fi
"$SIGN" --key "$T/key.pem" --version 1.2.3 --build 8 --min-from 1 \
    --issued-at 4102444800 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/ceilok"
if ! grep -qx 'issued_at=4102444800' "$T/ceilok/update-manifest.txt"; then
    echo "ceiling issued_at was not signed" >&2
    exit 1
fi
if "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 8 --min-from 1 \
    --issued-at 1700000000000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/msiss"; then
    echo "millisecond issued_at was signed" >&2
    exit 1
fi

if "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 8 --min-from 1 --sde 12345678901 \
    --issued-at 1700000000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/sde11"; then
    echo "11-digit sde was signed" >&2
    exit 1
fi
if "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 8 --min-from 1 --sde 01 \
    --issued-at 1700000000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/sde01"; then
    echo "non-canonical sde was signed" >&2
    exit 1
fi
"$SIGN" --key "$T/key.pem" --version 1.2.3 --build 8 --min-from 1 --sde 1234567890 \
    --issued-at 1700000000 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/sde10"
if ! grep -qx 'sde=1234567890' "$T/sde10/update-manifest.txt"; then
    echo "10-digit sde was not signed" >&2
    exit 1
fi

echo "test_sign_sh ok"
