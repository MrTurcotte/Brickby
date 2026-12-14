#!/usr/bin/env python3
"""Check the unchanged Classic and Fancy asset trees in source or a payload."""

import argparse
import hashlib
from pathlib import Path
import re
import sys


VARIANTS = ("classic", "fancy")
MANIFEST = Path(__file__).with_name("inherited-cards.sha256.txt")


def expected_files():
    expected = {}
    for line in MANIFEST.read_text(encoding="ascii").splitlines():
        digest, name = line.split("  ", 1)
        path = Path(name)
        if (
            not re.fullmatch(r"[0-9a-f]{64}", digest)
            or len(path.parts) < 2
            or path.parts[0] not in VARIANTS
            or ".." in path.parts
            or path.as_posix() != name
            or name in expected
        ):
            raise ValueError("invalid inherited-artwork manifest entry")
        expected[name] = digest
    if not expected:
        raise ValueError("empty inherited-artwork manifest")
    return expected


def inspect_directory(root, directory, expected, present):
    for path in sorted(directory.iterdir()):
        name = path.relative_to(root).as_posix()
        if path.is_symlink():
            raise ValueError(f"unexpected symlink: {name}")
        if path.is_dir():
            if not any(file.startswith(name + "/") for file in expected):
                raise ValueError(f"unexpected directory: {name}")
            inspect_directory(root, path, expected, present)
        elif name not in expected or not path.is_file():
            raise ValueError(f"unexpected file or special entry: {name}")
        else:
            with path.open("rb") as source:
                digest = hashlib.file_digest(source, "sha256").hexdigest()
            if digest != expected[name]:
                raise ValueError(f"SHA-256 mismatch: {name}")
            present.add(name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cards_directory", type=Path)
    root = parser.parse_args().cards_directory
    try:
        if root.is_symlink() or not root.is_dir():
            raise ValueError("missing or invalid cards directory")
        expected = expected_files()
        present = set()
        for variant in VARIANTS:
            directory = root / variant
            if directory.is_symlink() or not directory.is_dir():
                raise ValueError(f"missing or invalid {variant} directory")
            inspect_directory(root, directory, expected, present)
        missing = expected.keys() - present
        if missing:
            raise ValueError("missing inherited files: " + ", ".join(sorted(missing)))
    except (OSError, ValueError) as error:
        print(f"Inherited artwork check failed: {error}", file=sys.stderr)
        return 1
    print(f"PASS: all {len(present)} Classic and Fancy files are byte-for-byte unchanged")
    return 0


if __name__ == "__main__":
    sys.exit(main())
