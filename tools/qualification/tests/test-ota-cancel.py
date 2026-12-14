#!/usr/bin/env python3
"""Run the complete remote install/cancel shell with an owned native-like child."""

import base64
from contextlib import redirect_stdout
import hashlib
import io
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ota = runpy.run_path(str(HERE.parent / "install-ota.py"))
BOOT = "00000000-0000-0000-0000-000000000001"
STATE = b"BBAB1\n000000005\nB\n-\nstable\nnone\n-\n"
PACKAGE = b"fixture package"
DIGEST = hashlib.sha256(PACKAGE).hexdigest()
INVALID = b"BBINV1 invalid\n"

# This wrapper reads the real child's start tick and PPID. Negative controls
# perturb only the values returned to the unmodified production parser.
CAT = '''#!/usr/bin/env python3
import os, sys
from pathlib import Path
name = sys.argv[1]
data = Path(name).read_bytes()
if name.startswith("/proc/") and name.endswith("/stat"):
    marker = Path("first-stat")
    first = not marker.exists()
    marker.touch()
    head, tail = data.rsplit(b") ", 1)
    fields = tail.split()
    scenario = os.environ["SCENARIO"]
    if scenario == "parent":
        fields[1] = b"1"
    if scenario in ("changed-tick", "non-numeric-tick") and not first:
        fields[19] = str(int(fields[19]) + 1).encode() if scenario == "changed-tick" else b"x"
    data = head + b") " + b" ".join(fields) + b"\\n"
sys.stdout.buffer.write(data)
'''

READLINK = '''#!/bin/sh
case "$SCENARIO:$1" in
    executable:/proc/*/exe) printf 'unexpected executable\\n';;
    *) exec /usr/bin/readlink "$@";;
esac
'''

SIGNAL_PROBE = '''
kill() {
    printf '%s %s\\n' "$1" "$2" >> signal-calls
    [ "$SCENARIO" != missed ] || return 1
    command kill "$@"
}
'''


class Cancellation(unittest.TestCase):
    def test_remote_shell_signal_and_negative_controls(self):
        busybox = shutil.which("busybox")
        shell = [busybox, "ash"] if busybox else ["bash"]
        with tempfile.TemporaryDirectory(prefix="rel01-e1-cancel-") as scratch:
            work = Path(scratch)
            fixture = work / "native"
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            HERE / "cancel-native-fixture.c", "-o", fixture], check=True)
            for scenario in ("accepted", "executable", "parent", "changed-tick", "non-numeric-tick",
                             "missing-marker", "wrong-marker", "symlink-marker", "state-changed",
                             "only-full-progress", "missed"):
                with self.subTest(scenario=scenario):
                    root = work / scenario
                    bin_dir = root / "bin"
                    for directory in (root / "run", root / "app", bin_dir):
                        directory.mkdir(parents=True, exist_ok=True)
                    for name, script in (("cat", CAT), ("readlink", READLINK),
                                         ("id", "#!/bin/sh\nprintf '0\\n'\n")):
                        exe = bin_dir / name
                        exe.write_text(script)
                        exe.chmod(0o755)
                    (root / "state").write_bytes(STATE)
                    (root / "boot").write_text(BOOT + "\n")
                    (root / "meminfo").write_text("MemAvailable: 800000 kB\nSwapTotal: 0 kB\n")
                    (root / "mountinfo").write_text(f"1 0 0:1 / {root}/run rw,nosuid,nodev - tmpfs tmpfs rw\n")
                    (root / "good-root-sentinel").write_text("protected\n")
                    if scenario == "symlink-marker":
                        (root / "marker-source").write_bytes(INVALID)
                        (root / "inventory-A").symlink_to("marker-source")
                    script = ota["INSTALL_REMOTE"]
                    for original, substitute in {
                        "/usr/sbin/brickby-update": fixture,
                        "/proc/sys/kernel/random/boot_id": root / "boot",
                        "/var/lib/state/brickby-ab/ab08-integrated/trial-state": root / "state",
                        "/mnt/SDCARD/.userdata/brickby-app": root / "app",
                        "/mnt/SDCARD/Brickby": root / "legacy",
                        "/proc/meminfo": root / "meminfo", "/proc/self/mountinfo": root / "mountinfo",
                        "/run": root / "run",
                        "PATH=/usr/sbin:/usr/bin:/sbin:/bin": f"PATH={bin_dir}:/usr/bin:/bin",
                    }.items():
                        script = script.replace(original, str(substitute))
                    script = script.replace('[ "$(id -u)"', SIGNAL_PROBE + '\n[ "$(id -u)"', 1)
                    command = [*shell, "-c", script, "fixture", "install-cancel", BOOT,
                               base64.b64encode(STATE).decode(), "2", str(len(PACKAGE)),
                               DIGEST, "r0000000003-fixture", "A"]
                    run = subprocess.run(command, cwd=root, input=PACKAGE, capture_output=True,
                                         env=os.environ | {"SCENARIO": scenario}, timeout=8)
                    pid = (root / "child-pid").read_text().strip()
                    self.assertFalse(Path(f"/proc/{pid}").exists(), "fixture native child still exists")
                    self.assertFalse(list((root / "run").iterdir()), "owned package or FIFO survived")
                    self.assertEqual((root / "good-root-sentinel").read_text(), "protected\n")
                    self.assertIn(b"BBINSTALL1\twriting\t", run.stdout)
                    delivered = scenario == "accepted"
                    attempted = delivered or scenario == "missed"
                    self.assertEqual((root / "terms").read_text(), "1\n" if delivered else "0\n")
                    if attempted:
                        self.assertEqual((root / "signal-calls").read_text(), f"-TERM {pid}\n")
                        expected = b"sent" if delivered else b"missed"
                        self.assertIn(b"QLOTA1\tcancel-signal\t" + expected + b"\n", run.stdout)
                        self.assertEqual((root / "inventory-A").read_bytes(), INVALID)
                    else:
                        self.assertFalse((root / "signal-calls").exists())
                    self.assertEqual(run.returncode, 17 if delivered else 0, run.stderr)
                    with redirect_stdout(io.StringIO()):
                        if delivered:
                            ota["native_report"](run.returncode, run.stdout, DIGEST, "cancelled")
                        else:
                            with self.assertRaises(ota["Failure"]):
                                ota["native_report"](run.returncode, run.stdout, DIGEST, "cancelled")


if __name__ == "__main__":
    unittest.main(verbosity=2)
