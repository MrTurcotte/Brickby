#!/usr/bin/env python3
"""Host qualification fixtures. All deployment, reboot and SSH calls are simulated."""

import base64
from contextlib import redirect_stderr, redirect_stdout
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
ota = runpy.run_path(str(HERE / "install-ota.py"))
Failure = ota["Failure"]
OLD = b"00000000-0000-0000-0000-000000000001"
NEW = b"00000000-0000-0000-0000-000000000002"
DATA = b"synthetic-transfer\x00\r\n"
DIGEST = hashlib.sha256(DATA).hexdigest()
OLD_TAG = b"r0000000001-fixture"
TAG = b"r0000000002-fixture"
STATE = base64.b64encode(b"BBAB1\n000000001\nA\n-\nstable\nnone\n-\n")
FIELDS = {"release": TAG, "version": b"fixture-2", "order": b"0000000002",
          "image_sha256": b"a" * 64, "payload": b"b" * 64, "boot": b"c" * 64}
BEFORE = {"boot_id": OLD, "slot": b"A", "floor": b"1", "trial_state": STATE}
PENDING = {"boot_id": NEW, "slot": b"B", "floor": b"-"}
AFTER = {"boot_id": NEW, "slot": b"B", "floor": b"2"}
TRANSFER = b"QLOTA1\ttransferred\t" + DIGEST.encode() + b"\n"
HANDOFF = ota["HANDOFF"]
READY = TRANSFER + HANDOFF + b"BBINSTALL1\tauthenticating\t0\nBBINSTALL1\tready\t268435456\n"
HEALTH = "current-confirmation-and-process"
BUSYBOX = shutil.which("busybox")


class Deployment(unittest.TestCase):
    def run_deploy(self, scenario):
        actions = []
        collect = Mock(side_effect=[BEFORE, PENDING, AFTER])
        verify = Mock(side_effect=[(1, "factory-boot-no-supervised-trial", {"release": OLD_TAG}),
                                  (4, HEALTH, FIELDS), (5, HEALTH, FIELDS)])

        def package_input(path, expected, snapshot, authority):
            if scenario == "bad-local-package":
                raise Failure("package-sha256-mismatch")
            snapshot.write(DATA)
            return len(DATA), FIELDS, b"signed-envelope-fixture"

        def remote(dest, operation, *args, **kwargs):
            actions.append(operation)
            if operation == "install":
                self.assertEqual(tuple(args), (OLD.decode(), STATE.decode(), "1", len(DATA), DIGEST, TAG.decode()))
                kwargs["stream"].seek(0)
                self.assertEqual(kwargs["stream"].read(), ota["INSTALL_HEADER"] + DATA)
                if scenario == "failed-transfer":
                    return 3, b"QLOTA1\terror\ttransfer-checksum\n"
                if scenario == "disconnected-before-handoff":
                    return 255, b""
                if scenario == "disconnected-after-handoff":
                    return 255, TRANSFER + HANDOFF + b"BBINSTALL1\twriting\t16\n"
                if scenario == "missing-native-terminal":
                    return 0, TRANSFER + HANDOFF + b"BBINSTALL1\twriting\t16\n"
                if scenario == "timeout-after-request":
                    raise Failure("ssh-timeout", 124)
                if scenario == "lost-install-exit":
                    return 255, READY
                if scenario == "native-refusal":
                    return 19, TRANSFER + HANDOFF + b"BBINSTALL1\terror\ttrial-uncertain\n"
                return 0, READY
            self.assertEqual(operation, "reboot")
            staged = base64.b64decode(args[1])
            self.assertEqual(staged, b"BBAB2\n000000002\nA\nB\nready\npending\n" + TAG + b"\n" +
                             FIELDS["version"] + b"\n" + FIELDS["payload"] + b"\n" + FIELDS["image_sha256"] + b"\n")
            if scenario == "refused-reboot":
                return 3, b"QLOTA1\terror\ttransaction-changed\n"
            if scenario == "lost-reboot-request":
                return 255, b""
            return 255, b"QLOTA1\treboot-request\tordinary\n"

        mock_runtime = ota["runtime"] | {"factory_authority": Mock(return_value=()),
                                         "collect": collect, "verify": verify}
        transitions = [None, (OLD, b"staged", 2), (NEW, b"trial", 3), (NEW, b"success-pending", 4),
                       (NEW, b"stable", 5)]
        floor, expected_slot = "1", "A"
        if scenario == "wrong-baseline-floor":
            verify.side_effect = [(1, "stable", {"release": OLD_TAG})]
            collect.side_effect = [BEFORE | {"floor": b"8"}]
        elif scenario == "wrong-baseline-slot":
            expected_slot = "B"
        elif scenario == "floor-refusal":
            collect.side_effect = [BEFORE | {"floor": b"2"}]
        elif scenario == "rollback":
            transitions = [None, (NEW, b"incomplete-pending", 4)]
        elif scenario == "wrong-payload":
            verify.side_effect = [(1, "stable", {"release": OLD_TAG}), (4, HEALTH, FIELDS | {"payload": b"f"*64})]
        elif scenario == "missing-supervisor":
            verify.side_effect = [(1, "stable", {"release": OLD_TAG}), (4, "prior-boot-diagnostic", FIELDS)]
        elif scenario == "wrong-final-floor":
            collect.side_effect = [BEFORE, PENDING, AFTER | {"floor": b"3"}]
        elif scenario == "second-boot":
            transitions[-1] = (b"00000000-0000-0000-0000-000000000003", b"stable", 5)
        probe = Mock(side_effect=transitions)
        out, err = io.StringIO(), io.StringIO()
        failed = None
        with patch.dict(ota["deploy"].__globals__, {"runtime": mock_runtime, "package_input": package_input,
                                                    "remote": remote, "probe": probe, "PAUSE": 0}):
            with redirect_stdout(out), redirect_stderr(err):
                try:
                    baseline = () if scenario in ("automatic-baseline", "floor-refusal") else (
                        OLD_TAG.decode(), expected_slot, floor)
                    ota["deploy"]("root@fixture", "fixture.bbup", DIGEST, "factory", DIGEST, *baseline)
                except Failure as error:
                    failed = str(error)
        return failed, actions, out.getvalue(), err.getvalue(), collect.call_count, probe.call_count

    def test_complete_install_with_expected_reboot_disconnect(self):
        failed, actions, out, err, collected, probed = self.run_deploy("success")
        self.assertIsNone(failed)
        self.assertEqual(actions, ["install", "reboot"])
        self.assertEqual((collected, probed), (3, 5))
        self.assertIn("Press Continue", err)
        for record in ("reboot_ssh_exit=255", "confirmed_pending_generation=4", "generation=5",
                       "active_slot=B", "authenticated_release_floor=2", "verdict=verified"):
            self.assertIn(record + "\n", out)

    def test_preflight_rejects_without_transfer(self):
        for scenario, reason in (
            ("bad-local-package", "package-sha256-mismatch"),
            ("wrong-baseline-floor", "baseline-identity-mismatch"),
            ("wrong-baseline-slot", "baseline-identity-mismatch"),
            ("floor-refusal", "unexpected-package-order"),
        ):
            with self.subTest(scenario=scenario):
                failed, actions, out, _, _, _ = self.run_deploy(scenario)
                self.assertEqual((failed, actions), (reason, []))
                self.assertNotIn("verdict=verified", out)

    def test_uncertain_or_refused_install_never_retries_or_reboots(self):
        for scenario, reason in (("failed-transfer", "transfer-checksum"),
                                 ("disconnected-before-handoff", "install-outcome-unknown"),
                                 ("disconnected-after-handoff", "install-outcome-unknown"),
                                 ("missing-native-terminal", "install-outcome-unknown"),
                                 ("timeout-after-request", "install-outcome-unknown"),
                                 ("lost-install-exit", "install-outcome-unknown"),
                                 ("native-refusal", "install-outcome-unknown"),
                                 ("refused-reboot", "reboot-not-established"),
                                 ("lost-reboot-request", "reboot-not-established")):
            with self.subTest(scenario=scenario):
                failed, actions, out, _, _, probed = self.run_deploy(scenario)
                self.assertEqual(failed, reason)
                self.assertEqual(actions, ["install", "reboot"] if "reboot" in scenario else ["install"])
                self.assertEqual(probed, 0)
                self.assertNotIn("verdict=verified", out)

    def test_automatic_baseline_uses_native_floor_and_slot(self):
        failed, actions, out, _, _, _ = self.run_deploy("automatic-baseline")
        self.assertIsNone(failed)
        self.assertEqual(actions, ["install", "reboot"])
        self.assertIn("baseline_floor=1\n", out)
        self.assertIn("verdict=verified\n", out)

    def test_rejects_rollback_unverified_metadata_and_another_boot(self):
        for scenario, reason in (
            ("rollback", "unexpected-trial-outcome"),
            ("wrong-payload", "unexpected-active-update-identity"),
            ("missing-supervisor", "missing-current-supervisor-confirmation"),
            ("wrong-final-floor", "unexpected-final-release-floor"),
            ("second-boot", "unexpected-second-boot"),
        ):
            with self.subTest(scenario=scenario):
                failed, actions, out, _, _, _ = self.run_deploy(scenario)
                self.assertEqual((failed, actions), (reason, ["install", "reboot"]))
                self.assertNotIn("verdict=verified", out)

    def test_install_report_rejects_lost_malformed_and_duplicate_terminals(self):
        for payload in (TRANSFER, READY + READY, READY[:-1], b"PRIVATE-FIXTURE\n", READY.replace(b"268435456", b"1")):
            with self.subTest(payload=payload), redirect_stdout(io.StringIO()), self.assertRaises(Failure):
                ota["native_report"](0, payload, DIGEST)

    def test_transfer_size_refusal_counts_must_be_bound(self):
        terminal = b"QLOTA1\terror\ttransfer-size\n"
        valid = b"QLOTA1\ttransfer-size\t20,19\n"
        protocol_errors = (terminal, valid, valid + valid + terminal,
                           valid.replace(b"20,19", b"21,19") + terminal,
                           valid.replace(b"20,19", b"20,22") + terminal,
                           valid.replace(b"20,19", b"20,20") + terminal,
                           TRANSFER + valid + terminal)
        for wire in protocol_errors:
            with self.subTest(wire=wire), redirect_stdout(io.StringIO()), self.assertRaises(Failure):
                ota["native_report"](3, wire, DIGEST, expected_size=20)
        with redirect_stdout(io.StringIO()) as out, self.assertRaisesRegex(Failure, "^transfer-size$"):
            ota["native_report"](3, valid + terminal, DIGEST, expected_size=20)
        self.assertIn("expected_package_bytes=20\nreceived_package_bytes=19\n", out.getvalue())

    def test_native_refusal_and_owned_cancellation(self):
        refusal = TRANSFER + HANDOFF + b"BBINSTALL1\tverified\t0\nBBINSTALL1\terror\trelease-order\n"
        cancelled = (TRANSFER + HANDOFF + b"BBINSTALL1\twriting\t16777216\nQLOTA1\tcancel-signal\tsent\n"
                     b"BBINSTALL1\terror\tcancelled\n")
        cases = ((1, refusal, "release-order", True), (17, cancelled, "cancelled", True),
                 (0, READY, "cancelled", False), (255, cancelled, "cancelled", False),
                 (17, cancelled.replace(b"16777216", b"0"), "cancelled", False),
                 (17, cancelled.replace(b"\tsent", b"\tmissed"), "cancelled", False))
        for status, wire, expected, success in cases:
            with self.subTest(status=status, expected=expected, success=success), redirect_stdout(io.StringIO()):
                if success:
                    ota["native_report"](status, wire, DIGEST, expected)
                else:
                    with self.assertRaises(Failure):
                        ota["native_report"](status, wire, DIGEST, expected)

    def test_failed_trial_requires_bound_diagnostic_durable_ack_and_restore_refusal(self):
        recovered_boot = b"00000000-0000-0000-0000-000000000003"
        state = base64.b64encode(b"BBAB1\n000000008\nB\n-\nstable\nincomplete\n" + TAG + b"\n")
        before = BEFORE | {"slot": b"B", "inventory": b"receipt", "signed": b"signature",
                           "root_sha256": b"a"*64, "boot_partition_sha256": b"f"*64}
        diag = (b"BBDIAG1\t" + NEW + b"\t000000007\tA\t" + TAG +
                b"\tchallenge-sent\tpeer-eof\tdeadline-expired\t100\t10\t0\t1\n")
        after = before | {"boot_id": recovered_boot, "trial_state": STATE}
        for bad in (None, "wrong-diagnostic", "missing-refusal", "unexpected-restore"):
            recovered = after | {"trial_state": state, "diagnostic": base64.b64encode(
                diag.replace(b"000000007", b"000000006") if bad == "wrong-diagnostic" else diag)}
            remote = Mock(side_effect=[(0, b"LAUNCHER_HEALTH_REFUSAL readiness-lock\n")
                                       if bad != "missing-refusal" else (3, b""),
                                       (1, b"BBINSTALL1\terror\trestore-not-confirmed\n")
                                       if bad != "unexpected-restore" else (0, b"unexpected")])
            state_probe = Mock(side_effect=[(NEW, b"trial", 7), (recovered_boot, b"incomplete-pending", 8),
                                            (recovered_boot, b"stable", 9)])
            runtime = ota["runtime"] | {"collect": Mock(side_effect=[recovered, after]),
                                         "verify": Mock(side_effect=[(8, "prior-boot-diagnostic", {}),
                                                                     (9, "prior-boot-diagnostic",
                                                                      {"release": OLD_TAG, "payload": b"a"*64})])}
            with patch.dict(ota["observe_recovery"].__globals__, {
                "runtime": runtime, "remote": remote, "probe": state_probe, "PAUSE": 0,
                "slot_evidence": Mock(return_value=((), (), (0,)*6)),
            }), redirect_stdout(io.StringIO()) as out, redirect_stderr(io.StringIO()):
                if bad:
                    with self.assertRaises(Failure):
                        ota["observe_recovery"]("root@fixture", before, 5, FIELDS, ())
                else:
                    ota["observe_recovery"]("root@fixture", before, 5, FIELDS, ())
                    self.assertIn("verdict=watchdog-rollback-verified", out.getvalue())
                    self.assertEqual([args.args[1] for args in remote.call_args_list],
                                     ["refusal-proof", "failed-slot"])

    def test_acknowledgement_deadline_leaves_pending_outcome(self):
        clock = Mock()
        clock.monotonic.side_effect = range(10)
        runtime = ota["runtime"] | {
            "collect": Mock(return_value=PENDING),
            "verify": Mock(return_value=(4, HEALTH, FIELDS)),
        }
        remote = Mock()
        with patch.dict(ota["observe"].__globals__, {"runtime": runtime, "time": clock,
                                                     "ACK_TIMEOUT": 2, "remote": remote,
                                                     "probe": Mock(return_value=(NEW, b"success-pending", 4))}):
            with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
                with self.assertRaisesRegex(Failure, "acknowledgement-not-observed"):
                    ota["observe"]("root@fixture", OLD, 1, b"B", FIELDS, ())
        remote.assert_not_called()

    def test_explicit_authorization_required(self):
        invocation = [HERE/"install-ota.sh", "root@fixture", "package", DIGEST, "factory", DIGEST,
                      OLD_TAG.decode(), "A", "1"]
        result = subprocess.run(invocation, capture_output=True, text=True, check=False)
        self.assertEqual(result.returncode, 2)
        self.assertIn("Usage:", result.stderr)

    def test_short_cli_only_dispatches_ordinary_install(self):
        inputs = ["root@fixture", "package", DIGEST, "factory", DIGEST]
        deploy = Mock()
        main = ota["main"]
        with patch.dict(main.__globals__, {"deploy": deploy}), redirect_stdout(io.StringIO()):
            with patch.object(main.__globals__["sys"], "argv", ["install-ota.py", "--install", *inputs]):
                self.assertEqual(main(), 0)
            with patch.object(main.__globals__["sys"], "argv", ["install-ota.py", "--failed-trial", *inputs]):
                self.assertEqual(main(), 2)
        deploy.assert_called_once_with(*inputs, mode="--install")

    @unittest.skipUnless(BUSYBOX, "BusyBox executable required for the applet integration test")
    def test_busybox_read_only_probe_uses_real_head_and_dd_on_pipe(self):
        with tempfile.TemporaryDirectory() as directory:
            for applet in ("cat", "dd", "head", "sha256sum", "sh"):
                (Path(directory) / applet).symlink_to(BUSYBOX)
            busybox_sha = hashlib.sha256(Path(BUSYBOX).read_bytes()).hexdigest()
            calls = []

            def capture(dest, command, stream, timeout, *, diagnostic):
                frame = stream.read()
                size = ota["PROBE_FRAME_SIZE"]
                self.assertEqual(len(frame), size + 4096)
                self.assertNotIn(b"brickby-update", frame)
                args = shlex.split(command)
                args[2] = args[2].replace("PATH=/usr/sbin:/usr/bin:/sbin:/bin", f"PATH={directory}:/usr/bin:/bin")
                script = frame[:size].rstrip(b"x").replace(b"/bin/busybox", os.fsencode(BUSYBOX)).ljust(size, b"x")
                # OpenSSH delivers stdin through a pipe on the target. Use a
                # pipe, not a seekable descriptor, to exercise applet read-ahead.
                result = subprocess.run([BUSYBOX, "ash", *args[1:]], capture_output=True, timeout=5,
                                        input=script + frame[size:])
                self.assertFalse(result.stderr, result.stderr)
                calls.append(command)
                return result.returncode, result.stdout

            runtime = ota["runtime"] | {"ssh_capture": capture}
            with patch.dict(ota["probe_transport"].__globals__, {"runtime": runtime}), redirect_stdout(io.StringIO()) as out:
                ota["probe_transport"]("root@fixture")
        self.assertEqual(len(calls), 2)
        self.assertIn("head -c", calls[0])
        self.assertIn("dd bs=1", calls[1])
        self.assertIn("probe_dd_received_bytes=4096\n", out.getvalue())
        self.assertIn(f"probe_busybox_sha256={busybox_sha}\n", out.getvalue())

    def test_short_ssh_command_and_bounded_sanitized_failure(self):
        args = ("install", OLD.decode(), STATE.decode(), "1", len(DATA), DIGEST, TAG.decode())
        command = ota["install_command"](args)
        self.assertLess(len(command), 512)
        self.assertEqual(shlex.split(command)[0:2], ["sh", "-c"])
        self.assertNotIn("cancel_writer", command)
        self.assertNotIn(b"fixture-create", ota["INSTALL_HEADER"])
        with tempfile.TemporaryDirectory() as directory:
            fake = Path(directory) / "ssh"
            fake.write_text("#!/usr/bin/env python3\n"
                            "import sys\n"
                            "assert len(sys.argv[-1]) < 512 and 'cancel_writer' not in sys.argv[-1]\n"
                            f"assert sys.stdin.buffer.read() == {ota['INSTALL_HEADER'] + DATA!r}\n"
                            "sys.stderr.buffer.write(b'Connection reset by private-host.example\\n' + "
                            "b'private path /home/synthetic/.ssh/opaque\\n' * 4000)\n"
                            "sys.stdout.buffer.write(b'partial-record\\n')\n"
                            "sys.exit(255)\n")
            fake.chmod(0o755)
            with tempfile.TemporaryFile() as framed, redirect_stdout(io.StringIO()) as out:
                framed.write(ota["INSTALL_HEADER"] + DATA)
                with patch.dict(os.environ, {"PATH": f"{directory}:{os.environ['PATH']}"}):
                    with self.assertRaisesRegex(Failure, "install-outcome-unknown") as result:
                        ota["install_snapshot"]("root@fixture", args[1:], framed, DIGEST, "ready")
            self.assertEqual(result.exception.status, 255)
            self.assertEqual(out.getvalue(), "ssh_diagnostic=install:connection-lost\ninstall_ssh_exit=255\n")

    def test_target_shell_transfer_fd_and_cleanup(self):
        # Run the actual remote shell body with redirected synthetic paths.
        # There is no SSH, mount, block device, native installer or reboot here.
        shell = [BUSYBOX, "ash"] if BUSYBOX else ["bash"]
        subprocess.run(shell + ["-n"], input=ota["INSTALL_REMOTE"], text=True, check=True)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for subdir in ("run", "app", "bin"):
                (root / subdir).mkdir()
            fixture_native = root / "native"
            fixture_native.write_text(
                "#!/bin/sh\n"
                "case $1 in\n"
                "release-floor) printf 'BBINSTALL1\\trelease-floor\\t1\\n';;\n"
                "install-status) exit 0;;\n"
                "install-fd) case $(readlink /proc/$$/fd/3) in *' (deleted)') ;; *) exit 91;; esac;\n"
                "  if (printf forbidden >&3) 2>/dev/null; then exit 92; fi;\n"
                "  test ! -e \"$STAGE\"/* || exit 93;\n"
                "  cat <&3 >\"$TRACE\"; printf 'BBINSTALL1\\tready\\t268435456\\n';;\n"
                "*) exit 99;;\n"
                "esac\n")
            fixture_native.chmod(0o755)
            identity = root / "bin/id"
            identity.write_text("#!/bin/sh\nprintf '0\\n'\n")
            identity.chmod(0o755)
            launcher = root / "bin/sh"
            launcher.write_text("#!/bin/sh\nexec " + shlex.join(shell) + ' "$@"\n')
            launcher.chmod(0o755)
            if BUSYBOX:
                for applet in ("dd", "head", "wc", "sha256sum"):
                    (root / "bin" / applet).symlink_to(BUSYBOX)
            (root / "boot").write_bytes(OLD + b"\n")
            (root / "state").write_bytes(base64.b64decode(STATE))
            (root / "meminfo").write_text("MemAvailable: 800000 kB\nSwapTotal: 0 kB\n")
            (root / "mountinfo").write_text(f"1 0 0:1 / {root}/run rw,nosuid,nodev - tmpfs tmpfs rw\n")
            script = ota["INSTALL_REMOTE"]
            replacements = {
                "/usr/sbin/brickby-update": "native", "/proc/sys/kernel/random/boot_id": "boot",
                "/var/lib/state/brickby-ab/ab08-integrated/trial-state": "state",
                "/mnt/SDCARD/.userdata/brickby-app": "app", "/mnt/SDCARD/Brickby": "legacy",
                "/proc/meminfo": "meminfo", "/proc/self/mountinfo": "mountinfo", "/run": "run",
            }
            for production_path, fixture_path in replacements.items():
                script = script.replace(production_path, str(root / fixture_path))
            script = script.replace("PATH=/usr/sbin:/usr/bin:/sbin:/bin", f"PATH={root}/bin:/usr/bin:/bin")
            framed = script.strip("\n").encode()
            args = shlex.split(ota["install_command"](("install", OLD.decode(), STATE.decode(), "1",
                                                        len(DATA), DIGEST, TAG.decode()), len(framed)))
            args[2] = args[2].replace("PATH=/usr/sbin:/usr/bin:/sbin:/bin", f"PATH={root}/bin:/usr/bin:/bin")
            command = [*shell, *args[1:]]
            trace = root / "trace"
            for incoming, lock, expected in ((framed[:-1], False, b"short-install-script"),
                                             (framed + DATA[:-1], False, b"transfer-size"),
                                             (framed + DATA + b"extra", False, b"transfer-size"),
                                             (framed + b"x"*len(DATA), False, b"transfer-checksum"),
                                             (framed + DATA, True, b"activity-lock-state"),
                                             (framed + DATA, False, b"ready")):
                marker = root/"app/activity.lock"
                if lock:
                    marker.touch()
                else:
                    marker.unlink(missing_ok=True)
                result = subprocess.run(command, input=incoming, capture_output=True, timeout=5,
                                        env={"TRACE": str(trace), "STAGE": str(root / "run")})
                self.assertIn(expected, result.stdout, result.stderr)
                self.assertEqual(result.returncode, 0 if expected == b"ready" else 3)
                self.assertFalse(list((root/"run").iterdir()))
                if expected == b"ready":
                    self.assertEqual(trace.read_bytes(), DATA)
                    self.assertIn(HANDOFF, result.stdout)
                else:
                    self.assertFalse(trace.exists())
                    self.assertNotIn(HANDOFF, result.stdout)
                    if expected == b"transfer-size":
                        received = min(len(DATA) + 1, len(incoming) - len(framed))
                        self.assertIn(f"QLOTA1\ttransfer-size\t{len(DATA)},{received}\n".encode(), result.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
