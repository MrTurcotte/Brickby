#!/usr/bin/env python3
"""Read-only validation of a running Brick against a qualified factory image."""

import base64
import hashlib
import os
from pathlib import Path
import re
import select
import stat
import subprocess
import sys
import tempfile
import time

MIB = 1024 * 1024
HEX = rb"[a-f0-9]{64}"
BOOT_ID = rb"[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}"
REMOTE_LIMIT = 16 * 1024
DIAGNOSTIC_LIMIT = 8 * 1024
SSH_TIMEOUT = 120
REMOTE = r'''
set -eu
set -o pipefail
export LC_ALL=C PATH=/usr/sbin:/usr/bin:/sbin:/bin
state=/var/lib/state/brickby-ab/ab08-integrated
app=/usr/share/tortos/card/Brickby
emit() { printf 'REL01C1\t%s\t%s\n' "$1" "$2"; }
fail() { emit error "$1"; exit 3; }
small() {
    [ -f "$1" ] && [ ! -L "$1" ] || return 1
    value=$(head -c "$(($2 + 1))" "$1" | base64) || return 1
    # Strip wrapping from BusyBox base64. The host verifies the decoded size.
    printf '%s' "$value" | tr -d '\n'
}
sha() {
    value=$(sha256sum "$1") || return 1
    printf '%s' "${value%% *}"
}
find_active() {
    awk -v a="$a" -v b="$b" -v p4="$p4" -v p5="$p5" '
    function opt(list, name) { return index("," list ",", "," name ",") != 0 }
    {
        for (i=7; i<NF && $i!="-"; i++);
        if (i+3>NF) {bad=1; next}
        t=$(i+1); super=$(i+3)
        if ($5=="/") {
            roots++
            if ($4!="/" || t!="squashfs" || !opt($6,"ro") || !opt(super,"ro")) bad=1
            if ($3==a) active="A"; else if ($3==b) active="B"; else bad=1
        }
        if ($5=="/var/lib/state") {
            states++
            if ($3!=p4 || $4!="/" || t!="ext4" || !opt($6,"rw") || !opt(super,"rw") ||
                !opt($6,"nosuid") || !opt($6,"nodev")) bad=1
        }
        if ($5=="/mnt/SDCARD") {
            cards++
            if ($3!=p5 || $4!="/" || t!="exfat" || !opt($6,"rw") || !opt(super,"rw")) bad=1
        }
        if ($3==a) mounts_a++
        if ($3==b) mounts_b++
    }
    END {
        if (bad || roots!=1 || states!=1 || cards!=1 ||
            (active=="A" && (mounts_a!=1 || mounts_b)) ||
            (active=="B" && (mounts_b!=1 || mounts_a))) exit 1
        print active
    }' "${1:-/proc/self/mountinfo}"
}
[ "$(id -u)" = 0 ] || fail root-session-required
for entry in '1 boot 8192 131072' '2 plastron-root 139264 524288' \
             '3 plastron-root-b 663552 524288' '4 plastron-state 1187840 32768' \
             '5 tortos 1220608 -'; do
    set -- $entry
    p=/sys/class/block/mmcblk0p$1
    [ -b "/dev/mmcblk0p$1" ] && grep -qx "PARTNAME=$2" "$p/uevent" &&
        [ "$(cat "$p/start")" = "$3" ] || fail partition-layout
    [ "$4" = - ] || [ "$(cat "$p/size")" = "$4" ] || fail partition-layout
done
a=$(cat /sys/class/block/mmcblk0p2/dev)
b=$(cat /sys/class/block/mmcblk0p3/dev)
p4=$(cat /sys/class/block/mmcblk0p4/dev)
p5=$(cat /sys/class/block/mmcblk0p5/dev)
slot=$(find_active) || fail runtime-mounts
case "$slot" in A) active=/dev/mmcblk0p2; other=B;; B) active=/dev/mmcblk0p3; other=A;; *) fail active-root;; esac
boot=$(cat /proc/sys/kernel/random/boot_id)
before=$(small "$state/trial-state" 511) || fail transaction-record
receipt=$(small "$state/inventory-$slot" 362) || fail active-inventory
signed=$(small "$state/signed-$slot" 4170) || fail active-signature

floor=-
if [ "${pending_success:-0}" = 0 ]; then
    floor=$(/usr/sbin/brickby-update release-floor) || fail native-release-floor
    tab=$(printf '\t')
    case "$floor" in "BBINSTALL1${tab}release-floor${tab}"*) ;; *) fail native-release-floor;; esac
    floor=${floor#*"release-floor$tab"}
fi
boot_sha=$(sha /dev/mmcblk0p1) || fail read-boot-partition
root_sha=$(sha "$active") || fail read-active-root
version=$(small "$app/VERSION" 129) || fail version-file
payload=$(small "$app/PAYLOAD-ID" 65) || fail payload-file
policy=$(small /usr/share/brickby/update-policy 255) || fail trust-policy

other_state=absent
for f in "$state/inventory-$other" "$state/signed-$other"; do
    if [ -e "$f" ] || [ -L "$f" ]; then other_state=present; fi
done
diagnostic=-
if [ -e "$state/trial-diagnostic" ] || [ -L "$state/trial-diagnostic" ]; then
    diagnostic=$(small "$state/trial-diagnostic" 383) || fail supervisor-diagnostic
fi
supervisor=absent
for name in ab08-wdt-good ab08-wdt-wait; do
    for comm in /proc/[0-9]*/comm; do
        [ "$(cat "$comm" 2>/dev/null || :)" = "$name" ] || continue
        [ "$supervisor" = absent ] || fail supervisor-process
        supervisor=$name
    done
done

# Reject a reboot, slot change or changed authority during collection.
[ "$boot" = "$(cat /proc/sys/kernel/random/boot_id)" ] &&
    [ "$slot" = "$(find_active)" ] &&
    [ "$before" = "$(small "$state/trial-state" 511)" ] &&
    [ "$receipt" = "$(small "$state/inventory-$slot" 362)" ] &&
    [ "$signed" = "$(small "$state/signed-$slot" 4170)" ] || fail runtime-changed
emit boot_id "$boot"
emit slot "$slot"
emit trial_state "$before"
emit inventory "$receipt"
emit signed "$signed"
emit other_inventory "$other_state"
emit floor "$floor"
emit boot_partition_sha256 "$boot_sha"
emit root_sha256 "$root_sha"
emit version "$version"
emit payload "$payload"
emit policy "$policy"
emit supervisor "$supervisor"
emit diagnostic "$diagnostic"
'''
FIELDS = {"boot_id", "slot", "trial_state", "inventory", "signed", "other_inventory",
          "floor", "boot_partition_sha256", "root_sha256", "version", "payload", "policy",
          "supervisor", "diagnostic"}
REMOTE_ERRORS = {"root-session-required", "partition-layout", "runtime-mounts", "active-root",
                 "transaction-record", "active-inventory", "active-signature", "native-release-floor",
                 "read-boot-partition", "read-active-root", "version-file", "payload-file", "trust-policy",
                 "supervisor-diagnostic", "supervisor-process", "runtime-changed"}


class Failure(Exception):
    def __init__(self, reason, status=3):
        super().__init__(reason)
        self.status = status


def require(predicate, reason):
    if not predicate:
        raise Failure(reason)


def bounded_file(path, limit):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, "rb") as stream:
        require(stat.S_ISREG(os.fstat(fd).st_mode), "unexpected-local-input-type")
        data = stream.read(limit + 1)
    require(0 < len(data) <= limit, "invalid-local-input-size")
    return data


def manifest_fields(data):
    token = rb"[A-Za-z0-9][A-Za-z0-9._+-]{0,31}"
    pattern = (rb"BBUP1\nkey=(" + token + rb")\nhardware=brick-ab-v1\nboot=(" + HEX +
               rb")\nstate=(" + token + rb")\nrelease=(r([0-9]{10})-[A-Za-z0-9._-]{1,52})" +
               rb"\nversion=([A-Za-z0-9][A-Za-z0-9._+-]{0,127})\npayload_id=(" + HEX +
               rb")\nroot_bytes=([1-9][0-9]{1,8})\nroot_sha256=(" + HEX +
               rb")\nimage_sha256=(" + HEX + rb")\n")
    match = re.fullmatch(pattern, data)
    require(match and int(match[5]) and 96 <= int(match[8]) <= 256 * MIB, "invalid-qualified-manifest")
    return dict(zip(("key", "boot", "state", "release", "order", "version", "payload",
                     "root_bytes", "root_sha256", "image_sha256"), match.groups(), strict=True))


def inspect_factory(path, expected_sha, expected_slot):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, "rb") as image:
        require(stat.S_ISREG(os.fstat(fd).st_mode) and os.fstat(fd).st_size > 596 * MIB,
                "invalid-factory-image")
        require(hashlib.file_digest(image, "sha256").hexdigest() == expected_sha, "factory-image-sha256")
        image.seek(4 * MIB)
        digest = hashlib.sha256()
        for _ in range(64):
            data = image.read(MIB)
            require(len(data) == MIB, "factory-boot-extent")
            digest.update(data)
        slot_digest = hashlib.sha256()
        for _ in range(256):
            data = image.read(MIB)
            require(len(data) == MIB, "factory-slot-extent")
            slot_digest.update(data)
    require(slot_digest.hexdigest().encode() == expected_slot, "factory-manifest-slot-mismatch")
    return digest.hexdigest().encode("ascii")


def ssh_command(dest, command):
    require(re.fullmatch(r"[A-Za-z0-9_.@:%\[\]-]+", dest) and not dest.startswith("-"),
            "invalid-ssh-destination")
    return ["ssh", "-T", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes",
           "-o", "UpdateHostKeys=no", "-o", "ClearAllForwardings=yes",
           "-o", "ForwardAgent=no", "-o", "ForwardX11=no",
           "-o", "ConnectTimeout=10", "--", dest, command]


def ssh_capture(dest, command, stream, timeout=SSH_TIMEOUT, stderr=None, *, diagnostic=None):
    cmd = ssh_command(dest, command)
    environment = os.environ | {"LC_ALL": "C"} if diagnostic else None
    with subprocess.Popen(cmd, stdin=stream, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE if diagnostic else stderr, env=environment) as ssh:
        deadline = time.monotonic() + timeout
        response = bytearray()
        errors = bytearray()
        pipes = [ssh.stdout, ssh.stderr] if diagnostic else [ssh.stdout]
        try:
            while pipes:
                remaining = deadline - time.monotonic()
                ready = select.select(pipes, [], [], remaining)[0] if remaining > 0 else []
                if not ready:
                    raise Failure("ssh-timeout", 124)
                for pipe in ready:
                    chunk = os.read(pipe.fileno(), 4096)
                    if not chunk:
                        pipes.remove(pipe)
                    elif pipe is ssh.stdout:
                        response.extend(chunk)
                        require(len(response) <= REMOTE_LIMIT, "oversized-runtime-response")
                    else:
                        errors.extend(chunk[:DIAGNOSTIC_LIMIT - len(errors)])
            status = ssh.wait(timeout=max(deadline - time.monotonic(), 0.01))
        except BaseException:
            ssh.kill()
            raise
        finally:
            if diagnostic and errors:
                diagnostic(bytes(errors))
    return status, bytes(response)


def collect(dest, *, pending_success=False, include_floor=True, timeout=SSH_TIMEOUT, stderr=None,
            diagnostic=None):
    with tempfile.TemporaryFile() as script:
        if pending_success or not include_floor:
            script.write(b"pending_success=1\n")
        script.write(REMOTE.encode("ascii"))
        script.seek(0)
        status, response = ssh_capture(dest, "sh -s", script, timeout, stderr, diagnostic=diagnostic)
    lines = response.splitlines(keepends=True)
    if status:
        error = re.fullmatch(rb"REL01C1\terror\t([a-z-]+)\n", lines[0]) if len(lines) == 1 else None
        reason = error[1].decode("ascii") if error else ""
        raise Failure(reason if reason in REMOTE_ERRORS else "ssh-or-remote-command-failed", status)
    record = {}
    for line in lines:
        match = re.fullmatch(rb"REL01C1\t([a-z_0-9]+)\t([!-~]+)\n", line)
        require(match, "malformed-runtime-response")
        key = match[1].decode("ascii")
        require(key in FIELDS and key not in record, "unexpected-runtime-field")
        record[key] = match[2]
    require(record.keys() == FIELDS, "incomplete-runtime-response")
    return record


def decoded(record, key, maximum):
    try:
        data = base64.b64decode(record[key], validate=True)
    except ValueError as error:
        raise Failure("invalid-runtime-encoding") from error
    require(0 < len(data) <= maximum, "invalid-runtime-record-size")
    return data


def verify_signature(public, signature, manifest):
    with tempfile.TemporaryDirectory(prefix="rel01-c-public-") as work:
        sig, data, key = (Path(work) / name for name in ("signature", "manifest", "public.pem"))
        sig.write_bytes(signature)
        data.write_bytes(manifest)
        key.write_bytes(public)
        result = subprocess.run(["openssl", "pkeyutl", "-verify", "-pubin", "-inkey", key,
                                 "-rawin", "-sigfile", sig, "-in", data],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        require(result.returncode == 0, "active-signature-verification-failed")


def verify(record, factory_manifest, factory, public, public_hex, boot_sha, *,
           pending_success=False, pending_failure=None, staged=None):
    slot = record["slot"]
    require(slot in (b"A", b"B") and re.fullmatch(BOOT_ID, record["boot_id"]), "invalid-runtime-identity")
    result = rb"success\n([A-Za-z0-9._-]{1,64})" if pending_success else rb"none\n-"
    if pending_failure is not None:
        require(not pending_success, "conflicting-pending-kind")
        result = rb"incomplete\n" + re.escape(pending_failure)
    phase = rb"ready" if pending_success else rb"attempted"
    raw_state = decoded(record, "trial_state", 511)
    if staged is None:
        state = re.fullmatch(rb"BBAB1\n([0-9]{9})\n([AB])\n-\nstable\n" + result + rb"\n", raw_state)
        require(state and int(state[1]) and state[2] == slot, "active-root-disagrees-with-stable-state")
    else:
        state = re.match(rb"BBAB2\n([0-9]{9})\n([AB])\n([AB])\nready\npending\n", raw_state)
        require(not pending_success and pending_failure is None and raw_state == staged and
                state and int(state[1]) > 1 and state[2] == slot and state[3] != slot,
                "unexpected-staged-transaction")
    generation = int(state[1])
    # A staged record advances the generation by one without changing the
    # confirmation of the running root.
    running_generation = generation - (staged is not None)
    envelope = decoded(record, "signed", 4170)
    require(envelope[:10] == b"BBMETA1\n" + slot + b"\n", "active-signed-manifest-mismatch")
    manifest = envelope[74:]
    fields = manifest_fields(manifest)
    if running_generation == 1:
        require(manifest == factory_manifest, "initial-factory-manifest-mismatch")
    require(all(fields[k] == factory[k] for k in ("key", "boot", "state")) and
            int(fields["order"]) >= int(factory["order"]), "active-manifest-outside-factory-authority")
    verify_signature(public, envelope[10:74], manifest)
    receipt = re.fullmatch(rb"BBAB2\n([0-9]{9})\n([AB])\n([AB])\n" + phase + rb"\npending\n"
                           rb"([^\n]+)\n([^\n]+)\n([^\n]+)\n([^\n]+)\n",
                           decoded(record, "inventory", 362))
    require(receipt and int(receipt[1]) and receipt[2] != slot and receipt[3] == slot and
            receipt.groups()[3:] == tuple(fields[k] for k in ("release", "version", "payload", "image_sha256")),
            "active-inventory-identity")
    require(record["other_inventory"] in (b"absent", b"present"), "invalid-other-slot-status")
    if running_generation == 1:
        require(slot == b"A" and receipt[1] == b"000000001" and
                record["other_inventory"] == (b"present" if staged is not None else b"absent"),
                "initial-factory-enrollment-mismatch")
    elif pending_success:
        require(int(receipt[1]) + 2 == generation and state[3] == fields["release"],
                "pending-inventory-identity")
    else:
        require(int(receipt[1]) + 2 < running_generation, "active-inventory-not-confirmed")
    require(decoded(record, "version", 129) == fields["version"] + b"\n", "running-version-mismatch")
    require(decoded(record, "payload", 65) == fields["payload"] + b"\n", "running-payload-mismatch")
    policy = (b"BBTRUST2\nkey=" + fields["key"] + b"\npublic=" + public_hex +
              b"\nstate=" + fields["state"] + b"\norder=" + fields["order"] + b"\n")
    require(decoded(record, "policy", 255) == policy, "immutable-trust-mismatch")
    require(record["root_sha256"] == fields["image_sha256"], "active-slot-digest-mismatch")
    require(record["boot_partition_sha256"] == boot_sha, "shared-boot-partition-mismatch")
    floor = record["floor"]
    if pending_success or pending_failure is not None or staged is not None:
        require(floor == b"-", "unexpected-pending-floor")
    else:
        require(re.fullmatch(rb"[1-9][0-9]{0,9}", floor) and int(floor) >= int(fields["order"]) and
                (generation != 1 or int(floor) == int(fields["order"])), "authenticated-floor-mismatch")

    supervisor = record["supervisor"]
    require(supervisor in (b"absent", b"ab08-wdt-good"), "supervisor-state-inconsistent")
    diagnostic = record["diagnostic"]
    health = "confirmed-process-only" if supervisor == b"ab08-wdt-good" else "unavailable"
    if diagnostic != b"-":
        data = decoded(record, "diagnostic", 383)
        diag = re.fullmatch(rb"BBDIAG1\t(" + BOOT_ID +
                            rb")\t([0-9]{9})\t([AB])\t([A-Za-z0-9._-]{1,64})\t"
                            rb"([a-z-]+)\t([a-z-]+)\t([a-z-]+)\t[0-9]{1,20}\t[0-9]{1,20}\t"
                            rb"-?[0-9]{1,10}\t-?[0-9]{1,10}\n", data)
        require(diag, "malformed-supervisor-diagnostic")
        if diag[1] == record["boot_id"]:
            require(diag[3] == slot and diag[4] == fields["release"] and
                    diag.groups()[4:] == (b"confirmation-durable", b"confirmed", b"confirmed") and
                    int(diag[2]) == int(receipt[1]) + 1 and
                    running_generation == int(diag[2]) + (1 if pending_success else 2) and
                    supervisor == b"ab08-wdt-good", "current-supervisor-confirmation-mismatch")
            health = "current-confirmation-and-process"
        elif health == "unavailable":
            health = "prior-boot-diagnostic"
    if running_generation == 1:
        require(supervisor == b"absent", "unexpected-trial-supervisor-on-factory-boot")
        health = "factory-boot-no-supervised-trial"
    return generation, health, fields


def factory_authority(directory, expected_sha):
    require(re.fullmatch(r"[a-f0-9]{64}", expected_sha), "invalid-factory-sha256")
    manifest = bounded_file(directory / "prepared/unsigned-manifest", 4096)
    fields = manifest_fields(manifest)
    public = bounded_file(directory / "qualification-public.pem", 1024)
    der = subprocess.check_output(["openssl", "pkey", "-pubin", "-pubout", "-outform", "DER"],
                                  input=public, stderr=subprocess.DEVNULL)
    require(len(der) == 44 and der[:12].hex() == "302a300506032b6570032100", "invalid-qualification-public-key")
    boot_sha = inspect_factory(directory / "factory.img", expected_sha, fields["image_sha256"])
    return manifest, fields, public, der[12:].hex().encode(), boot_sha


def main():
    if len(sys.argv) != 4:
        return 2
    dest, directory, expected_sha = sys.argv[1:]
    print("phase=qualified-inputs", flush=True)
    try:
        authority = factory_authority(Path(directory), expected_sha)
        print("phase=runtime-collection", flush=True)
        record = collect(dest)
        print("phase=runtime-verification", flush=True)
        generation, health, fields = verify(record, *authority)
    except Failure as error:
        print(f"reason={error}")
        return error.status if error.status >= 0 else 128 - error.status
    except subprocess.TimeoutExpired:
        print("reason=ssh-timeout")
        return 124
    except KeyboardInterrupt:
        print("reason=interrupted")
        return 130
    except (OSError, subprocess.CalledProcessError):
        print("reason=local-io-or-verification-tool-failed")
        return 1
    print(f"factory_sha256={expected_sha}\nboot_id={record['boot_id'].decode()}\ngeneration={generation}\n"
          f"active_slot={record['slot'].decode()}\nrelease={fields['release'].decode()}\n"
          f"version={fields['version'].decode()}\npayload_id={fields['payload'].decode()}\n"
          f"boot_profile={fields['boot'].decode()}\nboot_partition_sha256={authority[-1].decode()}\n"
          f"active_slot_sha256={record['root_sha256'].decode()}\n"
          f"authenticated_release_floor={record['floor'].decode()}\n"
          f"persistent_state=verified-ext4-and-stable-record\n"
          f"enrollment={'factory-A' if generation == 1 else 'confirmed-active'}\n"
          f"supervisor={health}\nverdict=verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
