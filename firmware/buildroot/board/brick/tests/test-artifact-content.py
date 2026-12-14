#!/usr/bin/env python3
"""Semantic boot/root checks using regular-file fixtures and real decoders."""

import base64
import gzip
import hashlib
import io
import os
from pathlib import Path
import runpy
import shutil
import stat
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch


TEST = Path(__file__).resolve()
FIXTURES = runpy.run_path(TEST.with_name("test-ab-image.py"))
BOARD = FIXTURES["BOARD"]
CHECK = runpy.run_path(str(BOARD / "brick_image_content.py"))
REPO = BOARD.parents[2]
MODES = {"dev": 0o40755, "sys": 0o40755, "root": 0o40755}


def newc_entry(name, mode=0, payload=b"", links=1, *, uid=0, gid=0):
    name = name.encode("ascii") + b"\0"
    fields = (1, mode, uid, gid, links, 0, len(payload), 0, 0, 0, 0, len(name), 0)
    prefix = b"070701" + b"".join(f"{value:08x}".encode() for value in fields) + name
    return prefix + bytes(-len(prefix) % 4) + payload + bytes(-len(payload) % 4)


def newc_image(elf, entries=None, extra=b""):
    if entries is None:
        entries = [newc_entry(".", 0o40700)]
        entries += [newc_entry(name, mode) for name, mode in MODES.items()]
        entries.append(newc_entry("rdinit", 0o100755, elf))
    return b"".join(entries) + newc_entry("TRAILER!!!") + extra


class ContentTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="brick-semantic-test-")
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)

    def test_initramfs_positive_and_malformed_archives(self):
        elf = FIXTURES["elf_fixture"]()
        rdinit = self.work / "rdinit"
        rdinit.write_bytes(elf)
        archive = self.work / "initramfs.cpio.gz"
        valid = newc_image(elf)
        cases = {
            "valid": (gzip.compress(valid + bytes(511)), None),
            "duplicate": (gzip.compress(newc_image(elf, [newc_entry(".", 0o40700)] * 2)), "duplicate"),
            "escape": (gzip.compress(newc_image(elf, [newc_entry("../rdinit", 0o100755, elf)])), "path"),
            "wrong-mode": (gzip.compress(newc_image(elf, [newc_entry("rdinit", 0o100644, elf)])), "mode"),
            "symlink": (gzip.compress(newc_image(elf, [newc_entry("rdinit", 0o120777, b"target")])), "type"),
            "missing": (gzip.compress(newc_image(elf, [])), "incomplete"),
            "truncated-cpio": (gzip.compress(valid[:-2]), "bounds"),
            "bad-number": (gzip.compress(valid[:6] + b"Z" + valid[7:]), "numeric"),
            "trailing-cpio": (gzip.compress(valid + b"hidden"), "trailing"),
            "trailing-gzip": (gzip.compress(valid) + gzip.compress(b"extra"), "trailing"),
            "truncated-gzip": (gzip.compress(valid)[:-2], "truncated"),
            "wrong-copy": (gzip.compress(newc_image(elf[:-1] + b"x")), "differs"),
        }
        for name, (contents, expected) in cases.items():
            with self.subTest(name=name):
                archive.write_bytes(contents)
                if expected is None:
                    CHECK["verify_initramfs"](archive, rdinit)
                else:
                    with self.assertRaisesRegex(ValueError, expected):
                        CHECK["verify_initramfs"](archive, rdinit)
        host_elf = FIXTURES["elf_fixture"](62)
        rdinit.write_bytes(host_elf)
        archive.write_bytes(gzip.compress(newc_image(host_elf)))
        with self.assertRaisesRegex(ValueError, "ARM64"):
            CHECK["verify_initramfs"](archive, rdinit)
        dynamic = bytearray(elf)
        struct.pack_into("<I", dynamic, 64, 3)
        rdinit.write_bytes(dynamic)
        archive.write_bytes(gzip.compress(newc_image(dynamic)))
        with self.assertRaisesRegex(ValueError, "interpreter"):
            CHECK["verify_initramfs"](archive, rdinit)

    def test_initramfs_rejects_nonroot_ownership(self):
        elf = FIXTURES["elf_fixture"]()
        rdinit = self.work / "rdinit"
        rdinit.write_bytes(elf)
        archive = self.work / "initramfs.cpio.gz"
        files = {".": (0o40700, b""), "rdinit": (0o100755, elf)}
        files.update({name: (mode, b"") for name, mode in MODES.items()})
        for wrong_name in files:
            for uid, gid in ((1000, 0), (0, 1000)):
                with self.subTest(name=wrong_name, uid=uid, gid=gid):
                    entries = [
                        newc_entry(name, mode, payload, uid=uid if name == wrong_name else 0,
                                   gid=gid if name == wrong_name else 0)
                        for name, (mode, payload) in files.items()
                    ]
                    archive.write_bytes(gzip.compress(newc_image(elf, entries)))
                    with self.assertRaises(ValueError) as failure:
                        CHECK["verify_initramfs"](archive, rdinit)
                    self.assertEqual(str(failure.exception),
                                     f"initramfs entry is not owned by numeric root: {wrong_name.encode()!r}"
                                     f" (uid={uid}, gid={gid})")

    def test_uboot_script_checksums_and_source(self):
        source = self.work / "boot.cmd"
        script = self.work / "boot.scr"
        source.write_bytes(b"echo fixture\n")
        valid = FIXTURES["boot_script"](source.read_bytes())
        for contents, error in (
            (valid, None),
            (FIXTURES["boot_script"](b"echo different\n"), "differs"),
            (valid[:-1] + b"x", "checksum"),
            (valid[:4] + bytes(4) + valid[8:], "checksum"),
            (valid + b"extra", "checksum"),
        ):
            script.write_bytes(contents)
            if error is None:
                CHECK["verify_script"](script, source)
            else:
                with self.assertRaisesRegex(ValueError, error):
                    CHECK["verify_script"](script, source)

    def test_arm64_load_segments_and_entry(self):
        elf = FIXTURES["elf_fixture"]()
        CHECK["arm64_rdinit"](elf)
        for offset, value, error in (
            (24, 0x400079, "headers"),
            (24, 0x40007c, "entry point"),
            (72, 119, "load segment"),
            (80, 0x401079, "load segment"),
            (80, (1 << 39) + 120, "load segment"),
            (96, 5, "load segment"),
            (104, 3, "load segment"),
            (112, 3, "load segment"),
            (112, 0x800000, "load segment"),
        ):
            with self.subTest(offset=offset, value=value):
                invalid = bytearray(elf)
                struct.pack_into("<Q", invalid, offset, value)
                with self.assertRaisesRegex(ValueError, error):
                    CHECK["arm64_rdinit"](invalid)

        shared_page = bytearray(elf[:64])
        struct.pack_into("<Q", shared_page, 24, 0x4000b0)
        struct.pack_into("<H", shared_page, 56, 2)
        shared_page.extend(struct.pack("<IIQQQQQQ", 1, 5, 176, 0x4000b0, 0, 4, 4, 4096))
        shared_page.extend(struct.pack("<IIQQQQQQ", 1, 6, 180, 0x4000b4, 0, 4, 4, 4096))
        shared_page.extend(elf[-4:] + bytes(4))
        with self.assertRaisesRegex(ValueError, "entry point"):
            CHECK["arm64_rdinit"](shared_page)

    def test_real_lz4_comparison(self):
        lz4 = Path(shutil.which("lz4"))
        image = self.work / "Image"
        compressed = self.work / "Image.lz4"
        kernel = b"kernel fixture" * 8192
        image.write_bytes(kernel)
        subprocess.run([lz4, "-q", "--no-frame-crc", image, compressed], check=True)
        CHECK["compare_kernel"](self.work, lz4)
        valid = compressed.read_bytes()
        image.write_bytes(b"wrong" + image.read_bytes())
        with self.assertRaisesRegex(ValueError, "differs"):
            CHECK["compare_kernel"](self.work, lz4)
        image.write_bytes(kernel)
        for payload, error in (
            (valid[:-1], "decoding failed"),
            (valid + b"extra", "trailing data"),
            (valid + valid, "trailing data"),
            (valid + struct.pack("<II", 0x184d2a50, 0), "trailing data"),
            (valid[:6] + bytes([valid[6] ^ 1]) + valid[7:], "decoding failed|differs"),
            (valid[:7] + struct.pack("<I", 0x80000000) + valid[7:], "invalid block extent"),
        ):
            with self.subTest(error=error):
                compressed.write_bytes(payload)
                with self.assertRaisesRegex(ValueError, error):
                    CHECK["compare_kernel"](self.work, lz4)
        for option in ("-l", "-BD", "-BX", "--content-size"):
            with self.subTest(option=option):
                subprocess.run([lz4, "-q", "-f", "-B4", "--no-frame-crc", option, image, compressed],
                               check=True)
                with self.assertRaisesRegex(ValueError, "frame format"):
                    CHECK["compare_kernel"](self.work, lz4)
        with image.open("r+b") as stream:
            stream.truncate(32 * 1024 * 1024 + 1)
        with self.assertRaisesRegex(ValueError, "decode bounds"):
            CHECK["compare_kernel"](self.work, lz4)

    def test_real_squashfs_content_policy(self):
        def add_file(root, name, data=b"synthetic fixture"):
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)

        def add_link(root, name, target):
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.symlink_to(target)

        def append_inittab(root, line):
            path = root / "etc/inittab"
            path.write_bytes(path.read_bytes() + line)

        def add_hard_link(root, source, alias):
            path = root / alias
            path.parent.mkdir(parents=True, exist_ok=True)
            os.link(root / source, path)

        cases = {
            "valid": (lambda r: add_file(r, "usr/share/file with spaces"), None),
            "valid-link": (lambda r: add_link(r, "usr/share/link with spaces", " leading \\ target "), None),
            "valid-multiline-link": (lambda r: add_link(r, "usr/share/link\nname",
                "target\nforged D 0 755 0 0"), None),
            "valid-raw-name": (lambda r: add_file(r, os.fsdecode(b"usr/share/line\nback\\slash-\xff")), None),
            "valid-hard-link": (lambda r: add_hard_link(r, "usr/lib/os-release", "also-os-release"), None),
            "forbidden-alias": (lambda r: add_hard_link(r, "usr/lib/os-release", "zz/authorized_keys"),
                                "forbidden"),
            "valid-comment": (lambda r: append_inittab(r, b"  # another comment\n"), None),
            "identity": (lambda r: add_file(r, "usr/lib/os-release", b"OS_NAME=TortOS\n"), "identity"),
            "duplicate-identity": (
                lambda r: add_file(r, "usr/lib/os-release", b"OS_NAME=Brickby\nOS_NAME=Brickby\n"), "identity"),
            "identity-symlink": (lambda r: (r / "etc/os-release").unlink(), "symlink"),
            "identity-wrong-target": (lambda r: ((r / "etc/os-release").unlink(),
                                      add_link(r, "etc/os-release", "../usr/lib/os-release ")), "symlink"),
            "identity-multiline-target": (lambda r: ((r / "etc/os-release").unlink(),
                add_link(r, "etc/os-release", "../usr/lib/os-release\nforged D 0 755 0 0")), "symlink"),
            "state": (lambda r: add_file(r, "var/lib/state/seed"), "persistent state"),
            "state-link": (lambda r: ((r / "var/lib/state").rmdir(),
                                      add_link(r, "var/lib/state", "/tmp/state")), "typed"),
            "service": (lambda r: (r / "etc/init.d/brickby-ssh").chmod(0o644), "non-executable"),
            "hook": (lambda r: add_file(r, "etc/inittab", b"::sysinit:/etc/init.d/brickby-ssh boot\n"), "hooks"),
            "extra-hook": (lambda r: append_inittab(r, b"::once:/etc/init.d/brickby-ssh start\n"), "hooks"),
            "missing-installer": (lambda r: (r / "usr/sbin/brickby-update").unlink(),
                                  "non-executable"),
            "wrong-installer-type": (lambda r: add_file(r, "usr/sbin/brickby-update", b"#!/bin/sh\n"),
                                     "installer is not an ARM64 ELF"),
            "missing-shutdown-gate": (
                lambda r: (r / "etc/inittab").write_bytes((r / "etc/inittab").read_bytes().replace(
                    b"::shutdown:/usr/sbin/brickby-update shutdown-gate\n", b"")), "hooks"),
            "extra-startup": (lambda r: append_inittab(r, b"::sysinit:/bin/sh /etc/init.d/rcS\n"), "hooks"),
            "replacement-service": (lambda r: add_file(r, "etc/init.d/brickby-ssh", b"#!/bin/sh\nexit 0\n"),
                                    "service content"),
            "replacement-state-service": (lambda r: add_file(r, "etc/init.d/brickby-state", b"#!/bin/sh\nexit 0\n"),
                                          "service content"),
            "dangling-credential": (lambda r: add_link(r, "root/.ssh", "missing"), "forbidden"),
            "host-key": (lambda r: add_file(r, "etc/dropbear/dropbear_rsa_host_key"), "forbidden"),
            "authorized-keys": (lambda r: add_file(r, "home/demo/.ssh/authorized_keys"), "forbidden"),
            "seeded-ssh": (lambda r: add_link(r, "usr/share/tortos/card/Brickby/SSH.ENABLED", "missing"), "forbidden"),
            "legacy-startup": (lambda r: add_link(r, "etc/init.d/S50dropbear", "missing"), "forbidden"),
            "copied-header": (lambda r: add_file(r, "usr/share/ss_creds.h"), "forbidden"),
            "named-host-tool": (lambda r: add_file(r, "usr/bin/brickby-state-tool"), "forbidden"),
            "renamed-host-executable": (lambda r: add_file(r, "opt/renamed tool", FIXTURES["elf_fixture"](62)),
                                        "non-ARM64 ELF"),
            "renamed-arm64-host-tool": (
                lambda r: add_file(r, "opt/renamed ARM64 tool", FIXTURES["elf_fixture"]()),
                "host state utility"),
        }
        mksquashfs = shutil.which("mksquashfs")
        unsquashfs = Path(shutil.which("unsquashfs"))
        host_tool = self.work / "host-state-fixture"
        host_tool.write_bytes(FIXTURES["elf_fixture"]())
        for name, (modify, expected) in cases.items():
            with self.subTest(name=name):
                tree = self.work / name
                FIXTURES["make_root_tree"](tree)
                modify(tree)
                image = self.work / f"{name}.sqfs"
                subprocess.run([mksquashfs, tree, image, "-quiet", "-no-progress", "-processors", "1"],
                               check=True)
                if expected is None:
                    CHECK["verify_root_contents"](image, unsquashfs, host_tool)
                else:
                    with self.assertRaisesRegex(ValueError, expected):
                        CHECK["verify_root_contents"](image, unsquashfs, host_tool)

    def test_native_application_path_contract(self):
        for case in ("legacy-seed", "wrong-launch-directory", "legacy-compiled-directory", "missing-guard",
                     "invalid-version", "legacy-updater"):
            with self.subTest(case=case):
                tree = self.work / case
                FIXTURES["make_root_tree"](tree)
                app = tree / "usr/share/tortos/card/Brickby"
                launch = app / "launch.sh"
                if case == "legacy-seed":
                    app.rename(app.with_name("TortOS"))
                    expected = "legacy application path"
                elif case == "invalid-version":
                    (app / "VERSION").write_bytes(b"")
                    expected = "application VERSION"
                elif case == "legacy-updater":
                    updater = tree / "usr/sbin/tortos-update"
                    updater.parent.mkdir(exist_ok=True)
                    updater.write_bytes(b"legacy")
                    expected = "legacy application path"
                elif case == "legacy-compiled-directory":
                    exe = app / "brickby.elf"
                    exe.write_bytes(exe.read_bytes().replace(b"/usr/share/tortos/card/Brickby", b"/mnt/SDCARD/ChaOS"))
                    expected = "compiled native application path"
                else:
                    before, after = ((b"/usr/share/tortos/card/Brickby", b"/mnt/SDCARD/Brickby")
                                     if case == "wrong-launch-directory" else (b" || {", b""))
                    launch.write_bytes(launch.read_bytes().replace(before, after))
                    expected = "launcher path contract"
                image = self.work / f"{case}.sqfs"
                subprocess.run(["mksquashfs", tree, image, "-quiet", "-no-progress", "-processors", "1"],
                               check=True)
                with self.assertRaisesRegex(ValueError, expected):
                    CHECK["verify_root_contents"](image, Path(shutil.which("unsquashfs")))

    def test_slot_application_and_data_provisioning(self):
        card = self.work / "card"
        card.mkdir()
        mounts = self.work / "mounts"
        mounts.write_text(f"fixture {card} exfat rw 0 0\n")
        log, pid, result = (self.work / name for name in ("kmsg", "pid", "launched"))
        service = (BOARD / "rootfs-overlay/etc/init.d/brickby").read_text()
        env = dict(os.environ, TEST_RESULT=str(result))
        slots = {}
        for slot in ("A", "B"):
            tree = self.work / slot
            FIXTURES["make_root_tree"](tree)
            seed = tree / "usr/share/tortos/card"
            for folder in ("Roms", "Bios", "Saves", "Music", "Audiobooks", "Licenses"):
                (seed / folder).mkdir()
            (seed / "Roms/GBA/.media").mkdir(parents=True)
            app = seed / "Brickby"
            (app / "VERSION").write_text(slot + "\n")
            (app / "launch.sh").write_text('#!/bin/sh\npwd > "$TEST_RESULT"\ncat VERSION >> "$TEST_RESULT"\n')
            script = service
            for before, after in (("/mnt/SDCARD", card), ("/usr/share/tortos/card", seed),
                                  ("/proc/mounts", mounts), ("/dev/kmsg", log),
                                  ("/tmp/brickby-loop.pid", pid)):
                script = script.replace(before, str(after))
            slots[slot] = app, script

        for slot in ("A", "B", "A"):
            app, script = slots[slot]
            subprocess.run(["sh", "-c", script + "\nwait", "test", "start"], env=env, check=True)
            self.assertEqual(result.read_text().splitlines(), [str(app), slot])
            self.assertTrue((card / "Roms/GBA/.media").is_dir())
            if not (card / "Saves/game.srm").exists():
                self.assertFalse((card / "Brickby").exists())
                for name in ("Brickby", "ChaOS", "TortOS", ".userdata", "PICO-8"):
                    (card / name).mkdir()
                    (card / name / "keep").write_bytes(b"original")
                (card / "Brickby/launch.sh").write_text("exit 99\n")
                (card / "Saves/game.srm").write_bytes(b"game save")
            self.assertEqual((card / "Saves/game.srm").read_bytes(), b"game save")
            for name in ("Brickby", "ChaOS", "TortOS", ".userdata", "PICO-8"):
                self.assertEqual((card / name / "keep").read_bytes(), b"original")

        result.unlink()
        subprocess.run(["sh", "-c", "cd() { return 1; }\n" + slots["A"][1] + "\nwait",
                        "test", "start"], env=env, check=True)
        self.assertFalse(result.exists())
        self.assertIn("cannot change working directory", log.read_text())

    def test_real_native_launcher_keeps_resources_and_data_separate(self):
        launcher = Path(os.environ.get("BRICK_TEST_LAUNCHER", REPO.parent / "Brickby"))
        if not (launcher / "sd/brick/launch.sh").is_file():
            self.skipTest("requires the Brickby launcher source checkout")
        source = self.work / "source"
        source.mkdir()
        patch_file = REPO / "buildroot/package/tortos/native/brick-native-app.patch"
        patch_data = patch_file.read_text()
        for line in patch_data.splitlines():
            if line.startswith("--- a/"):
                name = line.removeprefix("--- a/")
                (source / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(launcher / name, source / name)
        subprocess.run(["patch", "--batch", "--forward", "-d", source, "-p1"],
                       input=patch_data, text=True, stdout=subprocess.DEVNULL, check=True)
        app, card, runtime = (self.work / name for name in ("app", "card", "runtime"))
        for dir_path in (app / "cores", card / ".userdata/tg3040", runtime):
            dir_path.mkdir(parents=True)
        (app / "VERSION").write_text("test-slot\n")
        settings = card / ".userdata/tg3040"
        (settings / "boot.env").write_text("WIFI='1'\nBLUETOOTH='0'\nexit 88\n")
        wifi = self.work / "wpa_supplicant"
        wifi.write_text('#!/bin/sh\nprintf "%s\\n" "$USERDATA_PATH" > "$TEST_WIFI"\nexit 1\n')
        wifi.chmod(0o755)
        launch = (source / "sd/brick/launch.sh").read_text()
        for before, after in (("/tmp/", str(runtime) + "/"),
                              ("/usr/share/tortos/card/Brickby", app), ("/mnt/SDCARD", card),
                              ("/usr/lib/brick/backlight", self.work / "absent-backlight"),
                              ("/dev/kmsg", self.work / "kmsg"),
                              ("/etc/init.d/wpa_supplicant", wifi)):
            launch = launch.replace(before, str(after))
        (app / "diatom").write_text('#!/bin/sh\nprintf "%s\\n" "$@" > "$TEST_DIATOM"\n')
        (app / "brickby.elf").write_text(
            '#!/bin/sh\nprintf "%s\\n" "$PWD" "$HOME" "$BRICKBY_DATA_DIR" > "$TEST_FRONTEND"\n'
            ': > "' + str(runtime / "tortos_poweroff") + '"\n')
        for executable in ("diatom", "brickby.elf"):
            (app / executable).chmod(0o755)
        frontend, diatom = self.work / "frontend", self.work / "diatom-args"
        wifi_result = self.work / "wifi-args"
        env = dict(os.environ, TEST_FRONTEND=str(frontend), TEST_DIATOM=str(diatom),
                   TEST_WIFI=str(wifi_result))
        subprocess.run(["sh", "-c", "poweroff() { :; }\nsync() { :; }\npidof() { return 1; }\n"
                        + launch + "\nwait"],
                       env=env, check=True, timeout=10)
        self.assertEqual(frontend.read_text().splitlines(),
                         [str(app), str(settings), str(card / ".userdata/brickby-app")])
        self.assertEqual(diatom.read_text().splitlines(),
                         ["--socket", str(runtime / "diatom.sock"), "--cores", str(app / "cores"),
                          "--save", str(card / "Saves"), "--system", str(card / "Bios")])
        self.assertEqual(wifi_result.read_text().strip(), str(settings))
        imports = card / "Brickby/ssh/keys"
        self.assertTrue(imports.is_dir())
        self.assertFalse((card / "Brickby/ssh.enabled").exists())
        self.assertFalse((card / ".userdata/brickby-app/ssh.enabled").exists())
        imports.rmdir()
        subprocess.run(["sh", "-c", "poweroff() { :; }\nsync() { :; }\npidof() { return 1; }\n"
                        + launch + "\nwait"], env=env, check=True, timeout=10)
        self.assertTrue(imports.is_dir())
        self.assertFalse((card / ".userdata/brick").exists())
        self.assertIn("test-slot", (settings / "logs/brickby.log").read_text())

        poweroff = self.work / "poweroff"
        env.update(BRICKBY_TRIAL="1", TEST_POWEROFF=str(poweroff))
        stubs = ('poweroff() { : > "$TEST_POWEROFF"; }\nsync() { :; }\n'
                 'pidof() { [ "$1" = ab08-wdt-wait ]; }\nsleep() { :; }\n')
        # Explicit user shutdown retains its normal path during a trial.
        subprocess.run(["sh", "-c", stubs + launch + "\nwait"], env=env, check=True, timeout=10)
        self.assertTrue(poweroff.exists())
        poweroff.unlink()
        # Repeated frontend failure hands recovery to the watchdog.
        (app / "brickby.elf").write_text("#!/bin/sh\nexit 1\n")
        subprocess.run(["sh", "-c", stubs + launch + "\nwait"], env=env, check=True, timeout=10)
        self.assertFalse(poweroff.exists())
        # Following promotion, a new frontend invocation uses stable startup.
        stubs = stubs.replace("ab08-wdt-wait", "ab08-wdt-good")
        subprocess.run(["sh", "-c", stubs + launch + "\nwait"], env=env, check=True, timeout=10)
        self.assertTrue(poweroff.exists())

        # Run the actual key library with separate invocations representing
        # both roots. A public candidate alone must never authorize a login.
        wire = struct.pack(">I", 11) + b"ssh-ed25519" + struct.pack(">I", 32) + bytes(range(32))
        candidate = b"ssh-ed25519 " + base64.b64encode(wire) + b" test-key\n"
        (imports / "candidate.pub").write_bytes(candidate)
        state = self.work / "brickby-ssh"
        state.mkdir()
        host = state / "dropbear_ed25519_host_key"
        host.write_bytes(b"existing test host key")
        authorized = state / "authorized_keys"
        authorized.touch(mode=0o600)
        probe = source / "check-import.c"
        probe.write_text(r"""
#include <assert.h>
#include <string.h>
#include "ssh_keys.h"

int main(int argc, char **argv)
{
    ssh_keys candidates, installed;
    unsigned skipped;
    assert(argc == 4);
    assert(!strcmp(SSH_IMPORT_DIR, "/mnt/SDCARD/Brickby/ssh/keys"));
    assert(!strcmp(SSH_IMPORT_HINT, "BRICKBY/Brickby/ssh/keys/"));
    assert(ssh_keys_scan(argv[1], &candidates, &skipped) == SSH_KEYS_OK);
    assert(candidates.count == 1 && skipped == 0);
    assert(ssh_keys_load(argv[2], &installed) == SSH_KEYS_OK);
    if (!strcmp(argv[3], "scan")) assert(installed.count == 0);
    else if (!strcmp(argv[3], "authorize"))
        assert(ssh_keys_add(argv[2], &candidates.keys[0]) == SSH_KEYS_OK);
    else {
        assert(installed.count == 1);
        assert(!strcmp(installed.keys[0].fingerprint, candidates.keys[0].fingerprint));
        assert(ssh_keys_remove(argv[2], installed.keys[0].fingerprint, true) == SSH_KEYS_LAST);
        if (!strcmp(argv[3], "remove"))
            assert(ssh_keys_remove(argv[2], installed.keys[0].fingerprint, false) == SSH_KEYS_OK);
    }
}
""")
        shutil.copyfile(launcher / "src/ssh_keys.c", source / "src/ssh_keys.c")
        tool_dir = source / "tools/tortos-update"
        tool_dir.mkdir(parents=True)
        for name in ("sha256.c", "sha256.h"):
            shutil.copyfile(launcher / "tools/tortos-update" / name, tool_dir / name)
        binary = self.work / "check-import"
        subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-I", source / "src",
                        probe, source / "src/ssh_keys.c", tool_dir / "sha256.c", "-o", binary],
                       check=True)
        for action in ("scan", "authorize", "reopen", "remove", "scan"):
            subprocess.run([binary, imports, state, action], check=True)
        self.assertEqual(host.read_bytes(), b"existing test host key")
        self.assertEqual((imports / "candidate.pub").read_bytes(), candidate)

    def test_payload_identity_determinism_and_readback_tampering(self):
        from payload_identity import tree_identity
        tree = self.work / "payload"
        FIXTURES["make_root_tree"](tree)
        app = tree / "usr/share/tortos/card/Brickby"
        (app / "sub").mkdir()
        (app / "sub/bytes").write_bytes(b"payload")
        os.link(app / "sub/bytes", app / "alias")
        (app / "link").symlink_to("sub/bytes")
        marker = app / "PAYLOAD-ID"
        value = tree_identity(app)
        marker.write_bytes(value)
        os.utime(app / "alias", (1, 1))
        self.assertEqual(tree_identity(app), value)
        decoder = Path(shutil.which("unsquashfs"))
        for name in ("valid", "content", "mode", "marker", "missing"):
            with self.subTest(name=name):
                if name == "content":
                    (app / "sub/bytes").write_bytes(b"changed")
                if name == "mode":
                    (app / "sub/bytes").write_bytes(b"payload")
                    (app / "sub/bytes").chmod(0o700)
                if name == "marker":
                    (app / "sub/bytes").chmod(0o644)
                    marker.write_bytes(b"0" * 64 + b"\n")
                if name == "missing":
                    marker.unlink()
                root = self.work / f"{name}.sqfs"
                subprocess.run(["mksquashfs", tree, root, "-quiet", "-no-progress", "-processors", "1"],
                               check=True)
                proof = {}
                if name == "valid":
                    CHECK["verify_root_contents"](root, decoder, payload_result=proof)
                    self.assertEqual(proof, {"version": "2.2.0", "payload": value.decode().strip()})
                else:
                    with self.assertRaisesRegex(ValueError, "PAYLOAD-ID"):
                        CHECK["verify_root_contents"](root, decoder, payload_result=proof)

    def test_pinned_powervr_firmware_path_and_identity(self):
        path = os.fsdecode(CHECK["PVR_FIRMWARE"])
        pin = CHECK["pvr_firmware_digest"]()
        if firmware := os.getenv("BRICK_TEST_PVR_FIRMWARE"):
            blob = Path(firmware).read_bytes()
            self.assertEqual(hashlib.sha256(blob).hexdigest(), pin)
        else:
            # A synthetic ELF32 little-endian MIPS header, no vendor binary.
            blob = bytearray(FIXTURES["elf_fixture"](8))
            blob[4] = 1
            blob = bytes(blob)
        expected = hashlib.sha256(blob).hexdigest()
        for case in ("pinned", "modified", "wrong-path", "alias", "arm64-replacement", "symlink"):
            with self.subTest(case=case):
                root = self.work / case
                FIXTURES["make_root_tree"](root)
                target = root / ("opt/firmware" if case == "wrong-path" else path)
                target.parent.mkdir(parents=True)
                if case == "symlink":
                    target.symlink_to("missing")
                else:
                    contents = {"modified": blob + b"x", "arm64-replacement": FIXTURES["elf_fixture"]()}
                    target.write_bytes(contents.get(case, blob))
                if case == "alias":
                    os.link(target, root / "alias")
                image = self.work / f"{case}.sqfs"
                subprocess.run(["mksquashfs", root, image, "-quiet", "-no-progress", "-processors", "1"],
                               check=True)
                errors = {"modified": "pinned checksum", "wrong-path": "non-ARM64 ELF",
                          "alias": "hard-link alias", "arm64-replacement": "pinned checksum",
                          "symlink": "regular file"}
                decoder = Path(shutil.which("unsquashfs"))
                overrides = {} if firmware else {"pvr_firmware_digest": lambda: expected}
                with patch.dict(CHECK["verify_root_stream"].__globals__, overrides):
                    if case == "pinned":
                        CHECK["verify_root_contents"](image, decoder)
                    else:
                        with self.assertRaisesRegex(ValueError, errors[case]):
                            CHECK["verify_root_contents"](image, decoder)

    def test_binary_stream_integrity_and_sparse_files(self):
        tree = self.work / "tree"
        FIXTURES["make_root_tree"](tree)
        module = tree / "usr/lib/brick/example.ko"
        module.parent.mkdir(parents=True)
        module.write_bytes(b"module fixture")
        with (tree / "sparse").open("wb") as sparse:
            sparse.seek(1024 * 1024)
            sparse.write(b"payload")
            sparse.truncate(2 * 1024 * 1024)
        os.link(tree / "sparse", tree / "sparse-alias")
        image = self.work / "root.sqfs"
        subprocess.run(["mksquashfs", tree, image, "-quiet", "-no-progress", "-processors", "1",
                        "-p", "device c 600 0 0 7 4097", "-p", "socket i 660 0 0 s"], check=True)
        stream = subprocess.check_output(["unsquashfs", "-pf-binary-v1", "-", image])
        self.assertLess(len(stream), 256 * 1024)
        inventory = {}
        modules = CHECK["verify_root_stream"](io.BytesIO(stream), None, inventory_result=inventory)
        self.assertEqual(modules, {"example.ko": {
            "size": 14, "sha256": hashlib.sha256(b"module fixture").hexdigest()}})
        sparse = inventory[b"sparse"]
        self.assertEqual(sparse, inventory[b"sparse-alias"])
        self.assertEqual(sparse[1], (b"sparse", b"sparse-alias"))
        self.assertEqual(sparse[2], hashlib.sha256((tree / "sparse").read_bytes()).digest())
        self.assertEqual(stat.S_IFMT(inventory[b"device"][0][0]), stat.S_IFCHR)
        self.assertIsNone(inventory[b"device"][2])
        record = CHECK["RECORD"]
        cursor = len(CHECK["BINARY_MAGIC"])
        tags = []
        while cursor < len(stream):
            tag, length = record.unpack_from(stream, cursor)
            tags.append((tag, cursor, length))
            cursor += record.size + length
        self.assertTrue(any(tag == CHECK["HOLE"] for tag, _, _ in tags))
        _, first_data, _ = next(item for item in tags if item[0] == CHECK["DATA"])
        invalid_offset = bytearray(stream)
        struct.pack_into("<Q", invalid_offset, first_data + record.size + 8, 1)
        for data, exception, error in (
            (stream[:-record.size], EOFError, "truncated"),
            (stream + b"extra", ValueError, "trailing"),
            (invalid_offset, ValueError, "extent"),
            (b"/ D 0 755 0 0\n", EOFError, "header"),
        ):
            with self.subTest(error=error):
                with self.assertRaisesRegex(exception, error):
                    CHECK["verify_root_stream"](io.BytesIO(data), None)

    def test_mount_and_recipe_remove_synthetic_credentials_for_brick(self):
        synthetic = self.work / "fixture-settings"
        synthetic.write_text("SS_DEVID=synthetic-id\nSS_DEVPASS=synthetic-pass\n")
        mount_test = self.work / "show-mounts.mk"
        mount_test.write_text(
            f"include {REPO / 'Makefile'}\n"
            "describe:\n\t@printf '%s\\n' '$(BRICK_RUN)' '$(DOCKER_RUN)'\n",
        )
        brick, pixel = subprocess.check_output(
            ["make", "--no-print-directory", "-f", mount_test, "describe", f"TORTOS_SS_ENV={synthetic}"],
            cwd=REPO, text=True,
        ).splitlines()
        self.assertNotIn("/tortos-ss.env", brick)
        self.assertIn(f"{synthetic}:/tortos-ss.env:ro", pixel)

        package = REPO / "buildroot/package/tortos/tortos.mk"
        source = self.work / "launcher"
        (source / "mk").mkdir(parents=True)
        (source / "mk/cross.mk").write_text(
            "creds:\n\t@printf '%s\\n' '$(SS_DEVID)' '$(SS_DEVPASS)' > observed\n",
        )
        makefile = self.work / "recipe.mk"
        makefile.write_text(
            f"include {package}\n"
            f"{source / 'run'}:\n\t$(TORTOS_GENERATE_CREDS)\n",
        )
        for device, expected in (("y", "\n\n"), ("", "synthetic-id\nsynthetic-pass\n")):
            with self.subTest(brick=bool(device)):
                env = dict(os.environ, SS_DEVID="synthetic-inherited-id", SS_DEVPASS="synthetic-inherited-pass")
                subprocess.run(
                    ["make", "--no-print-directory", "-f", makefile, source / "run",
                     f"BR2_PACKAGE_PVR_GE8300={device}", f"TORTOS_SS_ENV={synthetic}"],
                    env=env, stdout=subprocess.DEVNULL, check=True,
                )
                self.assertEqual((source / "observed").read_text(), expected)


if __name__ == "__main__":
    unittest.main()
