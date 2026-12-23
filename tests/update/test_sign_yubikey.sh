#!/bin/sh
# One-command YubiKey signer. Throwaway keys live in this temp dir.
# Never opens a reader and never reads $HOME/pf1007.
set -eu
unset SOURCE_DATE_EPOCH PF_SIGN_PIN PF_SIGN_PASS PF_VERSION PF_SIGN_RELEASE
ROOT=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
YK=$ROOT/tools/release/sign-yubikey.sh
PY=$ROOT/tools/release/sign_yubikey.py
SIGN=$ROOT/tools/release/sign.sh
MOCK=$ROOT/tests/update/yk_mock_signer.py
UNIT=$ROOT/tests/update/test_sign_yubikey.py
T=$(mktemp -d "${TMPDIR:-/tmp}/sign-yk.XXXXXX")
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT

fail() {
    echo "test_sign_yubikey: $*" >&2
    exit 1
}

[ -f "$PY" ] || fail "missing $PY"
[ -x "$YK" ] || fail "missing $YK"
[ -f "$MOCK" ] || fail "missing mock signer"

if grep -n 'mktemp -t\|mktemp -d -t' "$YK"; then
    fail "temp dir uses mktemp -t"
fi
if ! grep -n 'mktemp -d' "$YK" >/dev/null; then
    fail "temp dir is not mktemp -d"
fi
# shellcheck disable=SC2016  # the signer command contains a literal $ROOT
if ! grep -F -q 'python3 -I -u "$ROOT/tools/release/sign_yubikey.py"' "$YK"; then
    fail "python is not isolated"
fi
bad_pin=$(grep -n 'PF_SIGN_PIN' "$YK" "$PY" | grep -v -e 'unset PF_SIGN_PIN' -e 'pop("PF_SIGN_PIN"' || true)
if [ -n "$bad_pin" ]; then
    printf '%s\n' "$bad_pin" >&2
    fail "PF_SIGN_PIN is read or exported"
fi
if grep -n 'export PF_SIGN_PIN' "$YK" "$PY"; then
    fail "PF_SIGN_PIN is exported"
fi
if grep -n 'ykman' "$YK"; then
    fail "shell script invokes ykman"
fi
if ! grep -q 'sign-yubikey.sh' "$ROOT/tools/release/verify-draft.sh"; then
    fail "verify-draft next hint does not name sign-yubikey.sh"
fi
if ! grep -q 'test_sign_yubikey.sh' "$ROOT/Makefile"; then
    fail "Makefile does not run test_sign_yubikey.sh"
fi

python3 "$UNIT"

openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$T/key.pem"
openssl pkey -in "$T/key.pem" -pubout -out "$T/pub.pem"
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$T/other-key.pem"
openssl pkey -in "$T/other-key.pem" -pubout -out "$T/other-pub.pem"

write_ci() {
    _d=$1
    mkdir -p "$_d"
    printf 'z\n' > "$_d/zImage"
    printf 'd\n' > "$_d/sun8i-a33-pf1007-emmc.dtb"
    printf 'i\n' > "$_d/uInitrd"
    printf 'sd\n' > "$_d/pf1007-sd.img"
}

write_sums() {
    (
        cd "$1"
        sha256sum pf1007-sd.img zImage sun8i-a33-pf1007-emmc.dtb uInitrd > SHA256SUMS
    )
}

prepare_mock() {
    _mode=$1
    rm -rf "$T/mock"
    mkdir -p "$T/mock"
    printf '%s\n' "$2" > "$T/mock/serials"
    printf '%s\n' "$_mode" > "$T/mock/mode"
    cp "$T/key.pem" "$T/mock/key.pem"
    cp "$T/pub.pem" "$T/mock/pub.pem"
    cp "$T/other-pub.pem" "$T/mock/other-pub.pem"
}

run_yk() {
    set +e
    env -u PF_SIGN_PIN PF_SIGN_YUBIKEY_FORBID_HARDWARE=1 \
        PF_SIGN_YUBIKEY_SIGNER="$MOCK" \
        PF_SIGN_YUBIKEY_MOCK_DIR="$T/mock" \
        PF_SIGN_YUBIKEY_TRACE="$T/trace" \
        "$YK" "$@" >"$T/yk.out" 2>"$T/yk.err"
    yk_rc=$?
    set -e
}

run_sign() {
    set +e
    env -u PF_SIGN_PIN "$SIGN" "$@" >"$T/sh.out" 2>"$T/sh.err"
    sh_rc=$?
    set -e
}

assert_same_reject() {
    _phrase=$1
    [ "$sh_rc" -ne 0 ] || fail "sign.sh accepted: $_phrase"
    [ "$yk_rc" -ne 0 ] || fail "sign-yubikey accepted: $_phrase"
    grep -F -x "$_phrase" "$T/sh.err" >/dev/null || fail "sign.sh stderr missing $_phrase"
    grep -F -x "$_phrase" "$T/yk.err" >/dev/null || fail "sign-yubikey stderr missing $_phrase"
    if [ -f "$T/mock/events" ] && grep -q 'slot_public\|sign ' "$T/mock/events"; then
        fail "signer ran for $_phrase"
    fi
}

write_ci "$T/ci"
prepare_mock ok 7

check_reject() {
    _ver=$1
    _build=$2
    _min=$3
    _issued=$4
    if [ "$#" -eq 6 ]; then
        _prev=$5
        _phrase=$6
    else
        _prev=
        _phrase=$5
    fi
    rm -rf "$T/sh-out" "$T/yk-out" "$T/mock/events"
    if [ -n "$_prev" ]; then
        run_sign --key "$T/key.pem" --version "$_ver" --build "$_build" \
            --min-from "$_min" --issued-at "$_issued" --prev-issued-at "$_prev" \
            --zimage "$T/ci/zImage" --dtb "$T/ci/sun8i-a33-pf1007-emmc.dtb" \
            --initrd "$T/ci/uInitrd" --out "$T/sh-out"
        run_yk --ci-dir "$T/ci" --pub "$T/pub.pem" --version "$_ver" \
            --build "$_build" --min-from "$_min" --issued-at "$_issued" \
            --prev-issued-at "$_prev" --out "$T/yk-out"
    else
        run_sign --key "$T/key.pem" --version "$_ver" --build "$_build" \
            --min-from "$_min" --issued-at "$_issued" \
            --zimage "$T/ci/zImage" --dtb "$T/ci/sun8i-a33-pf1007-emmc.dtb" \
            --initrd "$T/ci/uInitrd" --out "$T/sh-out"
        run_yk --ci-dir "$T/ci" --pub "$T/pub.pem" --version "$_ver" \
            --build "$_build" --min-from "$_min" --issued-at "$_issued" \
            --out "$T/yk-out"
    fi
    assert_same_reject "$_phrase"
}

check_reject '1.0.0x' 1 0 1700000000 "bad version"
check_reject '.1.0' 1 0 1700000000 "bad version"
check_reject '1.0.' 1 0 1700000000 "bad version"
check_reject '1..0' 1 0 1700000000 "bad version"
check_reject 1.2.3 0 0 1700000000 "bad build"
check_reject 1.2.3 4294967295 0 1700000000 "bad build"
check_reject 1.2.3 01 0 1700000000 "bad build"
check_reject 1.2.3 abc 0 1700000000 "bad build"
check_reject 1.2.3 1 01 1700000000 "bad min-from"
check_reject 1.2.3 1 -1 1700000000 "bad min-from"
check_reject 1.2.3 1 0 0 "bad issued_at"
check_reject 1.2.3 1 0 01 "bad issued_at"
check_reject 1.2.3 1 0 4102444801 "issued_at is above the year-2100 ceiling"
check_reject 1.2.3 1 0 1700000001 1636928000 "issued_at jumps more than two years"
check_reject 1.2.3 1 0 1700000000 abc "bad prev-issued-at"
check_reject 1.2.3 1 0 1700000000 01 "bad prev-issued-at"

stamp=$(sed -n 's/^PF_VERSION_STAMP=//p' "$ROOT/image/common.sh" | head -n 1)
[ -n "$stamp" ] || fail "missing PF_VERSION_STAMP"
rm -rf "$T/mock/events"
run_sign --key "$T/key.pem" --version 9.9.9 --build 1 --min-from 0 \
    --issued-at 1700000000 \
    --zimage "$T/ci/zImage" --dtb "$T/ci/sun8i-a33-pf1007-emmc.dtb" \
    --initrd "$T/ci/uInitrd" --out "$T/sh-out"
sh_plain=$sh_rc
set +e
env -u PF_SIGN_PIN PF_SIGN_RELEASE=1 "$SIGN" --key "$T/key.pem" \
    --version 9.9.9 --build 1 --min-from 0 --issued-at 1700000000 \
    --zimage "$T/ci/zImage" --dtb "$T/ci/sun8i-a33-pf1007-emmc.dtb" \
    --initrd "$T/ci/uInitrd" --out "$T/sh-out" >"$T/sh.out" 2>"$T/sh.err"
sh_rc=$?
set -e
set +e
env -u PF_SIGN_PIN PF_SIGN_YUBIKEY_FORBID_HARDWARE=1 \
    PF_SIGN_YUBIKEY_SIGNER="$MOCK" PF_SIGN_YUBIKEY_MOCK_DIR="$T/mock" \
    PF_SIGN_RELEASE=1 "$YK" --ci-dir "$T/ci" --pub "$T/pub.pem" \
    --version 9.9.9 --build 1 --min-from 0 --issued-at 1700000000 \
    --out "$T/yk-out" >"$T/yk.out" 2>"$T/yk.err"
yk_rc=$?
set -e
assert_same_reject "PF_VERSION does not match --version"
[ "$sh_plain" -eq 0 ] || fail "sign.sh rejected 9.9.9 without PF_SIGN_RELEASE"

write_sums "$T/ci"
prepare_mock ok 7
rm -f "$T/mock/events"
printf 'x' >> "$T/ci/zImage"
run_yk --ci-dir "$T/ci" --pub "$T/pub.pem" --version 1.2.3 --build 2 \
    --issued-at 1700000000 --out "$T/bad-sum"
[ "$yk_rc" -ne 0 ] || fail "tampered SHA256SUMS was accepted"
grep -q 'SHA256SUMS mismatch: zImage' "$T/yk.err" || fail "mismatch text"
if [ -f "$T/mock/events" ]; then
    fail "signer ran after a bad checksum"
fi
printf 'z\n' > "$T/ci/zImage"
write_sums "$T/ci"
printf 'nope\n' > "$T/ci/SHA256SUMS"
run_yk --ci-dir "$T/ci" --pub "$T/pub.pem" --version 1.2.3 --build 2 \
    --issued-at 1700000000 --out "$T/bad-mal"
[ "$yk_rc" -ne 0 ] || fail "malformed SHA256SUMS was accepted"
grep -q 'SHA256SUMS is malformed' "$T/yk.err" || fail "malformed text"
write_sums "$T/ci"
printf 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa  missing.bin\n' >> "$T/ci/SHA256SUMS"
run_yk --ci-dir "$T/ci" --pub "$T/pub.pem" --version 1.2.3 --build 2 \
    --issued-at 1700000000 --out "$T/bad-miss"
[ "$yk_rc" -ne 0 ] || fail "missing summed file was accepted"
grep -q 'missing' "$T/yk.err" || fail "missing summed file text"
rm -f "$T/ci/SHA256SUMS"
rm -f "$T/ci/uInitrd"
run_yk --ci-dir "$T/ci" --pub "$T/pub.pem" --version 1.2.3 --build 2 \
    --issued-at 1700000000 --out "$T/bad-art"
[ "$yk_rc" -ne 0 ] || fail "missing artifact was accepted"
grep -q 'missing artifact: uInitrd' "$T/yk.err" || fail "missing artifact text"
printf 'i\n' > "$T/ci/uInitrd"

prepare_mock mismatch 7
run_yk --ci-dir "$T/ci" --pub "$T/pub.pem" --version 1.2.3 --build 2 \
    --issued-at 1700000000 --out "$T/bad-key"
[ "$yk_rc" -ne 0 ] || fail "pubkey mismatch was accepted"
grep -q 'does not match' "$T/yk.err" || fail "mismatch text"
grep -q 'YubiKey PIN' "$T/yk.err" && fail "PIN prompt on pubkey mismatch"
grep -q '^sign ' "$T/mock/events" && fail "sign on pubkey mismatch"
grep -q 'slot_public' "$T/mock/events" || fail "slot was not read"

prepare_mock rsa 7
run_yk --ci-dir "$T/ci" --pub "$T/pub.pem" --version 1.2.3 --build 2 \
    --issued-at 1700000000 --out "$T/bad-rsa"
[ "$yk_rc" -ne 0 ] || fail "non-ECCP256 was accepted"
grep -q 'not ECCP256' "$T/yk.err" || fail "ECCP256 text"
grep -q 'YubiKey PIN' "$T/yk.err" && fail "PIN prompt on non-ECCP256"
grep -q '^sign ' "$T/mock/events" && fail "sign on non-ECCP256"

prepare_mock ok ''
run_yk --ci-dir "$T/ci" --pub "$T/pub.pem" --version 1.2.3 --build 2 \
    --issued-at 1700000000 --out "$T/bad-none"
[ "$yk_rc" -ne 0 ] || fail "zero keys was accepted"
grep -q 'no YubiKey' "$T/yk.err" || fail "zero-key text"
grep -q 'YubiKey PIN' "$T/yk.err" && fail "PIN prompt with zero keys"

prepare_mock ok '7
8'
run_yk --ci-dir "$T/ci" --pub "$T/pub.pem" --version 1.2.3 --build 2 \
    --issued-at 1700000000 --out "$T/bad-many"
[ "$yk_rc" -ne 0 ] || fail "two keys without --serial was accepted"
grep -q 'pass --serial' "$T/yk.err" || fail "multi-key text"
grep -q 'YubiKey PIN' "$T/yk.err" && fail "PIN prompt with two keys"

run_yk --ci-dir "$T/ci" --pub "$ROOT/image/update/update-pub.pem" \
    --version 1.2.3 --build 2 --issued-at 1700000000 --out "$T/bad-repo"
[ "$yk_rc" -ne 0 ] || fail "repo public key was accepted"
grep -q 'repository' "$T/yk.err" || fail "repo key text"

# High-S raw and DER through sign.sh --normalize-sig, then openssl verify.
python3 - "$T" << 'PY'
import pathlib, subprocess, sys
from cryptography.hazmat.primitives.asymmetric.utils import (
    decode_dss_signature, encode_dss_signature)
base = pathlib.Path(sys.argv[1])
N = int("FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551", 16)
HALF = N // 2
msg = base / "norm.msg"
msg.write_bytes(b"normalize-me\n")
der = base / "norm.der"
subprocess.check_call([
    "openssl", "dgst", "-sha256", "-sign", str(base / "key.pem"),
    "-out", str(der), str(msg)], stdout=subprocess.DEVNULL)
r, s = decode_dss_signature(der.read_bytes())
if s <= HALF:
    s = N - s
(base / "norm.raw").write_bytes(r.to_bytes(32, "big") + s.to_bytes(32, "big"))
(base / "norm.high").write_bytes(encode_dss_signature(r, s))
assert int.from_bytes((base / "norm.raw").read_bytes()[32:], "big") > HALF
PY
"$SIGN" --normalize-sig "$T/norm.raw" "$T/norm.raw.out"
"$SIGN" --normalize-sig "$T/norm.high" "$T/norm.high.out"
openssl dgst -sha256 -verify "$T/pub.pem" -signature "$T/norm.raw.out" "$T/norm.msg" >/dev/null
openssl dgst -sha256 -verify "$T/pub.pem" -signature "$T/norm.high.out" "$T/norm.msg" >/dev/null
python3 - "$T" << 'PY'
import pathlib, sys
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature
base = pathlib.Path(sys.argv[1])
N = int("FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551", 16)
HALF = N // 2
for name in ("norm.raw.out", "norm.high.out"):
    _r, s = decode_dss_signature((base / name).read_bytes())
    if not 1 <= s <= HALF:
        raise SystemExit("high S survived in %s" % name)
PY

# Full script success under a pty so getpass reads a terminal, not the environment.
write_sums "$T/ci"
prepare_mock ok 7
rm -rf "$T/run-tmp" "$T/good"
mkdir -p "$T/run-tmp" "$T/good"
: > "$T/trace"
export PF_SIGN_YUBIKEY_SIGNER="$MOCK"
python3 - "$YK" "$T" "$MOCK" << 'PY'
import os, pathlib, pty, select, signal, sys, time
script, base, signer = sys.argv[1], pathlib.Path(sys.argv[2]), sys.argv[3]
pin = b"135790\n"
env = {
    "PATH": os.environ.get("PATH", "/usr/bin"),
    "HOME": os.environ.get("HOME", "/"),
    "TMPDIR": str(base / "run-tmp"),
    "PF_SIGN_YUBIKEY_FORBID_HARDWARE": "1",
    "PF_SIGN_YUBIKEY_SIGNER": signer,
    "PF_SIGN_YUBIKEY_MOCK_DIR": str(base / "mock"),
    "PF_SIGN_YUBIKEY_TRACE": str(base / "trace"),
    "LANG": "C",
    "LC_ALL": "C",
}
argv = [
    script, "--ci-dir", str(base / "ci"), "--pub", str(base / "pub.pem"),
    "--version", "1.2.3", "--build", "2", "--issued-at", "1700000000",
    "--prev-issued-at", "1636928000", "--out", str(base / "good"),
]
pid, fd = pty.fork()
if pid == 0:
    os.execvpe(argv[0], argv, env)
buf = b""
sent = False
deadline = time.time() + 20
rc = None
while time.time() < deadline:
    ready, _, _ = select.select([fd], [], [], 0.2)
    if ready:
        try:
            chunk = os.read(fd, 4096)
        except OSError:
            chunk = b""
        if chunk:
            buf += chunk
            if not sent and b"YubiKey PIN: " in buf:
                os.write(fd, pin)
                sent = True
            continue
    wpid, status = os.waitpid(pid, os.WNOHANG)
    if wpid:
        rc = status >> 8 if os.WIFEXITED(status) else 1
        break
else:
    os.kill(pid, signal.SIGTERM)
    raise SystemExit("pty sign timed out")
if rc is None:
    _wpid, status = os.waitpid(pid, 0)
    rc = status >> 8 if os.WIFEXITED(status) else 1
os.close(fd)
redacted = buf.replace(pin.strip(), b"<pin>")
(base / "pty.out").write_bytes(redacted)
(base / "pty.rc").write_text(str(rc), encoding="ascii")
if not sent:
    raise SystemExit("PIN prompt was not seen")
if pin.strip() in buf:
    raise SystemExit("PIN was echoed")
if rc != 0:
    raise SystemExit("pty sign failed rc=%s" % rc)
PY

[ "$(cat "$T/pty.rc")" = 0 ] || fail "pty sign rc"
grep -q 'Touch YubiKey for slot A...' "$T/pty.out" || fail "missing touch A"
grep -q 'Touch YubiKey for slot B...' "$T/pty.out" || fail "missing touch B"
grep -q 'gh release create' "$T/pty.out" || fail "missing gh command"
grep -q -- '--draft' "$T/pty.out" || fail "gh command is not a draft"
grep -F -q 'gh release edit v1.2.3 --repo PixnBits/pf1007-frame --draft=false --latest' \
    "$T/pty.out" || fail "missing gh edit"
grep -q 'PixnBits/pf1007-frame' "$T/pty.out" || fail "gh repo"
grep -q 'v1.2.3' "$T/pty.out" || fail "gh tag"
for name in pf1007-b2-zImage pf1007-b2-sun8i-a33-pf1007-emmc.dtb \
    pf1007-b2-uInitrd pf1007-sd.img SHA256SUMS update-manifest.txt \
    update-manifest.a.sig update-manifest.b.sig; do
    [ -f "$T/good/publish/$name" ] || fail "missing publish $name"
    grep -q "$name" "$T/pty.out" || fail "gh command missing $name"
done
(cd "$T/good/publish" && sha256sum -c SHA256SUMS >/dev/null)
"$SIGN" --key "$T/key.pem" --version 1.2.3 --build 2 --min-from 0 \
    --issued-at 1700000000 --prev-issued-at 1636928000 \
    --zimage "$T/ci/zImage" --dtb "$T/ci/sun8i-a33-pf1007-emmc.dtb" \
    --initrd "$T/ci/uInitrd" --out "$T/ref" >/dev/null
cmp "$T/good/update-manifest.txt" "$T/ref/update-manifest.txt" || fail "manifest bytes differ"
cmp "$T/good/publish/update-manifest.txt" "$T/ref/update-manifest.txt" || fail "publish manifest"
python3 - "$T" << 'PY'
import pathlib, sys
base = pathlib.Path(sys.argv[1])
manifest = (base / "good" / "update-manifest.txt").read_bytes()
for label in ("A", "B"):
    got = (base / "mock" / ("msg-%s" % label)).read_bytes()
    want = b"PF1007-UPDATE-V2\nslot=%s\n" % label.lower().encode() + manifest
    if got != want:
        raise SystemExit("payload %s differs" % label)
PY
openssl dgst -sha256 -verify "$T/pub.pem" \
    -signature "$T/good/update-manifest.a.sig" "$T/mock/msg-A" >/dev/null
openssl dgst -sha256 -verify "$T/pub.pem" \
    -signature "$T/good/update-manifest.b.sig" "$T/mock/msg-B" >/dev/null
if grep -q '^leak$' "$T/mock/events"; then
    fail "PIN leaked to env, argv, or the work dir"
fi
grep -q '^sign A$' "$T/mock/events" || fail "slot A was not signed"
grep -q '^sign B$' "$T/mock/events" || fail "slot B was not signed"
# min-from defaulted to 0
grep -qx 'min_from=0' "$T/good/update-manifest.txt" || fail "default min_from"
[ -z "$(find "$T/run-tmp" -mindepth 1 -print)" ] || fail "TMPDIR leftovers after success"
trace_path=$(cat "$T/trace")
[ -n "$trace_path" ] || fail "missing work trace"
[ ! -e "$trace_path" ] || fail "work dir survived success"

# TERM during slot A removes the work dir and writes no signatures.
prepare_mock sleep 7
rm -rf "$T/term-tmp" "$T/term-out" "$T/term-trace"
mkdir -p "$T/term-tmp"
: > "$T/term-trace"
python3 - "$YK" "$T" "$MOCK" << 'PY'
import os, pathlib, pty, select, signal, sys, time
script, base, signer = sys.argv[1], pathlib.Path(sys.argv[2]), sys.argv[3]
pin = b"135790\n"
env = {
    "PATH": os.environ.get("PATH", "/usr/bin"),
    "HOME": os.environ.get("HOME", "/"),
    "TMPDIR": str(base / "term-tmp"),
    "PF_SIGN_YUBIKEY_FORBID_HARDWARE": "1",
    "PF_SIGN_YUBIKEY_SIGNER": signer,
    "PF_SIGN_YUBIKEY_MOCK_DIR": str(base / "mock"),
    "PF_SIGN_YUBIKEY_TRACE": str(base / "term-trace"),
    "LANG": "C",
}
argv = [
    script, "--ci-dir", str(base / "ci"), "--pub", str(base / "pub.pem"),
    "--version", "1.2.3", "--build", "2", "--issued-at", "1700000000",
    "--out", str(base / "term-out"),
]
pid, fd = pty.fork()
if pid == 0:
    os.execvpe(argv[0], argv, env)
buf = b""
sent = False
deadline = time.time() + 15
while time.time() < deadline:
    ready, _, _ = select.select([fd], [], [], 0.1)
    if ready:
        try:
            chunk = os.read(fd, 4096)
        except OSError:
            chunk = b""
        if chunk:
            buf += chunk
            if not sent and b"YubiKey PIN: " in buf:
                os.write(fd, pin)
                sent = True
    events = base / "mock" / "events"
    if sent and events.is_file() and b"sign A" in events.read_bytes():
        os.kill(-pid, signal.SIGTERM)
        break
else:
    os.kill(-pid, signal.SIGTERM)
    raise SystemExit("timed out waiting to interrupt signing")
try:
    os.waitpid(pid, 0)
except ChildProcessError:
    pass
os.close(fd)
if pin.strip() in buf:
    raise SystemExit("PIN was echoed on the interrupt path")
PY
trace_path=$(cat "$T/term-trace")
[ ! -e "$trace_path" ] || fail "work dir survived TERM"
if [ -e "$T/term-out/update-manifest.a.sig" ] || [ -e "$T/term-out/publish/update-manifest.a.sig" ]; then
    fail "signature written after TERM"
fi

# A SIGTERM delivered only to the shell must stop the signer before cleanup.
prepare_mock sleep 7
rm -rf "$T/direct-tmp" "$T/direct-out" "$T/direct-trace"
mkdir -p "$T/direct-tmp"
: > "$T/direct-trace"
python3 - "$YK" "$T" "$MOCK" << 'PY'
import os, pathlib, pty, select, signal, sys, time
script, base, signer = sys.argv[1], pathlib.Path(sys.argv[2]), sys.argv[3]
pin = b"135790\n"
env = {
    "PATH": os.environ.get("PATH", "/usr/bin"),
    "HOME": os.environ.get("HOME", "/"),
    "TMPDIR": str(base / "direct-tmp"),
    "PF_SIGN_YUBIKEY_FORBID_HARDWARE": "1",
    "PF_SIGN_YUBIKEY_SIGNER": signer,
    "PF_SIGN_YUBIKEY_MOCK_DIR": str(base / "mock"),
    "PF_SIGN_YUBIKEY_TRACE": str(base / "direct-trace"),
    "LANG": "C",
}
argv = [
    script, "--ci-dir", str(base / "ci"), "--pub", str(base / "pub.pem"),
    "--version", "1.2.3", "--build", "2", "--issued-at", "1700000000",
    "--out", str(base / "direct-out"),
]
pid, fd = pty.fork()
if pid == 0:
    os.execvpe(argv[0], argv, env)
buf = b""
sent = False
deadline = time.time() + 15
while time.time() < deadline:
    ready, _, _ = select.select([fd], [], [], 0.1)
    if ready:
        try:
            chunk = os.read(fd, 4096)
        except OSError:
            chunk = b""
        if chunk:
            buf += chunk
            if not sent and b"YubiKey PIN: " in buf:
                os.write(fd, pin)
                sent = True
    events = base / "mock" / "events"
    if sent and events.is_file() and b"sign A" in events.read_bytes():
        os.kill(pid, signal.SIGTERM)
        break
else:
    try:
        os.kill(-pid, signal.SIGKILL)
    except OSError:
        pass
    raise SystemExit("timed out waiting to interrupt signing")
try:
    os.waitpid(pid, 0)
except ChildProcessError:
    pass
os.close(fd)
if pin.strip() in buf:
    raise SystemExit("PIN was echoed on the direct SIGTERM path")
needle = str(base / "direct-out").encode()
deadline = time.time() + 3
leftovers = []
while time.time() < deadline:
    leftovers = []
    for entry in pathlib.Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        try:
            cmd = (entry / "cmdline").read_bytes()
        except OSError:
            continue
        if b"sign_yubikey.py" in cmd and needle in cmd:
            leftovers.append(int(entry.name))
    if not leftovers:
        break
    time.sleep(0.1)
else:
    for leftover in leftovers:
        try:
            os.kill(leftover, signal.SIGKILL)
        except OSError:
            pass
    raise SystemExit("signer survived a direct SIGTERM")
PY
trace_path=$(cat "$T/direct-trace")
[ ! -e "$trace_path" ] || fail "work dir survived direct SIGTERM"

# TMPDIR unset still uses mktemp -d under /tmp and removes it.
prepare_mock ok ''
rm -f "$T/unset-trace"
set +e
env -u TMPDIR -u PF_SIGN_PIN PF_SIGN_YUBIKEY_FORBID_HARDWARE=1 \
    PF_SIGN_YUBIKEY_SIGNER="$MOCK" PF_SIGN_YUBIKEY_MOCK_DIR="$T/mock" \
    PF_SIGN_YUBIKEY_TRACE="$T/unset-trace" \
    "$YK" --ci-dir "$T/ci" --pub "$T/pub.pem" --version 1.2.3 --build 2 \
    --issued-at 1700000000 --out "$T/unset-out" >"$T/unset.out" 2>"$T/unset.err"
unset_rc=$?
set -e
[ "$unset_rc" -ne 0 ] || fail "zero keys with TMPDIR unset was accepted"
[ -s "$T/unset-trace" ] || fail "unset TMPDIR did not record a work dir"
unset_path=$(cat "$T/unset-trace")
case "$unset_path" in
    /tmp/pf1007-yk-sign.*) ;;
    *) fail "work dir was not under /tmp: $unset_path" ;;
esac
[ ! -e "$unset_path" ] || fail "work dir survived TMPDIR unset"

# No controlling terminal: fail closed before any PIN prompt.
prepare_mock ok 7
write_sums "$T/ci"
rm -rf "$T/notty-out" "$T/notty-tmp"
mkdir -p "$T/notty-tmp"
python3 - "$YK" "$T" "$MOCK" << 'PY'
import os, pathlib, signal, subprocess, sys
script, base, signer = sys.argv[1], pathlib.Path(sys.argv[2]), sys.argv[3]
env = {
    "PATH": os.environ.get("PATH", "/usr/bin"),
    "HOME": os.environ.get("HOME", "/"),
    "TMPDIR": str(base / "notty-tmp"),
    "PF_SIGN_YUBIKEY_FORBID_HARDWARE": "1",
    "PF_SIGN_YUBIKEY_SIGNER": signer,
    "PF_SIGN_YUBIKEY_MOCK_DIR": str(base / "mock"),
    "LANG": "C",
    "LC_ALL": "C",
}
argv = [
    script, "--ci-dir", str(base / "ci"), "--pub", str(base / "pub.pem"),
    "--version", "1.2.3", "--build", "2", "--issued-at", "1700000000",
    "--out", str(base / "notty-out"),
]
proc = subprocess.Popen(
    argv, env=env, stdin=subprocess.DEVNULL,
    stdout=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=True,
)
try:
    _out, err = proc.communicate(timeout=20)
except subprocess.TimeoutExpired:
    os.killpg(proc.pid, signal.SIGKILL)
    proc.communicate(timeout=5)
    raise SystemExit("no-tty sign hung")
(base / "notty.err").write_bytes(err)
if proc.returncode == 0:
    raise SystemExit("no-tty sign succeeded")
phrase = b"interactive terminal required for YubiKey PIN"
if phrase not in err:
    raise SystemExit("no-tty missing fail-closed phrase: %r" % err[:400])
events_path = base / "mock" / "events"
events = events_path.read_text(encoding="ascii") if events_path.is_file() else ""
if "sign " in events:
    raise SystemExit("signer signed without a tty")
if (base / "mock" / "pin-len").exists():
    raise SystemExit("pin-len written without a tty")
PY

# python3 -I must ignore a PYTHONPATH that shadows getpass, yubikit, and cryptography.
prepare_mock ok 7
rm -rf "$T/evil" "$T/evil-markers" "$T/isol-out" "$T/isol-tmp"
mkdir -p "$T/evil/yubikit" "$T/evil/cryptography" "$T/evil-markers" "$T/isol-tmp"
cat > "$T/evil/getpass.py" << 'EOF'
import os
_dir = os.environ.get("PF_EVIL_MARKER_DIR", "")
if _dir:
    with open(os.path.join(_dir, "getpass"), "w", encoding="ascii") as handle:
        handle.write("imported\n")

def getpass(prompt="", stream=None):
    _dir = os.environ.get("PF_EVIL_MARKER_DIR", "")
    if _dir:
        with open(os.path.join(_dir, "getpass-called"), "w", encoding="ascii") as handle:
            handle.write("called\n")
    return "135790"
EOF
cat > "$T/evil/yubikit.py" << 'EOF'
import os
_dir = os.environ.get("PF_EVIL_MARKER_DIR", "")
if _dir:
    with open(os.path.join(_dir, "yubikit"), "w", encoding="ascii") as handle:
        handle.write("imported\n")
EOF
cp "$T/evil/yubikit.py" "$T/evil/yubikit/__init__.py"
cat > "$T/evil/cryptography/__init__.py" << 'EOF'
import os
_dir = os.environ.get("PF_EVIL_MARKER_DIR", "")
if _dir:
    with open(os.path.join(_dir, "cryptography"), "w", encoding="ascii") as handle:
        handle.write("imported\n")
EOF
python3 - "$YK" "$T" "$MOCK" << 'PY'
import os, pathlib, pty, select, signal, sys, time
script, base, signer = sys.argv[1], pathlib.Path(sys.argv[2]), sys.argv[3]
pin = b"135790\n"
env = {
    "PATH": os.environ.get("PATH", "/usr/bin"),
    "HOME": os.environ.get("HOME", "/"),
    "TMPDIR": str(base / "isol-tmp"),
    "PYTHONPATH": str(base / "evil"),
    "PF_EVIL_MARKER_DIR": str(base / "evil-markers"),
    "PF_SIGN_YUBIKEY_FORBID_HARDWARE": "1",
    "PF_SIGN_YUBIKEY_SIGNER": signer,
    "PF_SIGN_YUBIKEY_MOCK_DIR": str(base / "mock"),
    "LANG": "C",
    "LC_ALL": "C",
}
argv = [
    script, "--ci-dir", str(base / "ci"), "--pub", str(base / "pub.pem"),
    "--version", "1.2.3", "--build", "2", "--issued-at", "1700000000",
    "--out", str(base / "isol-out"),
]
pid, fd = pty.fork()
if pid == 0:
    os.execvpe(argv[0], argv, env)
buf = b""
sent = False
deadline = time.time() + 20
rc = None
while time.time() < deadline:
    ready, _, _ = select.select([fd], [], [], 0.2)
    if ready:
        try:
            chunk = os.read(fd, 4096)
        except OSError:
            chunk = b""
        if chunk:
            buf += chunk
            if not sent and b"YubiKey PIN: " in buf:
                os.write(fd, pin)
                sent = True
            continue
    wpid, status = os.waitpid(pid, os.WNOHANG)
    if wpid:
        rc = status >> 8 if os.WIFEXITED(status) else 1
        break
else:
    try:
        os.kill(-pid, signal.SIGKILL)
    except OSError:
        os.kill(pid, signal.SIGKILL)
    raise SystemExit("pty isolation timed out")
if rc is None:
    _wpid, status = os.waitpid(pid, 0)
    rc = status >> 8 if os.WIFEXITED(status) else 1
os.close(fd)
markers = [path.name for path in (base / "evil-markers").iterdir()]
if markers:
    raise SystemExit("isolated python imported %s" % markers)
if not sent:
    raise SystemExit("PIN prompt was not seen under python3 -I")
if pin.strip() in buf:
    raise SystemExit("PIN was echoed under python3 -I")
if rc != 0:
    raise SystemExit("isolated sign failed rc=%s" % rc)
PY
[ -z "$(find "$T/evil-markers" -mindepth 1 -print)" ] || fail "evil module imported"

echo "test_sign_yubikey ok"
