#!/usr/bin/env python3
"""Assemble regular-file development media from the exact accepted boot image."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import re
import stat
import subprocess
import tempfile

from produce import BOARD, BOOT_FILES, boot_profile

MIB = 1024 * 1024
BASE_SHA = "d4576d807583c0f6740ac835fe41f59f093bd775a6cc25a8cc4a7d562a10d70e"
MANIFEST_SHA = "db6a325c70d267ba0b6d0588746e1ab004b817ddd9d46a301ba5347ed88caa35"
BOOT_SHA = "001f536977dae003c5498d207da943438ebe6b683734b7445b82943b44d54967"
CHECK = runpy.run_path(str(BOARD / "verify-brick-image.py"))


def regular(path):
    if not stat.S_ISREG(path.lstat().st_mode):
        raise ValueError(f"expected regular file: {path}")


def digest(path):
    regular(path)
    with path.open("rb") as src:
        return {"sha256": hashlib.file_digest(src, "sha256").hexdigest(),
                "size": os.fstat(src.fileno()).st_size}


def region(src, offset, size, dest=None):
    src.seek(offset)
    hash_ = hashlib.sha256()
    while size:
        data = src.read(min(MIB, size))
        if not data:
            raise ValueError("short source region")
        if dest is not None:
            dest.write(data)
        hash_.update(data)
        size -= len(data)
    return hash_.hexdigest()


def accepted(directory):
    image, manifest = directory / "sdcard.img", directory / "manifest.json"
    if digest(image)["sha256"] != BASE_SHA or digest(manifest)["sha256"] != MANIFEST_SHA:
        raise ValueError("AB-09e accepted image or manifest mismatch")
    record = json.loads(manifest.read_bytes())
    return image, record


def prepare(directory, work):
    base, record = accepted(directory)
    verified = record["verified"]["inputs"]
    boot = work / "accepted-boot"
    boot.mkdir()
    with base.open("rb") as src:
        CHECK["verify_gpt"](src, base.stat().st_size)
        with (work / "accepted-boot.vfat").open("xb") as out:
            if region(src, 4*MIB, 64*MIB, out) != BOOT_SHA:
                raise ValueError("accepted p1 digest mismatch")
        with (work / "accepted-root.squashfs").open("xb") as out:
            if region(src, 68*MIB, verified["rootfs.squashfs"]["size"], out) != verified["rootfs.squashfs"]["sha256"]:
                raise ValueError("accepted root digest mismatch")
        loader = verified["u-boot-sunxi-with-spl.bin"]
        if region(src, CHECK["SPL_OFFSET"], loader["size"]) != loader["sha256"]:
            raise ValueError("accepted SPL/U-Boot digest mismatch")
    subprocess.run(["7z", "x", "-y", f"-o{boot}", work / "accepted-boot.vfat", *BOOT_FILES],
                   stdout=subprocess.DEVNULL, check=True)
    for name in BOOT_FILES:
        if digest(boot / name) != verified[name]:
            raise ValueError(f"accepted shared boot asset differs: {name}")
    (work / "boot-profile").write_text(boot_profile(boot) + "\n", encoding="ascii")


def write_extent(src, out, offset, extent):
    regular(src)
    size = src.stat().st_size
    if not 0 < size <= extent:
        raise ValueError("replacement exceeds extent")
    out.seek(offset)
    with src.open("rb") as stream:
        shutil.copyfileobj(stream, out, MIB)
    zeros = bytes(MIB)
    for written in range(size, extent, MIB):
        out.write(zeros[:min(MIB, extent-written)])


def assemble(directory, work):
    base, record = accepted(directory)
    output = work / "bootstrap.img"
    if os.path.lexists(output):
        raise FileExistsError(output)
    root, state = work / "root-A.squashfs", work / "state.ext4"
    state_id = digest(state)
    if state_id["size"] != 16*MIB or (work / "state.sha256").read_text().strip() != state_id["sha256"]:
        raise ValueError("state image differs from the strictly verified factory filesystem")
    qualified = (work / "slot-A.verified").read_text(encoding="ascii")
    signed_image = re.findall(r"^image_sha256=([a-f0-9]{64})$", qualified, re.M)
    if len(signed_image) != 1:
        raise ValueError("missing unique authenticated padded A digest")
    provenance = {"baseline_image": BASE_SHA, "baseline_manifest": MANIFEST_SHA,
                  "bootstrap_root": digest(root), "state_image": state_id,
                  "partition_sha256": {}}
    with tempfile.NamedTemporaryFile(dir=work, prefix=".bootstrap-", mode="w+b") as image, base.open("rb") as prior:
        shutil.copyfileobj(prior, image, MIB)
        write_extent(root, image, 68*MIB, 256*MIB)
        write_extent(root, image, 324*MIB, 256*MIB)
        write_extent(state, image, 580*MIB, 16*MIB)
        image.flush()
        CHECK["verify_gpt"](image, base.stat().st_size)
        loader = record["verified"]["inputs"]["u-boot-sunxi-with-spl.bin"]
        if (region(image, 0, 68*MIB) != region(prior, 0, 68*MIB) or
                region(image, 596*MIB, base.stat().st_size-596*MIB) !=
                region(prior, 596*MIB, base.stat().st_size-596*MIB) or
                region(image, 4*MIB, 64*MIB) != BOOT_SHA or
                region(image, CHECK["SPL_OFFSET"], loader["size"]) != loader["sha256"]):
            raise ValueError("bootstrap changed accepted boot or GPT bytes")
        for name, _, offset, size in CHECK["LAYOUT"]:
            provenance["partition_sha256"][name] = region(image, offset*MIB, size*MIB)
        if any(provenance["partition_sha256"][name] != signed_image[0]
               for name in ("plastron-root", "plastron-root-b")):
            raise ValueError("assembled root differs from the signed padded A digest")
        for offset in (68*MIB, 324*MIB):
            CHECK["compare_region"](image, offset, root, 256*MIB, padded=True)
        CHECK["compare_region"](image, 580*MIB, state, 16*MIB)
        os.fsync(image.fileno())
        provenance["image"] = digest(Path(image.name))
        with (work / "bootstrap-provenance.json").open("x") as report:
            json.dump(provenance, report, sort_keys=True, indent=2)
            report.write("\n")
            report.flush()
            os.fsync(report.fileno())
        os.link(image.name, output)
        fd = os.open(work, os.O_DIRECTORY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)
    print(json.dumps(provenance, sort_keys=True))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("prepare", "assemble"))
    parser.add_argument("accepted", type=Path)
    parser.add_argument("workspace", type=Path)
    args = parser.parse_args()
    try:
        (prepare if args.command == "prepare" else assemble)(args.accepted, args.workspace)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"brick bootstrap: {error}\n")


if __name__ == "__main__":
    main()
