#!/usr/bin/env python3
"""Assemble an authenticated factory image from explicit local inputs."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from bootstrap import CHECK, MIB, region, write_extent
from factory import enrolled_files
from produce import BOARD, BOOT_FILES, boot_profile
import runpy


def assemble(args):
    args.hardware = "brick-ab-v1"
    args.decoder = args.host_dir / "bin/unsquashfs"

    if os.path.lexists(args.output):
        raise ValueError("output already exists")

    record = json.loads(
        (args.artifact / "manifest.json").read_text()
    )

    if record["build_succeeded"] is not True or record["mode"] != "development":
        raise ValueError("expected a successful development image")

    verified = record["verified"]["inputs"]

    # Verify the complete signed package, not just its envelope.
    result = subprocess.check_output([
        args.verifier, args.public, args.key_id, args.hardware,
        args.boot_profile, args.state_compat, args.package
    ], text=True)

    fields = dict(line.split("=", 1) for line in result.splitlines())

    for field, expected in (
        ("release", args.release_id),
        ("version", args.version),
        ("payload_id", args.payload_id),
    ):
        if fields[field] != expected:
            raise ValueError("signed package identity mismatch")

    # Independently derive and authenticate factory enrollment
    # against the supplied root.
    enrollment = enrolled_files(args)

    with tempfile.TemporaryDirectory(
        prefix=".factory-", dir=args.output.parent
    ) as temp:
        work = Path(temp)
        image = work / "factory.img"

        shutil.copyfile(args.artifact / "sdcard.img", image)

        with image.open("r+b") as media:
            size = os.fstat(media.fileno()).st_size

            if size != record["image"]["size"]:
                raise ValueError("template size mismatch")

            if hashlib.file_digest(media, "sha256").hexdigest() != record["image"]["sha256"]:
                raise ValueError("template checksum mismatch")

            CHECK["verify_gpt"](media, size)

            prefix = region(media, 0, 68 * MIB)
            suffix = region(media, 596 * MIB, size - 596 * MIB)

            loader = verified["u-boot-sunxi-with-spl.bin"]

            if region(media, CHECK["SPL_OFFSET"], loader["size"]) != loader["sha256"]:
                raise ValueError("template bootloader mismatch")

            boot = work / "boot"
            boot.mkdir()

            with (work / "boot.vfat").open("xb") as dest:
                region(media, 4 * MIB, 64 * MIB, dest)

            for name in BOOT_FILES:
                subprocess.run([
                    args.host_dir / "bin/mcopy",
                    "-i", work / "boot.vfat",
                    "::/" + name, boot / name
                ], check=True)

                data = (boot / name).read_bytes()

                if (len(data) != verified[name]["size"] or
                        hashlib.sha256(data).hexdigest() != verified[name]["sha256"]):
                    raise ValueError("template boot asset mismatch: " + name)

            if boot_profile(boot) != args.boot_profile:
                raise ValueError("signed release boot profile mismatch")

            state = work / "state.ext4"

            generator = runpy.run_path(
                str(BOARD / "make-state-image.py")
            )

            generator["make_image"](
                args.host_dir.absolute(),
                state,
                enrollment=enrollment
            )

            for offset in (68, 324):
                write_extent(args.root, media, offset * MIB, 256 * MIB)

            write_extent(state, media, 580 * MIB, 16 * MIB)

            media.flush()
            os.fsync(media.fileno())

            CHECK["verify_gpt"](media, size)

            if (region(media, 0, 68 * MIB) != prefix or
                    region(media, 596 * MIB, size - 596 * MIB) != suffix):
                raise ValueError("factory assembly changed shared boot or GPT")

            for offset in (68, 324):
                if region(media, offset * MIB, 256 * MIB) != fields["image_sha256"]:
                    raise ValueError("assembled slot differs from signed root")

            CHECK["compare_region"](
                media, 580 * MIB, state, 16 * MIB
            )

        # Publish without overwriting an existing image.
        os.link(image, args.output)

    with args.output.open("rb") as stream:
        print("factory_sha256=" +
              hashlib.file_digest(stream, "sha256").hexdigest())

    print("FACTORY IMAGE ASSEMBLY VERIFIED")


def main():
    parser = argparse.ArgumentParser(description=__doc__)

    for name in (
        "artifact", "host-dir", "public", "root",
        "package", "codec", "verifier", "output"
    ):
        parser.add_argument("--" + name, type=Path, required=True)

    for name in (
        "key-id", "state-compat", "release-id",
        "version", "payload-id", "boot-profile"
    ):
        parser.add_argument("--" + name, required=True)

    try:
        assemble(parser.parse_args())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Brickby factory assembly: {error}\n")


if __name__ == "__main__":
    main()
