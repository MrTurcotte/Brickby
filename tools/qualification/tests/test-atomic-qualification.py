#!/usr/bin/env python3
"""Host checks for the unsigned Atomic operation. No Docker or signing keys."""

from contextlib import redirect_stdout
import hashlib
import io
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

HERE = Path(__file__).resolve().parents[1]
ARTIFACT = runpy.run_path(str(HERE / "atomic-artifact.py"))

DOCKER = """#!/usr/bin/env bash
set -euo pipefail
case "$1:$2" in
    image:inspect) printf '%s\\n' "${!#}"; exit ;;
    volume:inspect) [[ $3 == brickby-permanent-build.gUJwGTTD ]]; exit ;;
    run:--rm) ;;
    *) exit 90 ;;
esac
args=$(printf '%s\\n' "$@")
for flag in --network=none --pull=never 'type=volume,src=brickby-permanent-build.gUJwGTTD,dst=/work,readonly,volume-nocopy'; do
    grep -Fxq -- "$flag" <<<"$args"
done
grep -Fq -- 'dst=/qualification-public.pem,readonly' <<<"$args"
! grep -Fq -- 'qualification-private.pem' <<<"$args"
out=$(sed -n 's|^type=bind,src=\\(.*\\),dst=/qualification$|\\1|p' <<<"$args")
operation=$(sed -n '/^--inside-/p' <<<"$args")
sequence=$(awk '/^--inside-/{getline; print; exit}' <<<"$args")
[[ $sequence == "$EXPECTED_SEQUENCE" ]]
if [[ $sequence == 7 ]]; then
    grep -Fq 'dst=/b6,readonly' <<<"$args"
    grep -Fq 'dst=/b6.bbup,readonly' <<<"$args"
fi
printf '%s\\n' "$operation" >> "$TRACE"
cd "$out"
if [[ $operation == --inside-prepare ]]; then
    mkdir prepared work
    for path in prepared/{candidate.squashfs,unsigned-manifest} boot-profile.txt atomic-assets.txt \\
        sdk-tools.txt manifest-readback.txt; do printf 'synthetic fixture\\n' > "$path"; done
    receipts=(prepared/candidate.squashfs prepared/unsigned-manifest boot-profile.txt sdk-tools.txt
              atomic-assets.txt manifest-readback.txt)
    if [[ $sequence == 7 ]]; then
        printf 'synthetic inventory comparison\\n' > inventory-delta.txt
        receipts+=(inventory-delta.txt)
    fi
    sha256sum "${receipts[@]}" > prepared.sha256
    echo complete > phase
    echo '0 restored' > container-result
else
    grep -Fxq -- '--inside-check' <<<"$args"
    echo release-inputs > phase
    echo '19 restored' > container-result
    exit 19
fi
echo 'UNPUBLISHED-LOG-MARKER'
"""

GIBLETS = """#!/bin/sh
set -eu
test "$1" = pack
cd "$2"
sha256sum --strict -c SHA256SUMS
! grep -q UNPUBLISHED-LOG-MARKER ./*.txt
"""

LEDGER = """#!/bin/sh
set -eu
test "$4" = check-claim
echo "$4" >> "$TRACE"
"""

GIT = """#!/bin/sh
set -eu
case "$*" in
    *'rev-parse HEAD') echo 07bab4876ac7cabcb8d315c3ce183a14990bea8b ;;
    *'status --porcelain --untracked-files=all') ;;
    *) exit 92 ;;
esac
"""


class AtomicQualification(unittest.TestCase):
    def test_unsigned_outer_runner_and_signing_preflight(self):
        self.check_outer_runner("6")

    def test_redundancy_uses_read_only_baseline_and_binds_inventory(self):
        self.check_outer_runner("7")

    def check_outer_runner(self, sequence):
        with tempfile.TemporaryDirectory(prefix="atomic-qualification-fixture-") as scratch:
            tmp = Path(scratch)
            tools = tmp / "repo/tools"
            runner = tools / "qualification/atomic-qualification.sh"
            for directory in (runner.parent, tools / "lib", tmp / "bin"):
                directory.mkdir(parents=True)
            vendor_check = tools / "check-firmware-inputs.sh"
            vendor_check.write_text("test \"$1\" = vendor\n")
            for name in ("giblets-evidence.sh", "qualification-release.sh"):
                shutil.copyfile(HERE.parent / "lib" / name, tools / "lib" / name)
            build = tmp / "Brickby-preservation/atomic-20261213T153138Z"
            source = build / "source"
            source.mkdir(parents=True)
            artifact = build / "development/.brick-sdcard-builds/generation-6ceffb0d31c1430f888afd2eb937bbef"
            base = build.parent
            script = (HERE / runner.name).read_text()
            fixtures = {
                "manifest_sha": artifact / "manifest.json",
                "image_sha": artifact / "sdcard.img",
                "assets_sha": build / "atomic-assets.txt",
                "sdk_sha": build / "sdk-tools.txt",
                "reference_sha": base / "rel01-e1-seq5-20261213T063640Z/prepared/candidate.squashfs",
                "public_sha": base / "rel01-b-20261212T193829Z/qualification-public.pem",
            }
            b6 = base / "rel01-f-atomic-unsigned-20261213T163605Z"
            fixtures.update(b6_root_sha=b6 / "prepared/candidate.squashfs",
                            b6_manifest_sha=b6 / "prepared/unsigned-manifest",
                            b6_package_sha=b6 / "brick-ab-v1-r0000000006-rel01-f-atomic-demo.bbup")
            for pin, path in fixtures.items():
                path.parent.mkdir(parents=True, exist_ok=True)
                data = pin.encode()
                path.write_bytes(data)
                script = re.sub(rf"(?m)^{pin}=[a-f0-9]{{64}}$", f"{pin}={hashlib.sha256(data).hexdigest()}", script)
            runner.write_text(script)
            for name, contents in (("docker", DOCKER), ("python3", LEDGER), ("git", GIT), ("giblets", GIBLETS)):
                tool = tmp / "bin" / name
                tool.write_text(contents)
                tool.chmod(0o755)
            trace = tmp / "trace"
            env = os.environ | {"HOME": str(tmp), "PATH": f"{tmp}/bin:{os.environ['PATH']}",
                                "TRACE": str(trace), "BRICKBY_GIBLETS": str(tmp / "bin/giblets"),
                                "BRICKBY_EVIDENCE_ROOT": str(tmp / "evidence"), "EXPECTED_SEQUENCE": sequence}
            output = tmp / "output"
            selector = ["--sequence", sequence] if sequence == "7" else []
            prepare = ["bash", runner, "--prepare", *selector, output]
            result = subprocess.run(prepare, env=env, capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("qualification_claim=unallocated", result.stdout)
            self.assertEqual(trace.read_text().splitlines(), ["check-claim", "--inside-prepare"])
            if sequence == "7":
                self.assertIn("  inventory-delta.txt\n", (output / "prepared.sha256").read_text())
                published = list((tmp / "evidence").glob("REL01-G3.*/inventory-delta.txt"))
                self.assertEqual(len(published), 1)
                self.assertEqual(published[0].read_bytes(), (output / "inventory-delta.txt").read_bytes())
                fixtures["b6_root_sha"].write_bytes(b"tampered baseline")
                result = subprocess.run([*prepare[:-1], tmp / "bad-root"], env=env,
                                        capture_output=True, text=True, timeout=10)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("checksum mismatch: candidate.squashfs", result.stderr)
                self.assertEqual(trace.read_text().splitlines(), ["check-claim", "--inside-prepare"])
                fixtures["b6_root_sha"].write_bytes(b"b6_root_sha")
            result = subprocess.run(prepare, env=env, capture_output=True, text=True, timeout=10)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("new output directory", result.stderr)
            self.assertEqual(trace.read_text().splitlines().count("--inside-prepare"), 1)
            result = subprocess.run(["bash", runner, "--sign", *selector, output, "a" * 64], env=env,
                                    capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 19, result.stderr)
            self.assertEqual(trace.read_text().splitlines()[-2:], ["check-claim", "--inside-check"])
            self.assertNotIn("--inside-sign", trace.read_text())

    def test_redundancy_compares_signed_identity_and_complete_inventory(self):
        source = HERE.parents[1]
        with patch.object(sys, "path", sys.path.copy()):
            recovery = runpy.run_path(str(HERE / "prepare-recovery.py"))
        identity = recovery["IDENTITY_PATHS"]

        def entry(path, digest, mode=0o100644):
            return (mode, 0, 0, 123, b"length"), (path,), digest

        binary = b"usr/bin/splash"
        old = {path: entry(path, b"old") for path in identity | {binary}}
        new = old | {path: entry(path, b"new") for path in identity}
        identity_file = next(iter(identity))
        metadata, _, digest = new[identity_file]
        aliased = new | {identity_file: (metadata, (identity_file, binary), digest)}
        baseline = Path("B6")
        candidate = Path("A7")
        args = (source, baseline, candidate, Path("decoder"), Path("public"), "a" * 64,
                "r0000000006-fixture", "baseline", "r0000000007-fixture", "candidate")

        def inspect(path, manifest, decoder, key, release, version, boot):
            self.assertEqual((decoder, key, boot), (Path("decoder"), b"fixture", "a" * 64))
            expected = args[6:8] if path.parent == baseline else args[8:]
            self.assertEqual((release, version), expected)
            self.assertEqual(manifest, path.parent / "unsigned-manifest")
            return (old, "old-id") if path.parent == baseline else (proposed, "new-id")

        fixture = recovery | {"inspect": inspect, "raw_public": lambda path: b"fixture"}
        for proposed, failure in (
            (new, None),
            (new | {binary: entry(binary, b"tampered")}, "unexpected filesystem change"),
            (new | {binary: entry(binary, b"old", 0o100755)}, "unexpected filesystem change"),
            (new | {b"extra": entry(b"extra", b"added")}, "accepted Atomic baseline"),
            (aliased, "unexpected release metadata change"),
        ):
            with self.subTest(failure=failure), patch.object(runpy, "run_path", return_value=fixture), \
                    redirect_stdout(io.StringIO()) as out:
                if failure:
                    with self.assertRaisesRegex(ValueError, failure):
                        ARTIFACT["compare_releases"](*args)
                else:
                    ARTIFACT["compare_releases"](*args)
                    self.assertIn("other_files_and_metadata=identical\n", out.getvalue())

    def test_padded_slot_check_is_independent_of_manifest_generator(self):
        root = b"synthetic non-aligned slot prefix"
        padded = hashlib.sha256(root)
        for offset in range(len(root), 256 * ARTIFACT["MIB"], ARTIFACT["MIB"]):
            padded.update(bytes(min(ARTIFACT["MIB"], 256 * ARTIFACT["MIB"] - offset)))
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            for good in (True, False):
                padded_sha = padded.hexdigest() if good else "0" * 64
                manifest = (f"BBUP1\npayload_id={'a' * 64}\nroot_sha256={hashlib.sha256(root).hexdigest()}\n"
                            f"image_sha256={padded_sha}\n").encode()
                (directory / "unsigned-manifest").write_bytes(manifest)
                fake = SimpleNamespace(manifest_for=lambda *args: (manifest, len(root)),
                                       raw_public=lambda path: b"synthetic",
                                       sealed_root=lambda path: io.BytesIO(root))
                with patch.dict(sys.modules, {"produce": fake}), patch.object(sys, "path", sys.path.copy()), \
                        redirect_stdout(io.StringIO()) as out:
                    args = (directory, directory, directory, directory, "qual", "qual-state",
                            "r0000000006-fixture", "fixture", "a" * 64)
                    if good:
                        ARTIFACT["check_manifest"](*args)
                        self.assertIn(f"independent_padded_slot_sha256={padded_sha}\n", out.getvalue())
                    else:
                        with self.assertRaisesRegex(ValueError, "padded slot digest differs"):
                            ARTIFACT["check_manifest"](*args)


if __name__ == "__main__":
    unittest.main(verbosity=2)
