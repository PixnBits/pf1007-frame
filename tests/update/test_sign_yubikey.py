#!/usr/bin/env python3
# In-process tests for the YubiKey release signer. No reader and no $HOME/pf1007.
import hashlib
import importlib.util
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

os.environ["PF_SIGN_YUBIKEY_FORBID_HARDWARE"] = "1"
os.environ.pop("PF_SIGN_PIN", None)

ROOT = pathlib.Path(__file__).resolve().parents[2]
MODULE_PATH = ROOT / "tools" / "release" / "sign_yubikey.py"
_N = int("FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551", 16)
_HALF = _N // 2


def load_module():
    spec = importlib.util.spec_from_file_location("sign_yubikey", MODULE_PATH)
    if spec is None or spec.loader is None:
        raise SystemExit("missing %s" % MODULE_PATH)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class KeyType:
    def __init__(self, name):
        self.name = name


class InvalidPinError(Exception):
    def __init__(self, attempts_remaining):
        self.attempts_remaining = attempts_remaining
        super().__init__("Invalid PIN/PUK, %s remaining" % attempts_remaining)


class FakeSigner:
    def __init__(self, serials, pem, key_type="ECCP256", sigs=None, sign_error=None):
        self.serials = list(serials)
        self.pem = pem
        self.key_type = key_type
        self.sigs = list(sigs or [b"\x11" * 64, b"\x22" * 64])
        self.sign_error = sign_error
        self.calls = []
        self.pins = []
        self.messages = []

    def list_serials(self):
        self.calls.append("list_serials")
        return list(self.serials)

    def slot_public(self, serial):
        self.calls.append("slot_public")
        return KeyType(self.key_type), self.pem

    def sign(self, serial, pin, label, message):
        self.calls.append("sign")
        self.pins.append(pin)
        self.messages.append((label, message))
        if self.sign_error is not None:
            raise self.sign_error
        return self.sigs.pop(0)


class SignYubiTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.mod = load_module()

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="pf1007-ykpy-")
        self.addCleanup(self.tmp.cleanup)
        self.base = pathlib.Path(self.tmp.name)
        self.ci = self.base / "ci"
        self.out = self.base / "out"
        self.work = self.base / "work"
        self.ci.mkdir()
        self.work.mkdir()
        (self.ci / "zImage").write_bytes(b"z\n")
        (self.ci / "sun8i-a33-pf1007-emmc.dtb").write_bytes(b"d\n")
        (self.ci / "uInitrd").write_bytes(b"i\n")
        (self.ci / "pf1007-sd.img").write_bytes(b"sd\n")
        subprocess.check_call(
            ["openssl", "genpkey", "-algorithm", "EC",
             "-pkeyopt", "ec_paramgen_curve:P-256",
             "-out", str(self.base / "key.pem")],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.check_call(
            ["openssl", "pkey", "-in", str(self.base / "key.pem"),
             "-pubout", "-out", str(self.base / "pub.pem")],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.pub = (self.base / "pub.pem").read_bytes()
        self.prompts = []

    def getpass(self, prompt):
        self.prompts.append(prompt)
        return "135790"

    def args(self, extra=None):
        argv = [
            "--ci-dir", str(self.ci),
            "--version", "1.2.3",
            "--build", "2",
            "--out", str(self.out),
            "--issued-at", "1700000000",
            "--pub", str(self.base / "pub.pem"),
        ]
        if extra:
            argv.extend(extra)
        return argv

    def run_main(self, signer, extra=None, getpass_fn=None, now=None):
        return self.mod.main(
            self.args(extra),
            signer=signer,
            getpass_fn=getpass_fn or self.getpass,
            now=now or (lambda: 1700000000),
            work=str(self.work),
        )

    def test_module_has_required_calls(self):
        text = MODULE_PATH.read_text(encoding="utf-8")
        for needle in (
            "getpass.getpass",
            "verify_pin",
            "SLOT.SIGNATURE",
            "KEY_TYPE.ECCP256",
            "hashes.SHA256()",
            "--normalize-sig",
            "Touch YubiKey for slot A...",
            "Touch YubiKey for slot B...",
        ):
            self.assertIn(needle, text)
        for line in text.splitlines():
            if "PF_SIGN_PIN" in line and 'pop("PF_SIGN_PIN"' not in line:
                self.fail("PF_SIGN_PIN is read or exported: %s" % line)

    def test_zero_and_many_serials_skip_pin(self):
        none = FakeSigner([], self.pub)
        code, err, _out = self.capture_io(lambda: self.run_main(none))
        self.assertEqual(code, 1)
        self.assertIn("no YubiKey", err)
        self.assertEqual(self.prompts, [])
        self.assertEqual(none.calls, ["list_serials"])
        many = FakeSigner([11, 22], self.pub)
        err = self.capture_err(lambda: self.run_main(many))
        self.assertNotEqual(err[0], 0)
        self.assertIn("pass --serial", err[1])
        self.assertEqual(self.prompts, [])
        self.assertNotIn("sign", many.calls)

    def test_explicit_serial_and_single_key(self):
        one = _OpenSSLSigner([7], self.pub, self.base / "key.pem")
        code, err, out = self.capture_io(lambda: self.run_main(one))
        self.assertEqual(code, 0, err)
        self.assertEqual(self.prompts, ["YubiKey PIN: "])
        self.assertEqual(one.pins, ["135790", "135790"])
        self.assertEqual([label for label, _ in one.messages], ["A", "B"])
        self.assertNotIn("135790", out)
        self.assertNotIn("135790", err)
        two = _OpenSSLSigner([11, 22], self.pub, self.base / "key.pem")
        self.prompts.clear()
        code, err, _out = self.capture_io(lambda: self.run_main(two, ["--serial", "22"]))
        self.assertEqual(code, 0, err)
        self.assertEqual(two.calls[0], "list_serials")
        missing = FakeSigner([11], self.pub)
        self.prompts.clear()
        err = self.capture_err(lambda: self.run_main(missing, ["--serial", "99"]))
        self.assertNotEqual(err[0], 0)
        self.assertIn("99", err[1])
        self.assertEqual(self.prompts, [])

    def test_mismatch_and_rsa_before_pin(self):
        other = self.base / "other.pem"
        subprocess.check_call(
            ["openssl", "genpkey", "-algorithm", "EC",
             "-pkeyopt", "ec_paramgen_curve:P-256", "-out", str(other)],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        pub = subprocess.check_output(
            ["openssl", "pkey", "-in", str(other), "-pubout"],
            stderr=subprocess.DEVNULL)
        mismatch = FakeSigner([7], pub)
        err = self.capture_err(lambda: self.run_main(mismatch))
        self.assertNotEqual(err[0], 0)
        self.assertIn("does not match", err[1])
        self.assertEqual(self.prompts, [])
        self.assertNotIn("sign", mismatch.calls)
        rsa = FakeSigner([7], self.pub, key_type="RSA2048")
        err = self.capture_err(lambda: self.run_main(rsa))
        self.assertNotEqual(err[0], 0)
        self.assertIn("ECCP256", err[1])
        self.assertEqual(self.prompts, [])
        self.assertNotIn("sign", rsa.calls)

    def test_exception_text_hides_pin(self):
        boom = FakeSigner([7], self.pub, sign_error=RuntimeError("135790"))
        err = self.capture_err(lambda: self.run_main(boom))
        self.assertNotEqual(err[0], 0)
        self.assertNotIn("135790", err[1])
        self.assertNotIn("135790", err[2])
        bad = FakeSigner([7], self.pub, sign_error=InvalidPinError(2))
        err = self.capture_err(lambda: self.run_main(bad))
        self.assertIn("rejected", err[1])
        self.assertIn("2", err[1])
        self.assertNotIn("135790", err[1])

    def test_payloads_match_sign_sh_and_publish(self):
        sigs = self._real_sigs()
        # Replaced after messages are known. First pass records messages via a
        # signer that signs with openssl for whatever it is given.
        signer = _OpenSSLSigner([7], self.pub, self.base / "key.pem")
        code, err, out = self.capture_io(lambda: self.run_main(signer))
        self.assertEqual(code, 0, err)
        self.assertNotIn("135790", out)
        self.assertNotIn("135790", err)
        sign_sh = ROOT / "tools" / "release" / "sign.sh"
        ref = self.base / "ref"
        subprocess.check_call([
            str(sign_sh), "--key", str(self.base / "key.pem"),
            "--version", "1.2.3", "--build", "2", "--min-from", "0",
            "--issued-at", "1700000000",
            "--zimage", str(self.ci / "zImage"),
            "--dtb", str(self.ci / "sun8i-a33-pf1007-emmc.dtb"),
            "--initrd", str(self.ci / "uInitrd"),
            "--out", str(ref),
        ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        got = (self.out / "update-manifest.txt").read_bytes()
        self.assertEqual(got, (ref / "update-manifest.txt").read_bytes())
        labels = []
        for label, message in signer.messages:
            labels.append(label)
            prefix = b"PF1007-UPDATE-V2\nslot=%s\n" % label.lower().encode()
            self.assertTrue(message.startswith(prefix))
            self.assertEqual(message[len(prefix):], got)
        self.assertEqual(labels, ["A", "B"])
        publish = self.out / "publish"
        names = [
            "pf1007-b2-zImage",
            "pf1007-b2-sun8i-a33-pf1007-emmc.dtb",
            "pf1007-b2-uInitrd",
            "pf1007-sd.img",
            "SHA256SUMS",
            "update-manifest.txt",
            "update-manifest.a.sig",
            "update-manifest.b.sig",
        ]
        for name in names:
            self.assertTrue((publish / name).is_file(), name)
        subprocess.check_call(["sha256sum", "-c", "SHA256SUMS"], cwd=publish,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for sig_name, slot in (("update-manifest.a.sig", "a"), ("update-manifest.b.sig", "b")):
            self.assertTrue(self._low_s((publish / sig_name).read_bytes()))
            payload = self.base / ("pay-" + slot)
            payload.write_bytes(b"PF1007-UPDATE-V2\nslot=%s\n" % slot.encode() + got)
            subprocess.check_call([
                "openssl", "dgst", "-sha256", "-verify", str(self.base / "pub.pem"),
                "-signature", str(publish / sig_name), str(payload),
            ], stdout=subprocess.DEVNULL)
        self.assertFalse((self.work / "msg-a").exists())
        self.assertFalse((self.work / "raw-a.sig").exists())
        self.assertFalse((self.work / "raw-b.sig").exists())

    def test_gh_command_and_stdout(self):
        signer = _OpenSSLSigner([7], self.pub, self.base / "key.pem")
        code, err, out = self.capture_io(lambda: self.run_main(signer))
        self.assertEqual(code, 0, err)
        lines = [line for line in out.splitlines() if line]
        self.assertGreaterEqual(len(lines), 2)
        self.assertTrue(lines[-2].startswith("gh release create "))
        command = lines[-2]
        self.assertIn("--draft", command)
        self.assertIn("v1.2.3", command)
        self.assertIn("PixnBits/pf1007-frame", command)
        for name in (
            "pf1007-b2-zImage",
            "pf1007-b2-sun8i-a33-pf1007-emmc.dtb",
            "pf1007-b2-uInitrd",
            "pf1007-sd.img",
            "SHA256SUMS",
            "update-manifest.txt",
            "update-manifest.a.sig",
            "update-manifest.b.sig",
        ):
            self.assertIn(name, command)
        self.assertEqual(
            lines[-1],
            "gh release edit v1.2.3 --repo PixnBits/pf1007-frame "
            "--draft=false --latest",
        )
        self.assertIn("Touch YubiKey for slot A...", err)
        self.assertIn("Touch YubiKey for slot B...", err)
        self.assertNotIn("135790", out)
        self.assertNotIn("135790", err)

    def test_sums_and_field_rejection_skip_signer(self):
        self._write_sums()
        blob = (self.ci / "zImage").read_bytes()
        (self.ci / "zImage").write_bytes(blob + b"x")
        signer = FakeSigner([7], self.pub)
        err = self.capture_err(lambda: self.run_main(signer))
        self.assertNotEqual(err[0], 0)
        self.assertIn("SHA256SUMS", err[1])
        self.assertEqual(signer.calls, [])
        (self.ci / "zImage").write_bytes(blob)
        (self.ci / "SHA256SUMS").write_text("nope\n", encoding="ascii")
        err = self.capture_err(lambda: self.run_main(signer))
        self.assertIn("malformed", err[1])
        self.assertEqual(signer.calls, [])
        (self.ci / "SHA256SUMS").unlink()
        (self.ci / "uInitrd").unlink()
        err = self.capture_err(lambda: self.run_main(signer))
        self.assertIn("missing", err[1])
        self.assertEqual(signer.calls, [])

    def test_issued_rules_and_defaults(self):
        signer = FakeSigner([7], self.pub)
        err = self.capture_err(lambda: self.run_main(
            signer, ["--issued-at", "4102444801"]))
        # args() already passed one --issued-at. The parser is last-wins.
        self.assertIn("ceiling", err[1])
        self.assertEqual(signer.calls, [])
        err = self.capture_err(lambda: self.run_main(
            signer, ["--prev-issued-at", "1636928000", "--issued-at", "1700000001"]))
        self.assertIn("two years", err[1])
        err = self.capture_err(lambda: self.run_main(signer, ["--build", "0"]))
        self.assertIn("bad build", err[1])
        err = self.capture_err(lambda: self.run_main(signer, ["--version", "1.0.0x"]))
        self.assertIn("bad version", err[1])
        err = self.capture_err(lambda: self.run_main(signer, ["--min-from", "01"]))
        self.assertIn("bad min-from", err[1])

    def test_repo_pub_and_forbid_hardware(self):
        signer = FakeSigner([7], self.pub)
        repo_pub = ROOT / "image" / "update" / "update-pub.pem"
        err = self.capture_err(lambda: self.mod.main(
            ["--ci-dir", str(self.ci), "--version", "1.2.3", "--build", "2",
             "--out", str(self.out), "--issued-at", "1700000000",
             "--pub", str(repo_pub)],
            signer=signer, getpass_fn=self.getpass, work=str(self.work)))
        self.assertNotEqual(err[0], 0)
        self.assertIn("repository", err[1])
        self.assertEqual(signer.calls, [])
        saved = os.environ.pop("PF_SIGN_YUBIKEY_SIGNER", None)
        try:
            err = self.capture_err(lambda: self.mod.main(
                self.args(), signer=None, getpass_fn=self.getpass, work=str(self.work)))
        finally:
            if saved is not None:
                os.environ["PF_SIGN_YUBIKEY_SIGNER"] = saved
        self.assertNotEqual(err[0], 0)
        self.assertIn("refusing real YubiKey", err[1])
        self.assertEqual(self.prompts, [])

    def test_shell_isolates_python(self):
        shell = (ROOT / "tools" / "release" / "sign-yubikey.sh").read_text(
            encoding="utf-8")
        self.assertIn('python3 -I -u "$ROOT/tools/release/sign_yubikey.py"', shell)
        source = MODULE_PATH.read_text(encoding="utf-8")
        self.assertNotIn("sys.path.insert", source)
        self.assertNotIn("sys.path[0]", source)

    def test_missing_tty_fails_before_pin(self):
        import getpass
        signer = FakeSigner([7], self.pub)
        called = []
        real_open = os.open

        def guarded_open(path, flags, *args, **kwargs):
            if path == "/dev/tty":
                raise OSError("no tty")
            return real_open(path, flags, *args, **kwargs)

        def spy(prompt):
            called.append(prompt)
            return "135790"

        old_getpass = getpass.getpass
        os.open = guarded_open
        getpass.getpass = spy
        try:
            code, err, _out = self.capture_io(lambda: self.mod.main(
                self.args(), signer=signer, getpass_fn=None, work=str(self.work)))
        finally:
            os.open = real_open
            getpass.getpass = old_getpass
        self.assertEqual(code, 1)
        self.assertIn("interactive terminal required for YubiKey PIN", err)
        self.assertEqual(called, [])
        self.assertNotIn("sign", signer.calls)
        self.assertNotIn("135790", err)

    def test_getpass_eof_fails_closed(self):
        self._assert_getpass_error(EOFError())

    def test_getpass_interrupt_fails_closed(self):
        try:
            self._assert_getpass_error(KeyboardInterrupt())
        except KeyboardInterrupt:
            self.fail("KeyboardInterrupt escaped the signer")

    def test_sums_reject_symlink_empty_duplicate_and_gap(self):
        signer = FakeSigner([7], self.pub)
        outside = self.base / "outside-z"
        outside.write_bytes(b"z\n")
        (self.ci / "zImage").unlink()
        (self.ci / "zImage").symlink_to(outside)
        err = self.capture_err(lambda: self.run_main(signer))
        self.assertNotEqual(err[0], 0)
        self.assertIn("refusing symlink: zImage", err[1])
        self.assertEqual(signer.calls, [])

        (self.ci / "zImage").unlink()
        (self.ci / "zImage").write_bytes(b"z\n")
        sums = self.base / "ext-sums"
        sums.write_bytes(self._sums_bytes())
        (self.ci / "SHA256SUMS").symlink_to(sums)
        err = self.capture_err(lambda: self.run_main(signer))
        self.assertIn("refusing symlink: SHA256SUMS", err[1])
        self.assertEqual(signer.calls, [])

        (self.ci / "SHA256SUMS").unlink()
        (self.ci / "SHA256SUMS").write_bytes(b"")
        err = self.capture_err(lambda: self.run_main(signer))
        self.assertIn("SHA256SUMS is empty", err[1])
        self.assertEqual(signer.calls, [])
        (self.ci / "SHA256SUMS").write_bytes(b"\n")
        err = self.capture_err(lambda: self.run_main(signer))
        self.assertIn("SHA256SUMS is empty", err[1])

        body = self._sums_bytes()
        first = body.splitlines()[0]
        (self.ci / "SHA256SUMS").write_bytes(first + b"\n" + body)
        err = self.capture_err(lambda: self.run_main(signer))
        self.assertIn("SHA256SUMS duplicate:", err[1])
        self.assertEqual(signer.calls, [])

        kept = [line for line in body.splitlines() if not line.endswith(b"uInitrd")]
        (self.ci / "SHA256SUMS").write_bytes(b"\n".join(kept) + b"\n")
        err = self.capture_err(lambda: self.run_main(signer))
        self.assertIn("SHA256SUMS missing: uInitrd", err[1])
        self.assertEqual(signer.calls, [])

    def test_nofollow_rejects_hidden_symlink(self):
        signer = FakeSigner([7], self.pub)
        real = self.base / "real-z"
        real.write_bytes((self.ci / "zImage").read_bytes())
        (self.ci / "zImage").unlink()
        (self.ci / "zImage").symlink_to(real)
        real_islink = os.path.islink

        def hidden(path):
            if os.path.basename(path) == "zImage":
                return False
            return real_islink(path)

        os.path.islink = hidden
        try:
            err = self.capture_err(lambda: self.run_main(signer))
        finally:
            os.path.islink = real_islink
        self.assertNotEqual(err[0], 0)
        self.assertIn("refusing symlink: zImage", err[1])
        self.assertEqual(signer.calls, [])

    def test_stage_rejects_changed_boot_and_sd(self):
        def mutate_z():
            (self.ci / "zImage").write_bytes(b"tampered-z\n")

        signer = _MutatingSigner([7], self.pub, self.base / "key.pem", mutate_z)
        code, err, _out = self.capture_io(lambda: self.run_main(signer))
        self.assertEqual(code, 1)
        self.assertIn("staged digest mismatch:", err)
        self.assertIn("pf1007-b2-zImage", err)
        self.assertNotIn("135790", err)
        self._assert_stage_clean()

        (self.ci / "zImage").write_bytes(b"z\n")

        def mutate_sd():
            (self.ci / "pf1007-sd.img").write_bytes(b"tampered-sd\n")

        signer = _MutatingSigner([7], self.pub, self.base / "key.pem", mutate_sd)
        code, err, _out = self.capture_io(lambda: self.run_main(signer))
        self.assertEqual(code, 1)
        self.assertIn("staged digest mismatch:", err)
        self.assertIn("pf1007-sd.img", err)
        self._assert_stage_clean()

    def _assert_getpass_error(self, exc):
        import getpass
        signer = FakeSigner([7], self.pub)
        real_open = os.open
        real_isatty = os.isatty

        def open_tty(path, flags, *args, **kwargs):
            if path == "/dev/tty":
                return real_open("/dev/null", os.O_RDONLY)
            return real_open(path, flags, *args, **kwargs)

        def spy(_prompt):
            raise exc

        old_getpass = getpass.getpass
        os.open = open_tty
        os.isatty = lambda _fd: True
        getpass.getpass = spy
        try:
            code, err, _out = self.capture_io(lambda: self.mod.main(
                self.args(), signer=signer, getpass_fn=None, work=str(self.work)))
        finally:
            os.open = real_open
            os.isatty = real_isatty
            getpass.getpass = old_getpass
        self.assertEqual(code, 1)
        self.assertIn("interactive terminal required for YubiKey PIN", err)
        self.assertNotIn("sign", signer.calls)

    def _sums_bytes(self):
        lines = []
        for name in (
            "pf1007-sd.img", "zImage", "sun8i-a33-pf1007-emmc.dtb", "uInitrd",
        ):
            digest = hashlib.sha256((self.ci / name).read_bytes()).hexdigest()
            lines.append("%s  %s" % (digest, name))
        return ("\n".join(lines) + "\n").encode("ascii")

    def _assert_stage_clean(self):
        names = (
            "update-manifest.txt",
            "update-manifest.a.sig",
            "update-manifest.b.sig",
        )
        for name in names:
            self.assertFalse((self.out / name).exists(), name)
            self.assertFalse((self.out / "publish" / name).exists(), name)
        publish = self.out / "publish"
        if publish.exists():
            for name in (
                "pf1007-b2-zImage",
                "pf1007-b2-sun8i-a33-pf1007-emmc.dtb",
                "pf1007-b2-uInitrd",
                "pf1007-sd.img",
                "SHA256SUMS",
            ):
                self.assertFalse((publish / name).exists(), name)
                self.assertFalse((publish / (name + ".tmp")).exists(), name)

    def _write_sums(self):
        with open(self.ci / "SHA256SUMS", "w", encoding="ascii") as handle:
            subprocess.check_call(
                ["sha256sum", "pf1007-sd.img", "zImage",
                 "sun8i-a33-pf1007-emmc.dtb", "uInitrd"],
                cwd=self.ci, stdout=handle)

    def _real_sigs(self):
        return None

    def _low_s(self, der):
        from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature
        _r, s_value = decode_dss_signature(der)
        return 1 <= s_value <= _HALF

    def capture_err(self, fn):
        return self.capture_io(fn)

    def capture_io(self, fn):
        from io import StringIO
        out, err = StringIO(), StringIO()
        old = sys.stdout, sys.stderr
        sys.stdout, sys.stderr = out, err
        try:
            code = fn()
        finally:
            sys.stdout, sys.stderr = old
        return code, err.getvalue(), out.getvalue()


class _OpenSSLSigner(FakeSigner):
    def __init__(self, serials, pem, key_path):
        super().__init__(serials, pem, sigs=[b"", b""])
        self.key_path = key_path

    def sign(self, serial, pin, label, message):
        self.calls.append("sign")
        self.pins.append(pin)
        self.messages.append((label, message))
        if "PF_SIGN_PIN" in os.environ or any(pin in v for v in os.environ.values()):
            raise SystemExit("pin reached the environment")
        if any(pin in arg for arg in sys.argv):
            raise SystemExit("pin reached argv")
        msg = self.key_path.parent / ("msg-%s" % label)
        der = self.key_path.parent / ("der-%s" % label)
        msg.write_bytes(message)
        subprocess.check_call([
            "openssl", "dgst", "-sha256", "-sign", str(self.key_path),
            "-out", str(der), str(msg),
        ], stdout=subprocess.DEVNULL)
        signature = der.read_bytes()
        from cryptography.hazmat.primitives.asymmetric.utils import (
            decode_dss_signature, encode_dss_signature)
        r_value, s_value = decode_dss_signature(signature)
        if s_value <= _HALF:
            s_value = _N - s_value
        if label == "A":
            return r_value.to_bytes(32, "big") + s_value.to_bytes(32, "big")
        return encode_dss_signature(r_value, s_value)


class _MutatingSigner(_OpenSSLSigner):
    def __init__(self, serials, pem, key_path, mutate):
        super().__init__(serials, pem, key_path)
        self.mutate = mutate

    def sign(self, serial, pin, label, message):
        if label == "A":
            self.mutate()
        return super().sign(serial, pin, label, message)


if __name__ == "__main__":
    raise SystemExit(unittest.main(verbosity=1))
