#!/usr/bin/env python3
"""Exercise the Brick assembly hook with regular files and explicit tool doubles."""

import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import re
import runpy
import shlex
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
import uuid
import zipfile
import zlib


TEST = Path(__file__).resolve()
BOARD = TEST.parents[1]
SOURCE = BOARD.parents[1] / "package/brick-rootswitch/src/rootswitch.c"
VERIFY = BOARD / "verify-brick-image.py"
MIB = 1024 * 1024
BOOT_FILES = ("Image", "Image.lz4", "brick.dtb", "initramfs.cpio.gz", "boot.scr")
sys.path.insert(0, str(BOARD))


def boot_script(source):
    payload = struct.pack(">II", len(source), 0) + source
    header = struct.pack(">7I4B32s", 0x27051956, 0, 0, len(payload), 0, 0,
                         zlib.crc32(payload), 5, 22, 6, 0, b"fixture")
    return header[:4] + struct.pack(">I", zlib.crc32(header)) + header[8:] + payload


def elf_fixture(machine=183):
    # ELF64 fixture containing a single executable LOAD segment.
    entry = 0x400078
    header = struct.pack("<16sHHIQQQIHHHHHH", b"\x7fELF\x02\x01\x01".ljust(16, b"\0"),
                         2, machine, 1, entry, 64, 0, 0, 64, 56, 1, 0, 0, 0)
    return header + struct.pack("<IIQQQQQQ", 1, 5, 120, entry, entry, 4, 4, 1) + b"\xc0\x03\x5f\xd6"


def make_root_tree(tree):
    (tree / "usr/lib").mkdir(parents=True)
    (tree / "usr/lib/os-release").write_bytes(b"VERSION=fixture\nOS_NAME=Brickby\n")
    (tree / "etc/init.d").mkdir(parents=True)
    (tree / "etc/os-release").symlink_to("../usr/lib/os-release")
    for name in ("etc/inittab", "etc/init.d/brickby-ssh", "etc/init.d/brickby-state", "etc/init.d/brickby"):
        shutil.copy2(BOARD / "rootfs-overlay" / name, tree / name)
    (tree / "usr/sbin").mkdir()
    installer = tree / "usr/sbin/brickby-update"
    installer.write_bytes(elf_fixture() + b"fixture installer")
    installer.chmod(0o755)
    (tree / "var/lib/state").mkdir(parents=True)
    app = tree / "usr/share/tortos/card/Brickby"
    (app / "cores").mkdir(parents=True)
    (app / "launch.sh").write_bytes(
        b'#!/bin/sh\nTORTOS_DIR=/usr/share/tortos/card/Brickby\nLOG=$LOGS_PATH/brickby.log\n'
        b'cd "$TORTOS_DIR" || {\n    exit 1\n}\n\t./brickby.elf >> "$LOG" 2>&1\n')
    for name in ("brickby.elf", "diatom", "muse", "btplayer"):
        (app / name).write_bytes(elf_fixture() + b"/usr/share/tortos/card/Brickby\0")
    (app / "VERSION").write_text("2.2.0\n")
    for path in app.iterdir():
        if path.is_file():
            path.chmod(0o755)
    from payload_identity import tree_identity
    (app / "PAYLOAD-ID").write_bytes(tree_identity(app))


def simulated_genimage(args):
    paths = dict(zip(args[::2], args[1::2]))
    config = Path(paths["--config"]).read_text()
    inputs, output = (Path(paths[key]) for key in ("--inputpath", "--outputpath"))
    work = inputs.parent
    assert Path(paths["--rootpath"]).parent == work
    assert Path(paths["--tmppath"]).parent == work
    assert output.parent == work and not any(output.iterdir())
    assert set(path.name for path in inputs.iterdir()) == {
        *BOOT_FILES, "state.ext4", "rootfs.squashfs", "u-boot-sunxi-with-spl.bin",
    }
    fault = os.getenv("IMAGE_FAULT")
    if fault == "root-after-check":
        with (inputs / "rootfs.squashfs").open("ab") as stream:
            stream.write(b"changed after the check")
    if fault == "state-after-check":
        with (inputs / "state.ext4").open("r+b") as stream:
            stream.write(b"changed after the check")
    assert not any(Path(paths["--rootpath"]).iterdir())
    assert not Path(paths["--tmppath"]).exists()
    boot = output / "boot.vfat"
    # The test double uses ZIP as a stand-in for FAT. FAT layout, genimage
    # behavior and real mtools output are outside the simulation.
    archive = io.BytesIO()
    with zipfile.ZipFile(archive, "w") as files:
        for name in BOOT_FILES:
            payload = (inputs / name).read_bytes()
            files.writestr(name, b"wrong" if fault == "boot-file" and name == "Image" else payload)
    with boot.open("wb") as stream:
        stream.write(struct.pack("<I", archive.tell()))
        stream.write(archive.getbuffer())
        stream.truncate(64 * MIB)

    partitions = []
    loader = None
    for name, body in re.findall(r"partition ([\w-]+) \{([^}]+)\}", config):
        source = re.search(r'image = "([^"]+)"', body)[1]
        offset, unit = re.search(r"offset = (\d+)([KM])", body).groups()
        start = int(offset) * (1024 if unit == "K" else MIB)
        if "in-partition-table = false" in body:
            loader = start, inputs / source
            continue
        length = int(re.search(r"size = (\d+)M", body)[1]) * MIB
        kind = re.search(r'partition-type-uuid = "([^"]+)"', body)[1]
        partitions.append((name, start, length, kind, source))

    # Use the real sfdisk strictly on this newly created regular file.
    image = output / "sdcard.img"
    end = max(start + length for _, start, length, _, _ in partitions)
    with image.open("xb") as stream:
        stream.truncate(end + 33 * 512)
    lines = ["label: gpt"]
    for name, start, length, kind, _ in partitions:
        if fault == "geometry" and name == "plastron-state":
            length -= 512
        lines.append(f'start={start // 512}, size={length // 512}, type={kind}, name="{name}"')
    subprocess.run(
        [os.environ["TEST_SFDISK"], "--quiet", "--no-reread", "--no-tell-kernel", image],
        input="\n".join(lines) + "\n", text=True, check=True,
    )
    assert loader is not None
    with image.open("r+b") as stream:
        start, source = loader
        stream.seek(start)
        stream.write(source.read_bytes())
        for _, start, _, _, source in partitions:
            path = boot if source == "boot.vfat" else inputs / source
            stream.seek(start)
            with path.open("rb") as data:
                shutil.copyfileobj(data, stream, MIB)
        corrupt = {
            "gpt-primary": 512 + 16,
            "gpt-backup": end + 32 * 512 + 16,
            "loader": 128 * 1024,
            "boot-region": 4 * MIB,
            "root-a": 68 * MIB,
            "root-padding": 324 * MIB + (inputs / "rootfs.squashfs").stat().st_size,
            "state-region": 580 * MIB,
        }
        if fault in corrupt:
            stream.seek(corrupt[fault])
            old = stream.read(1)
            stream.seek(-1, os.SEEK_CUR)
            stream.write(bytes([old[0] ^ 0xff]))


def tool_double(name, args):
    if os.getenv("IMAGE_FAIL_TOOL") == name:
        if name == "genimage":
            output = Path(args[args.index("--outputpath") + 1])
            (output / "sdcard.img").write_bytes(b"partial image from failed genimage")
        return 71
    if name == "genimage":
        simulated_genimage(args)
    elif name == "mkimage":
        source = Path(args[-2]).read_bytes()
        if os.getenv("IMAGE_FAULT") == "wrong-script-payload":
            source += b"\necho wrong-script-fixture\n"
        Path(args[-1]).write_bytes(boot_script(source))
    else:
        boot = Path(args[args.index("-i") + 1])
        with boot.open("rb") as stream:
            length, = struct.unpack("<I", stream.read(4))
            archive = io.BytesIO(stream.read(length))
        with zipfile.ZipFile(archive) as files:
            if name == "mlabel":
                label = "wrong" if os.getenv("IMAGE_FAULT") == "boot-label" else "BRICKBOOT"
                print(f" Volume label is {label}")
            elif name == "mdir":
                for member in files.namelist():
                    print(f"::/{member}")
                if os.getenv("IMAGE_FAULT") == "boot-list":
                    print("::/root-update")
            else:
                member = args[-2].removeprefix("::/")
                Path(args[-1]).write_bytes(files.read(member))
    return 0


def digest(path):
    checksum = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(MIB), b""):
            checksum.update(block)
    return checksum.hexdigest()


def write_gpt_fixture(path, fault):
    # Independent fixed GPT fixture. Compute both sets of CRCs after each
    # mutation, including when primary and backup intentionally disagree.
    sector = 512
    final = 1224703
    disk_guid = uuid.UUID(int=100).bytes_le
    types = (
        "ebd0a0a2-b9e5-4433-87c0-68b6b72699c7",
        "0fc63daf-8483-4772-8e79-3d69d8477de4",
    )
    parts = [
        ("boot", 0, 8192, 139263),
        ("plastron-root", 1, 139264, 663551),
        ("plastron-root-b", 1, 663552, 1187839),
        ("plastron-state", 1, 1187840, 1220607),
    ]
    if fault == "fifth":
        parts.append(("tortos", 0, 1220608, 1220608))
    count = {"short-array": 4, "large-array": 1025}.get(fault, 128)
    entry_size = {"entry-size": 192, "entry-policy": 256}.get(fault, 128)
    primary = bytearray(count * entry_size)
    table_sectors = (len(primary) + sector - 1) // sector
    backup_lba = final - table_sectors
    for i, (name, kind, first, last) in enumerate(parts):
        identity = 2 if fault == "duplicate-guid" and i == 2 else i + 1
        struct.pack_into("<16s16sQQQ72s", primary, i * entry_size,
                         uuid.UUID(types[kind]).bytes_le, uuid.UUID(int=identity).bytes_le,
                         first, last, 0, name.encode("utf-16-le"))
    backup = bytearray(primary)
    if fault == "inconsistent":
        backup[16:32] = uuid.UUID(int=200).bytes_le

    def header(current, alternate, table, data):
        first = 33 if fault == "first-usable" else max(34, 2 + table_sectors)
        last = backup_lba if fault == "last-usable" else backup_lba - 1
        block = bytearray(struct.pack(
            "<8sIIIIQQQQ16sQIII", b"EFI PART", 0x10000, 92, 0, 0, current, alternate,
            first, last, disk_guid, table, count, entry_size, zlib.crc32(data),
        ))
        struct.pack_into("<I", block, 16, zlib.crc32(block))
        return block

    mbr = bytearray(sector)
    mbr[446] = 0x80 if fault == "active-mbr" else 0
    mbr[450] = 0xee
    struct.pack_into("<II", mbr, 454, 1, final)
    mbr[510:] = b"\x55\xaa"
    with path.open("xb") as image:
        image.truncate((final + 1) * sector)
        for lba, data in (
            (0, mbr), (1, header(1, final, (1 << 63) if fault == "primary-lba" else 2, primary)),
            (2, primary),
            (backup_lba, backup),
            (final, header(final, 1, final if fault == "backup-lba" else backup_lba, backup)),
        ):
            image.seek(lba * sector)
            image.write(data)


class ImageTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="brick-ab-test-")
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name)
        cls.host = cls.work / "host"
        (cls.host / "bin").mkdir(parents=True)
        (cls.host / "sbin").mkdir()
        cls.env = dict(os.environ, LC_ALL="C")
        cls.tools = {}
        for name in ("debugfs", "e2fsck", "mkfs.ext4", "lz4", "gzip", "cpio", "cp", "rm",
                     "mksquashfs", "unsquashfs", "sfdisk"):
            tool = shutil.which(name)
            if tool is None:
                raise RuntimeError(f"required local test tool missing: {name}")
            cls.tools[name] = tool
        cls.env["TEST_SFDISK"] = cls.tools["sfdisk"]
        for name in ("debugfs", "e2fsck", "mkfs.ext4"):
            (cls.host / "sbin" / name).symlink_to(cls.tools[name])
        for name in ("lz4", "gzip", "cpio", "unsquashfs", "cp", "rm"):
            wrapper = cls.host / "bin" / name
            wrapper.write_text(
                f'#!/bin/sh\n[ "${{IMAGE_FAIL_TOOL:-}}" != {name} ] || exit 71\n'
                f'exec {shlex.quote(cls.tools[name])} "$@"\n', encoding="ascii",
            )
            wrapper.chmod(0o700)
        for name in ("mkimage", "genimage", "mlabel", "mdir", "mcopy"):
            wrapper = cls.host / "bin" / name
            wrapper.write_text(
                f'#!/bin/sh\nexec {shlex.quote(sys.executable)} {shlex.quote(str(TEST))} '
                f'--tool-double {name} "$@"\n', encoding="ascii",
            )
            wrapper.chmod(0o700)
        subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Werror", SOURCE,
             "-o", cls.host / "bin/brickby-state-tool"], check=True,
        )
        reference_state = cls.work / "reference.ext4"
        subprocess.run(
            [sys.executable, BOARD / "make-state-image.py", "--host-dir", cls.host, reference_state],
            check=True,
        )
        cls.state_hash = digest(reference_state)
        # Interpose only on the verifier process, leaving the real state
        # generator and all its sync calls intact.
        python = cls.host / "bin/python3"
        python.write_text(
            f'#!/bin/sh\nif [ "${{IMAGE_FAIL_SYNC:-}}" ]; then\n'
            f'    exec {shlex.quote(sys.executable)} {shlex.quote(str(TEST))} --sync-fault "$@"\n'
            f'fi\nexec {shlex.quote(sys.executable)} "$@"\n', encoding="ascii",
        )
        python.chmod(0o700)
        cls.roots = {}
        for version in ("one", "two"):
            tree = cls.work / f"tree-{version}"
            make_root_tree(tree)
            (tree / "content").write_bytes((f"root version {version}\n".encode()) * 15000)
            root = cls.work / f"{version}.squashfs"
            subprocess.run(
                [cls.tools["mksquashfs"], tree, root, "-comp", "lz4", "-processors", "1",
                 "-no-progress", "-quiet"], check=True,
            )
            cls.roots[version] = root
        binaries, kernel = cls.fixture()
        reference = cls.assemble(binaries, kernel)
        if reference.returncode:
            raise RuntimeError(reference.stdout + reference.stderr)
        cls.previous = binaries / "sdcard.img"
        cls.previous_hash = digest(cls.previous)

    @classmethod
    def fixture(cls):
        work = Path(tempfile.mkdtemp(prefix="case-", dir=cls.work))
        binaries = work / "images"
        binaries.mkdir()
        (binaries / "rdinit").write_bytes(elf_fixture())
        kernel = work / "kernel"
        kernel.mkdir()
        (kernel / "Image").write_bytes(b"fixture kernel")
        (kernel / "brick.dtb").write_bytes(b"fixture device tree")
        shutil.copyfile(cls.roots["one"], binaries / "rootfs.squashfs")
        return binaries, kernel

    @classmethod
    def assemble(cls, binaries, kernel, **settings):
        env = dict(cls.env, BR2_EXTERNAL_PX2_PATH=str(BOARD.parents[1]),
                   BINARIES_DIR=str(binaries), HOST_DIR=str(cls.host),
                   BRICK_KERNEL_IMAGES=str(kernel), **settings)
        return subprocess.run(
            ["/bin/sh", BOARD / "post-image.sh"], env=env, capture_output=True, text=True,
        )

    def assert_previous(self, output):
        self.assertTrue(output.samefile(self.previous))
        self.assertEqual(digest(output), self.previous_hash)

    def test_unprivileged_initramfs_pack_records_root_ownership(self):
        if os.geteuid() == 0:
            self.skipTest("ownership override must be exercised by a non-root builder")
        # The reference image ran the production hook with real GNU cpio under
        # this user. Decode the raw header fields independently of the verifier.
        with self.previous.open("rb") as image:
            image.seek(4 * MIB)
            length, = struct.unpack("<I", image.read(4))
            with zipfile.ZipFile(io.BytesIO(image.read(length))) as boot:
                data = gzip.decompress(boot.read("initramfs.cpio.gz"))
        seen = {}
        offset = 0
        while True:
            self.assertEqual(data[offset:offset + 6], b"070701")
            mode, uid, gid = (int(data[offset + index:offset + index + 8], 16)
                              for index in (14, 22, 30))
            size = int(data[offset + 54:offset + 62], 16)
            namesize = int(data[offset + 94:offset + 102], 16)
            name_end = offset + 110 + namesize
            name = data[offset + 110:name_end - 1]
            if name == b"TRAILER!!!":
                break
            self.assertEqual((uid, gid), (0, 0), name)
            seen[name] = mode
            payload = (name_end + 3) & ~3
            if name == b"rdinit":
                self.assertEqual(data[payload:payload + size], elf_fixture())
            offset = (payload + size + 3) & ~3
        self.assertEqual(seen, {b".": 0o40700, b"dev": 0o40755, b"sys": 0o40755,
                                b"root": 0o40755, b"rdinit": 0o100755})

    def test_independent_gpt_fixtures(self):
        verify = runpy.run_path(str(VERIFY))["verify_gpt"]
        cases = {
            "valid": None,
            "short-array": "entry count or size",
            "large-array": "entry count or size",
            "entry-size": "entry count or size",
            "entry-policy": "entry count or size",
            "active-mbr": "protective MBR",
            "first-usable": "usable range",
            "last-usable": "backup GPT array",
            "primary-lba": "primary GPT array",
            "backup-lba": "backup GPT array",
            "duplicate-guid": "unexpected GPT entry p3",
            "fifth": "unexpected GPT entry p5",
            "inconsistent": "primary and backup GPT disagree",
        }
        for fault, expected in cases.items():
            with self.subTest(fault=fault):
                path = self.work / f"gpt-{fault}.img"
                write_gpt_fixture(path, fault)
                with path.open("rb") as stream:
                    if expected is None:
                        verify(stream, path.stat().st_size)
                    else:
                        with self.assertRaisesRegex(ValueError, expected):
                            verify(stream, path.stat().st_size)

    def test_incremental_build_uses_changed_inputs(self):
        binaries, kernel = self.fixture()
        output = binaries / "sdcard.img"
        # These files imitate stale leftovers from the former build path.
        for name in ("state.ext4", "boot.vfat", "boot.scr", "Image.lz4", "initramfs.cpio.gz"):
            (binaries / name).write_bytes(b"stale")
        first = self.assemble(binaries, kernel)
        self.assertEqual(first.returncode, 0, first.stdout + first.stderr)
        first_hash = digest(output)
        shutil.copyfile(self.roots["two"], binaries / "rootfs.squashfs")
        (kernel / "Image").write_bytes(b"updated fixture kernel")
        second = self.assemble(binaries, kernel)
        self.assertEqual(second.returncode, 0, second.stdout + second.stderr)
        self.assertIn("current verified image published and synced", second.stdout)
        second_hash = digest(output)
        self.assertNotEqual(first_hash, second_hash)
        expected = self.roots["two"].read_bytes()
        with output.open("rb") as image:
            for offset in (68, 324):
                image.seek(offset * MIB)
                self.assertEqual(image.read(len(expected)), expected)
            image.seek(580 * MIB)
            state_hash = hashlib.sha256()
            for _ in range(16):
                state_hash.update(image.read(MIB))
            self.assertEqual(state_hash.hexdigest(), self.state_hash)
        layout = subprocess.check_output([self.tools["sfdisk"], "--json", output])
        parts = json.loads(layout)["partitiontable"]["partitions"]
        self.assertEqual(len(parts), 4)
        self.assertEqual(parts[-1]["name"], "plastron-state")
        self.assertEqual(((parts[-1]["start"] + parts[-1]["size"] + 8191) // 8192) * 8192,
                         1220608)
        failed = self.assemble(binaries, kernel, IMAGE_FAIL_TOOL="genimage")
        self.assertEqual(failed.returncode, 1, failed.stderr)
        self.assertEqual(digest(output), second_hash)
        for name in ("state.ext4", "boot.vfat", "boot.scr", "Image.lz4", "initramfs.cpio.gz"):
            self.assertEqual((binaries / name).read_bytes(), b"stale")
        self.assertFalse(list(binaries.glob(".brick-image.*")))
        print(f"Simulated incremental images SHA256: {first_hash} {second_hash}")
        print(f"Verified embedded state SHA256: {self.state_hash}")

    def test_invalid_roots_and_exact_size_limit(self):
        binaries, kernel = self.fixture()
        output = binaries / "sdcard.img"
        os.link(self.previous, output)
        root = binaries / "rootfs.squashfs"
        for fault in ("missing", "empty", "invalid", "payload", "oversize"):
            with self.subTest(fault=fault):
                root.unlink(missing_ok=True)
                if fault == "empty":
                    root.touch()
                elif fault == "invalid":
                    root.write_bytes(bytes(96))
                elif fault == "payload":
                    data = bytearray(self.roots["one"].read_bytes())
                    inode_offset, = struct.unpack_from("<Q", data, 64)
                    data[96:inode_offset] = bytes(inode_offset - 96)
                    root.write_bytes(data)
                elif fault == "oversize":
                    with root.open("wb") as stream:
                        stream.truncate(256 * MIB + 1)
                result = self.assemble(binaries, kernel)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("failed before publication", result.stderr)
                if fault == "payload":
                    self.assertIn("unsquashfs exited", result.stderr)
                self.assert_previous(output)
        shutil.copyfile(self.roots["one"], root)
        with root.open("r+b") as stream:
            stream.truncate(256 * MIB)
        result = subprocess.run(
            [sys.executable, VERIFY, "check-root", root, self.host], capture_output=True, text=True,
        )
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_corrupt_payload_in_later_squashfs_file(self):
        binaries, kernel = self.fixture()
        output = binaries / "sdcard.img"
        os.link(self.previous, output)
        tree = binaries.parent / "payload-tree"
        make_root_tree(tree)
        first = b"early clean payload\n" * 8000
        marker = b"late distinct payload"
        (tree / "a-first").write_bytes(first)
        (tree / "z-later").write_bytes((marker + b"\n") * 8000)
        root = binaries / "rootfs.squashfs"
        root.unlink()
        sort = binaries.parent / "sqfs-order"
        sort.write_text(f"{tree / 'a-first'} 10\n{tree / 'z-later'} -10\n", encoding="ascii")
        subprocess.run(
            [self.tools["mksquashfs"], tree, root, "-comp", "lz4", "-processors", "1",
             "-no-progress", "-quiet", "-no-fragments", "-no-duplicates", "-sort", sort],
            check=True,
        )
        data = bytearray(root.read_bytes())
        inode_offset, = struct.unpack_from("<Q", data, 64)
        offset = data.index(marker, 96, inode_offset)
        data[offset - 2:inode_offset] = bytes(inode_offset - offset + 2)
        root.write_bytes(data)
        clean_file = subprocess.check_output([self.tools["unsquashfs"], "-cat", root, "a-first"])
        self.assertEqual(clean_file, first)
        damaged_file = subprocess.run(
            [self.tools["unsquashfs"], "-strict-errors", "-cat", root, "z-later"],
            capture_output=True,
        )
        self.assertNotEqual(damaged_file.returncode, 0)
        result = self.assemble(binaries, kernel)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("unsquashfs exited", result.stderr)
        self.assert_previous(output)

    def test_current_invocation_stages_verified_candidate_without_publication(self):
        binaries, kernel = self.fixture()
        output = binaries / "sdcard.img"
        os.link(self.previous, output)
        run = binaries.parent / ".brick-run.fixture"
        run.mkdir()
        result = self.assemble(binaries, kernel, BRICK_ARTIFACT_RUN=str(run))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("awaiting overall build success", result.stdout)
        self.assert_previous(output)
        self.assertTrue((run / "verified/sdcard.img").is_file())
        self.assertTrue((run / "verified/verified.json").is_file())

    def test_tool_failures_preserve_previous_output(self):
        binaries, kernel = self.fixture()
        output = binaries / "sdcard.img"
        os.link(self.previous, output)
        for tool in ("cp", "cpio", "gzip", "mkimage", "lz4", "genimage", "mcopy"):
            with self.subTest(tool=tool):
                result = self.assemble(binaries, kernel, IMAGE_FAIL_TOOL=tool)
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertIn("previous image is from an earlier build", result.stderr)
                self.assert_previous(output)
                self.assertFalse(list(binaries.glob(".brick-image.*")))
        (kernel / "brick.dtb").unlink()
        result = self.assemble(binaries, kernel)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("missing, empty or non-regular input", result.stderr)
        self.assert_previous(output)

    def test_verification_failures_preserve_previous_output(self):
        binaries, kernel = self.fixture()
        output = binaries / "sdcard.img"
        os.link(self.previous, output)
        for fault in ("gpt-primary", "gpt-backup", "geometry", "loader", "boot-region", "boot-file",
                      "boot-label", "boot-list", "root-a", "root-padding", "state-region",
                      "root-after-check", "state-after-check", "wrong-script-payload"):
            with self.subTest(fault=fault):
                result = self.assemble(binaries, kernel, IMAGE_FAULT=fault)
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertIn("current image not published", result.stderr)
                if fault.endswith("after-check"):
                    self.assertIn("changed after verification", result.stderr)
                if fault == "wrong-script-payload":
                    self.assertIn("differs from snapshotted boot.cmd", result.stderr)
                self.assert_previous(output)
                self.assertFalse(list(binaries.glob(".brick-image.*")))

    def test_sync_failures_distinguish_publication_state(self):
        binaries, kernel = self.fixture()
        output = binaries / "sdcard.img"
        os.link(self.previous, output)
        result = self.assemble(binaries, kernel, IMAGE_FAIL_SYNC="file")
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("current image not published", result.stderr)
        self.assert_previous(output)
        for fault in ("target-dir", "source-dir"):
            with self.subTest(fault=fault):
                result = self.assemble(binaries, kernel, IMAGE_FAIL_SYNC=fault)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn("current verified image replaced the previous image", result.stderr)
                self.assertIn("crash durability is unconfirmed", result.stderr)
                self.assertIn("automatic export stopped", result.stderr)
                self.assertNotIn("current verified image published and synced", result.stdout)
                self.assertGreater(output.stat().st_size, 596 * MIB)
                self.assertFalse(list(binaries.glob(".brick-image.*")))

    def test_unexpected_publication_symlinks_are_rejected(self):
        for target in (self.previous, self.work / "missing-target"):
            with self.subTest(target=target):
                binaries, kernel = self.fixture()
                output = binaries / "sdcard.img"
                output.symlink_to(target)
                result = self.assemble(binaries, kernel)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn("refusing non-regular publication destination", result.stderr)
                self.assertEqual(output.readlink(), target)
                self.assertFalse(list(binaries.glob(".brick-image.*")))
        self.assertFalse((self.work / "missing-target").exists())
        self.assertEqual(digest(self.previous), self.previous_hash)

    def test_failures_after_successful_sync(self):
        for fault in ("close", "cleanup", "report"):
            with self.subTest(fault=fault):
                binaries, kernel = self.fixture()
                output = binaries / "sdcard.img"
                os.link(self.previous, output)
                if fault == "report":
                    env = dict(self.env, BR2_EXTERNAL_PX2_PATH=str(BOARD.parents[1]),
                               BINARIES_DIR=str(binaries), HOST_DIR=str(self.host),
                               BRICK_KERNEL_IMAGES=str(kernel))
                    result = subprocess.run(
                        ["/bin/sh", "-c", 'exec /bin/sh "$1" 1>&-', "test", BOARD / "post-image.sh"],
                        env=env, capture_output=True, text=True,
                    )
                    self.assertIn("success reporting failed", result.stderr)
                elif fault == "cleanup":
                    result = self.assemble(binaries, kernel, IMAGE_FAIL_TOOL="rm")
                    self.assertIn("workspace cleanup failed", result.stderr)
                    self.assertTrue(list(binaries.glob(".brick-image.*")))
                else:
                    result = self.assemble(binaries, kernel, IMAGE_FAIL_SYNC="close")
                    self.assertIn("injected directory close failure", result.stderr)
                self.assertEqual(result.returncode, 3, result.stdout + result.stderr)
                self.assertIn("published and synchronized", result.stderr)
                self.assertIn("automatic export stopped", result.stderr)
                self.assertNotIn("current image not published", result.stderr)
                self.assertNotIn("current verified image published and synced", result.stdout)
                self.assertFalse(output.samefile(self.previous))
                self.assertGreater(output.stat().st_size, 596 * MIB)


def sync_fault(argv):
    sys.argv = argv
    if argv[1] == "publish":
        real_fsync = os.fsync
        real_close = os.close
        first_directory = True
        synced_dirs = set()

        def fsync(fd):
            nonlocal first_directory
            boundary = "file"
            if stat.S_ISDIR(os.fstat(fd).st_mode):
                boundary = "target-dir" if first_directory else "source-dir"
                first_directory = False
            if os.environ["IMAGE_FAIL_SYNC"] == boundary:
                raise OSError(f"injected {boundary} sync failure")
            real_fsync(fd)
            if boundary != "file":
                synced_dirs.add(fd)

        def close(fd):
            real_close(fd)
            if fd in synced_dirs and len(synced_dirs) == 2 and os.environ["IMAGE_FAIL_SYNC"] == "close":
                synced_dirs.remove(fd)
                raise OSError("injected directory close failure")

        os.fsync = fsync
        os.close = close
    runpy.run_path(argv[0], run_name="__main__")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--tool-double"]:
        sys.exit(tool_double(sys.argv[2], sys.argv[3:]))
    if sys.argv[1:2] == ["--sync-fault"]:
        sync_fault(sys.argv[2:])
    else:
        unittest.main()
