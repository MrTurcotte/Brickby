#!/usr/bin/env python3
"""Produce strict signed factory p4 using the qualified A root."""
import argparse
import gzip
import pathlib
import runpy
import stat
import subprocess
import tempfile

from produce import BOARD, header, manifest_for, raw_public, sealed_root


def pull_entry(stream, name, maximum):
    block = stream.read(512)
    try:
        size = int(block[124:135], 8)
    except ValueError as error:
        raise ValueError("invalid signed enrollment archive header") from error
    if not 0 < size <= maximum or block != header(name, size):
        raise ValueError("noncanonical signed enrollment archive header")
    data = stream.read(size)
    if len(data) != size or stream.read(-size % 512) != bytes(-size % 512):
        raise ValueError("truncated or noncanonical enrollment entry")
    return data


def enrolled_files(args):
    with sealed_root(args.root) as root:
        expected, _ = manifest_for(root, args, raw_public(args.public))
    if not stat.S_ISREG(args.package.lstat().st_mode):
        raise ValueError("signed enrollment requires a regular package file")
    with gzip.open(args.package, "rb") as stream:
        manifest = pull_entry(stream, b"manifest", 4096)
        signature = pull_entry(stream, b"manifest.sig", 64)
    if manifest != expected or len(signature) != 64:
        raise ValueError("factory envelope differs from the qualified A identity")
    with tempfile.TemporaryDirectory(prefix="brick-factory-public-") as work:
        message, sigfile = (pathlib.Path(work) / name for name in ("manifest", "signature"))
        message.write_bytes(manifest)
        sigfile.write_bytes(signature)
        subprocess.run(["openssl", "pkeyutl", "-verify", "-pubin", "-inkey", args.public,
                        "-rawin", "-in", message, "-sigfile", sigfile],
                       stdout=subprocess.DEVNULL, check=True)
    image = manifest.split(b"\nimage_sha256=", 1)[1].rstrip(b"\n").decode("ascii")
    receipt = subprocess.check_output([args.codec, args.release_id, args.version, args.payload_id, image])
    return {"inventory-A": receipt, "signed-A": b"BBMETA1\nA\n" + signature + manifest}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("decoder", "public", "package", "root", "codec", "host-dir"):
        parser.add_argument("--" + arg, type=pathlib.Path, required=True)
    for arg in ("key-id", "boot-profile", "state-compat", "release-id", "version", "payload-id"):
        parser.add_argument("--" + arg, required=True)
    parser.add_argument("output", type=pathlib.Path)
    args = parser.parse_args()
    args.hardware = "brick-ab-v1"
    try:
        files = enrolled_files(args)
        state = runpy.run_path(str(BOARD / "make-state-image.py"))
        state["make_image"](args.host_dir.absolute(), args.output.absolute(), enrollment=files)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"brick factory enrollment: {error}\n")


if __name__ == "__main__":
    main()
