#!/usr/bin/env python3
"""REL01-E1 preparation, approval and signing boundaries exercised offline."""

import argparse
import hashlib
import os
from pathlib import Path
import re
import runpy
import shutil
import stat
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parents[1]
ROOT = HERE.parents[1]
RUNNER = HERE / "prepare-recovery.sh"
RECOVERY = runpy.run_path(str(HERE / "prepare-recovery.py"))
B2_PACKAGE = "brick-ab-v1-r0000000002-rel01-d-theme-fixes.bbup"

DOCKER = r'''#!/usr/bin/env bash
set -euo pipefail
case "$1:$2" in
    image:inspect) printf '%s\n' "${!#}"; exit ;;
    volume:inspect) [[ $3 == brickby-permanent-build.gUJwGTTD ]]; exit ;;
    run:--rm) ;;
    *) exit 90 ;;
esac
arg() { printf '%s\n' "$@" | grep -Fxq -- "$wanted"; }
for wanted in --network=none --pull=never 'type=volume,src=brickby-permanent-build.gUJwGTTD,dst=/work,readonly,volume-nocopy'; do
    arg "$@"
done
inside=$(printf '%s\n' "$@" | sed -n 's/^--inside-//p')
out=$(printf '%s\n' "$@" | sed -n 's|^type=bind,src=\(.*\),dst=/qualification$|\1|p')
case "$inside" in
    prepare|check)
        if printf '%s\n' "$@" | grep -Fq qualification-private.pem; then exit 91; fi
        ;;
    sign)
        wanted="type=bind,src=$AUTHORITY/qualification-private.pem,dst=/qualification-private.pem,readonly"
        arg "$@"
        [[ -f $TRACE.claim ]]
        ;;
    *) exit 92 ;;
esac
printf '%s\n' "$inside" >> "$TRACE"
cd "$out"
if [[ $inside == check && ${REFUSE_CHECK:-} == yes ]]; then
    echo 'fixture compares as incompatible' >&2
    echo release-inputs > phase
    echo '19 restored' > container-result
    exit 19
fi
if [[ $inside == prepare ]]; then
    mkdir work prepared
    echo root > prepared/candidate.squashfs
    echo manifest > prepared/unsigned-manifest
    echo identical > root-comparison.txt
    echo approved > boot-profile.txt
    sha256sum prepared/candidate.squashfs prepared/unsigned-manifest root-comparison.txt > prepared.sha256
elif [[ $inside == sign ]]; then
    seq=${@: -2:1}
    case "$seq" in 3) name=interrupted;; 4) name=failed-trial;; 5) name=recovered-update;; esac
    package="brick-ab-v1-r000000000$seq-rel01-e1-$name.bbup"
    echo signed-fixture > "$package"
    for file in verified-package.txt signed-manifest.txt negative-results.txt; do
        echo verified > "$file"
    done
    sha256sum prepared/candidate.squashfs prepared/unsigned-manifest root-comparison.txt "$package" > SHA256SUMS
fi
echo 'PRIVATE-FIXTURE' >&2
echo complete > phase
echo '0 restored' > container-result
'''
LEDGER = '''#!/usr/bin/env bash
set -euo pipefail
[[ $1 == -I && $2 == -B && $3 == */rel01-d.py ]]
case "$4" in
check-claim) [[ ! -e $TRACE.claim ]];;
claim) printf 'claim\\n' >> "$TRACE"; printf '%s\\n' "$*" > "$TRACE.claim";;
*) exit 93;;
esac
'''
GIBLETS = '''#!/bin/sh
set -eu
test "$1" = pack
cd "$2"
sha256sum --strict --check SHA256SUMS
test -z "$(grep -l PRIVATE-FIXTURE ./*.txt || :)"
'''


class RecoveryPackaging(unittest.TestCase):
    def test_comparison_preserves_entire_inventory_and_metadata(self):
        identity_paths = RECOVERY["IDENTITY_PATHS"]
        def file(path, digest):
            return (stat.S_IFREG | 0o644, 0, 0, 123, b"size"), (path,), digest
        old = {name: file(name, b"before") for name in identity_paths}
        new = {name: file(name, b"after") for name in identity_paths}
        protected = (b"usr/bin/splash", b"usr/share/tortos/card/Brickby/res/web/mark.svg")
        for name in protected:
            old[name] = new[name] = file(name, b"identical")
        RECOVERY["compare"](old, new)
        path = next(iter(identity_paths))
        for inventory in (
            new | {protected[0]: file(protected[0], b"modified")},
            new | {protected[1]: file(protected[1], b"modified")},
            new | {b"extra": file(b"extra", b"modified")},
            new | {path: (new[path][0], (path, protected[0]), b"after")},
            new | {path: ((stat.S_IFREG | 0o755, 0, 0, 123, b"size"), (path,), b"after")},
            new | {path: old[path]},
        ):
            with self.subTest(inventory=inventory), self.assertRaises(ValueError):
                RECOVERY["compare"](old, inventory)

    def test_measured_metadata_only_squashfs_fixture(self):
        decoder = shutil.which("unsquashfs")
        encoder = shutil.which("mksquashfs")
        if not decoder or not encoder:
            self.skipTest("SquashFS host tools unavailable")
        options = subprocess.run([decoder, "-help"], capture_output=True).stdout
        if b"-pf-binary-v1" not in options:
            self.skipTest("canonical binary inventory extension unavailable")
        make_tree = runpy.run_path(str(ROOT / "firmware/buildroot/board/brick/tests/test-ab-image.py"))
        from payload_identity import tree_identity

        with tempfile.TemporaryDirectory(prefix="recovery-root-fixture-") as work:
            tree = Path(work) / "input"
            make_tree["make_root_tree"](tree)
            app = tree / "usr/share/tortos/card/Brickby"
            policy = tree / "usr/share/brickby/update-policy"
            policy.parent.mkdir()
            public = b"x" * 32
            boot = "a" * 64

            def fixture(order, label, xattr=False):
                tag = f"r{order:010d}-{label}"
                version = f"2.2.0-{label}"
                if policy.exists():
                    policy.chmod(0o644)
                policy.write_text(f"BBTRUST2\nkey=rel01-b-qual\npublic={public.hex()}\n"
                                  f"state=rel01-b-qual-v1\norder={order:010d}\n")
                policy.chmod(0o444)
                (app / "VERSION").write_text(version + "\n")
                (app / "VERSION").chmod(0o644)
                marker = tree_identity(app)
                (app / "PAYLOAD-ID").write_bytes(marker)
                image = Path(work) / f"{label}.squashfs"
                manifest = Path(work) / f"{label}.manifest"
                if xattr:
                    os.setxattr(app / "VERSION", "user.fixture", b"unexpected")
                subprocess.run([encoder, tree, image, "-quiet", "-no-progress", "-processors", "1",
                                "-all-root", "-all-time", "1791936000", "-mkfs-time", "1791936000",
                                "-comp", "lz4", "-Xhc", "-b", "131072"], check=True)
                info = argparse.Namespace(decoder=Path(decoder), key_id="rel01-b-qual", hardware="brick-ab-v1",
                                          state_compat="rel01-b-qual-v1", boot_profile=boot,
                                          release_id=tag, version=version, payload_id=marker.decode().strip())
                with RECOVERY["sealed_root"](image) as root:
                    raw, _ = RECOVERY["manifest_for"](root, info, public)
                manifest.write_bytes(raw)
                return image, manifest, Path(decoder), public, tag, version, boot

            old, _ = RECOVERY["inspect"](*fixture(2, "rel01-d-theme-fixes"))
            new, _ = RECOVERY["inspect"](*fixture(3, "rel01-e1-interrupted"))
            RECOVERY["compare"](old, new)
            (app / "brickby.elf").write_bytes((app / "brickby.elf").read_bytes() + b"extra bytes")
            changed, _ = RECOVERY["inspect"](*fixture(4, "modified-program"))
            with self.assertRaisesRegex(ValueError, "brickby.elf"):
                RECOVERY["compare"](old, changed)
            with self.assertRaisesRegex(ValueError, "xattrs"):
                RECOVERY["inspect"](*fixture(5, "unexpected-xattr", xattr=True))

    def test_output_modes_and_offline_authorization_order(self):
        with tempfile.TemporaryDirectory(prefix="recover-package-fixture-") as scratch:
            tmp = Path(scratch)
            repo = tmp / "repo"
            tool = repo / "tools/qualification"
            lib = repo / "tools/lib"
            volume = tmp / "d2"
            artifact = volume / "development/.brick-sdcard-builds/generation-fa69e2c1cddd436493a12e2efe8fe551"
            authority = tmp / "authority"
            bins = tmp / "bin"
            for directory in (artifact, volume / "package/prepared", authority, bins, tool, lib):
                directory.mkdir(parents=True, exist_ok=True)
            authority.chmod(0o700)
            for name in ("qualification-release.sh", "giblets-evidence.sh"):
                shutil.copyfile(ROOT / "tools/lib" / name, lib / name)
            runner = tool / RUNNER.name
            script = RUNNER.read_text()
            fixtures = {
                "manifest_sha": artifact / "manifest.json",
                "development_sha": artifact / "sdcard.img",
                "b2_root_sha": volume / "package/prepared/candidate.squashfs",
                "b2_manifest_sha": volume / "package/prepared/unsigned-manifest",
                "b2_package_sha": volume / "package" / B2_PACKAGE,
                "public_sha": authority / "qualification-public.pem",
                "sdk_receipt_sha": authority / "sdk-tools.txt",
            }
            # Substitute only the fixed preflight digests for this synthetic
            # checkout. Run the unmodified approval/ownership/GIBLETS logic.
            for pin, path in fixtures.items():
                value = (pin + "\n").encode()
                path.write_bytes(value)
                script, count = re.subn(rf"(?m)^{pin}=[a-f0-9]{{64}}$",
                                        f"{pin}={hashlib.sha256(value).hexdigest()}", script)
                self.assertEqual(count, 1)
            runner.write_text(script)
            runner.chmod(0o755)
            private = authority / "qualification-private.pem"
            for name, script in (("docker", DOCKER), ("python3", LEDGER), ("giblets", GIBLETS)):
                exe = bins / name
                exe.write_text(script)
                exe.chmod(0o755)
            trace = tmp / "trace"
            env = os.environ | {"PATH": f"{bins}:{os.environ['PATH']}", "TRACE": str(trace),
                                "AUTHORITY": str(authority), "BRICKBY_GIBLETS": str(bins / "giblets"),
                                "BRICKBY_EVIDENCE_ROOT": str(tmp / "evidence")}
            out = tmp / "output"

            def run(mode, *extra, **more_env):
                return subprocess.run([runner, mode, "4", volume, authority, out, *extra],
                                      env=env | more_env, capture_output=True, text=True, timeout=15)

            result = run("--prepare")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertFalse(private.exists(), "fixture preparation must work without any private key")
            self.assertEqual(trace.read_text(), "prepare\n")
            receipt = hashlib.sha256((out / "prepared.sha256").read_bytes()).hexdigest()
            self.assertIn(f"prepared_receipt_sha256={receipt}", result.stdout)
            self.assertNotEqual(run("--prepare").returncode, 0)
            self.assertNotEqual(run("--sign", "a" * 64).returncode, 0)
            self.assertEqual(trace.read_text(), "prepare\n")

            private.write_text("PRIVATE-FIXTURE")
            private.chmod(0o600)
            result = run("--sign", receipt, REFUSE_CHECK="yes")
            self.assertEqual(result.returncode, 19, result.stderr)
            self.assertFalse((tmp / "trace.claim").exists())
            self.assertEqual(trace.read_text(), "prepare\ncheck\n")

            result = run("--sign", receipt)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(trace.read_text(), "prepare\ncheck\ncheck\nclaim\nsign\n")
            self.assertIn("r0000000004-rel01-e1-failed-trial.bbup", result.stdout)
            self.assertEqual(len(list(out.glob("check.*.log"))), 2)
            self.assertNotEqual(run("--sign", receipt).returncode, 0)
            self.assertEqual(trace.read_text(), "prepare\ncheck\ncheck\nclaim\nsign\n")
            for evidence in (tmp / "evidence").glob("*/*.txt"):
                self.assertNotIn("PRIVATE-FIXTURE", evidence.read_text())


if __name__ == "__main__":
    unittest.main(verbosity=2)
