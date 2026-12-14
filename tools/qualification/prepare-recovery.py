#!/usr/bin/env python3
"""Check a recovery root against authenticated B2 without extracting its files."""

import argparse
import gzip
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
RELEASE_TOOLS = (HERE if HERE == Path("/") else HERE.parent.parent) / "firmware/scripts/brick-update"
sys.path.insert(0, str(RELEASE_TOOLS))
from factory import pull_entry
from produce import manifest_for, raw_public, sealed_root
from brick_image_content import APP_MARKER, APP_VERSION, UPDATE_TRUST

IDENTITY_PATHS = frozenset((APP_VERSION, APP_MARKER, UPDATE_TRUST))


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def compare(old, new):
    require(old.keys() == new.keys(), "filesystem path inventory differs from B2")
    for path in sorted(old):
        before, after = old[path], new[path]
        if path in IDENTITY_PATHS:
            # File contents and size may change. Ownership, mode, timestamp
            # and single-link identity must remain the same.
            require(before[0][:4] == after[0][:4] and before[1] == after[1] == (path,) and
                    before[2] is not None and after[2] is not None and before[2] != after[2],
                    f"unexpected release metadata change: {path!r}")
        else:
            require(before == after, f"unexpected filesystem change: {path!r}")
    require(IDENTITY_PATHS <= old.keys(), "missing release metadata")


def inspect(path, manifest_path, decoder, public, release, version, boot):
    with sealed_root(path) as root:
        # The baseline has no xattrs. The canonical binary pseudo stream does
        # not report them, so reject any xattr table instead of ignoring it.
        root.seek(0)
        require(root.read(96)[56:64] == b"\xff" * 8, "unexpected SquashFS xattrs")
        with manifest_path.open("rb") as manifest:
            supplied = manifest.read(4097)
        require(0 < len(supplied) <= 4096, "invalid unsigned manifest size")
        rows = [line.removeprefix(b"payload_id=") for line in supplied.splitlines()
                if line.startswith(b"payload_id=")]
        require(len(rows) == 1, "invalid manifest payload identity")
        args = argparse.Namespace(decoder=decoder, key_id="rel01-b-qual", hardware="brick-ab-v1",
                                  state_compat="rel01-b-qual-v1", boot_profile=boot, release_id=release,
                                  version=version, payload_id=rows[0].decode("ascii"))
        inventory = {}
        expected, _ = manifest_for(root, args, public, inventory_result=inventory)
        require(supplied == expected, "unsigned manifest does not match measured root and release policy")
        return inventory, rows[0].decode("ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    diff = sub.add_parser("compare")
    for path in ("baseline", "candidate", "decoder", "public"):
        diff.add_argument(path, type=Path)
    for value in ("boot", "release", "version"):
        diff.add_argument(value)
    signed = sub.add_parser("signed-manifest")
    signed.add_argument("package", type=Path)
    signed.add_argument("approved", type=Path)
    args = parser.parse_args()
    try:
        if args.mode == "signed-manifest":
            with gzip.open(args.package, "rb") as package:
                require(pull_entry(package, b"manifest", 4096) == args.approved.read_bytes(),
                        "signed manifest differs from approved manifest")
            print("signed_manifest=approved-bytes")
            return
        public = raw_public(args.public)
        old, old_id = inspect(args.baseline / "candidate.squashfs", args.baseline / "unsigned-manifest",
                              args.decoder, public, "r0000000002-rel01-d-theme-fixes",
                              "2.2.0-rel01-d-theme-fixes", args.boot)
        new, new_id = inspect(args.candidate / "candidate.squashfs", args.candidate / "unsigned-manifest",
                              args.decoder, public, args.release, args.version, args.boot)
        compare(old, new)
        print(f"filesystem_entries={len(new)}\nbaseline_payload_id={old_id}\npayload_id={new_id}")
        print("changed_files=VERSION,PAYLOAD-ID,update-policy")
        print("other_files_and_metadata=identical")
        print("xattrs=absent-in-both")
    except (EOFError, OSError, ValueError) as error:
        parser.exit(1, f"REL01-E1: {error}\n")


if __name__ == "__main__":
    main()
