#!/usr/bin/env python3
"""Exercise failed-trial resume without a Brick, installer, signing or reboot."""

import base64
from contextlib import redirect_stdout
import hashlib
import io
import os
from pathlib import Path
import runpy
import shlex
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import Mock, patch

HERE = Path(__file__).resolve().parents[1]
OTA = runpy.run_path(str(HERE / "install-ota.py"))
Failure = OTA["Failure"]
BOOT = b"00000000-0000-0000-0000-000000000001"
B2 = b"r0000000002-fixture"
ROOT = b"b" * 64
P1 = b"c" * 64
SHA = "a" * 64
FIELDS = {"release": b"r0000000004-fixture", "version": b"fixture-4", "order": b"0000000004",
          "image_sha256": b"d" * 64, "payload": b"e" * 64}
SIGNED = b"signature-and-manifest"
READY = OTA["expected_ready"](b"B", b"A", 6, FIELDS)
REBOOT = b"QLOTA1\treboot-request\tordinary\n"


def encoded(value):
    return base64.b64encode(value)


def digest(value):
    return hashlib.sha256(value).hexdigest()


class Resume(unittest.TestCase):
    def test_control_command_streams_shell_body_over_ssh_stdin(self):
        def capture(dest, command, stream, timeout, stderr, *, diagnostic):
            self.assertEqual(dest, "root@fixture")
            self.assertEqual(shlex.split(command), ["sh", "-s", "--", "fixture-verify", "value with spaces"])
            self.assertEqual(stream.read(), OTA["REMOTE"].encode())
            return 0, b"fixture"

        runtime = OTA["runtime"] | {"ssh_capture": capture}
        with patch.dict(OTA["remote"].__globals__, {"runtime": runtime}):
            self.assertEqual(OTA["remote"]("root@fixture", "fixture-verify", "value with spaces"),
                             (0, b"fixture"))

    def test_resumption_controls_and_disconnection(self):
        for scenario in ("success", "failure-before-creation", "lost-after-creation",
                         "lost-even-with-durable-line", "verification-disconnected",
                         "verification-digest", "reboot-without-receipt",
                         "wrong-transaction", "wrong-boot", "wrong-active", "wrong-inventory",
                         "wrong-envelope", "wrong-target", "target-in-flight", "protected-writes"):
            with self.subTest(scenario=scenario):
                actions = []
                marker = None
                record = {"boot_id": BOOT, "slot": b"B", "trial_state": READY.encode(),
                          "floor": b"-", "root_sha256": ROOT, "boot_partition_sha256": P1}
                if scenario == "wrong-boot":
                    record["boot_id"] = b"10000000-0000-0000-0000-000000000001"
                if scenario == "wrong-active":
                    record["root_sha256"] = b"4"*64

                def verify(observed, *, staged):
                    self.assertEqual(staged, base64.b64decode(READY))
                    if scenario == "wrong-transaction":
                        raise Failure("unexpected-staged-transaction")
                    self.assertIs(observed, record)
                    return 6, "prior-boot-diagnostic", {"release": B2}

                candidate = [digest(base64.b64decode(READY)).encode(),
                             digest(b"BBMETA1\nA\n" + SIGNED).encode(), FIELDS["image_sha256"]]
                mismatch = {"wrong-inventory": 0, "wrong-envelope": 1, "wrong-target": 2}
                if scenario in mismatch:
                    candidate[mismatch[scenario]] = b"0"*64
                writes = (10, 100, int(scenario == "target-in-flight"))
                protected = (int(scenario == "protected-writes"), 0, 0, 0, 0, 0)
                slot_evidence = Mock(return_value=(tuple(candidate), writes, protected))

                def remote(dest, operation, *args, **kwargs):
                    nonlocal marker
                    self.assertEqual(dest, "root@fixture")
                    self.assertEqual(args[:6], (BOOT.decode(), READY, 6, "A",
                                               candidate[0].decode(), candidate[1].decode()))
                    self.assertRegex(args[6], r"^REL01E1_REFUSE_TRIAL_HEALTH-[a-f0-9]{32}$")
                    self.assertEqual(set(kwargs), {"timeout"})
                    actions.append(operation)
                    if operation == "fixture-create":
                        if scenario == "failure-before-creation":
                            return 255, b""
                        marker = args[6]
                        if scenario == "lost-after-creation":
                            return 255, b""
                        durable = f"QLOTA1\tfixture-durable\t{digest((marker + chr(10)).encode())}\n".encode()
                        return (255 if scenario == "lost-even-with-durable-line" else 0), durable
                    self.assertEqual(args[6], marker)
                    if operation == "fixture-verify":
                        if scenario == "verification-disconnected":
                            return 255, b""
                        supplied = "0"*64 if scenario == "verification-digest" else digest((marker + "\n").encode())
                        return 0, f"QLOTA1\tfixture-verified\t{supplied}\n".encode()
                    self.assertEqual(operation, "fixture-reboot")
                    return 255, b"" if scenario == "reboot-without-receipt" else REBOOT

                authority = ()
                runtime = OTA["runtime"] | {"collect": Mock(return_value=record), "verify": verify,
                                             "factory_authority": Mock(return_value=authority)}
                observe = Mock()
                package = Mock(return_value=(100, FIELDS, SIGNED))
                with patch.dict(OTA["resume_failed_trial"].__globals__, {
                    "runtime": runtime, "remote": remote, "slot_evidence": slot_evidence,
                    "observe_recovery": observe, "package_input": package,
                }), redirect_stdout(io.StringIO()) as evidence:
                    args = ("root@fixture", "fixture.bbup", SHA, "authority", SHA, B2.decode(), "B", "2",
                            "6", BOOT.decode(), ROOT.decode())
                    if scenario == "success":
                        OTA["resume_failed_trial"](*args)
                    else:
                        with self.assertRaises(Failure):
                            OTA["resume_failed_trial"](*args)
                if scenario == "success":
                    observe.assert_called_once_with("root@fixture", record, 5, FIELDS, authority,
                                                    expected_floor=b"2")
                    self.assertIn("fixture_verification=matched\n", evidence.getvalue())
                else:
                    observe.assert_not_called()
                if scenario in ("success", "reboot-without-receipt"):
                    self.assertEqual(actions, ["fixture-create", "fixture-verify", "fixture-reboot"])
                elif scenario.startswith("verification-"):
                    self.assertEqual(actions, ["fixture-create", "fixture-verify"])
                elif scenario.startswith(("failure-", "lost-")):
                    self.assertEqual(actions, ["fixture-create"])
                    self.assertEqual(marker is None, scenario == "failure-before-creation")
                else:
                    self.assertEqual(actions, [])

    def test_staged_runtime_receipt_and_floor_binding(self):
        # The rest of the REL01-C verifier is real. Only Ed25519 itself is a
        # stub, so the fixture creates no signature.
        q = OTA["runtime"]
        owner = b"f"*64
        manifest = (b"BBUP1\nkey=k\nhardware=brick-ab-v1\nboot=" + P1 + b"\nstate=s\nrelease=" + B2 +
                    b"\nversion=fixture-2\npayload_id=" + owner + b"\nroot_bytes=96\nroot_sha256=" + ROOT +
                    b"\nimage_sha256=" + ROOT + b"\n")
        policy = b"BBTRUST2\nkey=k\npublic=" + owner + b"\nstate=s\norder=0000000002\n"
        good = {"boot_id": BOOT, "slot": b"B", "trial_state": READY.encode(), "floor": b"-",
                "root_sha256": ROOT, "boot_partition_sha256": P1,
                "signed": encoded(b"BBMETA1\nB\n" + bytes(64) + manifest),
                "inventory": encoded(b"BBAB2\n000000002\nA\nB\nattempted\npending\n" + B2 +
                                     b"\nfixture-2\n" + owner + b"\n" + ROOT + b"\n"),
                "policy": encoded(policy), "version": encoded(b"fixture-2\n"),
                "payload": encoded(owner+b"\n"), "other_inventory": b"present", "supervisor": b"ab08-wdt-good",
                "diagnostic": encoded(b"BBDIAG1\t" + BOOT + b"\t000000003\tB\t" + B2 +
                                      b"\tconfirmation-durable\tconfirmed\tconfirmed\t10\t8\t0\t0\n")}
        expected = base64.b64decode(READY)
        authority = (manifest, q["manifest_fields"](manifest), b"mock-public", owner, P1)
        with patch.dict(q["verify"].__globals__, {"verify_signature": Mock()}):
            self.assertEqual(q["verify"](good, *authority, staged=expected)[:2],
                             (6, "current-confirmation-and-process"))
            for changed, reason in (({"trial_state": encoded(expected.replace(b"000000006", b"000000005"))},
                                     "unexpected-staged-transaction"),
                                    ({"floor": b"2"}, "unexpected-pending-floor"),
                                    ({"root_sha256": P1}, "active-slot-digest-mismatch")):
                with self.subTest(reason=reason), self.assertRaisesRegex(Failure, reason):
                    q["verify"](good | changed, *authority, staged=expected)

    def test_remote_shell_separates_publication_verification_and_reboot(self):
        shell = [shutil.which("busybox"), "ash"] if shutil.which("busybox") else ["bash"]
        with tempfile.TemporaryDirectory(prefix="resume-failed-trial-") as work:
            root = Path(work)
            for name in ("selected", "legacy", "bin", "state"):
                (root/name).mkdir()
            state = root/"state"
            (root/"boot").write_bytes(BOOT + b"\n")
            (root/"mountinfo").write_bytes(b"")
            candidate = base64.b64decode(READY)
            (state/"trial-state").write_bytes(candidate)
            (state/"inventory-A").write_bytes(candidate)
            (state/"signed-A").write_bytes(SIGNED)
            fake_native = root/"bin/native"
            fake_reboot = root/"bin/reboot"
            for path, content in (
                (fake_native, '#!/bin/sh\n[ "$1" = transaction-status ] || exit 99\n'
                              "printf 'BBINSTALL1\\tstate-staged\\t6\\n'\n"
                              'exit "${NATIVE_STATUS:-0}"\n'),
                (fake_reboot, '#!/bin/sh\ntest "$#" = 0 || exit 99\nprintf restart >> "$TRACE"\n'),
                (root/"bin/id", "#!/bin/sh\nprintf '0\\n'\n"),
                (root/"bin/timeout", '#!/bin/sh\ntest "$*" = "30 sync" || exit 99\n'
                                      'test -s "$FIXTURE" || exit 98\n'
                                      'printf sync >> "$TRACE"\n'),
            ):
                path.write_text(content)
                path.chmod(0o755)
            script = OTA["REMOTE"]
            for old, new in {
                "/usr/sbin/brickby-update": fake_native, "/sbin/reboot": fake_reboot,
                "/proc/sys/kernel/random/boot_id": root/"boot",
                "/var/lib/state/brickby-ab/ab08-integrated/trial-state": state/"trial-state",
                "/mnt/SDCARD/.userdata/brickby-app": root/"selected", "/mnt/SDCARD/Brickby": root/"legacy",
                "/proc/self/mountinfo": root/"mountinfo",
                "PATH=/usr/sbin:/usr/bin:/sbin:/bin": f"PATH={root}/bin:/usr/bin:/bin",
            }.items():
                script = script.replace(old, str(new))
            marker = "REL01E1_REFUSE_TRIAL_HEALTH-" + "a"*32
            sig_digest = digest(SIGNED)
            inventory_digest = digest(candidate)
            marker_digest = digest((marker + "\n").encode())
            fixture = root/"selected/activity.lock"
            trace = root/"trace"

            def run(operation, native_status="0"):
                return subprocess.run([*shell, "-s", "--", operation, BOOT.decode(), READY,
                                       "6", "A", inventory_digest, sig_digest, marker],
                                      input=script.encode(), capture_output=True, timeout=5,
                                      env=os.environ | {"TRACE": str(trace), "FIXTURE": str(fixture),
                                                        "NATIVE_STATUS": native_status})

            self.assertEqual(run("fixture-create", "1").stdout, b"QLOTA1\terror\tstaged-state-unavailable\n")
            self.assertFalse(fixture.exists())
            self.assertEqual(run("fixture-verify").stdout, b"QLOTA1\terror\tfixture-mismatch\n")
            self.assertEqual(run("fixture-reboot").returncode, 3)
            self.assertFalse(trace.exists())
            self.assertEqual(run("fixture-create").stdout, f"QLOTA1\tfixture-durable\t{marker_digest}\n".encode())
            self.assertEqual(trace.read_text(), "sync")
            self.assertEqual(run("fixture-create").returncode, 3)  # A second command can't overwrite it.
            self.assertEqual(run("fixture-verify").stdout, f"QLOTA1\tfixture-verified\t{marker_digest}\n".encode())
            self.assertEqual(trace.read_text(), "sync")
            (state/"signed-A").write_bytes(b"changed")
            self.assertEqual(run("fixture-reboot").stdout, b"QLOTA1\terror\tstaged-receipt-changed\n")
            self.assertEqual(trace.read_text(), "sync")
            (state/"signed-A").write_bytes(SIGNED)
            self.assertEqual(run("fixture-reboot").stdout, REBOOT)
            self.assertEqual(trace.read_text(), "syncrestart")


if __name__ == "__main__":
    unittest.main(verbosity=2)
