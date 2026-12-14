#!/usr/bin/env python3
"""Host-only authenticated package tests using ephemeral keys and files."""
import argparse
import fcntl
import gzip
import io
import os
from pathlib import Path
import random
import runpy
import shutil
import subprocess
import sys
import tempfile
import unittest
import zlib

import produce

HERE = Path(__file__).resolve().parent
BOOT = "12" * 32
TERMINATOR = bytes(1024)


class PackageTest(unittest.TestCase):
    release = "regression"
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="bbup-tests-")
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name)
        cls.key = cls.work / "test-key.pem"
        cls.pub = cls.work / "test-pub.pem"
        cls.other_pub = cls.work / "wrong-pub.pem"
        for private, public in ((cls.key, cls.pub), (cls.work / "wrong-key.pem", cls.other_pub)):
            subprocess.run(["openssl", "genpkey", "-algorithm", "Ed25519", "-out", private], check=True)
            subprocess.run(["openssl", "pkey", "-in", private, "-pubout", "-out", public], check=True)
        fixture = runpy.run_path(str(produce.BOARD / "tests/test-ab-image.py"))
        tree = cls.work / "tree"
        fixture["make_root_tree"](tree)
        cls.root = cls.work / "root.squashfs"
        subprocess.run([DECODER.with_name("mksquashfs"), tree, cls.root, "-comp", "lz4",
                        "-processors", "1", "-no-progress", "-quiet"], check=True)
        cls.valid = cls.work / "valid.tar.gz"
        cls.pack_cmd = [sys.executable, HERE / "produce.py", "pack", "--decoder", DECODER,
                        "--key", cls.key, "--key-id", "dev", "--hardware", "brick",
                        "--boot-profile", BOOT, "--state-compat", "shared-v1",
                        "--release-id", cls.release, cls.root, cls.valid]
        subprocess.run(cls.pack_cmd, check=True)
        cls.payload = cls.root.read_bytes()
        cls.archive = gzip.decompress(cls.valid.read_bytes())
        n = int(cls.archive[124:135], 8)
        cls.manifest = cls.archive[512:512+n]
        i = 512 + ((n + 511) & ~511)
        cls.signature = cls.archive[i+512:i+576]
        cls.lock = cls.work / "lock"
        cls.lock.mkdir()

    def sign(self, manifest):
        path = self.work / "manifest-to-sign"
        path.write_bytes(manifest)
        return subprocess.check_output(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey",
                                        self.key, "-in", path])

    def archive_with(self, manifest=None, signature=None, root=None, extra=b""):
        if manifest is None:
            manifest = self.manifest
        if signature is None:
            signature = self.sign(manifest)
        if root is None:
            root = self.payload
        out = io.BytesIO()
        produce.entry(out, b"manifest", manifest)
        produce.entry(out, b"manifest.sig", signature)
        produce.entry(out, b"root.squashfs", root)
        return out.getvalue() + extra + TERMINATOR

    def test_round_trip(self):
        result = self.verify(self.valid)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("release=regression\nversion=2.2.0\n", result.stdout)
        self.assertIn("image_sha256=" + self.manifest.split(b"image_sha256=")[1].decode(), result.stdout)
        original = self.valid.read_bytes()
        duplicate = subprocess.run(self.pack_cmd, capture_output=True)
        self.assertNotEqual(duplicate.returncode, 0)
        self.assertEqual(self.valid.read_bytes(), original)

    def verify(self, path, *, pub=None, key="dev", hardware="brick", boot=BOOT, state="shared-v1"):
        return subprocess.run([VERIFIER, pub or self.pub, key, hardware, boot, state, path],
                              capture_output=True, text=True, timeout=10)

    def simulate(self, path, mode="normal"):
        return subprocess.run([INTERFACE, mode, self.pub, path, BOOT, self.lock],
                              capture_output=True, text=True, timeout=10)

    def reject(self, data, reason=None, *, compressed=False):
        candidate = self.work / "negative.tar.gz"
        candidate.write_bytes(data if compressed else gzip.compress(data, mtime=0))
        result = self.simulate(candidate)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertNotIn("SIMULATED-WRITE", result.stdout)
        if reason:
            self.assertEqual(result.stderr.strip(), reason)

    def test_authentication(self):
        self.reject(self.archive_with(signature=bytes(64)), "signature-invalid")
        self.reject(self.archive_with(manifest=self.manifest.replace(b"regression", b"regressioN"),
                                      signature=self.signature), "signature-invalid")
        self.reject(self.archive_with(manifest=self.manifest.replace(b"key=dev", b"key=other")),
                    "unknown-key")
        self.assertEqual(self.verify(self.valid, pub=self.other_pub).stderr.strip(), "signature-invalid")

    def test_manifest_and_compatibility(self):
        changes = [
            (b"BBUP1", b"BBUP2", "manifest-format"),
            (b"hardware=brick", b"hardware=pixel2", "incompatible-hardware"),
            (BOOT.encode(), b"34" * 32, "incompatible-boot"),
            (b"shared-v1", b"shared-v2", "incompatible-state"),
            (b"release=regression", b"release=", "manifest-fields"),
            (b"release=regression", b"release=bad+id", "manifest-fields"),
            (b"version=2.2.0", b"version=bad/version", "manifest-fields"),
            (b"version=2.2.0", b"version=2.2.0\nversion=2.2.0", "manifest-fields"),
            (b"version=2.2.0", b"version=2.\x000", "manifest-fields"),
            (b"version=2.2.0", b"version=" + b"a" * 129, "manifest-fields"),
        ]
        for old, new, reason in changes:
            with self.subTest(new=new):
                self.reject(self.archive_with(manifest=self.manifest.replace(old, new)), reason)
        n = str(len(self.payload)).encode()
        fields = [(b"0" + n, "manifest-fields"), (b"9" * 80, "manifest-fields"),
                  (b"268435457", "manifest-fields"), (b"95", "manifest-fields"),
                  (str(len(self.payload) + 1).encode(), "root-size")]
        for size, reason in fields:
            self.reject(self.archive_with(manifest=self.manifest.replace(b"root_bytes=" + n,
                                                                        b"root_bytes=" + size)), reason)

    def test_payload_identity(self):
        data = self.payload[:-1] + bytes([self.payload[-1] ^ 1])
        self.reject(self.archive_with(root=data), "root-digest")
        old_hash = self.manifest.split(b"image_sha256=")[1].strip()
        self.reject(self.archive_with(manifest=self.manifest.replace(old_hash, b"0"*64)), "image-digest")
        self.reject(self.archive_with(root=b"x" + self.payload[1:]), "root-format")
        self.reject(self.archive_with(root=self.payload[:-1]), "root-size")

    def test_archive_structure(self):
        data = self.archive
        n = len(self.manifest)
        signature_at = 512 + ((n + 511) & ~511)
        root_at = signature_at + 1024
        for bad, index in ((b"/manifest", 0), (b"../manifest", 0), (b"./manifest", 0),
                           (b"x", 156), (b"2", 156), (b"1", 156), (b"3", 156),
                           (b"4", 156), (b"6", 156), (b"L", 156), (b"g", 156),
                           (b"\x80", 124), (b"9", 124), (b"z", 148)):
            changed = bytearray(data)
            changed[index:index+len(bad)] = bad
            if index != 148:
                changed[148:156] = b" " * 8
                changed[148:156] = f"{sum(changed[:512]):06o}".encode() + b"\0 "
            self.reject(changed, "manifest-archive")
        self.reject(data[:signature_at] + data[root_at:], "manifest-archive")
        self.reject(data[:signature_at] + data[:signature_at] + data[signature_at:], "manifest-archive")
        self.reject(data[:root_at] + data[:signature_at] + data[root_at:], "root-size")
        self.reject(data[:512+n] + b"x" + data[513+n:], "manifest-archive")
        self.reject(data[:-1024], "archive-end")
        self.reject(data[:-1024] + data[root_at:], "archive-end")
        self.reject(data + bytes(512), "archive-end")
        self.reject(data + bytes(2*1024*1024), "archive-end")

    def test_gzip_limits_and_robustness(self):
        valid = self.valid.read_bytes()
        for bad in (valid[:20], valid[:-1], valid[:-8], valid+b"z", valid+valid,
                    valid[:-8]+bytes([valid[-8]^1])+valid[-7:],
                    valid[:3]+b"\x08"+valid[4:]):
            self.reject(bad, compressed=True)
        for offset in random.Random(101).sample(range(10, len(valid)-8), 40):
            mutated = valid[:offset] + bytes([valid[offset] ^ 1]) + valid[offset+1:]
            try:
                decoded = gzip.decompress(mutated)
            except (EOFError, OSError, zlib.error):
                decoded = None
            if decoded != self.archive:
                self.reject(mutated, compressed=True)
            # DEFLATE padding bits can change without changing signed content.
        huge = self.work / "oversized.tar.gz"
        with huge.open("wb") as data:
            data.truncate(produce.CAP + 1)
        result = self.simulate(huge)
        self.assertEqual((result.returncode, result.stderr.strip(), result.stdout), (1, "source-size", ""))

    def test_sealed_source_and_locked_sink(self):
        copied = self.work / "modifiable.tar.gz"
        shutil.copyfile(self.valid, copied)
        result = self.simulate(copied, "substitute")
        self.assertEqual((result.returncode, result.stdout), (0, "SIMULATED-WRITE\n"), result.stderr)
        self.assertEqual(copied.read_bytes(), b"changed")
        fd = os.open(self.lock, os.O_DIRECTORY)
        try:
            fcntl.flock(fd, fcntl.LOCK_EX)
            result = self.simulate(self.valid)
            self.assertEqual((result.returncode, result.stderr.strip(), result.stdout), (1, "lock-busy", ""))
        finally:
            os.close(fd)
        result = self.simulate(self.valid, "sink-failure")
        self.assertEqual((result.returncode, result.stderr.strip(), result.stdout),
                         (1, "sink-error", "SIMULATED-WRITE\n"))

    def test_interrupted_staging(self):
        for mode, error in (("no-memfd", "staging-unavailable"), ("no-seals", "staging-seals"),
                            ("stage-interrupted", "staging-write")):
            result = self.simulate(self.valid, mode)
            self.assertEqual((result.returncode, result.stderr.strip(), result.stdout), (1, error, ""))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("verifier", type=lambda value: Path(value).resolve())
    parser.add_argument("interface", type=lambda value: Path(value).resolve())
    parser.add_argument("decoder", type=lambda value: Path(value).resolve())
    args = parser.parse_args()
    VERIFIER, INTERFACE, DECODER = args.verifier, args.interface, args.decoder
    unittest.main(argv=[sys.argv[0]], verbosity=2)
