#!/usr/bin/env python3
"""Replay Brick Buildroot transformations on the selected vendor cores."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT_OFFSET = 68 * 1024 * 1024
CORE_PATH = "usr/share/tortos/card/Brickby/cores"
CORES = ("mgba_libretro.so", "pcsx_rearmed_libretro.so")


def identity(path):
    with path.open("rb") as stream:
        return {"sha256": hashlib.file_digest(stream, "sha256").hexdigest(),
                "size": os.fstat(stream.fileno()).st_size}


def verify(image, vendor, host):
    # Resolve the generation once before opening the image and manifest.
    image = image.resolve(strict=True)
    manifest = json.loads(image.with_name("manifest.json").read_bytes())
    if (manifest.get("schema") != 1 or manifest.get("build_succeeded") is not True
            or identity(image) != manifest["image"]):
        raise ValueError("exported image does not match its completed build manifest")
    inputs = manifest.get("consumed_vendor_inputs") or manifest["observed_external_inputs"]
    with tempfile.TemporaryDirectory(prefix="brick-core-replay-") as directory:
        work = Path(directory)
        for name in CORES:
            source = vendor / "cores" / name
            selected = identity(source)
            if selected != inputs["vendor"]["cores/" + name]:
                raise ValueError(f"{name}: selected input differs from the build manifest")
            replayed = work / name
            shutil.copyfile(source, replayed)
            subprocess.run([host / "bin/aarch64-buildroot-linux-gnu-strip",
                            "--remove-section=.comment", "--remove-section=.note", replayed], check=True)
            # Mirrors Buildroot 2026.02.3 support/scripts/fix-rpath target.
            subprocess.run([host / "bin/patchelf", "--make-rpath-relative", host.parent / "target",
                            "--no-standard-lib-dirs", replayed], check=True)
            shipped = work / ("shipped-" + name)
            with shipped.open("xb") as stream:
                subprocess.run([host / "bin/unsquashfs", "-strict-errors", "-o", str(ROOT_OFFSET),
                                "-cat", image, CORE_PATH + "/" + name], stdout=stream, check=True)
            if replayed.read_bytes() != shipped.read_bytes():
                raise ValueError(f"{name}: shipped bytes differ after Buildroot replay")
            print(f"{name} input   {selected['sha256']} ({selected['size']} bytes)")
            actual = identity(shipped)
            print(f"{name} shipped {actual['sha256']} ({actual['size']} bytes)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("vendor", type=Path)
    parser.add_argument("host", type=Path, help="Buildroot host directory for this image")
    args = parser.parse_args()
    try:
        verify(args.image, args.vendor, args.host)
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Brick core verification: {error}\n")


if __name__ == "__main__":
    main()
