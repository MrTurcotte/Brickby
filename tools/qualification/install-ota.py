#!/usr/bin/env python3
"""Deliver a locally qualified BBUP1 package and observe the native trial."""

import base64
import gzip
import hashlib
import os
from pathlib import Path
import re
import runpy
import secrets
import shlex
import stat
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
runtime = runpy.run_path(str(HERE / "rel01-c.py"))
Failure = runtime["Failure"]
require = runtime["require"]
MIB = runtime["MIB"]
SLOT_BYTES = 256 * MIB
PACKAGE_CAP = 96 * MIB
INSTALL_TIMEOUT = 600
BOOT_TIMEOUT = 180
ACK_TIMEOUT = 180
PROBE_TIMEOUT = 12
PAUSE = 2

REMOTE_COMMON = r'''
set -eu
set -o pipefail
export LC_ALL=C PATH=/usr/sbin:/usr/bin:/sbin:/bin
umask 077
native=/usr/sbin/brickby-update
boot=/proc/sys/kernel/random/boot_id
state=/var/lib/state/brickby-ab/ab08-integrated/trial-state
emit() { printf 'QLOTA1\t%s\t%s\n' "$1" "$2"; }
fail() { emit error "$1"; exit 3; }
guard() {
    [ "$(cat "$boot")" = "$1" ] || fail boot-changed
    current=$(head -c 512 "$state" | base64 | tr -d '\n') || fail state-read
    [ "$current" = "$2" ] || fail transaction-changed
}
shared_dir() {
    [ -d "$1" ] && [ -r "$1" ] && [ -x "$1" ] && [ "$(readlink -f "$1")" = "$1" ] &&
        awk -v dir="$1" '$5!="/mnt/SDCARD" && index($5,"/mnt/SDCARD/")==1 &&
            (index(dir "/", $5 "/")==1 || index($5 "/", dir "/")==1) {bad=1}
            END {exit bad}' /proc/self/mountinfo
}
app_dir() {
    data=/mnt/SDCARD/.userdata/brickby-app
    legacy=/mnt/SDCARD/Brickby
    [ ! -L "$data" ] && [ ! -L "$legacy" ] || fail activity-lock-state
    if [ ! -e "$data" ] && [ -d "$legacy" ]; then data=$legacy; fi
    shared_dir "$data" || fail activity-lock-state
}
no_lock() {
    [ ! -e "$1/activity.lock" ] && [ ! -L "$1/activity.lock" ] || fail activity-lock-state
}
unlocked() {
    app_dir
    no_lock "$data"
}
'''
INSTALL_REMOTE = REMOTE_COMMON + r'''
mem() {
    awk -v need="$1" '
        /^MemAvailable:/ {a++; if (NF!=3 || $2 !~ /^[0-9]+$/ || $3!="kB") bad=1; avail=$2}
        /^SwapTotal:/ {s++; if (NF!=3 || $2!="0" || $3!="kB") bad=1}
        END {exit (a!=1 || s!=1 || bad || avail<need)}
    ' /proc/meminfo || fail inadequate-memory
}
ram_mount() {
    [ -d /run ] && [ ! -L /run ] &&
        awk '$5=="/run" {
            n++
            for (i=7; i<NF && $i!="-"; i++);
            if ($4=="/" && $(i+1)=="tmpfs" && $6 ~ /(^|,)rw(,|$)/ &&
                $6 ~ /(^|,)nodev(,|$)/ && $6 ~ /(^|,)nosuid(,|$)/) ok++
        } END {exit (n!=1 || ok!=1)}' /proc/self/mountinfo || fail unsafe-ram-staging
}
process_start() {
    pid=$1
    [ "$(readlink "/proc/$pid/exe")" = "$native" ] || return 1
    identity=$(cat "/proc/$pid/stat") || return 1
    [ "${identity%% *}" = "$pid" ] || return 1
    set -- ${identity##*) }
    [ "$#" -ge 20 ] && [ "$2" = "$$" ] || return 1
    case "${20}" in ''|*[!0-9]*) return 1;; esac
    printf '%s\n' "${20}"
}
cancel_writer() {
    fifo="$directory/events"
    mkfifo "$fifo" || fail staging-directory
    "$native" install-fd --expect-release "$tag" --expect-sha256 "$digest" < /dev/null > "$fifo" &
    child=$!
    sent=0
    start=
    tab=$(printf '\t')
    while IFS= read -r line; do
        printf '%s\n' "$line"
        case "$line" in
            "BBINSTALL1${tab}authenticating${tab}0"|"BBINSTALL1${tab}verified${tab}0")
                [ -n "$start" ] || start=$(process_start "$child") || continue
                ;;
            "BBINSTALL1${tab}writing${tab}"*)
                count=${line##*"$tab"}
                case "$count" in ''|*[!0-9]*) continue;; esac
                [ "$sent" = 0 ] && [ "$count" -gt 0 ] && [ "$count" -lt 268435456 ] || continue
                [ -n "$start" ] || continue
                case "$target" in A|B) ;; *) fail invalid-signal-target;; esac
                invalidation="${state%/*}/inventory-$target"
                [ -f "$invalidation" ] && [ ! -L "$invalidation" ] &&
                    printf 'BBINV1 invalid\n' | cmp -s - "$invalidation" || continue
                current=$(head -c 512 "$state" | base64 | tr -d '\n') || continue
                [ "$current" = "$expected_state" ] || continue
                [ "$(process_start "$child")" = "$start" ] || continue
                sent=1
                if kill -TERM "$child"; then emit cancel-signal sent
                else emit cancel-signal missed; fi
                ;;
        esac
    done < "$fifo"
    rc=0
    wait "$child" || rc=$?
    return "$rc"
}
[ "$(id -u)" = 0 ] || fail root-session-required
case "$1" in
    install|install-cancel)
        expected_boot=$2 expected_state=$3 floor=$4 size=$5 digest=$6 tag=$7 target=${8:-}
        case "$size" in ''|*[!0-9]*) fail invalid-transfer-size;; esac
        [ "${#size}" -le 9 ] && [ "$size" -gt 0 ] && [ "$size" -le 100663296 ] || fail invalid-transfer-size
        guard "$expected_boot" "$expected_state"
        unlocked
        expected_floor=$(printf 'BBINSTALL1\trelease-floor\t%s' "$floor")
        [ "$("$native" release-floor)" = "$expected_floor" ] || fail floor-changed
        "$native" install-status > /dev/null || fail installer-not-ready
        ram_mount
        # Budget both complete copies up front. The handoff check accounts for
        # the first copy already resident. The native cap remains authoritative.
        rounded_kib=$(( ((size + 65535) / 65536) * 64 ))
        mem "$((131072 + 2 * rounded_kib))"
        directory=$(mktemp -d /run/brickby-qual-ota.XXXXXXXX) || fail staging-directory
        cleanup() {
            rm -f -- "$directory/package" "$directory/events" &&
            rmdir -- "$directory"
        }
        finish() {
            rc=$?
            trap - EXIT
            cleanup || fail staging-cleanup
            exit "$rc"
        }
        trap finish EXIT
        trap 'exit 1' HUP INT TERM PIPE
        timeout 600 head -c "$((size+1))" > "$directory/package" || fail transfer-write
        received=$(wc -c < "$directory/package") || fail transfer-read
        if [ "$received" -ne "$size" ]; then
            emit transfer-size "$size,$((received + 0))"
            fail transfer-size
        fi
        actual=$(sha256sum "$directory/package") || fail transfer-read
        [ "${actual%% *}" = "$digest" ] || fail transfer-checksum
        emit transferred "$digest"
        guard "$expected_boot" "$expected_state"
        unlocked
        [ "$("$native" release-floor)" = "$expected_floor" ] || fail floor-changed
        ram_mount
        mem "$((131072 + rounded_kib))"
        exec 3< "$directory/package"
        if [ "$1" = install-cancel ]; then
            rm -- "$directory/package" || fail staging-cleanup
            emit handoff install-fd
            cancel_writer
            exit
        fi
        cleanup || fail staging-cleanup
        trap - EXIT HUP INT TERM PIPE
        emit handoff install-fd
        exec "$native" install-fd --expect-release "$tag" --expect-sha256 "$digest" < /dev/null
        ;;
    *) fail unknown-operation ;;
esac
'''
REMOTE = REMOTE_COMMON + r'''
staged_guard() {
    guard "$1" "$2"
    expected=$(printf 'BBINSTALL1\tstate-staged\t%s' "$3")
    observed=$("$native" transaction-status) || fail staged-state-unavailable
    [ "$observed" = "$expected" ] || fail staged-state-unavailable
    guard "$1" "$2"
}
receipt_guard() {
    case "$1" in A|B) ;; *) fail staged-receipt-changed;; esac
    for name in inventory signed; do
        file="${state%/*}/$name-$1"
        [ -f "$file" ] && [ ! -L "$file" ] || fail staged-receipt-changed
        sum=$(sha256sum "$file") || fail staged-receipt-changed
        if [ "$name" = inventory ]; then want=$2; else want=$3; fi
        [ "${sum%% *}" = "$want" ] || fail staged-receipt-changed
    done
}
fixture_context() {
    staged_guard "$2" "$3" "$4"
    receipt_guard "$5" "$6" "$7"
    app_dir
    for candidate in /mnt/SDCARD/.userdata/brickby-app "$legacy"; do
        if [ "$candidate" != "$data" ]; then no_lock "$candidate"; fi
    done
    fixture="$data/activity.lock"
}
fixture_check() {
    [ -f "$fixture" ] && [ ! -L "$fixture" ] &&
        printf '%s\n' "$1" | cmp -s - "$fixture" || fail fixture-mismatch
    digest=$(sha256sum "$fixture") || fail fixture-mismatch
    digest=${digest%% *}
}
[ "$(id -u)" = 0 ] || fail root-session-required
case "$1" in
    reboot|staged-proof)
        staged_guard "$2" "$3" "$4"
        unlocked
        guard "$2" "$3"
        if [ "$1" = staged-proof ]; then emit staged "$4"; exit; fi
        emit reboot-request ordinary
        exec /sbin/reboot
        ;;
    fixture-create|fixture-verify|fixture-reboot)
        fixture_context "$@"
        if [ "$1" = fixture-create ]; then
            no_lock "$data"
            (set -C; printf '%s\n' "$8" > "$fixture") || fail fixture-install
            timeout 30 sync || fail fixture-sync
            fixture_context "$@"
        fi
        fixture_check "$8"
        guard "$2" "$3"
        case "$1" in
            fixture-create) emit fixture-durable "$digest" ;;
            fixture-verify) emit fixture-verified "$digest" ;;
            fixture-reboot) emit reboot-request ordinary; exec /sbin/reboot ;;
        esac
        ;;
    refusal-proof)
        guard "$2" "$3"
        unlocked
        logs=/mnt/SDCARD/.userdata/brick/logs
        legacy_logs=/mnt/SDCARD/.userdata/tg3040/logs
        if [ ! -e "${logs%/*}" ] && [ -d "$legacy_logs" ]; then logs=$legacy_logs; fi
        shared_dir "$logs" || fail refusal-log-unavailable
        for file in "$logs/brickby.log.1" "$logs/brickby.log.prev" "$logs/brickby.log.2"; do
            [ -f "$file" ] && [ ! -L "$file" ] || continue
            if head -c 262145 "$file" | awk -v version="$4" -v app=/usr/share/tortos/card/Brickby "$5"; then
                guard "$2" "$3"
                exit
            fi
        done
        fail refusal-log-unavailable
        ;;
    slot-evidence)
        guard "$2" "$3"
        case "$4" in A) part=mmcblk0p2 good=mmcblk0p3;; B) part=mmcblk0p3 good=mmcblk0p2;;
            *) fail transaction-changed;; esac
        for name in inventory signed; do
            file="${state%/*}/$name-$4"
            if [ -f "$file" ] && [ ! -L "$file" ]; then
                result=$(sha256sum "$file")
                emit "$name" "${result%% *}"
            elif [ ! -e "$file" ] && [ ! -L "$file" ]; then emit "$name" absent
            else fail state-read; fi
        done
        sum=$(sha256sum "/dev/$part")
        emit target "${sum%% *}"
        if [ "$#" = 6 ]; then
            for attempt in 1 2 3 4 5 6 7 8 9 10; do
                if awk -v ios="$5" -v sectors="$6" 'NF>=9 {exit !($5>ios && $7>sectors && $9==0)}' \
                    "/sys/class/block/$part/stat"; then break; fi
                sleep 1
            done
        fi
        for device in "$part" mmcblk0p1 "$good"; do
            awk 'NF>=9 { print "QLOTA1\twrite-stat\t" $5 "," $7 "," $9; ok=1 } END {exit !ok}' "/sys/class/block/$device/stat"
        done
        guard "$2" "$3"
        ;;
    failed-slot)
        guard "$2" "$3"
        exec "$native" restore-status "$4"
        ;;
    probe)
        id=$(cat "$boot")
        status=$("$native" transaction-status)
        [ "$id" = "$(cat "$boot")" ] || fail boot-changed
        emit boot "$id"
        printf '%s\n' "$status"
        ;;
    *) fail unknown-operation ;;
esac
'''
INSTALL_HEADER = INSTALL_REMOTE.strip("\n").encode("ascii")
# BusyBox head can buffer past the script frame on a pipe. One-byte dd reads
# preserve the following package bytes. The count check also rejects early EOF.
FRAME_READ_EXACT = 'dd bs=1 count="$n" 2>/dev/null'
FRAME_READ_LEGACY = 'head -c "$n"'
INSTALL_BOOTSTRAP = r'''set -eu
export LC_ALL=C PATH=/usr/sbin:/usr/bin:/sbin:/bin
n=$1; shift
body=$(FRAME_READER) && [ "${#body}" -eq "$n" ] || {
    printf 'QLOTA1\terror\tshort-install-script\n'; exit 3;
}
exec sh -c "$body" qualification-ota "$@"'''
PROBE_FRAME_SIZE = 6175  # Script length in the failed REL01-E2f-D3 transport.
PROBE_SCRIPT = b'''set -eu
payload=$(cat)
sum=$(printf '%s' "$payload" | sha256sum)
busybox_sum=$(sha256sum /bin/busybox)
printf 'QLOTA1\\tframe-probe\\t%s,%s,%s\\n' "${#payload}" "${sum%% *}" "${busybox_sum%% *}"
#'''
HANDOFF = b"QLOTA1\thandoff\tinstall-fd\n"
NATIVE_PHASES = ("authenticating", "verified", "invalidating", "writing",
                 "flushing", "readback", "staging", "ready")
REMOTE_ERRORS = {"root-session-required", "boot-changed", "state-read", "transaction-changed",
                 "floor-changed", "installer-not-ready", "inadequate-memory", "unsafe-ram-staging",
                 "staging-directory", "transfer-write", "transfer-size", "invalid-transfer-size", "transfer-read",
                 "transfer-checksum", "short-install-script", "staging-cleanup", "staged-state-unavailable", "activity-lock-state",
                 "fixture-install", "fixture-sync", "fixture-mismatch", "staged-receipt-changed",
                 "refusal-log-unavailable"}
STATUS = rb"BBINSTALL1\tstate-(stable|staged|trial|success-pending|incomplete-pending|uncertain)\t([1-9][0-9]{0,8})\n"


def report(name, value):
    print(f"{name}={value}", flush=True)


def package_input(path, expected, snapshot, authority):
    require(re.fullmatch(r"[a-f0-9]{64}", expected), "invalid-package-sha256")
    start = snapshot.tell()
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, "rb") as source:
        meta = os.fstat(source.fileno())
        require(stat.S_ISREG(meta.st_mode) and 0 < meta.st_size <= PACKAGE_CAP, "invalid-package-size")
        digest = hashlib.sha256()
        remaining = meta.st_size
        while remaining:
            data = source.read(min(remaining, MIB))
            require(data, "short-package-input")
            snapshot.write(data)
            digest.update(data)
            remaining -= len(data)
        require(not source.read(1) and digest.hexdigest() == expected, "package-sha256-mismatch")
    # Use the canonical BBUP1 archive framing rather than accepting generic
    # tar extension records for the signed manifest.
    sys.path.insert(0, str(HERE.parents[1] / "firmware/scripts/brick-update"))
    from factory import pull_entry
    snapshot.seek(start)
    with gzip.GzipFile(fileobj=snapshot) as archive:
        manifest = pull_entry(archive, b"manifest", 4096)
        signature = pull_entry(archive, b"manifest.sig", 64)
    fields = runtime["manifest_fields"](manifest)
    require(len(signature) == 64, "invalid-package-signature-size")
    require(all(fields[key] == authority[1][key] for key in ("key", "boot", "state")),
            "package-outside-factory-authority")
    runtime["verify_signature"](authority[2], signature, manifest)
    snapshot.seek(start)
    return meta.st_size, fields, signature + manifest


def ssh_diagnostic(operation, data):
    # Publish only fixed classifications. SSH stderr may contain aliases,
    # addresses, local paths, server text or terminal control characters.
    lowered = data.lower()
    categories = (
        ("host-key", (b"host key verification failed", b"remote host identification has changed")),
        ("authentication", (b"permission denied", b"no supported authentication methods")),
        ("name-resolution", (b"could not resolve hostname",)),
        ("connection-refused", (b"connection refused",)),
        ("unreachable", (b"no route to host", b"network is unreachable")),
        ("connection-timeout", (b"connection timed out", b"operation timed out", b"timeout, server")),
        ("remote-exec-refused", (b"exec request failed", b"command too long", b"session request failed")),
        ("connection-lost", (b"broken pipe", b"connection reset", b"connection closed", b"closed by remote host")),
    )
    kind = next((category for category, patterns in categories if any(p in lowered for p in patterns)),
                "unclassified-stderr")
    report("ssh_diagnostic", operation + ":" + kind)


def install_command(args, header_size=len(INSTALL_HEADER), *, reader=FRAME_READ_EXACT):
    bootstrap = INSTALL_BOOTSTRAP.replace("FRAME_READER", reader)
    return shlex.join(("sh", "-c", bootstrap, "qualification-ota", str(header_size), *map(str, args)))


def probe_transport(dest):
    frame = PROBE_SCRIPT.ljust(PROBE_FRAME_SIZE, b"x")
    payload = b"0123456789abcdef" * 256
    report("probe_frame_bytes", len(frame))
    report("probe_expected_bytes", len(payload))
    observed_busybox = None
    with tempfile.TemporaryFile() as stream:
        stream.write(frame + payload)
        for label, reader in (("head", FRAME_READ_LEGACY), ("dd", FRAME_READ_EXACT)):
            stream.seek(0)
            status, data = runtime["ssh_capture"](
                dest, install_command((), len(frame), reader=reader), stream, PROBE_TIMEOUT,
                diagnostic=lambda data: ssh_diagnostic("probe-" + label, data))
            report("probe_" + label + "_ssh_exit", status)
            match = re.fullmatch(rb"QLOTA1\tframe-probe\t(0|[1-9][0-9]{0,3}),([a-f0-9]{64}),([a-f0-9]{64})\n", data)
            require(status == 0 and match, "transport-probe-unverified")
            received, received_sha, busybox = int(match[1]), match[2], match[3]
            require(received <= len(payload) and observed_busybox in (None, busybox), "transport-probe-identity")
            observed_busybox = busybox
            report("probe_" + label + "_received_bytes", received)
            require(received_sha == hashlib.sha256(payload[len(payload) - received:]).hexdigest().encode(),
                    "transport-probe-payload-mismatch")
            if label == "dd":
                require(received == len(payload), "transport-probe-dd-failed")
    report("probe_busybox_sha256", observed_busybox.decode())
    report("verdict", "transport-frame-verified")


def remote(dest, *args, stream=subprocess.DEVNULL, timeout=PROBE_TIMEOUT):
    operation = args[0]
    diagnostic = None if operation == "probe" else lambda data: ssh_diagnostic(operation, data)
    if stream != subprocess.DEVNULL:
        require(operation in ("install", "install-cancel"), "unexpected-package-stream")
        stream.seek(0)
        return runtime["ssh_capture"](dest, install_command(args), stream, timeout, subprocess.DEVNULL,
                                      diagnostic=diagnostic)
    with tempfile.TemporaryFile() as script:
        script.write(REMOTE.encode("ascii"))
        script.seek(0)
        command = shlex.join(("sh", "-s", "--", *map(str, args)))
        return runtime["ssh_capture"](dest, command, script, timeout, subprocess.DEVNULL, diagnostic=diagnostic)


def native_report(status, data, digest, outcome="ready", *, expected_size=None):
    report("install_ssh_exit", status)
    transferred = False
    handoff = False
    phase, count = -1, 0
    error = None
    size_refusal = False
    signalled = None
    lines = data.splitlines(keepends=True)
    for line in lines:
        if error is not None or phase == len(NATIVE_PHASES) - 1:
            raise Failure("records-after-install-terminal")
        counts = re.fullmatch(rb"QLOTA1\ttransfer-size\t([1-9][0-9]{0,8}),(0|[1-9][0-9]{0,8})\n", line)
        if counts:
            expected, received = map(int, counts.groups())
            require(not transferred and not size_refusal and expected == expected_size and
                    expected <= PACKAGE_CAP and received <= expected + 1 and received != expected,
                    "invalid-transfer-size-record")
            size_refusal = True
            report("expected_package_bytes", expected)
            report("received_package_bytes", received)
            continue
        require(not size_refusal or line == b"QLOTA1\terror\ttransfer-size\n", "transfer-size-terminal-missing")
        if line == b"QLOTA1\ttransferred\t" + digest.encode() + b"\n" and not transferred and phase == -1:
            transferred = True
            report("remote_package_sha256", digest)
            continue
        if line == HANDOFF and transferred and not handoff and phase == -1:
            handoff = True
            report("native_handoff", "requested")
            continue
        signal = re.fullmatch(rb"QLOTA1\tcancel-signal\t(sent|missed)\n", line)
        if signal and outcome == "cancelled" and phase == 3 and signalled is None:
            require(0 < count < SLOT_BYTES, "cancel-outside-partial-write")
            signalled = signal[1]
            report("cooperative_cancel", signalled.decode())
            continue
        failure = re.fullmatch(rb"(QLOTA1|BBINSTALL1)\terror\t([a-z0-9-]{1,64})\n", line)
        if failure:
            reason = failure[2].decode()
            if failure[1] == b"QLOTA1":
                require(reason in REMOTE_ERRORS and (not handoff or reason == "staging-cleanup"),
                        "unexpected-remote-error")
                require(reason != "transfer-size" or size_refusal, "transfer-size-record-missing")
            else:
                require(handoff, "native-error-before-handoff")
            error = reason
            report("reported_error", error)
            continue
        event = re.fullmatch(rb"BBINSTALL1\t([a-z-]{1,32})\t(0|[1-9][0-9]{0,8})\n", line)
        require(event and handoff and event[1].decode() in NATIVE_PHASES, "malformed-install-report")
        new_phase, new_count = NATIVE_PHASES.index(event[1].decode()), int(event[2])
        require(new_phase >= phase and new_count <= SLOT_BYTES and
                (new_phase != phase or (new_phase in (3, 5) and new_count > count)),
                "inconsistent-install-progress")
        phase, count = new_phase, new_count
        report("native_" + NATIVE_PHASES[phase], count)
    if outcome != "ready":
        require(handoff and error == outcome and
                ((outcome == "release-order" and status == 1 and phase <= 1) or
                 (outcome == "cancelled" and status == 17 and signalled == b"sent")), "expected-refusal-not-verified")
        return
    if status == 3 and error in REMOTE_ERRORS and not handoff:
        raise Failure(error)
    require(status == 0 and error is None, "install-not-verified")
    require(handoff and phase == len(NATIVE_PHASES) - 1 and count == SLOT_BYTES,
            "missing-durable-ready-record")


def install_snapshot(dest, args, snapshot, digest, outcome):
    operation = "install-cancel" if outcome == "cancelled" else "install"
    try:
        status, data = remote(dest, operation, *args, stream=snapshot, timeout=INSTALL_TIMEOUT)
    except (Failure, OSError, subprocess.TimeoutExpired) as error:
        reason = str(error) if isinstance(error, Failure) else "ssh-io-failed"
        if isinstance(error, subprocess.TimeoutExpired):
            reason = "ssh-timeout"
        report("install_transport_error", reason)
        raise Failure("install-outcome-unknown", 124 if reason == "ssh-timeout" else 3) from error
    try:
        native_report(status, data, digest, outcome, expected_size=args[3])
    except Failure as error:
        # A recorded handoff is progress evidence. Even a complete ready
        # line cannot establish a successful exit across a lost connection.
        if status == 255 or status < 0:
            raise Failure("install-outcome-unknown", 255 if status == 255 else 128 - status) from error
        if HANDOFF in data.splitlines(keepends=True):
            report("install_verification_error", str(error))
            raise Failure("install-outcome-unknown", status or 3) from error
        raise


def expected_ready(before, after, gen, fields):
    return base64.b64encode(
        b"BBAB2\n%09d\n%s\n%s\nready\npending\n" % (gen, before, after) +
        b"\n".join(fields[key] for key in ("release", "version", "payload", "image_sha256")) + b"\n"
    ).decode()


def probe(dest, deadline):
    remaining = deadline - time.monotonic()
    require(remaining > 0, "boot-observation-deadline")
    try:
        status, data = remote(dest, "probe", timeout=min(PROBE_TIMEOUT, remaining))
    except (Failure, subprocess.TimeoutExpired) as error:
        if isinstance(error, Failure) and error.status != 124:
            raise
        return None
    if status in (1, 255):
        return None  # SSH is down, or native status is temporarily unavailable.
    match = re.fullmatch(rb"QLOTA1\tboot\t(" + runtime["BOOT_ID"] + rb")\n" + STATUS, data)
    require(status == 0 and match, "invalid-boot-status")
    return match[1], match[2], int(match[3])


def observe(dest, old_boot, generation, next_slot, fields, authority):
    deadline = time.monotonic() + BOOT_TIMEOUT
    observed_boot = None
    pending_verified = False
    while time.monotonic() < deadline:
        status = probe(dest, deadline)
        if status is None:
            time.sleep(PAUSE)
            continue
        if status[0] == old_boot:
            require(observed_boot is None, "boot-identity-reverted")
            time.sleep(PAUSE)
            continue
        boot, transaction, gen = status
        require(observed_boot in (None, boot), "unexpected-second-boot")
        observed_boot = boot
        if transaction == b"trial" and gen == generation + 2 and not pending_verified:
            time.sleep(PAUSE)
            continue
        pending = transaction == b"success-pending"
        require((pending and gen == generation + 3) or
                (transaction == b"stable" and gen == generation + 4), "unexpected-trial-outcome")
        if pending and pending_verified:
            time.sleep(PAUSE)
            continue
        left = deadline - time.monotonic()
        require(left > 0, "boot-observation-deadline")
        record = runtime["collect"](dest, pending_success=pending,
                                    timeout=min(runtime["SSH_TIMEOUT"], left), stderr=subprocess.DEVNULL)
        verified_gen, health, verified_fields = runtime["verify"](record, *authority, pending_success=pending)
        require(record["boot_id"] == boot and record["slot"] == next_slot and verified_gen == gen and
                fields == verified_fields, "unexpected-active-update-identity")
        require(health == "current-confirmation-and-process", "missing-current-supervisor-confirmation")
        if not pending:
            require(int(record["floor"]) == int(fields["order"]), "unexpected-final-release-floor")
            return record, verified_gen, health
        pending_verified = True
        report("confirmed_pending_generation", gen)
        report("confirmed_boot_id", boot.decode())
        report("supervisor", health)
        print("Supervised trial confirmed. Press Continue on the Brick to acknowledge it.",
              file=sys.stderr, flush=True)
        deadline = time.monotonic() + ACK_TIMEOUT
    raise Failure("acknowledgement-not-observed" if pending_verified else "trial-not-verified")


def slot_evidence(dest, boot, state, slot, settle_after=()):
    status, data = remote(dest, "slot-evidence", boot, state, slot, *settle_after, timeout=120)
    stat_line = rb"QLOTA1\twrite-stat\t([0-9]{1,20}),([0-9]{1,20}),([0-9]{1,20})\n"
    match = re.fullmatch(rb"QLOTA1\tinventory\t(" + runtime["HEX"] + rb"|absent)\n"
                         rb"QLOTA1\tsigned\t(" + runtime["HEX"] + rb"|absent)\n"
                         rb"QLOTA1\ttarget\t(" + runtime["HEX"] + rb")\n" +
                         stat_line * 3, data)
    require(status == 0 and match, "target-evidence-unavailable")
    return match.groups()[:3], tuple(map(int, match.groups()[3:6])), tuple(map(int, match.groups()[6:]))


def verify_staged(dest, boot, slot, gen, fields, signed, authority, release, root_sha):
    target = b"B" if slot == b"A" else b"A"
    ready = expected_ready(slot, target, gen, fields)
    raw_ready = base64.b64decode(ready)
    record = runtime["collect"](dest, include_floor=False, stderr=subprocess.DEVNULL)
    observed, _, running = runtime["verify"](record, *authority, staged=raw_ready)
    require(record["boot_id"] == boot and record["slot"] == slot and observed == gen and
            running["release"] == release and record["root_sha256"] == root_sha,
            "protected-staged-baseline-mismatch")
    staged, writes, protected = slot_evidence(dest, boot.decode(), ready, target.decode())
    inventory_sha = hashlib.sha256(raw_ready).hexdigest()
    signed_sha = hashlib.sha256(b"BBMETA1\n" + target + b"\n" + signed).hexdigest()
    require(staged == (inventory_sha.encode(), signed_sha.encode(), fields["image_sha256"]) and
            writes[2] == 0 and protected == (0,) * 6, "staged-slot-identity-or-integrity-mismatch")
    report("staged_generation", gen)
    report("staged_boot_id", boot.decode())
    report("staged_slot_sha256", staged[2].decode())
    report("staged_inventory_sha256", inventory_sha)
    report("staged_signed_sha256", signed_sha)
    report("protected_slot_sha256", root_sha.decode())
    report("boot_partition_sha256", record["boot_partition_sha256"].decode())
    return record, (boot.decode(), ready, gen, target.decode(), inventory_sha, signed_sha)


def mutation_receipt(dest, operation, args, want, *, statuses=(0,), timeout=PROBE_TIMEOUT):
    try:
        status, response = remote(dest, operation, *args, timeout=timeout)
    except (Failure, subprocess.TimeoutExpired) as error:
        if isinstance(error, Failure) and error.status != 124:
            raise
        status, response = 124, b""
    report(operation.replace("-", "_") + "_ssh_exit", status)
    rejected = re.fullmatch(rb"QLOTA1\terror\t([a-z-]{1,64})\n", response)
    if rejected and rejected[1].decode() in REMOTE_ERRORS:
        report("remote_refusal", rejected[1].decode())
    require(status in statuses and response == want, operation + "-not-established")


def failed_trial_boot(dest, binding):
    marker = "REL01E1_REFUSE_TRIAL_HEALTH-" + secrets.token_hex(16)
    digest = hashlib.sha256((marker + "\n").encode()).hexdigest()
    report("fixture_sha256", digest)
    args = (*binding, marker)
    report("phase", "fixture-publication")
    mutation_receipt(dest, "fixture-create", args, f"QLOTA1\tfixture-durable\t{digest}\n".encode(), timeout=45)
    report("fixture_publication", "durable")
    report("phase", "fixture-verification")
    mutation_receipt(dest, "fixture-verify", args, f"QLOTA1\tfixture-verified\t{digest}\n".encode())
    report("fixture_verification", "matched")
    report("phase", "ordinary-reboot")
    mutation_receipt(dest, "fixture-reboot", args, b"QLOTA1\treboot-request\tordinary\n", statuses=(0, 255))


def observe_recovery(dest, before, gen, fields, authority, *, expected_floor=None):
    if expected_floor is None:
        expected_floor = before["floor"]
    deadline = time.monotonic() + BOOT_TIMEOUT
    attempted_boot = None
    while time.monotonic() < deadline:
        status = probe(dest, deadline)
        if status is None or status[0] == before["boot_id"]:
            time.sleep(PAUSE)
            continue
        boot, phase, generation = status
        if phase == b"trial" and generation == gen + 2:
            require(attempted_boot in (None, boot), "multiple-failed-trial-boots")
            attempted_boot = boot
            time.sleep(PAUSE)
            continue
        require(phase == b"incomplete-pending" and generation == gen + 3,
                "failed-trial-did-not-recover")
        recovered = runtime["collect"](dest, include_floor=False,
                                       timeout=min(runtime["SSH_TIMEOUT"], max(1, deadline - time.monotonic())),
                                       stderr=subprocess.DEVNULL)
        recovered_gen, _, _ = runtime["verify"](recovered, *authority, pending_failure=fields["release"])
        require(recovered_gen == generation and recovered["boot_id"] == boot and
                all(recovered[key] == before[key] for key in ("slot", "inventory", "signed",
                                                             "root_sha256", "boot_partition_sha256")),
                "protected-root-changed-during-rollback")
        diag = runtime["decoded"](recovered, "diagnostic", 383).rstrip(b"\n").split(b"\t")
        target = b"A" if before["slot"] == b"B" else b"B"
        require(diag[1] not in (before["boot_id"], boot) and attempted_boot in (None, diag[1]) and
                diag[2:6] == [f"{gen + 2:09}".encode(), target, fields["release"], b"challenge-sent"] and
                diag[6] == b"peer-eof" and diag[7] in (b"peer-eof", b"deadline-expired") and
                0 < int(diag[9]) <= int(diag[8]), "failed-trial-diagnostic-mismatch")
        parser = (HERE.parents[1] / "firmware/scripts/brick-update/qualification/launcher-refusal.awk").read_text()
        status, proof = remote(dest, "refusal-proof", boot.decode(), recovered["trial_state"].decode(),
                               fields["version"].decode(), parser)
        require(status == 0 and proof == b"LAUNCHER_HEALTH_REFUSAL readiness-lock\n",
                "failed-launcher-refusal-not-verified")
        report("attempted_boot_id", diag[1].decode())
        report("recovered_boot_id", boot.decode())
        report("recovery_pending_generation", generation)
        report("failed_trial", "readiness-lock")
        print("Rollback verified. Observe the recovery dialogue, then press Continue.",
              file=sys.stderr, flush=True)
        break
    else:
        raise Failure("failed-trial-recovery-deadline")

    deadline = time.monotonic() + ACK_TIMEOUT
    while time.monotonic() < deadline:
        status = probe(dest, deadline)
        if status is None or status == (boot, b"incomplete-pending", gen + 3):
            time.sleep(PAUSE)
            continue
        require(status == (boot, b"stable", gen + 4), "unexpected-recovery-acknowledgement")
        final = runtime["collect"](dest, stderr=subprocess.DEVNULL)
        final_gen, _, active = runtime["verify"](final, *authority)
        require(final_gen == gen + 4 and final["boot_id"] == boot and
                final["floor"] == expected_floor and
                all(final[key] == before[key] for key in ("slot", "inventory", "signed",
                                                        "root_sha256", "boot_partition_sha256")),
                "protected-root-changed-after-rollback")
        state = final["trial_state"].decode()
        _, _, protected = slot_evidence(dest, boot.decode(), state, target.decode())
        require(protected == (0,) * 6, "protected-partition-writes-after-recovery")
        status, receipt = remote(dest, "failed-slot", boot.decode(), state, final_gen)
        require((status, receipt) == (1, b"BBINSTALL1\terror\trestore-not-confirmed\n"),
                "failed-slot-restore-refusal-not-verified")
        report("active_slot", final["slot"].decode())
        report("release", active["release"].decode())
        report("payload_id", active["payload"].decode())
        report("generation", final_gen)
        report("authenticated_release_floor", final["floor"].decode())
        report("verdict", "watchdog-rollback-verified")
        return
    raise Failure("recovery-acknowledgement-deadline")


def resume_failed_trial(dest, package, digest, directory, factory_sha, release, slot, floor,
                        generation, boot_id, protected_digest):
    require(re.fullmatch(r"r[0-9]{10}-[A-Za-z0-9._-]{1,52}", release) and
            slot in ("A", "B") and re.fullmatch(r"[1-9][0-9]{0,9}", floor) and
            0 < int(release[1:11]) == int(floor) and
            re.fullmatch(r"[1-9][0-9]{0,8}", generation) and 2 <= int(generation) <= 999999996 and
            re.fullmatch(runtime["BOOT_ID"], boot_id.encode()) and
            re.fullmatch(r"[a-f0-9]{64}", protected_digest), "invalid-expected-resume-identity")
    runtime["ssh_command"](dest, "sh -s")
    authority = runtime["factory_authority"](Path(directory), factory_sha)
    report("phase", "package-verification")
    with tempfile.TemporaryFile() as snapshot:
        _, fields, signed = package_input(Path(package), digest, snapshot, authority)
    require(int(fields["order"]) > int(floor), "unexpected-package-order")
    report("package_release", fields["release"].decode())
    report("package_sha256", digest)
    report("package_payload_id", fields["payload"].decode())
    report("expected_recovered_floor", floor)
    report("phase", "staged-reauthentication")
    before, binding = verify_staged(dest, boot_id.encode(), slot.encode(), int(generation), fields, signed,
                                    authority, release.encode(), protected_digest.encode())
    failed_trial_boot(dest, binding)
    report("phase", "supervised-trial")
    observe_recovery(dest, before, int(generation) - 1, fields, authority, expected_floor=floor.encode())


def deploy(dest, package, digest, directory, factory_sha, release=None, slot=None, floor=None,
           generation=None, *, mode="--install"):
    automatic = mode == "--install" and (release, slot, floor, generation) == (None,) * 4
    if not automatic:
        require(release and floor and re.fullmatch(r"r[0-9]{10}-[A-Za-z0-9._-]{1,52}", release) and
                slot in ("A", "B") and re.fullmatch(r"[1-9][0-9]{0,9}", floor) and
                0 < int(release[1:11]) <= int(floor), "invalid-expected-baseline")
    require((generation is None and mode == "--install") or
            (generation is not None and re.fullmatch(r"[1-9][0-9]{0,8}", generation)),
            "invalid-expected-generation")
    runtime["ssh_command"](dest, "sh -s")  # Validate before accessing local artifacts.
    authority = runtime["factory_authority"](Path(directory), factory_sha)
    report("phase", "package-verification")
    with tempfile.TemporaryFile() as snapshot:
        snapshot.write(INSTALL_HEADER)
        size, fields, signed = package_input(Path(package), digest, snapshot, authority)
        downgrade = mode == "--require-downgrade-refusal"
        cancel = mode == "--cancel-while-writing"
        tag = fields["release"].decode()
        report("package_sha256", digest)
        report("package_release", tag)
        report("package_payload_id", fields["payload"].decode())
        report("phase", "baseline-verification")
        before = runtime["collect"](dest, stderr=subprocess.DEVNULL,
                                    diagnostic=lambda data: ssh_diagnostic("baseline", data))
        gen, _, running = runtime["verify"](before, *authority)
        if automatic:
            release, slot, floor = (item.decode() for item in (running["release"], before["slot"], before["floor"]))
        require((running["release"], before["slot"], before["floor"]) ==
                (release.encode(), slot.encode(), floor.encode()) and gen <= 999999995 and
                (generation is None or gen == int(generation)), "baseline-identity-mismatch")
        require((int(fields["order"]) > int(floor)) != downgrade, "unexpected-package-order")
        report("baseline_boot_id", before["boot_id"].decode())
        report("baseline_generation", gen)
        report("baseline_release", release)
        report("baseline_slot", slot)
        report("baseline_floor", floor)
        report("phase", "native-installation")
        old_boot = before["boot_id"].decode()
        state = before["trial_state"].decode()
        next_slot = "B" if slot == "A" else "A"
        if downgrade or cancel:
            old_target, old_writes, old_protected = slot_evidence(dest, old_boot, state, next_slot)
            require(old_writes[2] == old_protected[2] == old_protected[5] == 0, "target-writes-in-flight")
            invalid = hashlib.sha256(b"BBINV1 invalid\n").hexdigest().encode()
            if cancel:
                require(old_target[0] != invalid, "target-already-invalid")
        extra = (next_slot,) if cancel else ()
        install_snapshot(dest, (old_boot, state, floor, size, digest, tag, *extra), snapshot, digest,
                         "release-order" if downgrade else "cancelled" if cancel else "ready")
        if downgrade or cancel:
            after = runtime["collect"](dest, stderr=subprocess.DEVNULL)
            runtime["verify"](after, *authority)
            require(all(before[key] == after[key] for key in (
                "boot_id", "slot", "trial_state", "signed", "inventory", "floor", "root_sha256", "boot_partition_sha256"
            )), "baseline-changed-after-attempt")
            target, writes, protected = slot_evidence(
                dest, old_boot, state, next_slot, old_writes[:2] if cancel else ())
            require(protected == old_protected, "protected-partition-writes")
            if downgrade:
                require((target, writes) == (old_target, old_writes), "downgrade-changed-target")
            else:
                require(target[:2] == (invalid, old_target[1]) and writes[0] > old_writes[0] and
                        writes[1] > old_writes[1] and writes[2] == 0, "interruption-write-evidence-inconclusive")
            report("target_write_delta", f"{writes[0] - old_writes[0]},{writes[1] - old_writes[1]}")
            report("verdict", "downgrade-refused" if downgrade else "interrupted-before-stage")
            return

    report("staged", tag)
    next_slot = next_slot.encode()
    ready = expected_ready(before["slot"], next_slot, gen + 1, fields)
    if mode == "--stage-only":
        status, proof = remote(dest, "staged-proof", old_boot, ready, gen + 1)
        require((status, proof) == (0, f"QLOTA1\tstaged\t{gen + 1}\n".encode()),
                "staged-state-unavailable")
        report("staged_generation", gen + 1)
        report("target_slot", next_slot.decode())
        report("verdict", "staged-awaiting-owner")
        return
    if mode == "--failed-trial":
        report("phase", "staged-reauthentication")
        staged, binding = verify_staged(dest, before["boot_id"], before["slot"], gen + 1, fields, signed,
                                        authority, running["release"], before["root_sha256"])
        require(all(staged[key] == before[key] for key in ("inventory", "signed", "boot_partition_sha256")),
                "protected-receipt-changed-after-staging")
        failed_trial_boot(dest, binding)
        report("phase", "supervised-trial")
        observe_recovery(dest, before, gen, fields, authority)
        return
    report("phase", "ordinary-reboot")
    mutation_receipt(dest, "reboot", (old_boot, ready, gen + 1), b"QLOTA1\treboot-request\tordinary\n",
                     statuses=(0, 255))
    report("phase", "supervised-trial")
    after, final_gen, health = observe(dest, before["boot_id"], gen, next_slot, fields, authority)
    report("boot_id", after["boot_id"].decode())
    report("generation", final_gen)
    report("active_slot", after["slot"].decode())
    report("release", tag)
    report("payload_id", fields["payload"].decode())
    report("active_slot_sha256", fields["image_sha256"].decode())
    report("boot_profile", fields["boot"].decode())
    report("authenticated_release_floor", after["floor"].decode())
    report("supervisor_final", health)
    report("verdict", "verified")


def main():
    probe_mode = len(sys.argv) == 3 and sys.argv[1] == "--probe-transport"
    resume = len(sys.argv) == 13 and sys.argv[1] == "--resume-failed-trial"
    ordinary_install = len(sys.argv) == 7 and sys.argv[1] == "--install"
    deploy_mode = len(sys.argv) in (10, 11) and sys.argv[1] in (
        "--install", "--failed-trial", "--stage-only", "--require-downgrade-refusal", "--cancel-while-writing")
    if not (probe_mode or resume or ordinary_install or deploy_mode):
        return 2
    scope = "qualification-staged-trial-resume" if resume else "qualification-local-installer"
    report("scope", "qualification-read-only-transport-probe" if probe_mode else scope)
    try:
        if probe_mode:
            probe_transport(sys.argv[2])
        elif resume:
            resume_failed_trial(*sys.argv[2:])
        else:
            deploy(*sys.argv[2:], mode=sys.argv[1])
    except Failure as error:
        report("reason", str(error))
        return error.status if 0 < error.status < 256 else 1
    except subprocess.TimeoutExpired:
        report("reason", "ssh-timeout")
        return 124
    except (OSError, ValueError, subprocess.CalledProcessError):
        report("reason", "local-input-or-tool-failed")
        return 1
    except KeyboardInterrupt:
        report("reason", "interrupted")
        return 130
    return 0


if __name__ == "__main__":
    result = main()
    if result:
        print("Qualification stopped. Review the evidence and reconcile native state before any further mutation.",
              file=sys.stderr)
    raise SystemExit(result)
