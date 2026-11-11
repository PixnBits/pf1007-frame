#!/bin/sh
# Throwaway P-256 key in this temp dir. tools/release/sign.sh must accept it
# and must refuse a key path inside the repository.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
SIGN=$ROOT/tools/release/sign.sh
VERIFY=$ROOT/out/bin/pf1007-update-verify
T=$(mktemp -d "${TMPDIR:-/tmp}/sign-sh.XXXXXX")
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
    --version 1.2.3 --build 2 --min-from 1 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/refused"; then
    echo "a key inside the repository was accepted" >&2
    exit 1
fi

"$SIGN" --key "$T/key.pem" --version 1.2.3 --build 2 --min-from 1 --sde 0 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/out"
got=$("$VERIFY" "$T/pub.pem" "$T/out/update-manifest.txt" "$T/out/update-manifest.sig" 1 0 0)
if [ "$got" != OK ]; then
    echo "verifier returned $got" >&2
    exit 1
fi

cp "$T/out/update-manifest.txt" "$T/tampered.txt"
printf 'x' >> "$T/tampered.txt"
got=$("$VERIFY" "$T/pub.pem" "$T/tampered.txt" "$T/out/update-manifest.sig" 1 0 0 || true)
if [ "$got" != BADSIG ]; then
    echo "tampered manifest returned $got" >&2
    exit 1
fi
got=$("$VERIFY" "$T/pub.pem" "$T/out/update-manifest.txt" "$T/out/update-manifest.sig" 2 0 0 || true)
if [ "$got" != OLD ]; then
    echo "equal build returned $got" >&2
    exit 1
fi

if "$SIGN" --key "$T/key.pem" --version 1.2.3 --build 4294967295 --min-from 1 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/ceiling"; then
    echo "build 4294967295 was signed" >&2
    exit 1
fi
"$SIGN" --key "$T/key.pem" --version 1.2.3 --build 4294967294 --min-from 1 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/top"
got=$("$VERIFY" "$T/pub.pem" "$T/top/update-manifest.txt" "$T/top/update-manifest.sig" 4294967293 0 0)
if [ "$got" != OK ]; then
    echo "max build returned $got" >&2
    exit 1
fi

# Throwaway test passphrase. Not a release secret.
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -aes-256-cbc \
    -pass pass:test-only-pass -out "$T/key-enc.pem"
PF_SIGN_PASS=test-only-pass "$SIGN" --key "$T/key-enc.pem" \
    --version 1.2.3 --build 3 --min-from 1 \
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/enc"
openssl pkey -in "$T/key-enc.pem" -passin pass:test-only-pass -pubout -out "$T/enc-pub.pem"
got=$("$VERIFY" "$T/enc-pub.pem" "$T/enc/update-manifest.txt" "$T/enc/update-manifest.sig" 1 0 0)
if [ "$got" != OK ]; then
    echo "encrypted key returned $got" >&2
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
    --zimage "$T/zImage" --dtb "$T/dtb" --initrd "$T/uInitrd" \
    --out "$T/badverify"; then
    echo "self-verify accepted a failing openssl" >&2
    exit 1
fi
if [ -e "$T/badverify/update-manifest.sig" ]; then
    echo "failed self-verify left a signature" >&2
    exit 1
fi
echo "test_sign_sh ok"
