#!/usr/bin/env python3
"""Exercise REL01-C with synthetic Ed25519 enrollment and fake SSH."""

import base64
import hashlib
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


QUALIFICATION = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("rel01_c", QUALIFICATION / "rel01-c.py")
rel = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(rel)
BOOT_ID = b"12345678-0000-0000-0000-000000000000"
BOOT_PROFILE = b"a" * 64
PAYLOAD = b"b" * 64


def digest_zeros(mebibytes):
    data = bytes(rel.MIB)
    digest = hashlib.sha256()
    for _ in range(mebibytes):
        digest.update(data)
    return digest.hexdigest()


class Qualification(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        cls.root = Path(work.name)
        cls.factory = cls.root / "factory.img"
        with cls.factory.open("wb") as image:
            image.truncate(597 * rel.MIB)
        cls.image_sha = digest_zeros(597)
        cls.boot_sha = digest_zeros(64).encode()
        cls.slot_sha = digest_zeros(256).encode()
        cls.private = cls.root / "synthetic-private.pem"
        cls.public = cls.root / "qualification-public.pem"
        subprocess.run(["openssl", "genpkey", "-algorithm", "Ed25519", "-out", cls.private], check=True)
        subprocess.run(["openssl", "pkey", "-in", cls.private, "-pubout", "-out", cls.public], check=True)
        cls.public_hex = subprocess.check_output(
            ["openssl", "pkey", "-pubin", "-in", cls.public, "-outform", "DER"])[12:].hex().encode()
        cls.factory_manifest = cls.manifest(1)
        cls.expected = rel.manifest_fields(cls.factory_manifest)
        (cls.root / "prepared").mkdir()
        (cls.root / "prepared/unsigned-manifest").write_bytes(cls.factory_manifest)
        cls.bin = cls.root / "bin"
        cls.bin.mkdir()
        cls.command(cls.bin / "ssh", """#!/bin/sh
set -eu
test "$*" = "-T -o BatchMode=yes -o StrictHostKeyChecking=yes -o UpdateHostKeys=no -o ClearAllForwardings=yes -o ForwardAgent=no -o ForwardX11=no -o ConnectTimeout=10 -- root@fixture sh -s"
cat > "$FIXTURE_SCRIPT"
grep -q '/usr/sbin/brickby-update release-floor' "$FIXTURE_SCRIPT"
! grep -Eq 'brickby-update (ack|install|restore|transaction-status)' "$FIXTURE_SCRIPT"
cat "$FIXTURE_RECORDS"
exit "$FIXTURE_STATUS"
""")
        cls.command(cls.bin / "giblets", """#!/bin/sh
set -eu
test "$1" = pack
cd "$2"
sha256sum --strict -c SHA256SUMS
test "$(find . -maxdepth 1 -type f | wc -l)" = 3
! grep -Eq 'PRIVATE KEY|root@fixture|unreviewed-output|REL01C1' ./*.txt
""")

    @staticmethod
    def command(path, contents):
        path.write_text(contents)
        path.chmod(0o755)

    @classmethod
    def manifest(cls, order):
        return (b"BBUP1\nkey=fixture\nhardware=brick-ab-v1\nboot=" + BOOT_PROFILE +
                b"\nstate=fixture-state\nrelease=r%010d-fixture\nversion=2.2.0-fixture\npayload_id=" % order +
                PAYLOAD + b"\nroot_bytes=128\nroot_sha256=" + b"c" * 64 +
                b"\nimage_sha256=" + cls.slot_sha + b"\n")

    def record(self, generation=1, slot=b"A", entry=1, order=1):
        manifest = self.manifest(order)
        fields = rel.manifest_fields(manifest)
        message = self.root / "synthetic-manifest.txt"
        message.write_bytes(manifest)
        signature = subprocess.check_output(["openssl", "pkeyutl", "-sign", "-inkey", self.private,
                                             "-rawin", "-in", message])
        old = b"B" if slot == b"A" else b"A"
        return {
            "boot_id": BOOT_ID,
            "slot": slot,
            "trial_state": base64.b64encode(b"BBAB1\n%09d\n%s\n-\nstable\nnone\n-\n" % (generation, slot)),
            "inventory": base64.b64encode(b"BBAB2\n%09d\n%s\n%s\nattempted\npending\n" % (entry, old, slot)
                                          + b"\n".join(fields[k] for k in
                                                       ("release", "version", "payload", "image_sha256")) + b"\n"),
            "signed": base64.b64encode(b"BBMETA1\n" + slot + b"\n" + signature + manifest),
            "other_inventory": b"absent" if generation == 1 else b"present",
            "floor": str(order).encode(),
            "boot_partition_sha256": self.boot_sha,
            "root_sha256": self.slot_sha,
            "version": base64.b64encode(fields["version"] + b"\n"),
            "payload": base64.b64encode(fields["payload"] + b"\n"),
            "policy": base64.b64encode(b"BBTRUST2\nkey=fixture\npublic=" + self.public_hex +
                                       b"\nstate=fixture-state\norder=" + fields["order"] + b"\n"),
            "supervisor": b"absent",
            "diagnostic": b"-",
        }

    def verify(self, record):
        gen, health, _ = rel.verify(record, self.factory_manifest, self.expected, self.public.read_bytes(),
                                    self.public_hex, self.boot_sha)
        return gen, health

    def test_factory_and_supervised_confirmed_boot(self):
        self.assertEqual(self.verify(self.record()), (1, "factory-boot-no-supervised-trial"))
        record = self.record(generation=5, slot=b"B", entry=2, order=2)
        diag = (b"BBDIAG1\t" + BOOT_ID + b"\t000000003\tB\tr0000000002-fixture\t"
                b"confirmation-durable\tconfirmed\tconfirmed\t100\t90\t0\t1\n")
        record.update(supervisor=b"ab08-wdt-good", diagnostic=base64.b64encode(diag))
        self.assertEqual(self.verify(record), (5, "current-confirmation-and-process"))
        record["diagnostic"] = base64.b64encode(diag.replace(b"12345678", b"87654321"))
        record["supervisor"] = b"absent"
        self.assertEqual(self.verify(record), (5, "prior-boot-diagnostic"))

    def test_runtime_rejections(self):
        good = self.record()
        bad_sig = bytearray(base64.b64decode(good["signed"]))
        bad_sig[20] ^= 1
        for fields, reason in (
            ({"signed": base64.b64encode(bad_sig)}, "active-signature"),
            ({"slot": b"B"}, "active-root-disagrees"),
            ({"other_inventory": b"present"}, "initial-factory-enrollment"),
            ({"floor": b"2"}, "authenticated-floor"),
            ({"root_sha256": b"0" * 64}, "active-slot-digest"),
            ({"boot_partition_sha256": b"0" * 64}, "shared-boot-partition"),
            ({"payload": base64.b64encode(b"wrong\n")}, "running-payload"),
            ({"policy": base64.b64encode(b"wrong\n")}, "immutable-trust"),
            ({"supervisor": b"ab08-wdt-wait"}, "supervisor-state"),
            ({"diagnostic": base64.b64encode(b"bad")}, "malformed-supervisor"),
        ):
            with self.subTest(fields=fields), self.assertRaisesRegex(rel.Failure, reason):
                self.verify(good | fields)

    @staticmethod
    def encode(record):
        return b"".join(b"REL01C1\t" + key.encode() + b"\t" + val + b"\n" for key, val in record.items())

    def run_fixture(self, records, status, evidence, image_sha=None):
        response = self.root / "response.bin"
        response.write_bytes(records)
        env = os.environ | {
            "PATH": f"{self.bin}:{os.environ['PATH']}",
            "FIXTURE_RECORDS": str(response),
            "FIXTURE_SCRIPT": str(self.root / "sent.sh"),
            "FIXTURE_STATUS": str(status),
            "BRICKBY_EVIDENCE_ROOT": str(evidence),
            "BRICKBY_GIBLETS": str(self.bin / "giblets"),
        }
        output = subprocess.run([QUALIFICATION / "rel01-c.sh", "root@fixture", self.root,
                                 image_sha or self.image_sha],
                                env=env, capture_output=True, text=True, timeout=30)
        proof, = evidence.iterdir()
        self.assertTrue((proof / "SHA256SUMS").is_file())
        self.assertNotIn("GIBLETS publication failed", output.stderr)
        return output.returncode, (proof / "runtime.txt").read_text()

    def test_complete_runner_success_and_bounded_transport_failures(self):
        encoded = self.encode(self.record())
        for i, (records, ssh_status, expected, report) in enumerate((
            (encoded, 0, 0, "verdict=verified"),
            (b"REL01C1\terror\tnative-release-floor\n", 3, 3, "reason=native-release-floor"),
            (b"unreviewed-output\n", 255, 255, "reason=ssh-or-remote-command-failed"),
            (encoded.splitlines(keepends=True)[0], 0, 3, "reason=incomplete-runtime-response"),
            (encoded + encoded, 0, 3, "reason=unexpected-runtime-field"),
            (b"x" * (rel.REMOTE_LIMIT + 1), 0, 3, "reason=oversized-runtime-response"),
        )):
            with self.subTest(i=i):
                result, text = self.run_fixture(records, ssh_status, self.root / f"proof-{i}")
                self.assertEqual(result, expected, text)
                self.assertIn(report, text)
                self.assertNotIn("unreviewed-output", text)

    def test_bad_factory_digest_fails_before_ssh(self):
        sent = self.root / "sent.sh"
        sent.unlink(missing_ok=True)
        result, report = self.run_fixture(b"", 0, self.root / "invalid-proof", "0" * 64)
        self.assertEqual(result, 3)
        self.assertIn("reason=factory-image-sha256", report)
        self.assertFalse(sent.exists())

    def test_mount_identity_and_flags_using_remote_parser(self):
        shell = [shutil.which("busybox"), "ash"] if shutil.which("busybox") else ["bash"]
        subprocess.run(shell + ["-n"], input=rel.REMOTE, text=True, check=True)
        root = "1 0 179:2 / / ro,relatime - squashfs /dev/mmcblk0p2 ro\n"
        state = "2 1 179:4 / /var/lib/state rw,nodev,nosuid - ext4 /dev/mmcblk0p4 rw\n"
        shared = "3 1 179:5 / /mnt/SDCARD rw - exfat /dev/mmcblk0p5 rw\n"
        script = rel.REMOTE.split('\n[ "$(id -u)"', 1)[0]
        script += '\na=179:2 b=179:3 p4=179:4 p5=179:5\nfind_active "$1"\n'
        mounts = self.root / "mountinfo.txt"
        for text, expected in ((root + state + shared, b"A\n"),
                               (root.replace("179:2", "179:3") + state + shared, b"B\n"),
                               (root + state + shared + root, None),
                               (root + state.replace("nodev,", "") + shared, None),
                               (root.replace("ro,", "rw,") + state + shared, None),
                               (root + state + shared.replace("179:5", "179:6"), None)):
            mounts.write_text(text)
            proc = subprocess.run(shell + ["-s", "--", mounts], input=script.encode(), capture_output=True)
            if expected:
                self.assertEqual((proc.returncode, proc.stdout), (0, expected), proc.stderr)
            else:
                self.assertNotEqual(proc.returncode, 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
