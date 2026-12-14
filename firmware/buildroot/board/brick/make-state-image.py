#!/usr/bin/env python3
"""Create and verify a fresh Brickby state ext4 image from Buildroot host tools."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile


SIZE = 16 * 1024 * 1024
LABEL = "plastron-state"
UUID = "2d8f6a40-6c1e-4f5b-9e3a-706c61737465"
EPOCH = 1791936000
STATE_DIR = Path("brickby-ab/ab08-integrated")
RECORD = STATE_DIR / "trial-state"
# Match the AB-09c.14b proof image and the Brick Linux 4.9 ext4 masks.
FEATURES = (
    "has_journal", "ext_attr", "resize_inode", "dir_index", "filetype", "extent",
    "flex_bg", "metadata_csum_seed", "sparse_super", "large_file", "huge_file",
    "dir_nlink", "extra_isize", "metadata_csum",
)
GEOMETRY = {
    "Block size": "1024",
    "Block count": "16384",
    "First block": "1",
    "Blocks per group": "8192",
    "Inode size": "256",
    "Inode count": "4096",
    "Inodes per group": "2048",
    "Reserved block count": "819",
}


def make_image(host, output, *, enrollment=None):
    if enrollment is not None and (
            set(enrollment) != {"inventory-A", "signed-A"} or
            not 0 < len(enrollment["inventory-A"]) <= 362 or
            not 74 < len(enrollment["signed-A"]) <= 4170 or
            not enrollment["signed-A"].startswith(b"BBMETA1\nA\n")):
        raise ValueError("invalid signed factory enrollment input")
    # Stage on the destination filesystem for atomic publication without overwrite.
    if os.path.lexists(output):
        raise FileExistsError(f"output already exists: {output}")
    tools = {
        "state": host / "bin/brickby-state-tool",
        "mkfs": host / "sbin/mkfs.ext4",
        "debugfs": host / "sbin/debugfs",
        "fsck": host / "sbin/e2fsck",
    }
    for tool in tools.values():
        if not tool.is_file() or not os.access(tool, os.X_OK):
            raise ValueError(f"missing executable: {tool}")

    old_umask = os.umask(0o077)
    published = False
    try:
        with tempfile.TemporaryDirectory(prefix=".brickby-state-", dir=output.parent) as tmp:
            work = Path(tmp)
            config = work / "mke2fs.conf"
            config.write_text(
                "[defaults]\n"
                f"base_features = {','.join(FEATURES)}\n"
                "default_mntopts = acl,user_xattr\n"
                "enable_periodic_fsck = 0\n",
                encoding="ascii",
            )
            # Use absolute tool paths and an allowlist so caller settings
            # such as MKE2FS_DEVICE_SECTSIZE cannot change the image.
            env = {
                "LC_ALL": "C",
                "TZ": "UTC",
                "E2FSPROGS_FAKE_TIME": str(EPOCH),
                "MKE2FS_CONFIG": str(config),
                "E2FSCK_CONFIG": "/dev/null",
            }

            def run(tool, *args):
                result = subprocess.run(
                    [tools[tool], *args], cwd=work, env=env, encoding="ascii",
                    errors="replace", capture_output=True,
                )
                if result.returncode:
                    raise ValueError(
                        f"{tool} exited {result.returncode}\n{result.stdout}{result.stderr}"
                    )
                return result.stdout

            tree = work / "tree"
            staged_record = tree / RECORD
            staged_record.parent.mkdir(parents=True, mode=0o700)
            staged_record.parent.parent.chmod(0o700)
            run("state", "--state", staged_record.parent, "init", "A")
            record_bytes = staged_record.read_bytes()
            expected_files = {"trial-state": record_bytes, **(enrollment or {})}
            for name, data in (enrollment or {}).items():
                path = staged_record.parent / name
                path.write_bytes(data)
                path.chmod(0o600)
            image = work / "state.ext4"
            with image.open("xb") as stream:
                stream.truncate(SIZE)
            run(
                "mkfs", "-q", "-F", "-t", "ext4", "-L", LABEL,
                "-b", "1024", "-g", "8192", "-I", "256", "-N", "4096", "-m", "5",
                "-J", "size=1", "-U", UUID, "-E",
                f"hash_seed={UUID},root_owner=0:0,lazy_itable_init=0,lazy_journal_init=0,"
                "no_copy_xattrs",
                "-d", "tree", image.name,
            )

            # mkfs -d imports host inode metadata. utime cannot set ctime,
            # and traversing the staging tree can change directory atime.
            commands = work / "normalize"
            with commands.open("w", encoding="ascii") as stream:
                for entry in (STATE_DIR.parent, STATE_DIR, *(STATE_DIR / name for name in expected_files)):
                    print(f"set_inode_field /{entry} uid 0", file=stream)
                    print(f"set_inode_field /{entry} gid 0", file=stream)
                    for field in ("ctime", "atime", "mtime", "crtime"):
                        print(f"set_inode_field /{entry} {field} @{EPOCH}", file=stream)
                        print(f"set_inode_field /{entry} {field}_extra 0", file=stream)
            run("debugfs", "-w", "-f", commands.name, image.name)

            # debugfs batch mode can exit successfully after a failed command.
            # Reopen read-only and verify the persisted metadata and contents.
            stats = {}
            for line in run("debugfs", "-R", "stats", image.name).splitlines():
                key, separator, value = line.partition(":")
                if separator:
                    stats[key] = value.strip()
            expected_stats = {
                "Filesystem volume name": LABEL,
                "Filesystem UUID": UUID,
                "Directory Hash Seed": UUID,
                **GEOMETRY,
            }
            if image.stat().st_size != SIZE:
                raise ValueError("unexpected state image capacity")
            for key, value in expected_stats.items():
                if stats.get(key) != value:
                    raise ValueError(f"unexpected {key}: {stats.get(key)!r}, expected {value!r}")
            if set(stats.get("Filesystem features", "").split()) != set(FEATURES):
                raise ValueError(f"unexpected filesystem features: {stats.get('Filesystem features')}")

            expected = {
                "/": {".": "040755", "lost+found": "040700", "brickby-ab": "040700"},
                "/lost+found": {".": "040700"},
                "/brickby-ab": {".": "040700", "ab08-integrated": "040700"},
                f"/{STATE_DIR}": {".": "040700", **dict.fromkeys(expected_files, "100600")},
            }
            for directory, entries in expected.items():
                listing = run("debugfs", "-R", f"ls -p {directory}", image.name)
                observed = {}
                for line in listing.splitlines():
                    if line:
                        _, inode, mode, uid, gid, name, *_ = line.split("/")
                        if inode != "0" and name != "..":
                            observed[name] = (mode, uid, gid)
                if observed != {name: (mode, "0", "0") for name, mode in entries.items()}:
                    raise ValueError(f"unexpected entries or metadata in {directory}")

            expected_times = {
                field: f"0x{EPOCH:08x}:00000000"
                for field in ("ctime", "atime", "mtime", "crtime")
            }
            for entry in (*expected, *(f"/{STATE_DIR / name}" for name in expected_files)):
                stat = run("debugfs", "-R", f"stat {entry}", image.name)
                times = dict(re.findall(r"^\s*(ctime|atime|mtime|crtime):\s+(\S+)", stat, re.M))
                if times != expected_times:
                    raise ValueError(f"unexpected inode timestamps for {entry}: {times}")

            readback = work / STATE_DIR.name
            readback.mkdir()
            for name, data in expected_files.items():
                run("debugfs", "-R", f"dump /{STATE_DIR / name} {readback.name}/{name}", image.name)
                if (readback / name).read_bytes() != data:
                    raise ValueError(f"state record differs after filesystem readback: {name}")
            shown = run("state", "--state", readback, "show").splitlines()
            if shown != [
                "generation=1", "known_good=A", "trial=-", "phase=stable",
                "result=none", "update_id=-", "notice_pending=no",
            ]:
                raise ValueError(f"unexpected initial state: {shown}")
            run("fsck", "-fn", image.name)
            with image.open("rb") as stream:
                os.fsync(stream.fileno())
            os.link(image, output)
            published = True
        # Persist the destination entry after the private staging name is gone.
        directory = os.open(output.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(directory)
        finally:
            os.close(directory)
    except OSError as error:
        if published:
            raise OSError(
                f"verified image published at {output}; cleanup or durability sync failed: {error}"
            ) from error
        raise
    finally:
        os.umask(old_umask)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host-dir", type=Path, required=True)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        make_image(args.host_dir.absolute(), args.output.absolute())
    except (OSError, ValueError) as error:
        parser.exit(1, f"make-state-image: {error}\n")


if __name__ == "__main__":
    main()
