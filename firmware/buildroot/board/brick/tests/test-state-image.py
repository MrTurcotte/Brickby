#!/usr/bin/env python3
"""Regular-file tests for the standalone Brickby state image generator."""

import hashlib
import os
from pathlib import Path
import runpy
import shlex
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch


BOARD = Path(__file__).resolve().parents[1]
SOURCE = BOARD.parents[1] / "package/brick-rootswitch/src/rootswitch.c"
GENERATOR = BOARD / "make-state-image.py"
RECORD = "/brickby-ab/ab08-integrated/trial-state"
RECORD_HASH = "41d41e84567453d23d97aa87e9a54ea5d44660bf0da2d6678e76c0768e8324fe"
UUID = "2d8f6a40-6c1e-4f5b-9e3a-706c61737465"


class StateImageTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="brickby-state-test-")
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name)
        cls.host = cls.work / "host"
        (cls.host / "bin").mkdir(parents=True)
        (cls.host / "sbin").mkdir()
        cls.state_tool = cls.host / "bin/brickby-state-tool"
        subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Werror", SOURCE, "-o", cls.state_tool],
            check=True,
        )
        for name in ("mkfs.ext4", "debugfs", "e2fsck"):
            tool = shutil.which(name)
            if tool is None:
                raise RuntimeError(f"required host test tool missing: {name}")
            (cls.host / "sbin" / name).symlink_to(tool)
        cls.debugfs = (cls.host / "sbin/debugfs").resolve()
        cls.image = cls.work / "first.ext4"
        cls.second = cls.work / "second.ext4"
        cls.env = dict(os.environ, LC_ALL="C")
        # Synthetic credentials alongside the output and under the test HOME.
        ssh = cls.work / ".ssh"
        ssh.mkdir()
        cls.marker = b"brickby-test-only-credential-marker"
        (ssh / "authorized_keys").write_bytes(cls.marker)
        cls.env["HOME"] = str(cls.work)
        cls.generate_checked(cls.image)
        time.sleep(1.1)
        cls.generate_checked(cls.second)

    @classmethod
    def generate(cls, output, host=None, *, env=None, umask="022"):
        return subprocess.run(
            ["/bin/sh", "-c", 'umask "$1"; shift; exec "$@"', "test", umask,
             sys.executable, GENERATOR, "--host-dir", host or cls.host, output],
            cwd=cls.work, env=env or cls.env, capture_output=True, text=True,
        )

    @classmethod
    def generate_checked(cls, output):
        result = cls.generate(output)
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)

    def inspect(self, command):
        return subprocess.run(
            [self.debugfs, "-R", command, self.image], env=self.env,
            check=True, capture_output=True,
        ).stdout

    def test_record_and_reinitialization(self):
        state = self.work / "ab08-integrated"
        state.mkdir()
        record = state / "trial-state"
        record.write_bytes(self.inspect(f"cat {RECORD}"))
        self.assertEqual(len(record.read_bytes()), 34)
        self.assertEqual(hashlib.sha256(record.read_bytes()).hexdigest(), RECORD_HASH)
        cli = [self.state_tool, "--state", state]
        show = subprocess.check_output([*cli, "show"], text=True)
        self.assertIn("generation=1\nknown_good=A\ntrial=-\nphase=stable", show)
        refused = subprocess.run([*cli, "init", "B"], capture_output=True)
        self.assertNotEqual(refused.returncode, 0)
        self.assertEqual(hashlib.sha256(record.read_bytes()).hexdigest(), RECORD_HASH)
        record.write_bytes(record.read_bytes()[:-1])
        self.assertNotEqual(subprocess.run([*cli, "show"], capture_output=True).returncode, 0)

    def test_metadata_and_integrity(self):
        self.assertEqual(self.image.stat().st_size, 16 * 1024 * 1024)
        stats = self.inspect("stats").decode()
        for label, value in (
            ("Filesystem volume name", "plastron-state"),
            ("Filesystem UUID", UUID), ("Directory Hash Seed", UUID),
        ):
            self.assertRegex(stats, rf"(?m)^{label}:\s+{value}$")
        features = next(line.split() for line in stats.splitlines()
                        if line.startswith("Filesystem features:"))
        self.assertIn("has_journal", features)
        self.assertNotIn("64bit", features)
        self.assertNotIn("orphan_file", features)
        for entry, mode in (
            ("/", "0755"), ("/lost+found", "0700"), ("/brickby-ab", "0700"),
            ("/brickby-ab/ab08-integrated", "0700"), (RECORD, "0600"),
        ):
            with self.subTest(entry=entry):
                stat = self.inspect(f"stat {entry}").decode()
                self.assertRegex(stat, rf"Mode:\s+{mode}\b")
                self.assertRegex(stat, r"User:\s+0\s+Group:\s+0\b")
                for field in ("atime", "mtime", "ctime", "crtime"):
                    self.assertIn(f"{field}: 0x6acec600:00000000", stat)
        result = subprocess.run(
            [self.host / "sbin/e2fsck", "-fn", self.image], capture_output=True, text=True
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_whitelist_and_reproducibility(self):
        for directory, names in (
            ("/", {".", "..", "lost+found", "brickby-ab"}),
            ("/lost+found", {".", ".."}),
            ("/brickby-ab", {".", "..", "ab08-integrated"}),
            ("/brickby-ab/ab08-integrated", {".", "..", "trial-state"}),
        ):
            entries = [line.split("/") for line in self.inspect(f"ls -p {directory}")
                       .decode().splitlines() if line.startswith("/")]
            self.assertEqual({fields[5] for fields in entries if fields[1] != "0"}, names)
        image = self.image.read_bytes()
        self.assertNotIn(self.marker, image)
        self.assertEqual(hashlib.sha256(image).digest(),
                         hashlib.sha256(self.second.read_bytes()).digest())

    def test_conflicting_mkfs_config(self):
        config = self.work / "conflicting.conf"
        config.write_text(
            "[defaults]\nbase_features = sparse_super,large_file,filetype\n"
            "[fs_types]\next4 = {\nfeatures = has_journal,extent,64bit\n}\n",
            encoding="ascii",
        )
        output = self.work / "conflicting-config.ext4"
        env = dict(self.env, MKE2FS_CONFIG=str(config), MKE2FS_DEVICE_SECTSIZE="4096")
        result = self.generate(output, env=env)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(hashlib.sha256(output.read_bytes()).digest(),
                         hashlib.sha256(self.image.read_bytes()).digest())

    def test_reproducibility_across_caller_environment(self):
        output = self.work / "different-caller.ext4"
        env = dict(self.env, LC_ALL="C.UTF-8", TZ="HST10", E2FSPROGS_FAKE_TIME="0")
        result = self.generate(output, env=env, umask="777")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(output.read_bytes() == self.image.read_bytes())

    def test_existing_output_and_missing_tools(self):
        existing = self.work / "existing.ext4"
        existing.write_bytes(b"existing")
        result = self.generate(existing)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("output already exists", result.stderr)
        self.assertEqual(existing.read_bytes(), b"existing")
        missing = self.work / "missing.ext4"
        result = self.generate(missing, self.work / "missing-host")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("missing executable", result.stderr)
        self.assertFalse(missing.exists())

    def test_existing_symlinks(self):
        target = self.work / "target-of-link"
        target.write_bytes(b"untouched")
        absent = self.work / "absent-link-target"
        for name, destination in (("valid-link", target), ("dangling-link", absent)):
            with self.subTest(name=name):
                link = self.work / name
                link.symlink_to(destination)
                result = self.generate(link)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("output already exists", result.stderr)
                self.assertEqual(link.readlink(), destination)
        self.assertEqual(target.read_bytes(), b"untouched")
        self.assertFalse(absent.exists())

    def host_with_wrapper(self, tool, body):
        host = Path(tempfile.mkdtemp(prefix="host-wrapper-", dir=self.work))
        (host / "bin").symlink_to(self.host / "bin")
        (host / "sbin").mkdir()
        for name in ("debugfs", "e2fsck", "mkfs.ext4"):
            original = (self.host / "sbin" / name).resolve()
            wrapper = host / "sbin" / name
            if name == tool:
                wrapper.write_text(
                    f'#!/bin/sh\n{body}\nexec {shlex.quote(str(original))} "$@"\n',
                    encoding="ascii",
                )
                wrapper.chmod(0o700)
            else:
                wrapper.symlink_to(original)
        return host

    def test_destination_created_during_validation(self):
        directory = self.work / "race"
        directory.mkdir()
        output = directory / "state.ext4"
        # The fsck subprocess acts as the competing creator after the initial
        # existence check and before the generator attempts its final link.
        host = self.host_with_wrapper(
            "e2fsck", f"set -C\nprintf competitor > {shlex.quote(str(output))} || exit 1"
        )
        result = self.generate(output, host)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("File exists", result.stderr)
        self.assertEqual(output.read_bytes(), b"competitor")
        self.assertEqual(list(directory.iterdir()), [output])

    def test_fsync_order_and_failure_boundaries(self):
        make_image = runpy.run_path(str(GENERATOR))["make_image"]
        real_fsync = os.fsync
        for fail_at in ("file", "directory", None):
            with self.subTest(fail_at=fail_at):
                directory = Path(tempfile.mkdtemp(prefix="fsync-", dir=self.work))
                output = directory / "state.ext4"
                calls = []

                def sync(fd):
                    kind = "directory" if stat.S_ISDIR(os.fstat(fd).st_mode) else "file"
                    calls.append((kind, output.exists()))
                    if kind == fail_at:
                        raise OSError(f"injected {kind} sync failure")
                    real_fsync(fd)

                with patch("os.fsync", side_effect=sync):
                    if fail_at is None:
                        make_image(self.host, output)
                    else:
                        message = ("verified image published" if fail_at == "directory"
                                   else "file sync failure")
                        with self.assertRaisesRegex(OSError, message):
                            make_image(self.host, output)
                if fail_at == "file":
                    self.assertEqual(calls, [("file", False)])
                    self.assertEqual(list(directory.iterdir()), [])
                else:
                    self.assertEqual(calls, [("file", False), ("directory", True)])
                    self.assertEqual(list(directory.iterdir()), [output])
                    self.assertTrue(output.read_bytes() == self.image.read_bytes())

    def test_successful_debugfs_exit_without_changes_is_rejected(self):
        host = self.host_with_wrapper("debugfs", '[ "$1" != -w ] || exit 0')
        output = self.work / "broken.ext4"
        result = self.generate(output, host)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("unexpected", result.stderr)
        self.assertFalse(output.exists())

    def test_wrong_filesystem_label_is_rejected(self):
        debugfs = shlex.quote(str(self.debugfs))
        host = self.host_with_wrapper(
            "debugfs",
            f'if [ "$1" = -w ]; then\n'
            f"    {debugfs} -w -R 'set_super_value volume_name wrong' state.ext4 || exit 1\n"
            "fi",
        )
        output = self.work / "wrong-label.ext4"
        result = self.generate(output, host)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("unexpected Filesystem volume name: 'wrong'", result.stderr)
        self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
