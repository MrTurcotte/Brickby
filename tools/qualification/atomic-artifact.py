#!/usr/bin/env python3
"""Check Atomic build reuse and read assets directly from an unsigned root."""

import argparse
import hashlib
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
QUAL = runpy.run_path(str(HERE / "rel01-d.py"))
require = QUAL["require"]
APP = QUAL["APP"]
MIB = 1024 * 1024
ATOMIC_FIRMWARE = "d152a3474c28af90cc5a7b99ecf60b91ed68047b"
A5_ROOT = "4b5f2e93eefa0f399398ace685bcb1fed30c552d7c69ba565471cccdec238fa4"


def check_root(source, candidate, decoder, reference, vendor):
    with reference.open("rb") as data:
        require(hashlib.file_digest(data, "sha256").hexdigest() == A5_ROOT, "A5 reference changed")
    assets = {
        "usr/share/splash/atomic-brick.zlib":
            (source / "firmware/buildroot/package/splash/atomic-brick.zlib").read_bytes()
    }
    web = source / "frontend/res/web"
    for name in ("mark.svg", "icon.svg", "watermark.svg", "index.html", "app.css", "app.js"):
        assets[APP + "res/web/" + name] = (web / name).read_bytes()
    assets[APP + "res/web/wire.html"] = assets[APP + "res/web/index.html"].replace(
        b"Brickby Transfer", b"Brickby Wire")
    for path, expected in assets.items():
        installed = subprocess.check_output([decoder, "-cat", candidate, path])
        require(installed == expected, f"Atomic asset mismatch: {path}")
        print(f"{hashlib.sha256(installed).hexdigest()}  {path}")

    listing = subprocess.check_output([decoder, "-ls", candidate]).decode()
    entries = set(listing.splitlines())
    for obsolete in ("usr/share/splash/frames.bin", APP + "res/boot/brickby-splash-brick.bin"):
        require(f"squashfs-root/{obsolete}" not in entries, f"obsolete splash asset remains: {obsolete}")

    elf = QUAL["read_elf"]
    splash = "usr/bin/splash"
    renderer = subprocess.check_output([decoder, "-cat", candidate, splash])
    require(b"/usr/share/splash/atomic-brick.zlib\0" in renderer and
            b"/usr/share/splash/frames.bin\0" not in renderer, "incorrect Brick splash renderer")
    for path in (splash, APP + "brickby.elf"):
        installed = elf(decoder, candidate, path)
        require(installed != elf(decoder, reference, path), f"expected changed executable: {path}")
        print(f"{installed}  {path}")
    protected = [APP + name for name in ("diatom", "muse", "btplayer", "pico8/lib/overlay.so")]
    protected += ["usr/sbin/brickby-update", "usr/sbin/brickby-ota"]
    protected += [APP + "cores/" + path.name for path in sorted((vendor / "cores").glob("*.so"))]
    for path in protected:
        original = elf(decoder, reference, path)
        require(elf(decoder, candidate, path) == original, f"protected executable changed: {path}")
        print(f"{original}  {path}")


def check_build(source, baseline, artifact, decoder, reference, vendor):
    tools = runpy.run_path(str(source / "firmware/scripts/brick-artifacts.py"))
    before = tools["json_read"](baseline)
    # The reviewed Atomic firmware tree is the only exception to REL01-D's
    # source-tree equality check. All its boot and external checks still apply.
    before["checkout_observations"]["plastron"]["tree"] = ATOMIC_FIRMWARE
    if artifact is None:
        QUAL["verify_workspace"](tools, before, Path("/work"))
        return
    after = tools["json_read"](artifact / "manifest.json")
    QUAL["compare"](before, after)
    expected = after["verified"]["inputs"]["rootfs.squashfs"]
    size = expected["size"]
    require(type(size) is int and 96 <= size <= 256 * MIB, "invalid development root extent")
    with tempfile.TemporaryDirectory() as scratch:
        root = Path(scratch) / "candidate.squashfs"
        with (artifact / "sdcard.img").open("rb") as image, root.open("xb") as out:
            image.seek(68 * MIB)
            for offset in range(0, size, MIB):
                count = min(MIB, size - offset)
                data = image.read(count)
                require(len(data) == count, "short development root")
                out.write(data)
        require(tools["digest"](root) == expected, "development root digest mismatch")
        check_root(source, root, decoder, reference, vendor)


def check_manifest(source, directory, decoder, public, key, state, release, version, boot):
    tools_dir = source / "firmware/scripts/brick-update"
    sys.path.insert(0, str(tools_dir))
    from produce import manifest_for, raw_public, sealed_root

    with (directory / "unsigned-manifest").open("rb") as stream:
        supplied = stream.read(4097)
    require(len(supplied) <= 4096, "unsigned manifest exceeds bound")
    payloads = [line.removeprefix(b"payload_id=") for line in supplied.splitlines()
                if line.startswith(b"payload_id=")]
    require(len(payloads) == 1, "missing or ambiguous payload identity")
    args = argparse.Namespace(decoder=decoder, key_id=key, state_compat=state, release_id=release,
                              hardware="brick-ab-v1", version=version, boot_profile=boot,
                              payload_id=payloads[0].decode("ascii"))
    with sealed_root(directory / "candidate.squashfs") as root:
        actual, _ = manifest_for(root, args, raw_public(public))
        root.seek(0)
        padded = hashlib.sha256()
        size = 0
        while data := root.read(MIB):
            padded.update(data)
            size += len(data)
        require(0 < size <= 256 * MIB, "invalid independent slot length")
        require(f"root_sha256={padded.hexdigest()}".encode() in actual.splitlines(),
                "independent raw root digest differs")
        for offset in range(size, 256 * MIB, MIB):
            padded.update(bytes(min(MIB, 256 * MIB - offset)))
    require(supplied == actual, "unsigned manifest does not match measured root and trust")
    require(f"image_sha256={padded.hexdigest()}".encode() in supplied.splitlines(),
            "independent padded slot digest differs")
    print("unsigned_manifest=verified")
    print(f"independent_padded_slot_sha256={padded.hexdigest()}")
    print(actual.decode("ascii"), end="")


def compare_releases(source, baseline, candidate, decoder, public, boot,
                     baseline_release, baseline_version, release, version):
    recovery = runpy.run_path(str(source / "tools/qualification/prepare-recovery.py"))
    key = recovery["raw_public"](public)
    inspect = recovery["inspect"]
    old, old_id = inspect(baseline / "candidate.squashfs", baseline / "unsigned-manifest", decoder,
                          key, baseline_release, baseline_version, boot)
    new, new_id = inspect(candidate / "candidate.squashfs", candidate / "unsigned-manifest", decoder,
                          key, release, version, boot)
    require(old.keys() == new.keys(), "filesystem paths differ from the accepted Atomic baseline")
    recovery["compare"](old, new)
    print(f"baseline_release={baseline_release}\nrelease={release}\nfilesystem_entries={len(new)}")
    print(f"baseline_payload_id={old_id}\npayload_id={new_id}")
    print("changed_files=VERSION,PAYLOAD-ID,update-policy")
    print("other_files_and_metadata=identical\nxattrs=absent-in-both")


if __name__ == "__main__":
    action, *args = sys.argv[1:]
    try:
        if action == "workspace":
            source, baseline = map(Path, args)
            check_build(source, baseline, None, None, None, None)
        elif action == "development":
            check_build(*map(Path, args))
        elif action == "root":
            check_root(*map(Path, args))
        elif action == "manifest":
            check_manifest(*map(Path, args[:4]), *args[4:])
        elif action == "compare":
            compare_releases(*map(Path, args[:5]), *args[5:])
        else:
            raise ValueError("expected workspace, development, root, manifest or compare")
    except (EOFError, KeyError, OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"Atomic artifact: {error}")
