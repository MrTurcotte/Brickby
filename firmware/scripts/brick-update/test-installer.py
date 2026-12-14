#!/usr/bin/env python3
"""Exercise the native installer core entirely against regular files."""
import argparse
import gzip
import hashlib
import importlib.util
import os
from pathlib import Path
import subprocess
import tempfile
import time

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("package_fixture", HERE / "test-package.py")
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)


def main():
    completed = 0
    parser = argparse.ArgumentParser()
    parser.add_argument("fixture", type=lambda path: Path(path).resolve())
    parser.add_argument("decoder", type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    fixture.DECODER = args.decoder
    package = fixture.PackageTest
    package.release = "r0000000002-regression"
    package.setUpClass()
    try:
        cases = {
            "above-confirmed-floor": ("ok", "ready", "ready", "changed"),
            "previous-replay": ("release-order", "stable", "attempted", "same"),
            "active-replay": ("release-order", "stable", "attempted", "same"),
            "floor-bad-signature": ("signature-invalid", "stable", "attempted", "same"),
            "downgrade": ("release-order", "stable", "attempted", "same"),
            "ota-bound": ("ok", "ready", "ready", "changed"),
            "ota-release-substitution": ("expected-release", "stable", "attempted", "same"),
            "ota-digest-substitution": ("expected-package-digest", "stable", "attempted", "same"),
            "normal": ("ok", "ready", "ready", "changed"),
            "bad-package": ("source-size", "stable", "attempted", "same"),
            "bad-signature": ("signature-invalid", "stable", "attempted", "same"),
            "wrong-active": ("target-authorization", "stable", "attempted", "same"),
            "wrong-known-good": ("target-authorization", "stable", "attempted", "same"),
            "mounted": ("target-authorization", "stable", "attempted", "same"),
            "held": ("target-authorization", "stable", "attempted", "same"),
            "swap": ("target-authorization", "stable", "attempted", "same"),
            "identity-change": ("target-authorization", "stable", "invalid", "same"),
            "replaced": ("target-authorization", "stable", "invalid", "same"),
            "short-write": ("ok", "ready", "ready", "changed"),
            "first-interrupted": ("ok", "ready", "ready", "changed"),
            "partial": ("target-write", "stable", "invalid", "changed"),
            "flush-failure": ("target-flush", "stable", "invalid", "changed"),
            "corrupted": ("readback-digest", "stable", "invalid", "changed"),
            "cancel-before": ("cancelled", "stable", "attempted", "same"),
            "cancel-writing": ("cancelled", "stable", "invalid", "changed"),
            "cancel-before-stage": ("cancelled", "stable", "ready", "changed"),
            "shutdown-latched": ("shutdown-or-busy", "stable", "attempted", "same"),
            "shutdown-waits": ("ok", "ready", "ready", "changed"),
            "tx-busy": ("transaction-busy", "stable", "attempted", "same"),
            "installer-busy": ("shutdown-or-busy", "stable", "attempted", "same"),
            "ack-faults": ("ok", "ready", "ready", "changed"),
            "promote": ("ok", "ready", "ready", "changed"),
            "recover": ("ok", "ready", "ready", "changed"),
            "invalidation-fsync": ("invalidation-unpublished", "stable", "attempted", "same"),
            "cut-writing": ("power-cut", "stable", "invalid", "changed"),
            "cut-flush": ("power-cut", "stable", "invalid", "changed"),
        }
        for step, field in (("invalidate", "invalidation"), ("candidate", "candidate"),
                            ("trial", "trial")):
            changed = "same" if step == "invalidate" else "changed"
            old_receipt = {"invalidate": "attempted", "candidate": "invalid", "trial": "ready"}[step]
            new_receipt = "invalid" if step == "invalidate" else "ready"
            new_state = "ready" if step == "trial" else "stable"
            cases[f"unpublished-{step}"] = (f"{field}-unpublished", "stable", old_receipt, changed)
            cases[f"uncertain-{step}"] = (f"{field}-uncertain", new_state, new_receipt, changed)
            for cut in ("renamed", "durable"):
                cases[f"cut-{cut}-{step}"] = ("power-cut", new_state, new_receipt, changed)
        cases["unpublished-metadata"] = ("metadata-unpublished", "stable", "invalid", "changed")
        cases["uncertain-metadata"] = ("metadata-uncertain", "stable", "invalid", "changed")
        for where in ("renamed", "durable"):
            cases[f"cut-{where}-metadata"] = ("power-cut", "stable", "invalid", "changed")
        bad = package.work / "bad"
        bad.write_bytes(b"bad")
        untrusted = package.work / "wrong-signature.tar.gz"
        case = package("test_round_trip")
        case.setUp()
        untrusted.write_bytes(gzip.compress(case.archive_with(signature=bytes(64)), mtime=0))
        alternate = package.work / "alternate-release.tar.gz"
        alternate.write_bytes(gzip.compress(case.archive_with(
            manifest=package.manifest.replace(b"r0000000002-regression",b"r0000000003-regression")), mtime=0))
        same_release = package.work / "alternate-compression.tar.gz"
        raw = bytearray(package.valid.read_bytes())
        raw[8] ^= 1  # Gzip XFL is advisory. The entire signed archive is unchanged.
        same_release.write_bytes(raw)
        picked = hashlib.sha256(package.valid.read_bytes()).hexdigest()
        inputs = {"bad-package": bad, "bad-signature": untrusted,
                  "ota-release-substitution": alternate, "ota-digest-substitution": same_release}
        selected = os.environ.get("BBINSTALL_TEST_CASE")
        if selected in (None, "disarm-failure"):
            with tempfile.TemporaryDirectory(prefix="bbinstall-", dir=package.work) as folder:
                root = Path(folder)
                gate = root / "gate"
                gate.mkdir()
                subprocess.run([args.fixture, "disarm-failure", package.valid, package.pub,
                                fixture.BOOT, root, gate], check=True, timeout=20)
                completed += 1
        for mode, expected in cases.items():
            if os.environ.get("BBINSTALL_TEST_CASE", mode) != mode:
                continue
            with tempfile.TemporaryDirectory(prefix="bbinstall-", dir=package.work) as workspace:
                root = Path(workspace)
                gate = root / "gate"
                gate.mkdir()
                start = time.monotonic()
                result = subprocess.run(
                    [args.fixture, mode, inputs.get(mode, package.valid),
                     package.pub, fixture.BOOT, root, gate, *([picked] if mode.startswith("ota-") else
                       [alternate] if mode=="above-confirmed-floor" else [])], capture_output=True,
                    text=True, timeout=20,
                )
                assert result.returncode == 0, (mode, result.returncode, result.stderr)
                prefix = "{} state={} inventory={} target={} ".format(*expected)
                assert result.stdout.startswith(prefix), (mode, result.stdout, prefix)
                if expected[-1] == "same":
                    assert result.stdout.endswith("writes=0\n"), (mode, result.stdout)
                print(f"{mode:26s} passed ({time.monotonic() - start:.3f}s)", flush=True)
                completed += 1
        print(f"{completed} installer cases passed")
    finally:
        package.doClassCleanups()


if __name__ == "__main__":
    main()
