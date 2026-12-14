#!/usr/bin/env python3
"""Offline signed restore against regular-file slot fixtures."""
import argparse
import subprocess
import tempfile
import sys
from pathlib import Path

from importlib.util import module_from_spec, spec_from_file_location

HERE = Path(__file__).resolve().parent
spec = spec_from_file_location("package_fixture", HERE / "test-package.py")
fixture = module_from_spec(spec)
spec.loader.exec_module(fixture)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("fixture", type=lambda path: Path(path).resolve())
    parser.add_argument("decoder", type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    fixture.DECODER = args.decoder
    package = fixture.PackageTest
    package.release = "r0000000002-newer"
    package.setUpClass()
    try:
        older = package.work / "older.tar.gz"
        tree = package.work / "tree"
        app = tree / "usr/share/tortos/card/Brickby"
        (app / "VERSION").write_text("2.1.0\n")
        subprocess.run([sys.executable, fixture.produce.BOARD / "payload_identity.py", app], check=True)
        older_root = package.work / "older.squashfs"
        subprocess.run([args.decoder.with_name("mksquashfs"), tree, older_root, "-comp", "lz4",
                        "-processors", "1", "-no-progress", "-quiet"], check=True)
        command = list(package.pack_cmd)
        command[-3:] = ["r0000000001-older", older_root, older]
        subprocess.run(command, check=True)
        for mode in (
            "repeat", "recover", "missing", "modified-manifest", "bad-signature",
            "wrong-slot-metadata", "identity-mismatch", "untrusted", "wrong-key-id", "incompatible-state", "incompatible-boot",
            "incompatible-hardware", "corrupted", "unconfirmed", "invalid",
            "restore-unpublished", "busy", "metadata-cut",
        ):
            with tempfile.TemporaryDirectory(dir=package.work) as directory:
                gate = Path(directory) / "gate"
                gate.mkdir()
                subprocess.run([args.fixture, mode, directory, gate, older, package.valid,
                                package.pub, package.other_pub, fixture.BOOT], check=True, timeout=20)
        print("18 restore cases passed")
    finally:
        package.doClassCleanups()


if __name__ == "__main__":
    main()
