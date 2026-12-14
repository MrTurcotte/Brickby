#!/usr/bin/env python3
"""Qualification-only input comparison and durable sequence claims."""

import hashlib
import os
from pathlib import Path
import re
import runpy
import stat
import struct
import subprocess
import sys
import tempfile

APP = "usr/share/tortos/card/Brickby/"
REUSED = ("kernel", "observed_external_inputs", "buildroot_archive",
          "buildroot_config", "buildroot_version", "target_compiler")


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def compare(baseline, candidate):
    for key in REUSED:
        require(baseline[key] and baseline[key] == candidate[key], f"changed build input: {key}")
    for key in ("plastron", "diatom", "mgba"):
        require(baseline["checkout_observations"][key]["tree"] ==
                candidate["checkout_observations"][key]["tree"], f"changed source tree: {key}")
    require(baseline["checkout_observations"]["launcher"]["tree"] !=
            candidate["checkout_observations"]["launcher"]["tree"], "frontend tree did not change")
    old, new = (entry["verified"] for entry in (baseline, candidate))
    require(old["modules"] == new["modules"], "installed kernel modules changed")
    require(old["inputs"]["u-boot-sunxi-with-spl.bin"] == new["inputs"]["u-boot-sunxi-with-spl.bin"],
            "bootloader changed")


def verify_workspace(tools, baseline, work):
    # Run inside the canonical /work lock before rebuilding the frontend.
    sdk = work / "output-brick"
    archive = work / f'dl/buildroot-{baseline["buildroot_version"]}.tar.xz'
    require(tools["digest"](archive) == baseline["buildroot_archive"], "Buildroot archive changed")
    require(tools["digest"](sdk / ".config") == baseline["buildroot_config"], "Buildroot config changed")
    compilers = [tools["tool_version"](path, "-dumpfullversion")
                 for path in sorted((sdk / "host/bin").glob("aarch64-*-gcc"))]
    require(compilers == baseline["target_compiler"] and compilers, "target compiler changed")
    current = tools["build_inputs"](False)
    require(current["observed_external_inputs"] == baseline["observed_external_inputs"],
            "vendor or hardware input identity changed")
    for key in ("plastron", "diatom", "mgba"):
        require(current["checkout_observations"][key]["tree"] ==
                baseline["checkout_observations"][key]["tree"], f"changed source tree: {key}")
    kernel = baseline["kernel"]
    images = work / "brick-kernel/images"
    require(kernel["receipt_matches_selected_outputs"] and kernel["installed_modules_match_selected_outputs"] and
            kernel["boot_matches_selected_outputs"] and
            tools["json_read"](images / "receipt.json") == kernel["receipt"] and
            tools["inventory"](images, kernel["selected_outputs"]) == kernel["selected_outputs"] and
            tools["kernel_inputs"]() == kernel["receipt"]["inputs"], "kernel inputs or receipt changed")
    require((work / f'buildroot-{baseline["buildroot_version"]}').is_dir(), "qualified Buildroot tree missing")


def read_elf(decoder, root, name):
    with tempfile.TemporaryFile() as capture:
        subprocess.run([decoder, "-cat", root, name], stdout=capture, check=True)
        require(capture.tell() >= 64, f"missing target binary: {name}")
        capture.seek(0)
        header = capture.read(64)
        require(header[:7] == b"\x7fELF\x02\x01\x01" and struct.unpack_from("<H", header, 18)[0] == 183,
                f"expected ARM64 binary: {name}")
        capture.seek(0)
        return hashlib.file_digest(capture, "sha256").hexdigest()


def compare_binaries(tools, baseline, candidate, old_root, image, decoder, scratch):
    expected = candidate["verified"]["inputs"]["rootfs.squashfs"]
    root_bytes = expected["size"]
    require(type(root_bytes) is int and 96 <= root_bytes <= 256 * 1024 * 1024, "invalid developer root size")
    root = scratch / "development.squashfs"
    with image.open("rb") as raw, root.open("xb") as extracted:
        digest = hashlib.sha256()
        raw.seek(68 * 1024 * 1024)
        for remaining in range(0, root_bytes, 1024 * 1024):
            size = min(root_bytes - remaining, 1024 * 1024)
            data = raw.read(size)
            require(len(data) == size, "short development root")
            digest.update(data)
            extracted.write(data)
    require(digest.hexdigest() == expected["sha256"], "development root hash changed")
    require(tools["digest"](old_root)["sha256"] ==
            "bd3ee110309099de50e70c567f48041d1388a9cbb3f7686451fcff02ac97f791",
            "accepted release root changed")
    paths = [APP + name for name in ("brickby.elf", "diatom", "muse", "btplayer")]
    paths += ["usr/sbin/brickby-update", "usr/sbin/brickby-ota"]
    paths += [APP + (name if name.startswith("cores/") else "pico8/lib/overlay.so")
              for name in baseline["observed_external_inputs"]["vendor"] if name.endswith(".so")]
    for path in paths:
        old, new = (read_elf(decoder, squashfs, path) for squashfs in (old_root, root))
        if path == APP + "brickby.elf":
            require(old != new, "frontend executable did not change")
            print(f"baseline_frontend_sha256={old}")
            print(f"candidate_frontend_sha256={new}")
        else:
            require(old == new, f"protected executable changed: {path}")
            print(f"{new}  {path}")
    root.unlink()


def sequence_ledger(base, authority, release, checksums_sha=None):
    match = re.fullmatch(r"r([0-9]{10})-[A-Za-z0-9._-]+", release)
    require(match and int(match[1]) > 1 and re.fullmatch(r"[a-f0-9]{64}", authority)
            and (checksums_sha is None or re.fullmatch(r"[a-f0-9]{64}", checksums_sha)),
            "invalid qualification claim")
    flags = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW
    parent = os.open(base, flags)
    try:
        if checksums_sha is not None:
            try:
                os.mkdir("qualification-sequences", 0o700, dir_fd=parent)
            except FileExistsError:
                pass
        try:
            ledger = os.open("qualification-sequences", flags, dir_fd=parent)
        except FileNotFoundError:
            if checksums_sha is None:
                return
            raise
        try:
            metadata = os.fstat(ledger)
            require(metadata.st_uid == os.getuid() and stat.S_IMODE(metadata.st_mode) == 0o700,
                    "qualification sequence directory must be private and caller-owned")
            name = f"{authority}.{match[1]}.txt"
            if checksums_sha is None:
                try:
                    os.stat(name, dir_fd=ledger, follow_symlinks=False)
                except FileNotFoundError:
                    return
                raise FileExistsError("qualification sequence already claimed")
            with os.fdopen(os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                                   0o600, dir_fd=ledger), "w") as claim:
                claim.write(f"release={release}\nprepared_checksums_sha256={checksums_sha}\n")
                claim.flush()
                os.fsync(claim.fileno())
            os.fsync(ledger)
            os.fsync(parent)
        finally:
            os.close(ledger)
    finally:
        os.close(parent)


def main():
    action, *args = sys.argv[1:]
    if action in ("claim", "check-claim"):
        require(len(args) == (4 if action == "claim" else 3), "invalid number of claim arguments")
        sequence_ledger(*args)
    else:
        firmware, before, *remaining = map(Path, args)
        tools = runpy.run_path(str(firmware / "scripts/brick-artifacts.py"))
        baseline = tools["json_read"](before)
        if action == "workspace":
            verify_workspace(tools, baseline, *remaining)
        elif action == "compare":
            compare(baseline, tools["json_read"](remaining[0]))
        elif action == "binaries":
            candidate, *inputs = remaining
            compare_binaries(tools, baseline, tools["json_read"](candidate), *inputs)
        else:
            raise ValueError("unknown qualification operation")


if __name__ == "__main__":
    try:
        main()
    except (KeyError, OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"REL01-D: {error}")
