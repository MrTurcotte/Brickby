#!/usr/bin/env python3
"""Exercise the flash guards with mock sysfs, procfs, block I/O and sudo."""

from contextlib import redirect_stdout, redirect_stderr
import errno
import fcntl
import hashlib
import importlib.util
import io
import os
from pathlib import Path
import stat
import struct
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch, Mock

spec = importlib.util.spec_from_file_location(
    "flash_image", Path(__file__).resolve().parents[1] / "flash-image.py")
flash = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = flash
spec.loader.exec_module(flash)

DATA = b"w" * 1024
SHA = hashlib.sha256(DATA).hexdigest()
NATIVE_SD_CID = "a1" * 16


def block(major, minor):
    return SimpleNamespace(st_mode=stat.S_IFBLK | 0o600, st_rdev=os.makedev(major, minor))


class FlashTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.dev = self.root / "dev"
        self.proc = self.root / "proc"
        self.sys = self.root / "sys"
        self.usb = self.sys / "devices/usb1/1-2"
        self.device = self.usb / "1-2:1.0/host1/1:0:0:0"
        self.disk = self.device / "block/sdz"
        self.partition = self.disk / "sdz1"
        self.node = self.dev / "sdz"
        self.part_node = self.dev / "sdz1"
        self.mounts = self.proc / "self/mountinfo"
        self.swaps = self.proc / "swaps"
        self.seq = self.disk / "diskseq"
        self.holder = self.partition / "holders/dm-1"
        for path in (self.dev, self.sys / "dev/block", self.sys / "block",
                     self.sys / "bus/usb", self.disk / "queue", self.disk / "holders",
                     self.partition / "holders", self.proc / "self",
                     self.proc / "sys/kernel/random"):
            path.mkdir(parents=True, exist_ok=True)
        for path in (self.node, self.part_node):
            path.touch()
        (self.disk / "device").symlink_to(self.device)
        (self.sys / "dev/block/65:144").symlink_to(self.disk)
        (self.sys / "dev/block/65:145").symlink_to(self.partition)
        (self.sys / "block/sdz").symlink_to(self.disk)
        (self.usb / "subsystem").symlink_to(self.sys / "bus/usb")
        for path, contents in (
            (self.disk / "dev", "65:144"), (self.partition / "dev", "65:145"),
            (self.partition / "partition", "1"), (self.disk / "removable", "1"),
            (self.disk / "ro", "0"), (self.disk / "size", "8"),
            (self.disk / "queue/logical_block_size", "512"), (self.seq, "71"),
            (self.usb / "idVendor", "1234"), (self.usb / "idProduct", "abcd"),
            (self.mounts, "29 27 0:24 / / rw - tmpfs tmpfs rw"),
            (self.swaps, "Filename Type Size Used Priority"),
            (self.proc / "sys/kernel/random/boot_id", "ce9b1004-4ae5-4949-8795-fec75b3e27b9"),
        ):
            self.put(path, contents)
        real_stat = Path.stat

        def fake_stat(path, *args, **kwargs):
            devices = {self.node: block(65, 144), self.part_node: block(65, 145)}
            return devices.get(path) or real_stat(path, *args, **kwargs)

        for override in (
            patch.multiple(flash, SYS=self.sys, PROC=self.proc, DEV=self.dev),
            patch.object(Path, "stat", fake_stat),
            redirect_stdout(io.StringIO()),
            redirect_stderr(io.StringIO()),
        ):
            override.__enter__()
            self.addCleanup(override.__exit__, None, None, None)

    @staticmethod
    def put(path, contents):
        path.write_text(contents + "\n", encoding="ascii")

    def target(self, path=None, size=len(DATA)):
        return flash.target_details(self.node if path is None else path, size)

    def refuse(self, reason, *, path=None, size=len(DATA)):
        with self.assertRaisesRegex(flash.Refusal, f"^{reason}$"):
            self.target(path, size)

    def test_explicit_usb_disk_and_session_identity(self):
        alias = self.dev / "brick-card"
        alias.symlink_to(self.node)
        first = self.target(alias)
        self.assertEqual((first.node, first.transport, first.hardware, first.capacity),
                         (str(self.node), "usb", "1234:abcd", 4096))
        self.assertEqual(first, self.target())
        self.put(self.seq, "72")
        self.assertNotEqual(first.token(SHA, len(DATA)), self.target().token(SHA, len(DATA)))
        self.refuse("explicit-device-path-required", path="sdz")

    def test_partition_internal_unsupported_and_read_only(self):
        self.refuse("target-is-a-partition", path=self.part_node)
        self.put(self.disk / "removable", "0")
        self.refuse("device-not-removable")
        self.put(self.disk / "removable", "1")
        self.put(self.disk / "ro", "1")
        self.refuse("device-read-only")
        self.put(self.disk / "ro", "0")
        (self.usb / "subsystem").unlink()
        self.refuse("device-is-not-usb-or-native-sd")

    def test_native_sd_cid_required_and_emmc_refused(self):
        sd = self.device / "block/mmcblk9"
        self.disk.rename(sd)
        (self.sys / "dev/block/65:144").unlink()
        (self.sys / "dev/block/65:144").symlink_to(sd)
        (self.sys / "block/mmcblk9").symlink_to(sd)
        self.node.rename(self.dev / "mmcblk9")
        self.node = self.dev / "mmcblk9"
        self.put(self.device / "type", "MMC")
        self.refuse("native-media-is-not-sd")
        self.put(self.device / "type", "SD")
        self.put(self.device / "cid", "0" * 32)
        self.refuse("sd-card-identity-unavailable")
        self.put(self.device / "cid", NATIVE_SD_CID)
        self.assertEqual(self.target().hardware, NATIVE_SD_CID)

    def test_all_partitions_checked_for_mounts_swap_and_holders(self):
        for mount in ("29 27 65:145 / / rw - ext4 none rw",
                      f"29 27 0:99 / / rw - btrfs {self.part_node} rw"):
            self.put(self.mounts, mount)
            self.refuse("device-mounted")
        self.put(self.mounts, "29 27 0:24 / / rw - tmpfs tmpfs rw")
        self.put(self.swaps, f"Filename Type Size Used Priority\n{self.part_node} partition 100 0 -2")
        self.refuse("device-has-active-swap")
        self.put(self.swaps, "Filename Type Size Used Priority")
        self.holder.touch()
        self.refuse("device-has-active-holder")
        self.holder.unlink()
        self.put(self.swaps, "invalid")
        self.refuse("swap-status-unavailable")

    def test_image_size_capacity_alignment_and_diskseq(self):
        self.refuse("insufficient-device-capacity", size=8192)
        self.refuse("image-not-aligned-to-device", size=1023)
        self.put(self.seq, "0")
        self.refuse("media-generation-unavailable")

    def test_inspection_never_opens_device_or_requests_elevation(self):
        image = self.root / "image"
        image.write_bytes(DATA)
        with patch.object(flash, "invoke_worker") as worker:
            self.assertEqual(flash.caller(self.root, "--inspect", image, SHA, self.node), 0)
        worker.assert_not_called()
        with self.assertRaisesRegex(flash.Refusal, "image-checksum-mismatch"):
            flash.caller(self.root, "--inspect", image, "0" * 64, self.node)

    def test_write_requires_current_token_and_hands_sudo_anonymous_snapshot(self):
        image = self.root / "image"
        image.write_bytes(DATA)
        token = self.target().token(SHA, len(DATA))
        with patch.object(flash.subprocess, "run") as sudo:
            with self.assertRaisesRegex(flash.Refusal, "target-identity-does-not-match"):
                flash.caller(self.root, "--write", image, SHA, self.node, "0" * 64)
            sudo.assert_not_called()

        def fake_sudo(args, **options):
            self.assertEqual(args[:5], ["/usr/bin/sudo", "--", "/usr/bin/python3", "-I", "-B"])
            self.assertEqual(options["stdin"], subprocess.DEVNULL)
            self.assertNotIn(str(image), args)
            pid, fd = args[-2:]
            with patch.object(flash, "PROC", Path("/proc")), patch.dict(os.environ, SUDO_UID=str(os.getuid())):
                with flash.worker_image(pid, fd) as snapshot:
                    self.assertEqual(os.fstat(snapshot.fileno()).st_nlink, 0)
                    self.assertEqual(snapshot.read(), DATA)
            return subprocess.CompletedProcess(args, 0, b"phase=readback\nverdict=verified\n")

        if os.getuid() != 0:
            with patch.object(flash.subprocess, "run", side_effect=fake_sudo) as sudo:
                self.assertEqual(flash.caller(self.root, "--write", image, SHA, str(self.node), token), 0)
                sudo.assert_called_once()
            self.assertFalse(any(p.name.startswith("tmp") for p in self.root.iterdir()))

    def test_worker_rejects_named_input(self):
        if os.getuid() == 0:
            self.skipTest("published owner flow requires a regular caller")
        source = self.root / "named"
        source.write_bytes(DATA)
        with source.open("rb") as stream, patch.object(flash, "PROC", Path("/proc")), \
                patch.dict(os.environ, SUDO_UID=str(os.getuid())):
            with self.assertRaisesRegex(flash.Refusal, "invalid-image-descriptor"):
                flash.worker_image(str(os.getpid()), str(stream.fileno()))

    def test_image_symlink_refused_before_reading(self):
        source = self.root / "named-image"
        source.write_bytes(DATA)
        alias = self.root / "image-symlink"
        alias.symlink_to(source)
        with self.assertRaisesRegex(flash.Refusal, "expected-nonempty-regular-image"):
            flash.image_stream(alias)

    def test_privileged_status_and_sanitized_receipt(self):
        with tempfile.TemporaryFile() as source, patch.object(flash.subprocess, "run",
                return_value=subprocess.CompletedProcess([], 6, b"reason=readback-checksum-mismatch\nPRIVATE\n")):
            self.assertEqual(flash.invoke_worker(source, SHA, len(DATA), str(self.node), "0" * 64), 6)
            self.assertNotIn("PRIVATE", sys.stdout.getvalue())
        with tempfile.TemporaryFile() as source, patch.object(flash.subprocess, "run",
                return_value=subprocess.CompletedProcess([], 0, b"unverified\n")):
            with self.assertRaisesRegex(flash.Refusal, "missing-or-invalid-worker-verdict"):
                flash.invoke_worker(source, SHA, len(DATA), str(self.node), "0" * 64)

    def fake_io(self, *, media_changed=False, busy=False, corrupt=False, flush_error=False):
        fd = 777
        media = io.BytesIO(b"x" * 4096)
        operations = []
        local_os = SimpleNamespace(**vars(os))

        def open_target(node, flags):
            self.assertEqual(node, str(self.node))
            self.assertTrue(flags & os.O_EXCL and flags & os.O_NOFOLLOW)
            operations.append("open")
            if busy:
                raise OSError(errno.EBUSY, "simulated busy block device")
            return fd

        def write(dev, payload):
            self.assertEqual(dev, fd)
            operations.append("write")
            return media.write(payload[:257])   # Exercise short positive writes.

        def read(dev, size):
            self.assertEqual(dev, fd)
            operations.append("read")
            self.assertLessEqual(media.tell() + size, len(DATA))
            result = media.read(size)
            return b"!" + result[1:] if corrupt else result

        def ioctl(dev, code, *args):
            self.assertEqual(dev, fd)
            if code == flash.BLKGETDISKSEQ:
                return struct.pack("=Q", 72 if media_changed else 71)
            self.assertEqual(code, flash.BLKFLSBUF)
            operations.append("invalidate")
            if flush_error:
                raise OSError(errno.EIO, "simulated flush error")

        local_os.open = Mock(side_effect=open_target)
        local_os.fstat = lambda dev: block(65, 144) if dev == fd else os.fstat(dev)
        local_os.lseek = lambda dev, offset, whence: media.seek(offset, whence)
        local_os.write = write
        local_os.read = read
        local_os.close = lambda dev: operations.append("close")
        local_os.fsync = lambda dev: operations.append("fsync")
        return (media, operations, patch.object(flash, "os", local_os),
                patch.object(flash.fcntl, "ioctl", ioctl))

    def simulate(self, **options):
        media, operations, mock_os, mock_ioctl = self.fake_io(**options)
        token = self.target().token(SHA, len(DATA))
        with tempfile.TemporaryFile() as source:
            source.write(DATA)
            source.seek(0)
            with mock_os, mock_ioctl:
                try:
                    flash.flash(source, SHA, len(DATA), str(self.node), token)
                    return media.getvalue(), operations, None
                except (flash.Refusal, OSError) as error:
                    return media.getvalue(), operations, error

    def test_exclusive_descriptor_flush_and_exact_extent_readback(self):
        media, operations, error = self.simulate()
        self.assertIsNone(error)
        self.assertEqual(media, DATA + b"x" * (4096 - len(DATA)))
        self.assertEqual(operations, ["open"] + ["write"] * 4 + ["fsync", "invalidate", "read", "close"])

    def test_busy_or_changed_open_device_has_no_writes(self):
        _, operations, error = self.simulate(busy=True)
        self.assertEqual(error.errno, errno.EBUSY)
        self.assertEqual(operations, ["open"])
        _, operations, error = self.simulate(media_changed=True)
        self.assertEqual(str(error), "opened-media-identity-or-capacity-changed")
        self.assertEqual(operations, ["open", "close"])

    def test_flush_failure_or_readback_mismatch_is_failure(self):
        _, operations, error = self.simulate(flush_error=True)
        self.assertEqual(error.errno, errno.EIO)
        self.assertNotIn("read", operations)
        _, operations, error = self.simulate(corrupt=True)
        self.assertEqual(error.status, 6)
        self.assertEqual(str(error), "readback-checksum-mismatch")
        self.assertEqual(operations[-1], "close")

    def test_shell_publishes_checksum_evidence_on_success_and_failure(self):
        bin_dir = self.root / "bin"
        bin_dir.mkdir()
        evidence_root = self.root / "evidence"
        programs = {
            "python3": 'printf "phase=target\\nmode=inspect\\n"\nexit "$MOCK_FLASH_EXIT"',
            "giblets": ('test "$1" = pack && cd "$2" && sha256sum --strict -c SHA256SUMS || exit 70\n'
                        'cp RESULT.txt "$BRICKBY_EVIDENCE_ROOT/result"\nexit "$MOCK_GIBLETS_EXIT"'),
        }
        for name, shell in programs.items():
            tool = bin_dir / name
            tool.write_text("#!/bin/bash\n" + shell + "\n")
            tool.chmod(0o700)
        runner = Path(flash.__file__).with_suffix(".sh")
        for operation, publication, expected in ((0, 0, 0), (3, 1, 3), (0, 1, 1)):
            with self.subTest(operation=operation, publication=publication):
                env = dict(os.environ, PATH=f"{bin_dir}:{os.environ['PATH']}",
                           BRICKBY_GIBLETS=str(bin_dir / "giblets"),
                           BRICKBY_EVIDENCE_ROOT=str(evidence_root),
                           MOCK_FLASH_EXIT=str(operation), MOCK_GIBLETS_EXIT=str(publication))
                result = subprocess.run([runner, "--inspect", "unused", SHA, self.node],
                                        env=env, capture_output=True, text=True)
                self.assertEqual(result.returncode, expected, result.stderr)
                self.assertIn(f"exit={operation}", (evidence_root / "result").read_text())


if __name__ == "__main__":
    unittest.main(verbosity=2)
