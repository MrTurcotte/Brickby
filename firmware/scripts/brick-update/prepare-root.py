#!/usr/bin/env python3
"""Prepare an unsigned Brickby release root from a verified local build."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from produce import BOARD, SLOT, raw_public, token, sealed_root, manifest_for


def prepare(args):
    if os.geteuid() != 0:
        raise ValueError("root privileges required inside the build container")

    args.hardware = "brick-ab-v1"
    public = raw_public(args.public)

    token(args.key_id, 32)
    token(args.state_compat, 32)
    token(args.version, 128)
    token(args.release_id, 64, release=True)

    release = re.fullmatch(
        r"r([0-9]{10})-[A-Za-z0-9._-]+", args.release_id
    )
    if not release or not int(release[1]):
        raise ValueError("invalid release identity")

    if not re.fullmatch(r"[a-f0-9]{64}", args.boot_profile):
        raise ValueError("invalid target boot profile")

    if not args.output.is_dir() or any(args.output.iterdir()):
        raise ValueError("output must be an existing empty directory")

    record = json.loads(
        (args.artifact / "manifest.json").read_text()
    )
    if record["build_succeeded"] is not True or record["mode"] != "development":
        raise ValueError("expected a successful development build")

    expected = record["verified"]["inputs"]["rootfs.squashfs"]

    if not 96 <= expected["size"] <= SLOT:
        raise ValueError("invalid root size")

    args.decoder = args.host_dir / "bin/unsquashfs"

    with tempfile.TemporaryDirectory(prefix="brick-release-root-") as temp:
        work = Path(temp)
        original = work / "original.squashfs"

        with (args.artifact / "sdcard.img").open("rb") as image:
            digest = hashlib.file_digest(image, "sha256").hexdigest()
            if digest != record["image"]["sha256"]:
                raise ValueError("development image checksum mismatch")

            image.seek(68 * 1024 * 1024)
            root = image.read(expected["size"])

        if (len(root) != expected["size"] or
                hashlib.sha256(root).hexdigest() != expected["sha256"]):
            raise ValueError("development root checksum mismatch")

        original.write_bytes(root)
        del root

        tree = work / "root"

        subprocess.run([
            args.decoder, "-no-progress", "-d", tree, original
        ], check=True)

        app = tree / "usr/share/tortos/card/Brickby"
        policy = tree / "usr/share/brickby/update-policy"

        if os.path.lexists(policy):
            raise ValueError("refusing to replace an existing trust policy")

        policy.parent.mkdir(parents=True, exist_ok=True)

        with policy.open("x", encoding="ascii") as stream:
            stream.write(
                f"BBTRUST2\nkey={args.key_id}\n"
                f"public={public.hex()}\n"
                f"state={args.state_compat}\n"
                f"order={release[1]}\n"
            )

        policy.chmod(0o444)

        version = work / "VERSION"
        version.write_text(args.version + "\n", encoding="ascii")
        version.chmod(0o644)
        os.replace(version, app / "VERSION")

        subprocess.run([
            "python3", BOARD / "payload_identity.py", app
        ], check=True)

        args.payload_id = (app / "PAYLOAD-ID").read_text().strip()

        # Normalize timestamps of the release files and directories
        # touched during preparation. Preserve other root metadata.
        epoch = 1791936000
        for entry in (
            policy,
            policy.parent,
            policy.parent.parent,
            app / "VERSION",
            app / "PAYLOAD-ID",
            app,
        ):
            os.utime(entry, (epoch, epoch), follow_symlinks=False)

        candidate = work / "candidate.squashfs"

        subprocess.run([
            args.host_dir / "bin/mksquashfs",
            tree, candidate, "-noappend", "-comp", "lz4",
            "-Xhc", "-b", "131072", "-no-progress",
            "-mkfs-time", str(epoch)
        ], check=True)

        with sealed_root(candidate) as snapshot:
            manifest, _ = manifest_for(snapshot, args, public)

        with (args.output / "candidate.squashfs").open("xb") as dest:
            with candidate.open("rb") as source:
                shutil.copyfileobj(source, dest)
            dest.flush()
            os.fsync(dest.fileno())

        with (args.output / "unsigned-manifest").open("xb") as dest:
            dest.write(manifest)
            dest.flush()
            os.fsync(dest.fileno())

        print(manifest.decode("ascii"), end="")
        print("UNSIGNED ROOT PREPARED; NOT AUTHORIZED FOR INSTALLATION")


def main():
    parser = argparse.ArgumentParser(description=__doc__)

    for name in ("artifact", "host-dir", "public", "output"):
        parser.add_argument("--" + name, type=Path, required=True)

    for name in ("key-id", "state-compat", "release-id",
                 "version", "boot-profile"):
        parser.add_argument("--" + name, required=True)

    try:
        prepare(parser.parse_args())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Brickby release preparation: {error}\n")


if __name__ == "__main__":
    main()
