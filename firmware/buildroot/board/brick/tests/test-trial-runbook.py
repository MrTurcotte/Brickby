#!/usr/bin/env python3
"""Exercise the trial bundle renderer with regular-file fixtures."""

import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

TRIAL = Path(__file__).resolve().parents[4] / "scripts/brick-trial"
TOKEN = re.compile(r"@[A-Z][A-Z0-9_]*@")


class TrialRunbookTest(unittest.TestCase):
    def test_both_artifacts_are_fully_rendered(self):
        # Run the actual final heredoc without running the image tools.
        render = (TRIAL / "prepare-trial.sh").read_text().split(
            'python3 - "$repo" "$bundle" "$work" "$manifest" "$image" <<\'PY\'\n', 1
        )[1].split("\nPY\n", 1)[0]
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            board = work / "buildroot/board/brick"
            board.mkdir(parents=True)
            (board / "brick_image_content.py").write_text(
                "def verify_initramfs(archive, tool):\n    assert archive.is_file() and tool.is_file()\n"
            )
            image = work / "generation-synthetic/sdcard.img"
            image.parent.mkdir()
            manifest = image.parent / "manifest.json"
            expected = {
                "@GPT_ROWS@": "1 8192 131072 synthetic-uuid boot",
                "@A_VERSION@": "1.2.3", "@B_VERSION@": "1.2.3-health-fail",
                "@A_PAYLOAD@": "a" * 64, "@B_PAYLOAD@": "b" * 64,
                "@FRONTEND_SHA@": "c" * 64, "@DIATOM_SHA@": "d" * 64,
                "@B_DIATOM@": "e" * 64, "@FAULT@": "1",
                "@DISK_GUID@": "synthetic-disk", "@BUNDLE@": str(work),
                "@GENERATION@": image.parent.name,
            }
            (work / "gpt.json").write_text(json.dumps({"partitiontable": {
                "id": "SYNTHETIC-DISK",
                "partitions": [{"start": 8192, "size": 131072, "uuid": "SYNTHETIC-UUID", "name": "boot"}],
            }}))
            (work / "payload-validation.txt").write_text(
                "fixture\n" + "\n".join(f"{key} {expected[token]}" for key, token in (
                    ("A_VERSION", "@A_VERSION@"), ("B_VERSION", "@B_VERSION@"),
                    ("A_PAYLOAD", "@A_PAYLOAD@"), ("B_PAYLOAD", "@B_PAYLOAD@"),
                    ("brickby.elf", "@FRONTEND_SHA@"), ("diatom", "@DIATOM_SHA@"),
                    ("B_DIATOM", "@B_DIATOM@"),
                )) + "\n"
            )
            for token, path in (
                ("@A_SHA@", work / "slot-a.partition"), ("@B_SHA@", work / "slot-b.partition"),
                ("@BOOT_SHA@", work / "boot.vfat"), ("@TOOL_SHA@", work / "state-tool"),
                ("@B_ROOT_SHA@", work / "slot-b-root.squashfs"),
                ("@IMAGE_SHA@", image), ("@MANIFEST_SHA@", manifest),
            ):
                data = b"BBAB2-health-v1 " + token.encode()
                path.write_bytes(data)
                expected[token] = hashlib.sha256(data).hexdigest()
            expected["@B_ROOT_BYTES@"] = str((work / "slot-b-root.squashfs").stat().st_size)
            (work / "initramfs.cpio.gz").touch()

            subprocess.run(
                [sys.executable, "-c", render, str(work), str(TRIAL), str(work), str(manifest), str(image)],
                env=dict(os.environ, BRICK_TRIAL_FAULT="1"), check=True,
            )
            for template, output in (
                ("device-template.sh", "brick-ab09e4.sh"),
                ("runbook-template.md", "HARDWARE-ACCEPTANCE.md"),
            ):
                with self.subTest(output=output):
                    generated = (work / output).read_text()
                    self.assertIsNone(TOKEN.search(generated))
                    self.assertEqual(generated, TOKEN.sub(
                        lambda match: expected[match[0]], (TRIAL / template).read_text()
                    ))


if __name__ == "__main__":
    unittest.main()
