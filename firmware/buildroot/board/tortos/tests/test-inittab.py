#!/usr/bin/env python3
"""Check the Pixel 2 inittab without running any of its actions."""

from pathlib import Path

inittab = Path(__file__).resolve().parents[1] / "rootfs-overlay/etc/inittab"
entries = [
    line.split(":", 3)
    for line in inittab.read_text().splitlines()
    if line.strip() and not line.lstrip().startswith("#")
]
shutdown = [entry[3] for entry in entries if entry[2] == "shutdown"]

assert shutdown == [
    "/etc/init.d/tortos stop",
    "/etc/init.d/rcK",
    "/bin/kill -TERM -1",
    "/bin/usleep 200000",
    "/etc/init.d/datapart stop",
    "/bin/umount -a -r",
], shutdown
assert all(entry[2] != "restart" for entry in entries)
print("PASS: Pixel 2 keeps all six ordered shutdown actions after updater retirement")
