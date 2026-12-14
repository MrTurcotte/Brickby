#!/usr/bin/env python3
"""Signed factory integration against real regular-file SquashFS and ext4."""
import argparse
import gzip
import hashlib
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile

import produce

BOARD = produce.BOARD


def run(*args):
    return subprocess.check_output(args, stderr=subprocess.STDOUT)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("decoder", "codec", "fixture"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    parser.add_argument("--accepted", type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="ab105-test-") as work:
        workspace = Path(work)
        host = workspace / "host"
        (host / "bin").mkdir(parents=True)
        (host / "sbin").mkdir()
        for tool in ("debugfs", "mkfs.ext4", "e2fsck"):
            (host / "sbin" / tool).symlink_to(shutil.which(tool))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror",
                        BOARD.parents[1] / "package/brick-rootswitch/src/rootswitch.c",
                        "-o", host / "bin/brickby-state-tool"], check=True)
        key, pub, other = (workspace / name for name in ("test.key", "test.pub", "other.key"))
        for path in (key, other):
            run("openssl", "genpkey", "-algorithm", "Ed25519", "-out", path)
        run("openssl", "pkey", "-in", key, "-pubout", "-out", pub)
        other_pub = workspace / "other.pub"
        run("openssl", "pkey", "-in", other, "-pubout", "-out", other_pub)
        raw = produce.raw_public(pub).hex()
        boot = "12" * 32
        make = runpy.run_path(str(BOARD / "tests/test-ab-image.py"))["make_root_tree"]
        tree = workspace / "tree"
        make(tree)
        app = tree / "usr/share/tortos/card/Brickby"
        trust = tree / "usr/share/brickby/update-policy"
        trust.parent.mkdir(parents=True)
        packs = []
        for sequence, version in ((1, "2.1.0"), (2, "2.2.0")):
            (app / "VERSION").write_text(version + "\n")
            run(sys.executable, BOARD / "payload_identity.py", app)
            payload = (app / "PAYLOAD-ID").read_text().strip()
            trust.unlink(missing_ok=True)
            trust.write_text(f"BBTRUST2\nkey=dev\npublic={raw}\nstate=shared-v1\norder={sequence:010}\n")
            trust.chmod(0o444)
            root = workspace / f"root-{sequence}.sqfs"
            run(args.decoder.with_name("mksquashfs"), tree, root, "-all-root", "-comp", "lz4",
                "-processors", "1", "-no-progress", "-quiet")
            release = f"r{sequence:010}-test"
            fields = ["--decoder", args.decoder, "--key-id", "dev", "--boot-profile", boot,
                      "--state-compat", "shared-v1", "--release-id", release, "--version", version,
                      "--payload-id", payload]
            package = workspace / f"{release}.tar.gz"
            cmd = [sys.executable, Path(produce.__file__), "pack", "--hardware", "brick-ab-v1",
                   "--key", key, *fields, root]
            run(*cmd, package)
            packs.append((package, root, fields, cmd))
        older, root, fields, cmd = packs[0]
        for option, value in (("--key", other), ("--key-id", "wrong"), ("--state-compat", "wrong"),
                              ("--release-id", "r0000000002-test"), ("--version", "8.0"),
                              ("--payload-id", "0"*64)):
            altered = cmd.copy()
            altered[altered.index(option)+1] = value
            bad = workspace / "unexpected-package"
            failure = subprocess.run([*altered, bad], capture_output=True)
            assert failure.returncode != 0 and b"embedded" in failure.stderr and not bad.exists()

        factory = [sys.executable, Path(produce.__file__).with_name("factory.py"),
                   "--host-dir", host, "--codec", args.codec, "--public", pub, "--root", root, *fields]
        state = workspace / "state.ext4"
        run(*factory, "--package", older, state)
        readback = workspace / "factory"
        readback.mkdir()
        for name in ("trial-state", "inventory-A", "signed-A"):
            run("debugfs", "-R", f"dump /brickby-ab/ab08-integrated/{name} {readback / name}", state)
        assert (readback / "trial-state").read_bytes() == b"BBAB1\n000000001\nA\n-\nstable\nnone\n-\n"
        assert (readback / "inventory-A").read_bytes().startswith(
            b"BBAB2\n000000001\nB\nA\nattempted\npending\nr0000000001-test\n")
        raw = bytearray(gzip.decompress(older.read_bytes()))
        manifest_length = int(raw[124:135], 8)
        signature = 512 + ((manifest_length+511)//512)*512 + 512
        bad = workspace / "bad-signature.gz"
        raw[signature] ^= 1
        bad.write_bytes(gzip.compress(raw, mtime=0))
        for invalid in (bad, packs[1][0]):
            output = workspace / "unexpected-state"
            failure = subprocess.run([*factory, "--package", invalid, output], capture_output=True)
            assert failure.returncode != 0 and not output.exists()

        slots, gate = workspace / "slots", workspace / "gate"
        slots.mkdir()
        gate.mkdir()
        print(run(args.fixture, "factory", slots, gate, older, packs[1][0], pub, other_pub, boot,
                  readback).decode().strip())
        print("PASS: factory BBAB1 gen 1, B acknowledged gen 5, A restored and acknowledged gen 9")
        print("PASS: six pre-sign identity rejections and two malformed enrollment rejections")
        if args.accepted:
            shutil.copyfile(root, workspace / "root-A.squashfs")
            (workspace / "state.sha256").write_text(hashlib.sha256(state.read_bytes()).hexdigest()+"\n")
            signed = gzip.decompress(older.read_bytes())[512:512+manifest_length]
            (workspace / "slot-A.verified").write_bytes(
                b"image_sha256="+signed.split(b"image_sha256=", 1)[1])
            builder = Path(produce.__file__).with_name("bootstrap.py")
            message = run(sys.executable, builder, "assemble", args.accepted, workspace)
            assert b"001f536977dae003c5498d207da943438ebe6b683734b7445b82943b44d54967" in message
            with (workspace / "slot-A.verified").open("w") as wrong:
                wrong.write("image_sha256=" + "0"*64 + "\n")
            (workspace / "bootstrap.img").unlink()
            (workspace / "bootstrap-provenance.json").unlink()
            failure = subprocess.run([sys.executable, builder, "assemble", args.accepted, workspace],
                                     capture_output=True)
            assert failure.returncode != 0 and b"signed padded A digest" in failure.stderr
            assert not (workspace / "bootstrap.img").exists()
            print("PASS: synthetic bootstrap preserves accepted p1, loader and GPT, rejects wrong signed A digest")


if __name__ == "__main__":
    main()
