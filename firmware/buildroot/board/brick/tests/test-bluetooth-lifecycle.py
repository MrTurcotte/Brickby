#!/usr/bin/env python3
"""Run the real init and publisher scripts under BusyBox ash with fake hardware."""

import argparse
import fcntl
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time

BOARD = Path(__file__).resolve().parent.parent
OVERLAY = BOARD / "rootfs-overlay"
INIT = (OVERLAY / "etc/init.d/bluetooth").read_text()
PUBLISHER = (OVERLAY / "usr/lib/brick/bt-reconnect").read_text()
HEADSET = "AA:BB:CC:DD:EE:FF"
ADAPTER = "01:02:03:04:05:06"
PCM = "bt_AA_BB_CC_DD_EE_FF"

DAEMON = r"""
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static volatile sig_atomic_t stopped;
static void stop(int sig) { (void)sig; stopped = 1; }

int main(int argc, char **argv)
{
    const char *name = strrchr(argv[0], '/') + 1;
    int attach = !strcmp(name, "hciattach");
    const char *hci = getenv("FIX_HCI");
    const char *resist = getenv("FIX_RESIST");
    FILE *log = fopen(getenv("FIX_DAEMONS"), "a");
    if (!log || argc < 1) return 1;
    signal(SIGTERM, strcmp(name, resist) ? stop : SIG_IGN);
    fprintf(log, "%s %ld\n", name, (long)getpid());
    if (fclose(log)) return 1;
    if (attach && mkdir(hci, 0700)) return 1;
    while (!stopped) sleep(1);
    if (attach && rmdir(hci)) return 1;
    return 0;
}
"""

COMMAND = r"""#!/bin/sh
name=${0##*/}
printf '%s %s\n' "$name" "$*" >> "$FIX_COMMANDS"
case "$name $*" in
    "hciconfig hci0 up") : ;;
    "hciconfig hci0")
        [ -d "$FIX_HCI" ] && echo 'BD Address: 01:02:03:04:05:06' ;;
    "hcitool con")
        [ ! -f "$FIX_CONNECTED" ] || echo '  > ACL AA:BB:CC:DD:EE:FF handle 47 state 1' ;;
    "bluetoothctl show")
        [ ! -f "$FIX_START_GATE" ] || /bin/sleep 0.3
        [ -d "$FIX_HCI" ] && echo 'Powered: yes' ;;
    "bluetoothctl power on") : ;;
    "bluetoothctl info "*)
        if [ -f "$FIX_CONNECTED" ]; then echo 'Connected: yes'; else echo 'Connected: no'; fi ;;
    "bluetoothctl connect "*) : ;;
    "bluealsa-cli status") [ ! -f "$FIX_NO_BLUEALSA" ] ;;
    "bluealsa-aplay -l")
        if [ -f "$FIX_LATE" ]; then
            printf '%s\n' "$$" > "$FIX_LATE_PID"
            while [ ! -f "$FIX_REPLY" ]; do /bin/sleep 0.05; done
        fi
        [ ! -f "$FIX_NO_BLUEALSA" ] || exit 1
        if [ -f "$FIX_WRONG_PCM" ]; then
            printf '%s\n' "hci0: $FIX_HEADSET" '  SCO playback' 'hci0: 11:11:11:11:11:11' '  A2DP playback'
        elif [ -f "$FIX_CONNECTED" ]; then
            printf '%s\n' "hci0: $FIX_HEADSET" '  A2DP playback'
        fi ;;
    *) echo "unexpected fixture command: $name $*" >&2; exit 95 ;;
esac
"""

READ_ROUTE = r"""
#include <stdio.h>
#include "bt.h"

int main(int argc, char **argv)
{
    char sink[128], link[32];
    if (argc != 3) return 2;
    if (bt_read_route(argv[1], argv[2], sink, sizeof sink, link, sizeof link)) {
        printf("%s\n%s\n", sink, link);
        return 0;
    }
    return sink[0] || link[0] ? 3 : 1;
}
"""


def wait_until(predicate, seconds=5):
    deadline = time.monotonic() + seconds
    while not predicate():
        if time.monotonic() >= deadline:
            raise AssertionError("timed out waiting for fixture observation")
        time.sleep(0.025)


def start_tick(pid):
    try:
        fields = Path(f"/proc/{pid}/stat").read_text().rsplit(") ", 1)[1].split()
    except FileNotFoundError:
        return None
    return None if fields[0] in ("Z", "X") else fields[19]


class Fixture:
    def __init__(self, work, ash, daemon, alsa, *, resist=""):
        self.path = {}
        for name in (
            "control", "sink", "pass", "hci", "rfkill", "state", "app", "publisher",
            "helper", "modules", "dbus_dir", "bonds", "userdata", "daemons", "commands",
            "connected", "no_bluealsa", "late", "late_pid", "reply", "start_gate",
            "wrong_pcm", "register", "register_seen", "register_reply",
        ):
            self.path[name] = work / name
        for name in ("app", "bonds", "userdata", "state"):
            self.path[name].mkdir()
        self.sink = self.path["sink"]
        self.control = self.path["control"]
        self.bond = self.path["bonds"] / ADAPTER / HEADSET
        self.ash = ash
        self.script = work / "bluetooth"
        fake_bin = work / "bin"
        fake_bin.mkdir()
        self.env = dict(os.environ, PATH=f"{fake_bin}:/usr/bin:/bin")
        self.env.update({f"FIX_{key.upper()}": str(value) for key, value in self.path.items()})
        self.env.update(FIX_RESIST=resist, FIX_HEADSET=HEADSET)
        self.controllers = []
        for command in ("hciconfig", "hcitool", "bluetoothctl", "bluealsa-cli", "bluealsa-aplay"):
            path = fake_bin / command
            path.write_text(COMMAND)
            path.chmod(0o755)
        move = fake_bin / "mv"
        move.write_text("""#!/bin/sh
if [ "$#" -eq 3 ] && [ "$3" = "$FIX_CONTROL/syslog.pid" ] && [ -f "$FIX_REGISTER" ]; then
    : > "$FIX_REGISTER_SEEN"
    while [ ! -f "$FIX_REGISTER_REPLY" ]; do /bin/sleep 0.05; done
fi
exec /usr/bin/mv "$@"
""")
        move.chmod(0o755)
        daemons = {
            "/sbin/syslogd": "syslogd",
            "/usr/bin/hciattach": "hciattach",
            "/usr/bin/dbus-daemon": "dbus-daemon",
            "/usr/libexec/bluetooth/bluetoothd": "bluetoothd",
            "/usr/bin/bluealsa": "bluealsa",
        }
        for program in daemons.values():
            (fake_bin / program).symlink_to(daemon)
        (self.path["app"] / "btplayer").symlink_to(daemon)
        self.path["helper"].write_text("#!/bin/sh\nexit 0\n")
        self.path["helper"].chmod(0o755)
        self.path["rfkill"].write_text("0\n")
        self.path["modules"].write_text("bluetooth 0\nhci_uart 0\nxradio_btlpm 0\nxradio_btfdi 0\n")
        replacements = {
            "/var/run/brickby-bluetooth": "control",
            "/tmp/tortos_btsink": "sink",
            "/tmp/tortos_btpass": "pass",
            "/sys/class/bluetooth/hci0": "hci",
            "/sys/class/rfkill/rfkill0/state": "rfkill",
            "/var/lib/state": "state",
            "/usr/share/tortos/card/Brickby": "app",
            "/usr/lib/brick/bt-reconnect": "publisher",
            "/etc/init.d/brickby-state": "helper",
            "/proc/modules": "modules",
            "/run/dbus": "dbus_dir",
            "/var/lib/bluetooth": "bonds",
        }
        def substitute(script):
            for source, key in replacements.items():
                script = script.replace(source, str(self.path[key]))
            return script
        (self.path["app"] / "bt-alsa.sh").write_text(substitute(alsa))
        source = substitute(INIT)
        for source_path, program in daemons.items():
            source = source.replace(source_path, str(fake_bin / program))
        # The worker uses the same ash as init. The fixture has no host radio
        # commands on PATH, and unexpected module loads cannot reach modprobe.
        (fake_bin / "insmod").write_text("#!/bin/sh\nexit 99\n")
        (fake_bin / "insmod").chmod(0o755)
        ash_link = fake_bin / "ash"
        ash_link.symlink_to(ash)
        source = source.replace("SHELL_EXE=/bin/sh", f"SHELL_EXE={ash_link}")
        self.script.write_text(source)
        self.path["publisher"].write_text(substitute(PUBLISHER))

    def spawn(self, action):
        child = subprocess.Popen(
            [self.ash, "ash", self.script, action, self.path["userdata"]],
            env=self.env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.controllers.append(child)
        return child

    def finish(self, child, expected=0):
        out, err = child.communicate(timeout=22)
        assert child.returncode == expected, (child.args[-2], child.returncode, out, err)
        return out

    def run(self, action, expected=0):
        return self.finish(self.spawn(action), expected)

    def status(self, expected):
        assert self.run("status") == expected + "\n", expected

    def bonded(self):
        self.bond.mkdir(parents=True)
        (self.bond / "info").write_text("Trusted=true\n[LinkKey]\n")
        self.path["connected"].touch()

    def commands(self):
        path = self.path["commands"]
        return path.read_text() if path.exists() else ""

    def daemon_pids(self):
        path = self.path["daemons"]
        return [(name, int(pid)) for name, pid in (line.split() for line in path.read_text().splitlines())] if path.exists() else []

    def lease_is_free(self):
        with (self.control / "publisher.lock").open("rb") as lease:
            try:
                fcntl.flock(lease, fcntl.LOCK_EX | fcntl.LOCK_NB)
                return True
            except BlockingIOError:
                return False

    def assert_off(self):
        self.status("off")
        assert self.lease_is_free() and not self.sink.exists()
        assert all(start_tick(pid) is None for name, pid in self.daemon_pids() if name != "dbus-daemon")
        before = self.commands()
        time.sleep(1.1)
        assert before == self.commands(), "Bluetooth Off still probes hardware"

    def close(self):
        self.path["reply"].touch()
        self.path["register_reply"].touch()
        for child in self.controllers:
            if child.poll() is None:
                child.kill()
                child.communicate(timeout=3)
        # Clean only the fixture executables started by this test.
        for _, pid in self.daemon_pids():
            try:
                if os.path.samefile(f"/proc/{pid}/exe", self.path["app"] / "btplayer"):
                    os.kill(pid, signal.SIGKILL)
            except (FileNotFoundError, ProcessLookupError):
                continue


def delayed_boot(f):
    f.status("idle")
    assert not f.commands()
    f.run("disable")
    f.run("boot-start")
    f.assert_off()
    assert not f.daemon_pids()


def concurrent_boot_and_runtime(f):
    f.path["start_gate"].touch()
    boot = f.spawn("boot-start")
    wait_until(lambda: "bluetoothctl show" in f.commands(), 8)
    f.status("starting")
    explicit = f.spawn("stop")
    f.finish(boot)
    f.finish(explicit)
    f.run("boot-start")
    f.assert_off()
    assert sum(n == "hciattach" for n, _ in f.daemon_pids()) == 1


def enabled_and_repeated(f):
    one = f.spawn("enable")
    two = f.spawn("start")
    f.finish(one)
    f.finish(two)
    f.run("boot-start")
    f.status("on")
    assert len(f.daemon_pids()) == 6
    assert not f.lease_is_free() and not f.sink.exists()
    assert (f.path["userdata"] / ".asoundrc").read_bytes() == b""
    f.run("stop")
    f.assert_off()
    f.run("start")
    f.status("on")
    f.run("stop")
    f.assert_off()
    assert sum(n == "dbus-daemon" for n, _ in f.daemon_pids()) == 1


def interrupted_registration(f):
    f.path["register"].touch()
    starter = f.spawn("start")
    wait_until(f.path["register_seen"].exists)
    starter.kill()
    f.finish(starter, -signal.SIGKILL)
    f.status("starting")
    stop = f.spawn("stop")
    time.sleep(0.15)
    assert stop.poll() is None and not f.daemon_pids()
    f.path["register_reply"].touch()
    f.finish(stop)
    f.assert_off()


def stale_pid(f):
    f.control.mkdir()
    victim = subprocess.Popen(["/usr/bin/sleep", "30"])
    try:
        tick = start_tick(victim.pid)
        assert tick is not None
        token = f.control / "bluealsa.pid"
        token.write_text(f"{victim.pid} {int(tick) + 1}\n")
        f.run("stop")
        assert victim.poll() is None and not token.exists()
        f.assert_off()
        token.write_text(f"{victim.pid} {tick}\n")
        f.run("stop", 1)
        f.status("unavailable")
        assert victim.poll() is None and token.exists()
    finally:
        victim.terminate()
        victim.wait(timeout=3)


def late_reply(f, lose_worker=False):
    f.bonded()
    f.path["late"].touch()
    f.run("start")
    wait_until(f.path["late_pid"].exists)
    pid = int(f.path["late_pid"].read_text())
    assert start_tick(pid) is not None
    if lose_worker:
        publisher, tick = map(int, (f.control / "publisher.pid").read_text().split())
        assert start_tick(publisher) == str(tick)
        os.kill(publisher, signal.SIGKILL)
        wait_until(lambda: start_tick(publisher) is None)
        f.status("unavailable")
        assert not f.lease_is_free(), "the outstanding command must keep its lease"
    stop = f.spawn("stop")
    wait_until(lambda: not (f.control / "publish").exists())
    assert not f.sink.exists() and stop.poll() is None and not f.lease_is_free()
    f.path["reply"].touch()
    f.finish(stop)
    assert start_tick(pid) is None
    f.assert_off()


def lost_publisher(f):
    late_reply(f, lose_worker=True)


def blocked_lease(f):
    f.control.mkdir()
    (f.control / "publish").touch()
    (f.control / "ready").touch()
    f.sink.touch()
    with (f.control / "publisher.lock").open("wb") as lease:
        fcntl.flock(lease, fcntl.LOCK_EX)
        f.run("stop", 1)
        f.status("unavailable")
        assert not f.sink.exists() and not (f.control / "publish").exists()
        f.run("start", 1)
        assert not f.daemon_pids(), "a remaining command permitted a replacement"
    f.run("stop")
    f.assert_off()


def route_contract(f, reader):
    f.bonded()
    f.path["wrong_pcm"].touch()
    f.run("start")
    wait_until(lambda: "bluealsa-aplay -l" in f.commands())
    assert not f.sink.exists()
    f.path["wrong_pcm"].unlink()
    f.path["pass"].touch()
    wait_until(f.sink.exists)
    assert f.sink.read_text() == PCM + "\n47\n"
    read_route(f, reader, PCM + "\n47\n")
    token = f.control / "publisher.pid"
    original = token.read_text()
    pid, tick = original.split()
    token.write_text(f"{pid} {int(tick) + 1}\n")
    read_route(f, reader, None)
    token.write_text(original)
    f.run("stop")
    f.assert_off()


def read_route(f, reader, expected):
    result = subprocess.run([reader, f.sink, f.control], capture_output=True, text=True, timeout=3)
    assert (result.returncode, result.stdout) == ((0, expected) if expected else (1, ""))
    assert not result.stderr


def reject_orphaned_route(f, reader, role):
    f.bonded()
    f.run("start")
    wait_until(f.sink.exists)
    published = PCM + "\n47\n"
    read_route(f, reader, published)

    if role == "publisher":
        # A live child can still hold the lease after the real publisher dies.
        f.path["late"].touch()
        f.path["pass"].touch()
        wait_until(f.path["late_pid"].exists)
    pid, tick = (f.control / (role + ".pid")).read_text().split()
    assert start_tick(int(pid)) == tick
    os.kill(int(pid), signal.SIGKILL)
    wait_until(lambda: start_tick(int(pid)) is None)

    if role == "publisher":
        assert not f.lease_is_free(), "the original command is still outstanding"
    # Test the audio consumer *before* invoking status or explicit disable.
    assert f.sink.read_text() == published
    read_route(f, reader, None)
    f.status("unavailable")
    assert f.sink.read_text() == published, "status must not withdraw the route"
    f.path["reply"].touch()
    f.run("disable")
    f.assert_off()


def lost_published_route(f, reader):
    reject_orphaned_route(f, reader, "publisher")


def lost_audio_service(f, reader):
    # Keep the publisher in its idle wait in this fixture. Read-route must not
    # depend on its next refresh or on a changed ACL to reject dead BlueALSA.
    reject_orphaned_route(f, reader, "bluealsa")


def unreachable_audio_service(f, reader):
    f.bonded()
    f.run("start")
    wait_until(f.sink.exists)
    read_route(f, reader, PCM + "\n47\n")
    f.path["no_bluealsa"].touch()
    f.status("unavailable")
    f.path["pass"].touch()
    wait_until(lambda: not f.sink.exists())
    read_route(f, reader, None)
    f.run("disable")
    f.assert_off()


def failed_daemon_stop(f):
    f.run("start")
    f.run("disable", 1)
    f.status("unavailable")
    assert not f.sink.exists() and f.lease_is_free()
    assert (f.control / "bluealsa.pid").exists()
    assert any(start_tick(pid) is not None for name, pid in f.daemon_pids() if name == "bluealsa")


def failed_start_still_allows_off(f):
    boot_env = f.path["userdata"] / "boot.env"
    boot_env.write_text("BLUETOOTH='0'\n")
    (f.path["app"] / "bt-alsa.sh").unlink()
    f.run("enable", 1)
    f.status("unavailable")
    pid, tick = (f.control / "bluealsa.pid").read_text().split()
    assert start_tick(int(pid)) == tick
    f.run("disable", 1)
    f.status("unavailable")
    assert boot_env.read_text() == "BLUETOOTH='0'\n"
    # Release the synthetic resistant daemon only after the failed stop.
    assert start_tick(int(pid)) == tick
    os.kill(int(pid), signal.SIGKILL)
    wait_until(lambda: start_tick(int(pid)) is None)
    f.run("disable")
    f.assert_off()


def missing_service(f):
    boot_env = f.path["userdata"] / "boot.env"
    boot_env.write_text("BLUETOOTH='1'\n")
    f.path["no_bluealsa"].touch()
    f.run("boot-start", 1)
    f.status("unavailable")
    assert boot_env.read_text() == "BLUETOOTH='1'\n"
    assert not f.sink.exists() and f.lease_is_free()
    f.path["no_bluealsa"].unlink()
    f.run("start")
    f.status("on")
    f.path["no_bluealsa"].touch()
    f.status("unavailable")
    f.run("stop")
    f.assert_off()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--busybox", required=True, type=Path)
    parser.add_argument("--brickby", required=True, type=Path, help="paired Brickby source")
    options = parser.parse_args()
    ash = options.busybox.resolve(strict=True)
    alsa = (options.brickby / "sd/tortos/bt-alsa.sh").read_text()
    subprocess.run([ash, "ash", "-n", OVERLAY / "etc/init.d/bluetooth"], check=True)
    subprocess.run([ash, "ash", "-n", OVERLAY / "usr/lib/brick/bt-reconnect"], check=True)
    with tempfile.TemporaryDirectory(prefix="brickby-bt-test-") as tmp:
        work = Path(tmp)
        source = work / "daemon.c"
        daemon = work / "daemon"
        source.write_text(DAEMON)
        subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(daemon)], check=True)
        reader_source = work / "read-route.c"
        reader = work / "read-route"
        reader_source.write_text(READ_ROUTE)
        frontend = options.brickby / "src"
        subprocess.run(["cc", "-D_GNU_SOURCE", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-format-truncation", "-I", str(frontend), str(reader_source),
                        str(frontend / "bt.c"), "-o", str(reader)], check=True)
        route_cases = (route_contract, lost_published_route, lost_audio_service, unreachable_audio_service)
        for case in (delayed_boot, concurrent_boot_and_runtime, enabled_and_repeated, interrupted_registration, stale_pid,
                     late_reply, lost_publisher, blocked_lease, failed_daemon_stop,
                     failed_start_still_allows_off, missing_service, *route_cases):
            scratch = work / case.__name__
            scratch.mkdir()
            resist = "bluealsa" if case in (failed_daemon_stop, failed_start_still_allows_off) else ""
            fixture = Fixture(scratch, ash, daemon, alsa, resist=resist)
            try:
                if case in route_cases:
                    case(fixture, reader)
                else:
                    case(fixture)
                print("PASS", case.__name__, flush=True)
            finally:
                fixture.close()


if __name__ == "__main__":
    main()
