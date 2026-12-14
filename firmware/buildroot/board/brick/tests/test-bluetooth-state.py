#!/usr/bin/env python3
"""Regression tests for Bluetooth persistent storage initialization."""

from pathlib import Path
import os
import shlex
import subprocess
import tempfile

BOARD = Path(__file__).resolve().parent.parent
SCRIPT = BOARD / "rootfs-overlay/etc/init.d/bluetooth"

source = SCRIPT.read_text()

assert source.count("\nstate() {\n") == 1

function = "state() {\n" + source.split(
    "\nstate() {\n", 1
)[1].split("\n}\n", 1)[0] + "\n}\n"

assert function.count("/etc/init.d/brickby-state") == 1
assert function.count("/dev/kmsg") == 1

passed = 0

with tempfile.TemporaryDirectory(
    prefix="brickby-bluetooth-test-"
) as tmp:
    work = Path(tmp)

    native = work / "native-state"
    calls = work / "calls"
    log = work / "kmsg"

    native.write_text(
        '#!/bin/sh\n'
        'printf "%s\\n" "$*" >> "$CALLS"\n'
        'exit "$NATIVE_RC"\n'
    )
    native.chmod(0o755)

    function = function.replace(
        "/etc/init.d/brickby-state",
        shlex.quote(str(native)),
    ).replace(
        "/dev/kmsg",
        shlex.quote(str(log)),
    )

    def check(
        name,
        prepare,
        verify,
        native_rc=0,
        expected=0,
        repeat=False,
    ):
        global passed

        state = work / f"state-{passed}"
        state.mkdir()

        calls.write_text("")
        log.write_text("")

        prepare(state)

        env = os.environ.copy()
        env.update(
            STATE=str(state),
            CALLS=str(calls),
            NATIVE_RC=str(native_rc),
        )

        count = 2 if repeat else 1

        for _ in range(count):
            result = subprocess.run(
                ["sh", "-c", function + "\nstate\n"],
                env=env,
                capture_output=True,
                text=True,
            )

            assert result.returncode == expected, (
                name,
                result.returncode,
                result.stderr,
            )

        assert calls.read_text().splitlines() == (
            ["start"] * count
        ), name

        verify(state)

        if expected:
            assert "persistent storage unavailable" in (
                log.read_text()
            ), name

        passed += 1
        print("PASS:", name)

    def directories_exist(state):
        assert (state / "bluetooth").is_dir()
        assert (state / "bluealsa").is_dir()

    def directories_absent(state):
        assert not (state / "bluetooth").exists()
        assert not (state / "bluealsa").exists()

    check(
        "Already-mounted fresh state initializes directories",
        lambda s: None,
        directories_exist,
    )

    check(
        "Existing directories accepted",
        directories_exist_prepare := lambda s: [
            (s / name).mkdir()
            for name in ("bluetooth", "bluealsa")
        ],
        directories_exist,
    )

    check(
        "Partially initialized state completed",
        lambda s: (s / "bluetooth").mkdir(),
        directories_exist,
    )

    check(
        "Repeated initialization is idempotent",
        lambda s: None,
        directories_exist,
        repeat=True,
    )

    def prepare_existing_data(state):
        directories_exist_prepare(state)

        (state / "bluetooth/pairing").write_text(
            "SYNTHETIC PAIRING"
        )
        (state / "bluealsa/volume").write_text("75")

    def verify_existing_data(state):
        directories_exist(state)

        assert (
            state / "bluetooth/pairing"
        ).read_text() == "SYNTHETIC PAIRING"

        assert (
            state / "bluealsa/volume"
        ).read_text() == "75"

    check(
        "Existing pairing and volume data preserved",
        prepare_existing_data,
        verify_existing_data,
        repeat=True,
    )

    check(
        "Unavailable native state rejected",
        lambda s: None,
        directories_absent,
        native_rc=1,
        expected=1,
    )

    check(
        "Failed native validation cannot be bypassed",
        prepare_existing_data,
        verify_existing_data,
        native_rc=1,
        expected=1,
    )

    def collision(state):
        (state / "bluetooth").write_text(
            "SYNTHETIC COLLISION"
        )

    def verify_collision(state):
        assert (
            state / "bluetooth"
        ).read_text() == "SYNTHETIC COLLISION"

    check(
        "Directory creation failure reported",
        collision,
        verify_collision,
        expected=1,
    )

print(f"PASS: All {passed} Bluetooth state tests")
print("No physical Bluetooth or storage access performed.")
