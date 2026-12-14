#!/usr/bin/env python3
"""Exercise the hardware trial helper's swap guard with regular-file inputs."""

from pathlib import Path
import subprocess
import tempfile
import unittest


TEMPLATE = Path(__file__).resolve().parents[4] / "scripts/brick-trial/device-template.sh"
GUARD = TEMPLATE.read_text().split("\nrequire_no_swap() {", 1)[1].split("\n}\n", 1)[0]
HEADER = "Filename\tType\tSize\tUsed\tPriority\n"


class SwapGuardTest(unittest.TestCase):
    def check_guard(self, meminfo, swaps, expected):
        with tempfile.TemporaryDirectory() as tmp:
            memory = Path(tmp) / "meminfo"
            entries = Path(tmp) / "swaps"
            for path, value in ((memory, meminfo), (entries, swaps)):
                if value == "directory":
                    path.mkdir()
                elif value == "dangling":
                    path.symlink_to("absent")
                elif value is not None:
                    path.write_text(value)
            result = subprocess.run(
                ["sh", "-c", "require_no_swap() {" + GUARD + "\n}\nrequire_no_swap \"$@\"",
                 "guard", memory, entries], capture_output=True)
            self.assertEqual(result.returncode, 0 if expected else 1, result.stderr)

    def test_zero_swap_with_and_without_proc_swaps(self):
        for swaps in (None, HEADER):
            with self.subTest(swaps=swaps):
                self.check_guard("SwapTotal: 0 kB\n", swaps, True)

    def test_active_swap_on_any_device_or_file(self):
        for entry in ("/dev/mmcblk0p3 partition 64 0 -2", "/swapfile file 64 0 -2"):
            with self.subTest(entry=entry):
                self.check_guard("SwapTotal: 0 kB\n", HEADER + entry + "\n", False)
        self.check_guard("SwapTotal: 64 kB\n", None, False)

    def test_missing_unreadable_or_malformed_swap_total(self):
        for info in (None, "directory", "dangling", "", "SwapTotal: 0",
                     "SwapTotal: 0 kB extra", "SwapTotal: 0 kB\nSwapTotal: 1 kB\n"):
            with self.subTest(info=info):
                self.check_guard(info, None, False)

    def test_unreadable_or_malformed_proc_swaps(self):
        for swaps in ("directory", "dangling", "", "wrong header\n", HEADER + "broken\n"):
            with self.subTest(swaps=swaps):
                self.check_guard("SwapTotal: 0 kB\n", swaps, False)


if __name__ == "__main__":
    unittest.main()
