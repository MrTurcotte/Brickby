#!/usr/bin/env python3
"""Test Brickby build-time identity using synthetic roots."""

from pathlib import Path
import os
import subprocess
import tempfile

BOARD = Path(__file__).resolve().parent.parent
source = (BOARD / "post-build.sh").read_text()

start = "# Brickby identity:"
end = "# When this system was built,"

assert source.count(start) == 1
assert source.count(end) == 1

branding = (
    "set -eu\n# "
    + source.split(start, 1)[1].split(end, 1)[0]
)

BASE = (
    "NAME=Buildroot\n"
    "VERSION=2026.02.3\n"
    "ID=buildroot\n"
    "VERSION_ID=2026.02.3\n"
    'PRETTY_NAME="Buildroot 2026.02.3"\n'
)

passed = 0

def check(
    name,
    content=BASE,
    expected=None,
    repeat=False,
    modify=lambda root: None,
    error=None,
):
    global passed

    with tempfile.TemporaryDirectory(
        prefix="brickby-identity-test-"
    ) as tmp:
        root = Path(tmp)

        (root / "usr/lib").mkdir(parents=True)
        (root / "etc").mkdir()

        canonical = root / "usr/lib/os-release"
        canonical.write_text(content)
        canonical.chmod(0o644)

        link = root / "etc/os-release"
        link.symlink_to("../usr/lib/os-release")

        modify(root)

        env = os.environ.copy()
        env["TARGET_DIR"] = str(root)

        for _ in range(2 if repeat else 1):
            result = subprocess.run(
                ["sh", "-c", branding],
                env=env,
                capture_output=True,
                text=True,
            )

            if error is not None:
                assert result.returncode != 0, name
                assert error in result.stderr, (
                    name, result.stderr
                )
                continue

            assert result.returncode == 0, (
                name, result.stderr
            )

            wanted = (
                expected if expected is not None
                else BASE + "OS_NAME=Brickby\n"
            )

            assert canonical.read_text() == wanted, name
            assert link.read_text() == wanted, name
            assert link.is_symlink(), name
            assert canonical.stat().st_mode & 0o777 == 0o644

        assert not list(
            canonical.parent.glob("os-release.*")
        ), name

        passed += 1
        print("PASS:", name)

check("Fresh Buildroot identity branded")

check(
    "Existing ChaOS identity replaced",
    content=BASE + "OS_NAME=ChaOS\n",
)

check(
    "Duplicate identity fields normalized",
    content=BASE + "OS_NAME=ChaOS\nOS_NAME=TortOS\n",
)

check(
    "Repeated branding is idempotent",
    repeat=True,
)

check(
    "Missing trailing newline normalized",
    content=BASE.rstrip("\n"),
)

future = BASE.replace("2026.02.3", "2099.01")

check(
    "Future Buildroot version preserved",
    content=future,
    expected=future + "OS_NAME=Brickby\n",
)

check(
    "Missing canonical file rejected",
    modify=lambda r: (r / "usr/lib/os-release").unlink(),
    error="invalid canonical os-release file",
)

def wrong_link(root):
    link = root / "etc/os-release"
    link.unlink()
    link.symlink_to("unexpected")

check(
    "Unexpected os-release link rejected",
    modify=wrong_link,
    error="unexpected os-release link",
)

print(f"PASS: All {passed} OS identity tests")
print("No physical operating system files modified.")
