#!/usr/bin/env python3
"""Package a verified Brick root with an externally supplied Ed25519 key."""
import argparse
import fcntl
import gzip
import hashlib
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile

BOARD = Path(__file__).resolve().parents[2] / "buildroot/board/brick"
sys.path.insert(0, str(BOARD))
from brick_image_content import verify_root_contents

SLOT = 256 * 1024 * 1024
CAP = 96 * 1024 * 1024
CHUNK = 64 * 1024
BOOT_FILES = ("Image", "Image.lz4", "boot.scr", "brick.dtb", "initramfs.cpio.gz")


def boot_profile(directory):
    """Canonical profile of already qualified shared-boot file contents."""
    digest = hashlib.sha256(b"BBBOOT1\n")
    for name in BOOT_FILES:
        path = directory / name
        with path.open("rb") as stream:
            metadata = os.fstat(stream.fileno())
            size = metadata.st_size
            if not stat.S_ISREG(metadata.st_mode) or not 0 < size <= 64 * 1024 * 1024:
                raise ValueError(f"invalid boot asset size: {name}")
            sha = measure(stream, size).hexdigest()
        digest.update(f"{name}\t{size}\t{sha}\n".encode("ascii"))
    return digest.hexdigest()


def header(name, size):
    block = bytearray(512)
    block[:len(name)] = name
    block[100:124] = b"0000644\0" + b"0000000\0" * 2
    block[124:136] = f"{size:011o}".encode() + b"\0"
    block[136:148] = b"00000000000\0"
    block[148:156] = b" " * 8
    block[156] = ord("0")
    block[257:265] = b"ustar\0" b"00"
    block[148:156] = f"{sum(block):06o}".encode() + b"\0 "
    return block


def entry(output, name, data):
    output.write(header(name, len(data)))
    output.write(data)
    output.write(bytes(-len(data) % 512))


def token(text, maximum, release=False):
    alphabet = r"[A-Za-z0-9._-]" if release else r"[A-Za-z0-9._+\-]"
    if len(text) > maximum or not re.fullmatch(r"[A-Za-z0-9]" + alphabet + "*", text):
        raise ValueError(f"invalid manifest token {text!r}")
    return text


def measure(root, size, output=None):
    digest = hashlib.sha256()
    remaining = size
    while remaining:
        block = root.read(min(remaining, CHUNK))
        if not block:
            raise ValueError("truncated input root")
        digest.update(block)
        if output is not None:
            output.write(block)
        remaining -= len(block)
    if root.read(1):
        raise ValueError("input root grew")
    return digest


def sealed_root(path):
    source_fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_CLOEXEC)
    with os.fdopen(source_fd, "rb") as source:
        metadata = os.fstat(source.fileno())
        if not stat.S_ISREG(metadata.st_mode) or not 96 <= metadata.st_size <= SLOT:
            raise ValueError("invalid input root file or size")
        fd = os.memfd_create("brick-package-root", os.MFD_CLOEXEC | os.MFD_ALLOW_SEALING)
        root = os.fdopen(fd, "w+b")
        try:
            measure(source, metadata.st_size, root)
            root.flush()
            seals = fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL
            fcntl.fcntl(fd, fcntl.F_ADD_SEALS, seals)
            if fcntl.fcntl(fd, fcntl.F_GET_SEALS) != seals:
                raise ValueError("root snapshot is not sealed")
            return root
        except BaseException:
            root.close()
            raise


def raw_public(key, private=False):
    command = ["openssl", "pkey", "-in", key, "-pubout", "-outform", "DER"]
    if not private:
        command.append("-pubin")
    public = subprocess.check_output(command)
    if len(public) != 44 or public[:12] != bytes.fromhex("302a300506032b6570032100"):
        raise ValueError("expected an Ed25519 key")
    return public[12:]


def qualify_native_fields(args, fields, public):
    release = re.fullmatch(r"r([0-9]{10})-[A-Za-z0-9._-]+", args.release_id)
    if not release or not int(release[1]):
        raise ValueError("invalid native release sequence")
    policy = (f"BBTRUST2\nkey={token(args.key_id,32)}\npublic={public.hex()}\n"
              f"state={token(args.state_compat,32)}\norder={release[1]}\n").encode("ascii")
    if fields.get("trust") != policy:
        raise ValueError("embedded immutable key, key ID, cohort or release order differs")
    if fields["version"] != args.version or fields["payload"] != args.payload_id:
        raise ValueError("embedded VERSION or PAYLOAD-ID differs from the qualified identity")


def manifest_for(root, args, public, *, inventory_result=None):
    size = os.fstat(root.fileno()).st_size
    snapshot_path = Path(f"/proc/{os.getpid()}/fd/{root.fileno()}")
    fields = {}
    verify_root_contents(snapshot_path, args.decoder.resolve(strict=True), payload_result=fields,
                         inventory_result=inventory_result)
    if args.hardware == "brick-ab-v1":
        qualify_native_fields(args, fields, public)
    root.seek(0)
    sb = root.read(96)
    if (sb[:4] != b"hsqs" or int.from_bytes(sb[12:16], "little") != 131072 or
            int.from_bytes(sb[20:22], "little") != 5 or sb[28:32] != b"\x04\x00\x00\x00" or
            not 96 <= int.from_bytes(sb[40:48], "little") <= size):
        raise ValueError("unsupported root superblock")
    root.seek(0)
    digest = measure(root, size)
    root_sha = digest.hexdigest()
    zeros = bytes(CHUNK)
    for offset in range(size, SLOT, CHUNK):
        digest.update(zeros[:min(CHUNK, SLOT - offset)])
    boot = args.boot_profile
    if not re.fullmatch(r"[a-f0-9]{64}", boot):
        raise ValueError("expected canonical boot profile SHA-256")
    manifest = ("BBUP1\n" + "".join(f"{k}={v}\n" for k, v in (
        ("key", token(args.key_id, 32)), ("hardware", token(args.hardware, 32)),
        ("boot", boot), ("state", token(args.state_compat, 32)),
        ("release", token(args.release_id, 64, release=True)),
        ("version", token(fields["version"], 128)), ("payload_id", fields["payload"]),
        ("root_bytes", size), ("root_sha256", root_sha), ("image_sha256", digest.hexdigest()),
    ))).encode("ascii")
    return manifest, size


def produce(args):
    public = raw_public(args.key, private=True)
    with sealed_root(args.root) as root:
        manifest, size = manifest_for(root, args, public)
        with tempfile.TemporaryDirectory(prefix="brick-sign-") as work:
            message = Path(work) / "manifest"
            message.write_bytes(manifest)
            signature = subprocess.check_output(["openssl", "pkeyutl", "-sign", "-rawin",
                                                 "-inkey", args.key, "-in", message])
        if len(signature) != 64:
            raise ValueError("expected a detached Ed25519 signature")
        with tempfile.NamedTemporaryFile(dir=args.output.parent, prefix=".bbup-", delete=True) as target:
            with gzip.GzipFile(filename="", mode="wb", fileobj=target, mtime=0, compresslevel=1) as archive:
                entry(archive, b"manifest", manifest)
                entry(archive, b"manifest.sig", signature)
                archive.write(header(b"root.squashfs", size))
                root.seek(0)
                shutil.copyfileobj(root, archive, CHUNK)
                archive.write(bytes(-size % 512 + 1024))
            if target.tell() > CAP:
                raise ValueError("compressed package exceeds staging cap")
            target.flush()
            os.fsync(target.fileno())
            os.link(target.name, args.output)  # No replacement of a previous release asset.


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    profile = commands.add_parser("boot-profile")
    profile.add_argument("directory", type=Path)
    pack = commands.add_parser("pack")
    pack.add_argument("--decoder", required=True, type=Path)
    pack.add_argument("--key", required=True, type=Path)
    for field in ("key-id", "hardware", "boot-profile", "state-compat", "release-id"):
        pack.add_argument("--" + field, required=True)
    pack.add_argument("--version")
    pack.add_argument("--payload-id")
    pack.add_argument("root", type=Path)
    pack.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "boot-profile":
            print(boot_profile(args.directory))
        else:
            produce(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"brick-update: {error}\n")


if __name__ == "__main__":
    main()
