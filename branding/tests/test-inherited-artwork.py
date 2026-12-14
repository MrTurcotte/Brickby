#!/usr/bin/env python3
"""Exercise the inheritance guard without editing source or built assets."""

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def check(checker, root, status, message):
    result = subprocess.run(
        [sys.executable, str(checker), str(root)],
        capture_output=True, text=True, check=False,
    )
    output = result.stdout + result.stderr
    if result.returncode != status or message not in output:
        raise AssertionError(f"expected {status} and {message!r}, got {result.returncode}: {output}")
    print(f"PASS expected {status}: {message}")


def main():
    source = Path(sys.argv[1])
    checker = Path(__file__).with_name("check-inherited-artwork.py")
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary) / "cards"
        for variant in ("classic", "fancy"):
            shutil.copytree(source / variant, root / variant)
        check(checker, root, 0, "40 Classic and Fancy files")
        for theme in ("brickby-signature", "brickby-light", "space-hunter"):
            native = root / theme
            native.mkdir()
            (native / "NES.png").write_bytes(b"dedicated-set fixture")
        check(checker, root, 0, "40 Classic and Fancy files")

        original = root / "classic/NES.png"
        data = original.read_bytes()
        original.write_bytes(bytes([data[0] ^ 1]) + data[1:])
        check(checker, root, 1, "SHA-256 mismatch: classic/NES.png")
        original.unlink()
        check(checker, root, 1, "missing inherited files: classic/NES.png")
        original.symlink_to((source / "classic/NES.png").resolve())
        check(checker, root, 1, "unexpected symlink: classic/NES.png")
        original.unlink()
        original.write_bytes(data)

        extra = root / "fancy/EXTRA.png"
        extra.write_bytes(data)
        check(checker, root, 1, "unexpected file or special entry: fancy/EXTRA.png")
        extra.unlink()
        extra.mkdir()
        check(checker, root, 1, "unexpected directory: fancy/EXTRA.png")
        extra.rmdir()

        moved = root.parent / "original-fancy"
        (root / "fancy").rename(moved)
        (root / "fancy").symlink_to(moved, target_is_directory=True)
        check(checker, root, 1, "missing or invalid fancy directory")


if __name__ == "__main__":
    main()
