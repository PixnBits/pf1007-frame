#!/usr/bin/env python3
# One offline PF1007 release signature on YubiKey PIV slot 9c.
# The PIN is read with getpass.getpass and passed only to verify_pin.
import hashlib
import importlib.util
import os
import shutil
import subprocess
import sys
import time

from cryptography.hazmat.primitives.serialization import (
    Encoding,
    PublicFormat,
    load_pem_public_key,
)

ROOT = os.path.realpath(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
SIGN_SH = os.path.join(ROOT, "tools", "release", "sign.sh")
BOOT_CAP = 50331648
TOTAL_CAP = 100663296
ISSUED_CEILING = 4102444800
ISSUED_JUMP = 63072000
REQUIRED = (
    "zImage",
    "sun8i-a33-pf1007-emmc.dtb",
    "uInitrd",
    "pf1007-sd.img",
)
USAGE = (
    "usage: sign-yubikey.sh --ci-dir DIR --version X.Y.Z --build N --out DIR "
    "[--min-from N] [--prev-issued-at N] [--issued-at N] [--pub PATH] "
    "[--serial N] [--publish-dir DIR]\n"
)


class SignError(Exception):
    def __init__(self, message):
        self.message = message
        super().__init__(message)


class UsageError(Exception):
    pass


def _digits(value):
    return bool(value) and all(c in "0123456789" for c in value)


def version_ok(value):
    if not 1 <= len(value) <= 32:
        return False
    if any(c not in "0123456789." for c in value):
        return False
    if value.startswith(".") or value.endswith(".") or ".." in value:
        return False
    return True


def u32_ok(value, minimum):
    if not _digits(value):
        return False
    if value.startswith("0") and value != "0":
        return False
    if len(value) > 10:
        return False
    if len(value) == 10 and value > "4294967295":
        return False
    if minimum == 1 and value == "0":
        return False
    return True


def issued_ok(value):
    if not _digits(value) or value.startswith("0"):
        return False
    if len(value) > 19:
        return False
    if len(value) == 19 and value > "9223372036854775807":
        return False
    return True


def version_stamp():
    path = os.path.join(ROOT, "image", "common.sh")
    with open(path, "r", encoding="utf-8") as handle:
        for line in handle:
            if line.startswith("PF_VERSION_STAMP="):
                return line[len("PF_VERSION_STAMP="):].strip()
    return ""


def child_env():
    env = os.environ.copy()
    env.pop("PF_SIGN_PIN", None)
    return env


def home_pf1007():
    return os.path.abspath(os.path.join(os.path.expanduser("~"), "pf1007"))


def under_home_keys(path):
    root = home_pf1007()
    target = os.path.abspath(path)
    return target == root or target.startswith(root + os.sep)


def refuse_pub(path):
    if (os.environ.get("PF_SIGN_YUBIKEY_FORBID_HARDWARE") == "1"
            and under_home_keys(path)):
        raise SignError("refusing a key path under $HOME/pf1007")
    root = os.path.realpath(ROOT)
    given = os.path.abspath(path)
    resolved = os.path.realpath(path)
    for candidate in (given, resolved):
        if candidate == root or candidate.startswith(root + os.sep):
            raise SignError("refusing a key path inside the repository")
    if not os.path.isfile(path):
        raise SignError("key is not a regular file")


def spki_der(pem):
    try:
        key = load_pem_public_key(pem)
        return key.public_bytes(Encoding.DER, PublicFormat.SubjectPublicKeyInfo)
    except (ValueError, TypeError):
        raise SignError("public key could not be read")


def check_artifacts(ci_dir):
    if not os.path.isdir(ci_dir):
        raise SignError("ci-dir is not a directory")
    paths = []
    for name in REQUIRED:
        path = os.path.join(ci_dir, name)
        if not os.path.isfile(path):
            raise SignError("missing artifact: %s" % name)
        paths.append(path)
    return paths


def file_meta(path, capped):
    with open(path, "rb") as handle:
        blob = handle.read()
    size = len(blob)
    if capped and (size < 1 or size > BOOT_CAP):
        raise SignError("size out of range: %s" % path)
    digest = hashlib.sha256(blob).hexdigest()
    return digest, str(size)


def check_sums(ci_dir):
    path = os.path.join(ci_dir, "SHA256SUMS")
    if not os.path.isfile(path):
        return
    with open(path, "rb") as handle:
        data = handle.read()
    for raw in data.splitlines():
        if len(raw) < 67:
            raise SignError("SHA256SUMS is malformed")
        digest, sep, name = raw[:64], raw[64:66], raw[66:]
        if sep not in (b"  ", b" *"):
            raise SignError("SHA256SUMS is malformed")
        if any(c not in b"0123456789abcdef" for c in digest):
            raise SignError("SHA256SUMS is malformed")
        if (not name or b"/" in name or b"\\" in name or name in (b".", b"..")
                or name.startswith(b".")):
            raise SignError("SHA256SUMS is malformed")
        try:
            name_s = name.decode("utf-8")
        except UnicodeError:
            raise SignError("SHA256SUMS is malformed")
        full = os.path.join(ci_dir, name_s)
        if not os.path.isfile(full):
            raise SignError("SHA256SUMS missing: %s" % name_s)
        with open(full, "rb") as handle:
            got = hashlib.sha256(handle.read()).hexdigest().encode("ascii")
        if got != digest:
            raise SignError("SHA256SUMS mismatch: %s" % name_s)


def manifest_bytes(version, build, issued, min_from, files):
    z_hex, z_sz = file_meta(files[0], True)
    d_hex, d_sz = file_meta(files[1], True)
    i_hex, i_sz = file_meta(files[2], True)
    if int(z_sz) + int(d_sz) + int(i_sz) > TOTAL_CAP:
        raise SignError("files exceed 96 MiB")
    lines = [
        "pf1007-update=1",
        "board=pf1007",
        "version=%s" % version,
        "build=%s" % build,
        "issued_at=%s" % issued,
        "min_from=%s" % min_from,
        "tag=v%s" % version,
        "file zImage %s %s pf1007-b%s-zImage" % (z_hex, z_sz, build),
        "file sun8i-a33-pf1007-emmc.dtb %s %s pf1007-b%s-sun8i-a33-pf1007-emmc.dtb"
        % (d_hex, d_sz, build),
        "file uInitrd %s %s pf1007-b%s-uInitrd" % (i_hex, i_sz, build),
    ]
    return ("\n".join(lines) + "\n").encode("ascii")


def parse_args(argv):
    values = {}
    index = 0
    flags = {
        "--ci-dir", "--version", "--build", "--out", "--min-from",
        "--prev-issued-at", "--issued-at", "--pub", "--serial", "--publish-dir",
    }
    while index < len(argv):
        flag = argv[index]
        if flag not in flags:
            raise UsageError()
        if index + 1 >= len(argv) or argv[index + 1].startswith("--"):
            raise UsageError()
        values[flag] = argv[index + 1]
        index += 2
    for flag in ("--ci-dir", "--version", "--build", "--out"):
        if flag not in values:
            raise UsageError()
    return values


def validate(values, now):
    version = values["--version"]
    build = values["--build"]
    min_from = values.get("--min-from", "0")
    issued = values.get("--issued-at")
    prev = values.get("--prev-issued-at")
    if not version_ok(version):
        raise SignError("bad version")
    if not u32_ok(build, 1) or build == "4294967295":
        raise SignError("bad build")
    if not u32_ok(min_from, 0):
        raise SignError("bad min-from")
    if issued is None:
        clock = now() if now is not None else time.time()
        issued = str(int(clock))
    if not issued_ok(issued):
        raise SignError("bad issued_at")
    if int(issued) > ISSUED_CEILING:
        raise SignError("issued_at is above the year-2100 ceiling")
    if prev is not None:
        if not issued_ok(prev) and prev != "0":
            raise SignError("bad prev-issued-at")
        if prev != "0" and int(issued) > int(prev) + ISSUED_JUMP:
            raise SignError("issued_at jumps more than two years")
    if os.environ.get("PF_SIGN_RELEASE") == "1":
        stamp = os.environ.get("PF_VERSION") or version_stamp()
        if not stamp or version != stamp:
            raise SignError("PF_VERSION does not match --version")
    return version, build, min_from, issued


def canonical_serial(text):
    if not u32_ok(text, 1):
        return None
    return int(text)


class YubiKeyPivSigner:
    def _guard(self):
        if os.environ.get("PF_SIGN_YUBIKEY_FORBID_HARDWARE") == "1":
            raise SignError("refusing real YubiKey")

    def _devices(self):
        self._guard()
        from ykman.pcsc import list_devices
        return list_devices()

    def _open(self, serial):
        self._guard()
        from yubikit.core.smartcard import SmartCardConnection
        from yubikit.piv import PivSession
        from yubikit.support import read_info
        for dev in self._devices():
            conn = dev.open_connection(SmartCardConnection)
            try:
                info = read_info(conn, dev.pid)
            except Exception:
                conn.close()
                raise
            if info.serial is None or int(info.serial) != int(serial):
                conn.close()
                continue
            return conn, PivSession(conn)
        raise SignError("no YubiKey")

    def list_serials(self):
        self._guard()
        from yubikit.core.smartcard import SmartCardConnection
        from yubikit.support import read_info
        found = []
        try:
            devices = self._devices()
        except SignError:
            raise
        except Exception:
            raise SignError("could not list YubiKeys")
        for dev in devices:
            try:
                with dev.open_connection(SmartCardConnection) as conn:
                    info = read_info(conn, dev.pid)
            except Exception:
                raise SignError("could not list YubiKeys")
            if info.serial is not None:
                found.append(int(info.serial))
        return found

    def slot_public(self, serial):
        self._guard()
        from yubikit.piv import SLOT
        try:
            conn, session = self._open(serial)
        except SignError:
            raise
        except Exception:
            raise SignError("could not read slot 9C")
        try:
            meta = session.get_slot_metadata(SLOT.SIGNATURE)
            pem = meta.public_key.public_bytes(
                Encoding.PEM, PublicFormat.SubjectPublicKeyInfo)
            return meta.key_type, pem
        finally:
            conn.close()

    def sign(self, serial, pin, label, message):
        self._guard()
        from cryptography.hazmat.primitives import hashes
        from yubikit.piv import KEY_TYPE, SLOT
        del label
        try:
            conn, session = self._open(serial)
        except SignError:
            raise
        except Exception:
            raise SignError("could not open slot 9C")
        try:
            session.verify_pin(pin)
            return session.sign(
                SLOT.SIGNATURE, KEY_TYPE.ECCP256, message, hashes.SHA256())
        finally:
            conn.close()


def load_signer():
    forbid = os.environ.get("PF_SIGN_YUBIKEY_FORBID_HARDWARE") == "1"
    seam = os.environ.get("PF_SIGN_YUBIKEY_SIGNER", "")
    if seam and not forbid:
        raise SignError("refusing signer override")
    if forbid and not seam:
        raise SignError("refusing real YubiKey")
    if seam:
        spec = importlib.util.spec_from_file_location(
            "pf_sign_yubikey_signer", seam)
        if spec is None or spec.loader is None:
            raise SignError("signer could not be loaded")
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module.Signer()
    return YubiKeyPivSigner()


def choose_serial(signer, requested):
    try:
        serials = list(signer.list_serials())
    except SignError:
        raise
    except Exception:
        raise SignError("could not list YubiKeys")
    if requested is None:
        if len(serials) == 0:
            raise SignError("no YubiKey is connected")
        if len(serials) != 1:
            raise SignError("more than one YubiKey is connected; pass --serial")
        return serials[0]
    serial = canonical_serial(requested)
    if serial is None:
        raise SignError("bad serial")
    if serial not in serials:
        raise SignError("YubiKey serial %s is not connected" % requested)
    return serial


def same_public_key(pem, expected_der):
    return spki_der(pem) == expected_der


def normalize_sig(raw, dest):
    result = subprocess.run(
        [SIGN_SH, "--normalize-sig", raw, dest],
        env=child_env(),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    if result.returncode != 0 or not os.path.isfile(dest):
        raise SignError("could not normalize the signature")


def verify_sig(pub, sig, payload):
    result = subprocess.run(
        [
            "openssl", "dgst", "-sha256", "-verify", pub,
            "-signature", sig, payload,
        ],
        env=child_env(),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    if result.returncode != 0:
        raise SignError("signature did not verify")


def write_bytes(path, blob):
    tmp = path + ".tmp"
    with open(tmp, "wb") as handle:
        handle.write(blob)
    os.chmod(tmp, 0o644)
    os.replace(tmp, path)


def quote_cmd(argv):
    import shlex
    return " ".join(shlex.quote(part) for part in argv)


def stage(out_dir, publish, build, manifest, sig_a, sig_b, files):
    os.makedirs(out_dir, 0o755, exist_ok=True)
    os.makedirs(publish, 0o755, exist_ok=True)
    names = [
        "pf1007-b%s-zImage" % build,
        "pf1007-b%s-sun8i-a33-pf1007-emmc.dtb" % build,
        "pf1007-b%s-uInitrd" % build,
        "pf1007-sd.img",
    ]
    write_bytes(os.path.join(out_dir, "update-manifest.txt"), manifest)
    write_bytes(os.path.join(publish, "update-manifest.txt"), manifest)
    write_bytes(os.path.join(out_dir, "update-manifest.a.sig"), sig_a)
    write_bytes(os.path.join(out_dir, "update-manifest.b.sig"), sig_b)
    write_bytes(os.path.join(publish, "update-manifest.a.sig"), sig_a)
    write_bytes(os.path.join(publish, "update-manifest.b.sig"), sig_b)
    staged = []
    for name, src in zip(names, files):
        dest = os.path.join(publish, name)
        shutil.copyfile(src, dest)
        os.chmod(dest, 0o644)
        staged.append(name)
    staged.extend([
        "update-manifest.txt",
        "update-manifest.a.sig",
        "update-manifest.b.sig",
    ])
    sums = []
    for name in staged:
        with open(os.path.join(publish, name), "rb") as handle:
            digest = hashlib.sha256(handle.read()).hexdigest()
        sums.append("%s  %s\n" % (digest, name))
    write_bytes(os.path.join(publish, "SHA256SUMS"), "".join(sums).encode("ascii"))
    return staged[:4] + ["SHA256SUMS"] + staged[4:]


def gh_command(version, build, publish, names):
    argv = [
        "gh", "release", "create", "v" + version,
        "--repo", "PixnBits/pf1007-frame",
        "--draft",
        "--title", "pf1007 v%s (build %s)" % (version, build),
        "--notes",
        "Draft PF1007 release. Publish only after checking these signed assets.",
    ]
    for name in names:
        argv.append(os.path.abspath(os.path.join(publish, name)))
    return quote_cmd(argv)


def _sign_both(signer, serial, pin, work, pub, pay_a, pay_b):
    produced = []
    try:
        sigs = []
        sys.stderr.write("Touch YubiKey for slot A...\n")
        sys.stderr.flush()
        raw_a = signer.sign(serial, pin, "A", pay_a)
        path_a = os.path.join(work, "slot-a.raw")
        der_a = os.path.join(work, "slot-a.der")
        msg_a = os.path.join(work, "slot-a.msg")
        produced.extend((path_a, der_a, msg_a))
        write_bytes(msg_a, pay_a)
        write_bytes(path_a, raw_a)
        normalize_sig(path_a, der_a)
        verify_sig(pub, der_a, msg_a)
        with open(der_a, "rb") as handle:
            sigs.append(handle.read())

        sys.stderr.write("Touch YubiKey for slot B...\n")
        sys.stderr.flush()
        raw_b = signer.sign(serial, pin, "B", pay_b)
        path_b = os.path.join(work, "slot-b.raw")
        der_b = os.path.join(work, "slot-b.der")
        msg_b = os.path.join(work, "slot-b.msg")
        produced.extend((path_b, der_b, msg_b))
        write_bytes(msg_b, pay_b)
        write_bytes(path_b, raw_b)
        normalize_sig(path_b, der_b)
        verify_sig(pub, der_b, msg_b)
        with open(der_b, "rb") as handle:
            sigs.append(handle.read())
        return sigs[0], sigs[1]
    finally:
        for path in produced:
            if os.path.exists(path):
                os.remove(path)


def _main(argv, signer, getpass_fn, now, work):
    values = parse_args(argv)
    version, build, min_from, issued = validate(values, now)
    pub = values.get("--pub")
    if pub is None:
        pub = os.path.join(home_pf1007(), "keys", "primary-pub.pem")
    refuse_pub(pub)
    with open(pub, "rb") as handle:
        expected = spki_der(handle.read())
    files = check_artifacts(values["--ci-dir"])
    check_sums(values["--ci-dir"])
    if signer is None:
        signer = load_signer()
    serial = choose_serial(signer, values.get("--serial"))
    try:
        key_type, pem = signer.slot_public(serial)
    except SignError:
        raise
    except Exception:
        raise SignError("could not read slot 9C")
    if getattr(key_type, "name", "") != "ECCP256":
        raise SignError("slot 9C key is not ECCP256")
    if not same_public_key(pem, expected):
        raise SignError("slot 9C public key does not match --pub")
    manifest = manifest_bytes(version, build, issued, min_from, files)
    pay_a = b"PF1007-UPDATE-V2\nslot=a\n" + manifest
    pay_b = b"PF1007-UPDATE-V2\nslot=b\n" + manifest
    if work is None:
        work = os.environ.get("PF_SIGN_YUBIKEY_WORK")
    if not work:
        raise SignError("work directory is missing")
    os.makedirs(work, 0o700, exist_ok=True)
    if getpass_fn is None:
        import getpass
        getpass_fn = getpass.getpass
    pin_box = [None]
    try:
        pin_box[0] = getpass_fn("YubiKey PIN: ")
        if not isinstance(pin_box[0], str) or pin_box[0] == "":
            raise SignError("YubiKey PIN was rejected")
        try:
            sig_a, sig_b = _sign_both(
                signer, serial, pin_box[0], work, pub, pay_a, pay_b)
        except SignError:
            raise
        except Exception as exc:
            kind = type(exc).__name__
            attempts = getattr(exc, "attempts_remaining", None)
            del exc
            if kind == "InvalidPinError" and attempts is not None:
                raise SignError(
                    "YubiKey PIN was rejected (%s attempts remaining)" % attempts)
            raise SignError("YubiKey signing failed")
    finally:
        pin_box[0] = None
    out_dir = values["--out"]
    publish = values.get("--publish-dir") or os.path.join(out_dir, "publish")
    gh_names = stage(out_dir, publish, build, manifest, sig_a, sig_b, files)
    print("signed %s" % os.path.join(out_dir, "update-manifest.txt"))
    print(gh_command(version, build, publish, gh_names))
    return 0


def main(argv, signer=None, getpass_fn=None, now=None, work=None):
    os.environ.pop("PF_SIGN_PIN", None)
    try:
        return _main(argv, signer, getpass_fn, now, work)
    except UsageError:
        sys.stderr.write(USAGE)
        return 2
    except SignError as exc:
        sys.stderr.write("%s\n" % exc.message)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
