"""Canonical identity of the installed native application tree."""
import hashlib
import os
from pathlib import Path
import stat
import struct
import sys

PREFIX = b"BRICKBY-PAYLOAD-V1\0"
MARKER = b"PAYLOAD-ID"


def identity(entries):
    digest = hashlib.sha256(PREFIX)
    for path, (mode, content) in sorted(entries.items()):
        kind = stat.S_IFMT(mode)
        tag = {stat.S_IFDIR: b"D", stat.S_IFREG: b"F", stat.S_IFLNK: b"L"}.get(kind)
        if tag is None:
            raise ValueError(f"unsupported application entry: {path!r}")
        digest.update(tag + struct.pack(">I", len(path)) + path + struct.pack(">I", mode & 0o7777))
        if tag == b"L":
            digest.update(struct.pack(">I", len(content)))
        digest.update(content)
    return digest.hexdigest().encode() + b"\n"


def tree_identity(root):
    entries = {}

    def walk(path, relative):
        mode = os.lstat(path).st_mode
        content = b""
        if stat.S_ISREG(mode):
            with open(path, "rb") as source:
                content = hashlib.file_digest(source, "sha256").digest()
        elif stat.S_ISLNK(mode):
            content = os.readlink(path)
        entries[relative] = (mode, content)
        if stat.S_ISDIR(mode):
            for name in os.listdir(path):
                child = relative + b"/" + name if relative else name
                if child != MARKER:
                    walk(path + b"/" + name, child)

    walk(os.fsencode(root), b"")
    return identity(entries)


if __name__ == "__main__":
    app = Path(sys.argv[1])
    value = tree_identity(app)
    marker = app / os.fsdecode(MARKER)
    if marker.is_symlink() or (marker.exists() and not marker.is_file()):
        raise ValueError("invalid application identity marker")
    # Replace, rather than modifying an existing inode with other aliases.
    import tempfile
    with tempfile.NamedTemporaryFile(dir=app, delete=False) as output:
        try:
            output.write(value)
            output.flush()
            os.fchmod(output.fileno(), 0o644)
            os.replace(output.name, marker)
        finally:
            Path(output.name).unlink(missing_ok=True)
