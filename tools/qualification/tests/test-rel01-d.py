#!/usr/bin/env python3
"""Host fixtures for REL01-D. No Docker, firmware build, key or signature."""

from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
import hashlib
from pathlib import Path
import runpy
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch


HERE = Path(__file__).resolve().parents[1]
D = runpy.run_path(str(HERE / "rel01-d.py"))
AUTH = "a" * 64
SUMS = "b" * 64
RELEASE = "r0000000002-rel01-d-theme-fixes"


def baseline():
    return {
        "kernel": {"receipt": {"config": "pinned"}, "selected_outputs": {"Image": "pinned"},
                   "receipt_matches_selected_outputs": True, "installed_modules_match_selected_outputs": True,
                   "boot_matches_selected_outputs": True},
        "observed_external_inputs": {"vendor": {"cores/mgba_libretro.so": "pinned"}},
        "buildroot_archive": {"sha256": "pinned"},
        "buildroot_config": {"sha256": "pinned"},
        "buildroot_version": "2026.02.3",
        "target_compiler": ["15.2.0"],
        "checkout_observations": {key: {"tree": key} for key in ("plastron", "diatom", "mgba", "launcher")},
        "verified": {"modules": {"module.ko": "pinned"}, "inputs": {"u-boot-sunxi-with-spl.bin": "pinned"}},
    }


class Qualification(unittest.TestCase):
    def test_exact_baseline_input_reuse(self):
        old = baseline()
        new = deepcopy(old)
        new["checkout_observations"]["launcher"]["tree"] = "new-frontend"
        D["compare"](old, new)
        for name in D["REUSED"]:
            mutated = deepcopy(new)
            mutated[name] = {}
            with self.subTest(input=name), self.assertRaisesRegex(ValueError, name):
                D["compare"](old, mutated)
        for name in ("plastron", "diatom", "mgba"):
            mutated = deepcopy(new)
            mutated["checkout_observations"][name]["tree"] = "changed"
            with self.subTest(tree=name), self.assertRaisesRegex(ValueError, name):
                D["compare"](old, mutated)
        for name in ("modules", "bootloader"):
            mutated = deepcopy(new)
            if name == "modules":
                mutated["verified"]["modules"] = {}
            else:
                mutated["verified"]["inputs"]["u-boot-sunxi-with-spl.bin"] = "changed"
            with self.subTest(receipt=name), self.assertRaisesRegex(ValueError, name):
                D["compare"](old, mutated)
        with self.assertRaisesRegex(ValueError, "frontend tree"):
            D["compare"](old, old)

    def test_reused_workspace_matches_before_build(self):
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            (root / "buildroot-2026.02.3").mkdir()
            tools_dir = root / "output-brick/host/bin"
            tools_dir.mkdir(parents=True)
            (tools_dir / "aarch64-fixture-gcc").touch()
            old = baseline()
            kernel = old["kernel"]
            kernel["receipt"]["inputs"] = {"patch": "pinned"}

            tools = {
                "digest": lambda _: {"sha256": "pinned"},
                "tool_version": lambda *_: "15.2.0",
                "build_inputs": lambda _: {"checkout_observations": old["checkout_observations"],
                                           "observed_external_inputs": old["observed_external_inputs"]},
                "json_read": lambda _: kernel["receipt"],
                "inventory": lambda *_: kernel["selected_outputs"],
                "kernel_inputs": lambda: kernel["receipt"]["inputs"],
            }
            D["verify_workspace"](tools, old, root)
            for function, result, reason in (("digest", {}, "archive changed"),
                                               ("tool_version", "other", "compiler changed"),
                                               ("json_read", {}, "kernel inputs or receipt changed"),
                                               ("inventory", {}, "kernel inputs or receipt changed")):
                with self.subTest(function=function), self.assertRaisesRegex(ValueError, reason):
                    D["verify_workspace"](tools | {function: lambda *_, result=result: result}, old, root)

    def test_elf_identity_uses_actual_bytes_and_architecture(self):
        elf = bytearray(64)
        elf[:7] = b"\x7fELF\x02\x01\x01"
        struct.pack_into("<H", elf, 18, 183)
        elf += b"fixture"

        def part(*_, stdout, **unused):
            stdout.write(elf)

        with patch.object(subprocess, "run", side_effect=part):
            self.assertEqual(D["read_elf"]("decoder", "root", "diatom"), hashlib.sha256(elf).hexdigest())
            struct.pack_into("<H", elf, 18, 62)
            with self.assertRaisesRegex(ValueError, "ARM64 binary"):
                D["read_elf"]("decoder", "root", "diatom")

    def test_durable_per_key_numeric_claim_and_contention(self):
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            D["sequence_ledger"](root, AUTH, RELEASE)
            self.assertFalse((root / "qualification-sequences").exists())

            def claim(i):
                try:
                    D["sequence_ledger"](root, AUTH, f"r0000000002-run{i}", SUMS)
                    return True
                except FileExistsError:
                    return False

            with ThreadPoolExecutor(max_workers=8) as pool:
                self.assertEqual(sum(pool.map(claim, range(16))), 1)
            receipt = root / "qualification-sequences" / f"{AUTH}.0000000002.txt"
            self.assertIn(f"prepared_checksums_sha256={SUMS}", receipt.read_text())
            self.assertEqual(receipt.stat().st_mode & 0o777, 0o600)
            with self.assertRaises(FileExistsError):
                D["sequence_ledger"](root, AUTH, RELEASE)
            D["sequence_ledger"](root, "c" * 64, RELEASE, SUMS)
            with self.assertRaisesRegex(ValueError, "invalid qualification claim"):
                D["sequence_ledger"](root, AUTH, "r0000000001-rel01-b", SUMS)

    def test_ledger_refuses_symlink_and_unprotected_directory(self):
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            ledger = root / "qualification-sequences"
            sentinel = root / "outside"
            sentinel.mkdir()
            ledger.symlink_to(sentinel, target_is_directory=True)
            with self.assertRaises(OSError):
                D["sequence_ledger"](root, AUTH, RELEASE, SUMS)
            self.assertFalse(list(sentinel.iterdir()))
            ledger.unlink()
            ledger.mkdir()
            ledger.chmod(0o755)
            with self.assertRaisesRegex(ValueError, "private"):
                D["sequence_ledger"](root, AUTH, RELEASE, SUMS)

    def test_build_orchestration_order_and_early_exit(self):
        # Mock only the canonical calls. This uses the actual shell function and
        # verifies that a failed preflight prevents both Buildroot invocations.
        harness = '''
source "$1"
python3() { printf '%s\\n' "$*"; return "$fixture_status"; }
sh() { printf 'UMASK=%s FLAVOR=%s EXPORT=%s %s\\n' "$(umask)" "$FLAVOR" "${BRICK_ARTIFACT_EXPORT:-}" "$*"; }
fixture_status=$2
build_in_container
'''
        for status in (0, 13):
            result = subprocess.run(["bash", "-c", harness, "_", HERE / "rel01-d.sh", str(status)],
                                    check=False, capture_output=True, text=True)
            self.assertEqual(result.returncode, status, result.stderr)
            self.assertEqual(result.stdout.splitlines(), [
                "/rel01-d.py workspace /src /baseline/manifest.json /work",
                *([] if status else ["UMASK=0022 FLAVOR=brick EXPORT= /src/scripts/build.sh tortos-dirclean",
                                     "UMASK=0022 FLAVOR=brick EXPORT=/out /src/scripts/build.sh"]),
            ])


if __name__ == "__main__":
    unittest.main(verbosity=2)
