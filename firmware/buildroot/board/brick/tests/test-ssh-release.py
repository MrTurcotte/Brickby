#!/usr/bin/env python3
"""Test SSH release safeguards with synthetic build directories."""

from pathlib import Path
import os
import subprocess
import tempfile

BOARD = Path(__file__).resolve().parent.parent
REPO = BOARD.parents[2]

release = (REPO / "scripts/release.sh").read_text()
postbuild = (BOARD / "post-build.sh").read_text()

# Execute only the actual credential-validation section,
# never the full release script.
start = "# Checked, not trusted:"
end = 'if [ "$DEVICE" = pixel2 ]; then'

assert release.count(start) == 1
validation = release.split(start, 1)[1]
assert end in validation
validation = validation.split(end, 1)[0]
validation = "set -eu\n# " + start + validation

# Execute only the actual credential cleanup section.
marker = "# TortOS's version, as a number,"
assert postbuild.count(marker) == 1
cleanup = postbuild.split(marker, 1)[0]

passed = 0

def put(root, name, content="SYNTHETIC TEST DATA\n"):
    path = root / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content)
    return path

def fixture(output):
    root = output / "target"

    (root / "var/lib/state").mkdir(parents=True)
    (root / "usr/share/tortos/card/ChaOS").mkdir(parents=True)
    (root / "root").mkdir()

    service = put(
        root,
        "etc/init.d/brickby-ssh",
        "#!/bin/sh\nexit 0\n",
    )
    service.chmod(0o755)

    put(
        root,
        "etc/inittab",
        "::sysinit:/etc/init.d/brickby-ssh boot\n",
    )

    return root

def check(name, modify, error=None, device="brick"):
    global passed

    with tempfile.TemporaryDirectory(
        prefix="brickby-release-test-"
    ) as tmp:
        output = Path(tmp)
        root = fixture(output)
        modify(root)

        env = os.environ.copy()
        env.update(OUTPUT=str(output), DEVICE=device)

        result = subprocess.run(
            ["sh", "-c", validation],
            env=env,
            capture_output=True,
            text=True,
        )

        if error is None:
            assert result.returncode == 0, (
                name, result.stderr
            )
        else:
            assert result.returncode == 1, (
                name, result.returncode, result.stderr
            )
            assert error in result.stderr, (
                name, result.stderr
            )

        passed += 1
        print("PASS:", name)

check("Clean Brick release accepted", lambda r: None)

check(
    "Embedded authorized keys rejected",
    lambda r: put(r, "root/.ssh/authorized_keys"),
    "/root/.ssh is in the image",
)

check(
    "Dangling credential symlink rejected",
    lambda r: (r / "root/.ssh").symlink_to("missing"),
    "unexpected SSH credential directory",
)

check(
    "Legacy Dropbear startup rejected",
    lambda r: put(r, "etc/init.d/S50dropbear"),
    "dropbear's start script is in the image",
)

check(
    "Dangling legacy startup symlink rejected",
    lambda r: (
        r / "etc/init.d/S50dropbear"
    ).symlink_to("missing"),
    "legacy SSH startup remains",
)

check(
    "Persistent authorized keys rejected",
    lambda r: put(
        r, "var/lib/state/brickby-ssh/authorized_keys"
    ),
    "persistent state is not empty",
)

check(
    "Persistent host key rejected",
    lambda r: put(
        r, "var/lib/state/brickby-ssh/dropbear_ed25519_host_key"
    ),
    "persistent state is not empty",
)

check(
    "Missing persistent state mount point rejected",
    lambda r: (r / "var/lib/state").rmdir(),
    "invalid persistent state mount point",
)

def symlink_state(root):
    state = root / "var/lib/state"
    state.rmdir()
    state.symlink_to("missing")

check(
    "Symlinked persistent state mount point rejected",
    symlink_state,
    "invalid persistent state mount point",
)

check(
    "Seeded SSH boot preference rejected",
    lambda r: put(
        r, "usr/share/tortos/card/ChaOS/ssh.enabled"
    ),
    "SSH enabled in seeded card",
)

check(
    "Nested SSH boot preference rejected",
    lambda r: put(
        r, "usr/share/tortos/card/extra/ssh.enabled"
    ),
    "SSH enabled in seeded card",
)

check(
    "Missing Brickby service rejected",
    lambda r: (r / "etc/init.d/brickby-ssh").unlink(),
    "Brickby SSH service missing",
)

check(
    "Nonexecutable Brickby service rejected",
    lambda r: (r / "etc/init.d/brickby-ssh").chmod(0o644),
    "Brickby SSH service missing",
)

check(
    "Missing SSH boot hook rejected",
    lambda r: put(r, "etc/inittab", "# empty\n"),
    "Brickby SSH boot hook missing",
)

check(
    "Pixel 2 unaffected by Brick-specific checks",
    lambda r: (r / "etc/init.d/brickby-ssh").unlink(),
    device="pixel2",
)

# Test removal of synthetic upstream credentials from both
# development and release builds.
for mode in ("0", "1"):
    with tempfile.TemporaryDirectory(
        prefix="brickby-cleanup-test-"
    ) as tmp:
        root = fixture(Path(tmp))

        put(root, "root/.ssh/authorized_keys")
        put(root, "root/.ssh/fake_host_key")
        put(root, "etc/init.d/S50dropbear")
        sentinel = put(root, "root/unrelated-file")

        env = os.environ.copy()
        env.update(
            TARGET_DIR=str(root),
            PLASTRON_RELEASE=mode,
        )

        result = subprocess.run(
            ["sh", "-c", cleanup],
            env=env,
            capture_output=True,
            text=True,
        )

        assert result.returncode == 0, result.stderr
        assert not (root / "root/.ssh").exists()
        assert not (root / "etc/init.d/S50dropbear").exists()
        assert (root / "etc/init.d/brickby-ssh").exists()
        assert sentinel.exists()

        passed += 1
        print("PASS: Credential cleanup, release =", mode)

print(f"PASS: All {passed} SSH release safety tests")
print("No actual credentials or device files accessed.")
