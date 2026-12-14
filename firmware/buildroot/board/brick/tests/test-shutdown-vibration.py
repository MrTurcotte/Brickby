#!/usr/bin/env python3
"""Regression tests for Brickby shutdown storage safety.

Uses synthetic sysfs and mountinfo fixtures.
Never executes shutdown or accesses physical GPIO.
"""

from pathlib import Path
import subprocess
import tempfile

BOARD = Path(__file__).resolve().parent.parent
SCRIPT = (
    BOARD / "rootfs-overlay/etc/init.d/"
    "brickby-shutdown-vibration"
)

source = SCRIPT.read_text()

# Include only function definitions. Never invoke main().
assert source.count("\nmain() {") == 1
functions = source.split("\nmain() {", 1)[0]

passed = 0

with tempfile.TemporaryDirectory(
    prefix="brickby-shutdown-test-"
) as tmp:
    work = Path(tmp)
    block = work / "block"
    table = work / "mountinfo"

    block.mkdir()

    labels = {
        1: "plastron-boot",
        2: "plastron-root",
        3: "plastron-root-b",
        4: "plastron-state",
        5: "tortos",
    }

    for n in range(6):
        name = "mmcblk0" if n == 0 else f"mmcblk0p{n}"
        node = block / name
        node.mkdir()
        (node / "dev").write_text(f"179:{n}\n")

        if n:
            (node / "uevent").write_text(
                f"PARTNAME={labels[n]}\n"
            )

    def check(name, contents, expected):
        global passed

        table.write_text(contents)

        result = subprocess.run(
            [
                "sh",
                "-c",
                functions + '\ncard_is_quiet "$1" "$2"\n',
                "test",
                str(table),
                str(block),
            ],
            capture_output=True,
            text=True,
        )

        wanted = 0 if expected else 1

        assert result.returncode == wanted, (
            f"{name}: expected status {wanted}, "
            f"got {result.returncode}\n{result.stderr}"
        )

        passed += 1
        print("PASS:", name)

    def mount(n, path, fs, mode="rw"):
        return (
            f"30 20 179:{n} / {path} {mode} - "
            f"{fs} /dev/mmcblk0p{n} {mode}\n"
        )

    a = "20 1 179:2 / / ro - squashfs /dev/mmcblk0p2 ro\n"
    b = "20 1 179:3 / / ro - squashfs /dev/mmcblk0p3 ro\n"
    proc = "21 20 0:5 / /proc rw - proc proc rw\n"

    cases = [
        ("Quiet slot A", a + proc, True),
        ("Quiet slot B", b + proc, True),

        ("A with games mounted",
         a + mount(5, "/mnt/SDCARD", "exfat"), False),

        ("B with games mounted",
         b + mount(5, "/mnt/SDCARD", "exfat"), False),

        ("A with state mounted",
         a + mount(4, "/var/lib/state", "ext4"), False),

        ("B with state mounted",
         b + mount(4, "/var/lib/state", "ext4"), False),

        ("Boot partition mounted",
         b + mount(1, "/boot", "vfat"), False),

        ("A with inactive root mounted",
         a + mount(3, "/tmp/other", "squashfs", "ro"), False),

        ("B with inactive root mounted",
         b + mount(2, "/tmp/other", "squashfs", "ro"), False),

        ("Writable root",
         b.replace("/ / ro ", "/ / rw "), False),

        ("Unexpected root filesystem",
         b.replace("- squashfs ", "- ext4 "), False),

        ("Missing root", proc, False),

        ("Duplicate root", b + b, False),

        ("Wrong root partition",
         mount(4, "/", "ext4", "ro"), False),

        ("Root device alias",
         b.replace("/dev/mmcblk0p3", "/dev/root") + proc,
         True),

        ("Games device alias",
         b + mount(5, "/mnt/SDCARD", "exfat").replace(
             "/dev/mmcblk0p5", "/dev/card"
         ), False),

        ("Root is a filesystem subtree",
         b.replace("179:3 / /", "179:3 /subtree /"),
         False),

        ("Additional read-only mount of active root",
         b + mount(3, "/tmp/root", "squashfs", "ro"),
         False),

        ("Unrelated RAM filesystem",
         b + "31 20 0:8 / /tmp rw - tmpfs tmpfs rw\n",
         True),

        ("Unexpected root overmount",
         b + "31 20 0:8 / / rw - tmpfs tmpfs rw\n",
         False),
    ]

    for name, contents, expected in cases:
        check(name, contents, expected)

    # Legacy layout: partition 3 is state, not slot B.
    (block / "mmcblk0p3/uevent").write_text(
        "PARTNAME=plastron-state\n"
    )

    check("Legacy slot A accepted", a + proc, True)
    check("Legacy state rejected as root", b + proc, False)

    # Reject missing or unrecognized root identity.
    (block / "mmcblk0p2/uevent").write_text(
        "PARTNAME=unexpected\n"
    )

    check("Unknown root identity", a + proc, False)

    (block / "mmcblk0p2/uevent").write_text(
        "PARTNAME=plastron-root\n"
    )

    (block / "mmcblk0p4/dev").unlink()

    check("Missing partition metadata", a + proc, False)

print(f"PASS: All {passed} shutdown safety tests")
print("No physical storage or motor access performed.")
