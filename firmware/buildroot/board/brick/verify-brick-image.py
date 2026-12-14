#!/usr/bin/env python3
"""Verify and publish a staged Brick A/B card image."""

import argparse
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import uuid
import zlib

from brick_image_content import verify_boot_contents, verify_root_contents


MIB = 1024 * 1024
SECTOR = 512
SPL_OFFSET = 128 * 1024
LINUX = uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4")
BASIC_DATA = uuid.UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7")
LAYOUT = (
    ("boot", BASIC_DATA, 4, 64),
    ("plastron-root", LINUX, 68, 256),
    ("plastron-root-b", LINUX, 324, 256),
    ("plastron-state", LINUX, 580, 16),
)
STATE_END = 596 * MIB // SECTOR
BOOT_FILES = {"Image", "Image.lz4", "brick.dtb", "initramfs.cpio.gz", "boot.scr"}
GPT_HEADER = struct.Struct("<8sIIIIQQQQ16sQIII")
GPT_MIN_ARRAY_BYTES = 16 * 1024
ZERO = bytes(MIB)


def file_size(path):
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or not info.st_size:
        raise ValueError(f"missing data or non-regular file: {path}")
    return info.st_size


def run_tool(tool, *args, stdout=None):
    result = subprocess.run([tool, *args], stdout=stdout, check=False)
    if result.returncode:
        raise ValueError(f"{tool.name} exited with status {result.returncode}")
    return result.stdout


def check_root(root, host, module_report=None):
    size = file_size(root)
    if not 96 <= size <= 256 * MIB:
        raise ValueError(f"invalid SquashFS size: {size} bytes")
    with root.open("rb") as stream:
        header = stream.read(96)
    major, minor = struct.unpack_from("<HH", header, 28)
    used, = struct.unpack_from("<Q", header, 40)
    if header[:4] != b"hsqs" or (major, minor) != (4, 0) or not 96 <= used <= size:
        raise ValueError("invalid SquashFS superblock or bytes_used")
    # This exact staged snapshot is compared with both full slots at publish.
    modules = verify_root_contents(root, host / "bin/unsquashfs", host / "bin/brickby-state-tool", require_payload=True)
    if module_report is not None:
        with module_report.open("x", encoding="utf-8") as report:
            json.dump(modules, report, sort_keys=True)
    checksum = hashlib.sha256()
    with root.open("rb") as stream:
        for block in iter(lambda: stream.read(MIB), b""):
            checksum.update(block)
    return checksum.hexdigest()


def read_at(stream, offset, size):
    stream.seek(offset)
    data = stream.read(size)
    if len(data) != size:
        raise ValueError(f"short read at byte {offset}")
    return data


def read_gpt(stream, sectors, lba, other):
    raw = read_at(stream, lba * SECTOR, SECTOR)
    (magic, revision, size, checksum, reserved, current, alternate, first, last,
     disk_id, entries_lba, count, entry_size, entries_crc) = GPT_HEADER.unpack_from(raw)
    if (magic != b"EFI PART" or revision != 0x10000 or not GPT_HEADER.size <= size <= SECTOR
            or reserved or current != lba or alternate != other or not any(disk_id)):
        raise ValueError(f"invalid GPT header at LBA {lba}")
    if zlib.crc32(raw[:16] + bytes(4) + raw[20:size]) != checksum:
        raise ValueError(f"invalid GPT header checksum at LBA {lba}")
    # Brickby's format uses 128-byte entries and caps the count to bound reads.
    # Require the array itself to fill GPT's minimum 16 KiB reservation.
    if entry_size != 128 or count > 1024 or count * entry_size < GPT_MIN_ARRAY_BYTES:
        raise ValueError("invalid GPT entry count or size")
    if not 2 + GPT_MIN_ARRAY_BYTES // SECTOR <= first <= last < sectors - 1:
        raise ValueError("invalid GPT usable range")
    array_size = count * entry_size
    array_end = entries_lba + (array_size + SECTOR - 1) // SECTOR
    if current == 1:
        if not 2 <= entries_lba < array_end <= min(first, SPL_OFFSET // SECTOR):
            raise ValueError("primary GPT array overlaps reserved boot area")
    elif not last < entries_lba < array_end <= lba or entries_lba < STATE_END:
        raise ValueError("backup GPT array overlaps partition data")
    entries = read_at(stream, entries_lba * SECTOR, array_size)
    if zlib.crc32(entries) != entries_crc:
        raise ValueError(f"invalid GPT entry checksum at LBA {entries_lba}")
    return first, last, disk_id, count, entries


def verify_gpt(stream, size):
    sectors, remainder = divmod(size, SECTOR)
    if remainder or sectors <= STATE_END + 1:
        raise ValueError("invalid card image length")
    mbr = read_at(stream, 0, SECTOR)
    start, length = struct.unpack_from("<II", mbr, 454)
    # GPT requires a zero boot indicator. Brickby also excludes hybrid MBRs.
    if (mbr[510:] != b"\x55\xaa" or mbr[446] != 0 or mbr[450] != 0xee or start != 1
            or length != min(sectors - 1, 0xffffffff) or any(mbr[462:510])):
        raise ValueError("invalid protective MBR")
    primary = read_gpt(stream, sectors, 1, sectors - 1)
    if primary != read_gpt(stream, sectors, sectors - 1, 1):
        raise ValueError("primary and backup GPT disagree")
    first, last, _, count, entries = primary
    seen_ids = set()
    for index in range(count):
        entry = entries[index * 128:(index + 1) * 128]
        if index >= len(LAYOUT):
            if any(entry):
                raise ValueError(f"unexpected GPT entry p{index + 1}")
            continue
        name, kind, offset, length = LAYOUT[index]
        type_bytes, guid, begin, end, attributes = struct.unpack_from("<16s16sQQQ", entry)
        actual_name = entry[56:].decode("utf-16-le").rstrip("\0")
        if (type_bytes != kind.bytes_le or actual_name != name or attributes
                or begin != offset * MIB // SECTOR or end != (offset + length) * MIB // SECTOR - 1
                or not first <= begin <= end <= last or not any(guid) or guid in seen_ids):
            raise ValueError(f"unexpected GPT entry p{index + 1}: {actual_name}")
        seen_ids.add(guid)


def compare_region(stream, offset, path, length, *, padded=False, expected_digest=None):
    size = file_size(path)
    if size > length or (not padded and size != length):
        raise ValueError(f"{path.name} has unexpected size for region at byte {offset}")
    stream.seek(offset)
    checksum = hashlib.sha256() if expected_digest is not None else None
    with path.open("rb") as source:
        for block in iter(lambda: source.read(MIB), b""):
            if block != stream.read(len(block)):
                raise ValueError(f"{path.name} differs from image region at byte {offset}")
            if checksum is not None:
                checksum.update(block)
    if checksum is not None and checksum.hexdigest() != expected_digest:
        raise ValueError(f"staged {path.name} changed after verification")
    remaining = length - size
    while remaining:
        count = min(remaining, MIB)
        if stream.read(count) != ZERO[:count]:
            raise ValueError(f"invalid zero padding for {path.name} at byte {offset}")
        remaining -= count


def verify_boot(boot, inputs, host, work):
    label = run_tool(host / "bin/mlabel", "-i", boot, "-s", "::", stdout=subprocess.PIPE)
    if not re.fullmatch(rb"\s*Volume label is BRICKBOOT\s*", label):
        raise ValueError(f"unexpected boot FAT label: {label!r}")
    listing = work / "boot-list"
    with listing.open("xb") as stream:
        run_tool(host / "bin/mdir", "-i", boot, "-a", "-b", "::", stdout=stream)
    with listing.open("rb") as stream:
        data = stream.read(1024)
    if len(data) == 1024:
        raise ValueError("unexpectedly large boot FAT file list")
    names = data.decode("ascii").splitlines()
    if sorted(name.casefold() for name in names) != sorted(f"::/{name.casefold()}" for name in BOOT_FILES):
        raise ValueError(f"unexpected boot FAT file list: {names!r}")
    readback = work / "boot-readback"
    readback.mkdir()
    for name in sorted(BOOT_FILES):
        copy = readback / name
        run_tool(host / "bin/mcopy", "-i", boot, f"::/{name}", copy)
        if file_size(copy) != file_size(inputs / name):
            raise ValueError(f"unexpected FAT file length: {name}")
        with copy.open("rb") as stream:
            compare_region(stream, 0, inputs / name, file_size(copy))


def expected_digest(work, name):
    with (work / f"{name}-checked.sha256").open("rb") as checked:
        digest = checked.read(66)
    if not re.fullmatch(rb"[0-9a-f]{64}\n", digest):
        raise ValueError(f"invalid staged {name} verification digest")
    return digest[:-1].decode("ascii")


def verify(work, host):
    inputs = work / "input"
    candidate = work / "output/sdcard.img"
    boot = work / "output/boot.vfat"
    loader = inputs / "u-boot-sunxi-with-spl.bin"
    root = inputs / "rootfs.squashfs"
    state = inputs / "state.ext4"
    size = file_size(candidate)
    loader_size = file_size(loader)
    if SPL_OFFSET + loader_size > 4 * MIB:
        raise ValueError("SPL/U-Boot overlaps the boot partition")
    with candidate.open("rb") as stream:
        verify_gpt(stream, size)
        compare_region(stream, SPL_OFFSET, loader, loader_size)
        compare_region(stream, 4 * MIB, boot, 64 * MIB)
        compare_region(stream, 68 * MIB, root, 256 * MIB, padded=True,
                       expected_digest=expected_digest(work, "root"))
        compare_region(stream, 324 * MIB, root, 256 * MIB, padded=True)
        compare_region(stream, 580 * MIB, state, 16 * MIB,
                       expected_digest=expected_digest(work, "state"))
    verify_boot(boot, inputs, host, work)
    verify_boot_contents(work / "boot-readback", work, host)
    return candidate


class PublishedError(OSError):
    """An error after rename, with the synchronization boundary recorded."""

    def __init__(self, output, synced, cause):
        self.status = 3 if synced else 2
        if synced:
            message = f"current verified image is published and synchronized at {output}; subsequent failure"
        else:
            message = (f"current verified image replaced the previous image at {output}; "
                       "crash durability is unconfirmed")
        super().__init__(f"{message}: {cause}; automatic export stopped")


def publish(work, host, output):
    candidate = verify(work, host)
    with candidate.open("rb") as stream:
        os.fsync(stream.fileno())
    renamed = False
    synced = False
    try:
        with ExitStack() as directories:
            source_dir = os.open(candidate.parent, os.O_RDONLY | os.O_DIRECTORY)
            directories.callback(os.close, source_dir)
            target_dir = os.open(output.parent, os.O_RDONLY | os.O_DIRECTORY)
            directories.callback(os.close, target_dir)
            try:
                existing = os.stat(output.name, dir_fd=target_dir, follow_symlinks=False)
            except FileNotFoundError:
                pass
            else:
                if not stat.S_ISREG(existing.st_mode):
                    raise ValueError(f"refusing non-regular publication destination: {output}")
            os.replace(candidate.name, output.name, src_dir_fd=source_dir, dst_dir_fd=target_dir)
            renamed = True
            for directory, fd in ((output.parent, target_dir), (candidate.parent, source_dir)):
                try:
                    os.fsync(fd)
                except OSError as error:
                    raise OSError(f"directory sync failed for {directory}: {error}") from error
            synced = True
    except OSError as error:
        if renamed:
            raise PublishedError(output, synced, error) from error
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    root = commands.add_parser("check-root")
    root.add_argument("root", type=Path)
    root.add_argument("host", type=Path)
    root.add_argument("--module-report", type=Path)
    assembly = commands.add_parser("publish")
    assembly.add_argument("work", type=Path)
    assembly.add_argument("host", type=Path)
    assembly.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "check-root":
            print(check_root(args.root, args.host, args.module_report))
        else:
            publish(args.work, args.host, args.output)
    except PublishedError as error:
        parser.exit(error.status, f"brick post-image: {error}\n")
    except (OSError, ValueError) as error:
        parser.exit(1, f"brick post-image: current image not published; "
                    f"any previous image is from an earlier build: {error}\n")


if __name__ == "__main__":
    main()
