# Test double for tools/release/sign_yubikey.py. No PC/SC, no ykman, no home keys.
# Control directory: PF_SIGN_YUBIKEY_MOCK_DIR
#   serials   one decimal serial per line
#   mode      ok | mismatch | rsa | sleep | boom | badpin
#   key.pem   P-256 private key used only to mint signatures
#   pub.pem   public key that matches key.pem
#   other-pub.pem  required for mode=mismatch
import os
import subprocess
import sys
import time

_N = int("FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551", 16)
_HALF = _N // 2


class _KeyType:
    def __init__(self, name):
        self.name = name


def _dir():
    path = os.environ.get("PF_SIGN_YUBIKEY_MOCK_DIR", "")
    if not path:
        raise SystemExit("PF_SIGN_YUBIKEY_MOCK_DIR is not set")
    return path


def _log(line):
    path = os.path.join(_dir(), "events")
    with open(path, "a", encoding="ascii") as handle:
        handle.write(line + "\n")


def _mag32(blob):
    raw = blob.lstrip(b"\x00") or b"\x00"
    if len(raw) > 32:
        raise SystemExit("integer does not fit in 32 bytes")
    return raw.rjust(32, b"\x00")


def _der_ints(der):
    if len(der) < 2 or der[0] != 0x30:
        raise SystemExit("not a DER signature")
    length = der[1]
    index = 2
    if length & 0x80:
        count = length & 0x7F
        if count == 0 or index + count > len(der):
            raise SystemExit("bad DER length")
        index += count
    values = []
    while index < len(der):
        if der[index] != 0x02:
            raise SystemExit("not a DER integer")
        index += 1
        if index >= len(der):
            raise SystemExit("truncated DER integer")
        ilen = der[index]
        index += 1
        if ilen & 0x80:
            raise SystemExit("long DER length")
        values.append(der[index:index + ilen])
        index += ilen
    if len(values) != 2:
        raise SystemExit("DER signature needs two integers")
    return values[0], values[1]


def _high_s_raw(message):
    work = _dir()
    msg_path = os.path.join(work, "mock-msg")
    der_path = os.path.join(work, "mock-der")
    with open(msg_path, "wb") as handle:
        handle.write(message)
    try:
        subprocess.run(
            [
                "openssl", "dgst", "-sha256", "-sign",
                os.path.join(work, "key.pem"),
                "-out", der_path, msg_path,
            ],
            check=True,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        with open(der_path, "rb") as handle:
            der = handle.read()
    finally:
        for name in (msg_path, der_path):
            if os.path.isfile(name):
                os.remove(name)
    r_bytes, s_bytes = _der_ints(der)
    r_bytes = _mag32(r_bytes)
    s_value = int.from_bytes(_mag32(s_bytes), "big")
    if s_value <= _HALF:
        s_value = _N - s_value
    return r_bytes + s_value.to_bytes(32, "big")


def _pin_leaked(pin):
    if not pin:
        return False
    if "PF_SIGN_PIN" in os.environ:
        return True
    for value in os.environ.values():
        if pin in value:
            return True
    for arg in sys.argv:
        if pin in arg:
            return True
    work = os.environ.get("PF_SIGN_YUBIKEY_WORK", "")
    if work and os.path.isdir(work):
        for root, dirs, files in os.walk(work):
            dirs[:] = [name for name in dirs if name != "."]
            for name in files:
                path = os.path.join(root, name)
                try:
                    with open(path, "rb") as handle:
                        blob = handle.read()
                except OSError:
                    continue
                if pin.encode() in blob:
                    return True
    return False


class Signer:
    def list_serials(self):
        _log("list_serials")
        serials = []
        path = os.path.join(_dir(), "serials")
        if not os.path.isfile(path):
            return serials
        with open(path, "r", encoding="ascii") as handle:
            for line in handle:
                line = line.strip()
                if line:
                    serials.append(int(line))
        return serials

    def slot_public(self, serial):
        _log("slot_public %s" % serial)
        mode = "ok"
        mode_path = os.path.join(_dir(), "mode")
        if os.path.isfile(mode_path):
            with open(mode_path, "r", encoding="ascii") as handle:
                mode = handle.read().strip() or "ok"
        if mode == "rsa":
            with open(os.path.join(_dir(), "pub.pem"), "rb") as handle:
                pem = handle.read()
            return _KeyType("RSA2048"), pem
        pub_name = "other-pub.pem" if mode == "mismatch" else "pub.pem"
        with open(os.path.join(_dir(), pub_name), "rb") as handle:
            pem = handle.read()
        return _KeyType("ECCP256"), pem

    def sign(self, serial, pin, label, message):
        _log("sign %s" % label)
        if _pin_leaked(pin):
            _log("leak")
        with open(os.path.join(_dir(), "pin-len"), "a", encoding="ascii") as handle:
            handle.write("%s %d\n" % (label, len(pin)))
        with open(os.path.join(_dir(), "msg-%s" % label), "wb") as handle:
            handle.write(message)
        mode = "ok"
        mode_path = os.path.join(_dir(), "mode")
        if os.path.isfile(mode_path):
            with open(mode_path, "r", encoding="ascii") as handle:
                mode = handle.read().strip() or "ok"
        if mode == "sleep":
            time.sleep(30)
        if mode == "boom":
            raise RuntimeError(pin)
        if mode == "badpin":
            raise InvalidPinError(2)
        return _high_s_raw(message)


class InvalidPinError(Exception):
    def __init__(self, attempts_remaining):
        self.attempts_remaining = attempts_remaining
        super().__init__("Invalid PIN/PUK, %s remaining" % attempts_remaining)
