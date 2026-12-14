#!/usr/bin/env python3
"""Linux implementation of the SD-card inspection and exclusive flash helper."""

from dataclasses import asdict, dataclass
import fcntl
import hashlib
import hmac
import json
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import sys
import tempfile

DEV = Path("/dev")
SYS = Path("/sys")
PROC = Path("/proc")
CHUNK = 1024 * 1024
# Linux asm-generic block ioctls (x86-64 and AArch64 hosts).
BLKGETDISKSEQ = 0x80081280
BLKFLSBUF = 0x1261
WORKER_RECORD = re.compile(
    r"(?:phase=(?:worker-image|claim|write|flush|readback)|verdict=verified|"
    r"(?:written_bytes|readback_bytes|errno)=[0-9]{1,20}|readback_sha256=[a-f0-9]{64}|"
    r"reason=[a-z][a-z-]{0,63})"
)


class Refusal(Exception):
    """A failed precondition with a numeric exit status and a safe reason."""

    def __init__(self, reason, status=3):
        super().__init__(reason)
        self.status = status


def evidence(**fields):
    for key, value in fields.items():
        print(f"{key}={value}", flush=True)


def digest(stream, size, copy=None):
    result = hashlib.sha256()
    remaining = size
    while remaining:
        data = stream.read(min(CHUNK, remaining))
        if not data:
            raise Refusal("short-input", 4)
        result.update(data)
        if copy is not None:
            copy.write(data)
        remaining -= len(data)
    if stream.read(1):
        raise Refusal("input-size-changed", 4)
    return result.hexdigest()


def check_sha(observed, expected):
    if not hmac.compare_digest(observed, expected):
        raise Refusal("image-checksum-mismatch", 4)


def require_digest(value):
    if not re.fullmatch(r"[0-9a-f]{64}", value):
        raise Refusal("invalid-sha256-or-token", 2)


def device_number(info):
    return f"{os.major(info.st_rdev)}:{os.minor(info.st_rdev)}"


def sys_number(path):
    value = path.read_text(encoding="ascii").strip()
    if not re.fullmatch(r"[0-9]+", value):
        raise Refusal("invalid-device-metadata")
    return int(value)


def kernel_path(text):
    # mountinfo and /proc/swaps escape whitespace and backslashes as octal.
    return Path(re.sub(r"\\([0-7]{3})", lambda m: chr(int(m[1], 8)), text))


def check_inactive(disk, number):
    devices = {number}
    members = [disk, *(p for p in disk.iterdir() if (p / "partition").is_file())]
    for member in members:
        devices.add((member / "dev").read_text(encoding="ascii").strip())
        if any((member / "holders").iterdir()):
            raise Refusal("device-has-active-holder")

    with (PROC / "self/mountinfo").open(encoding="utf-8", errors="surrogateescape") as mounts:
        for line in mounts:
            fields, separator, filesystem = line.partition(" - ")
            if not separator or len(fields.split()) < 6 or len(filesystem.split()) < 3:
                raise Refusal("mount-status-unavailable")
            if fields.split()[2] in devices:
                raise Refusal("device-mounted")
            # Some filesystems expose a synthetic st_dev in mountinfo.
            source = kernel_path(filesystem.split()[1])
            if source.is_relative_to(DEV):
                try:
                    info = source.stat()
                except FileNotFoundError:
                    continue
                if stat.S_ISBLK(info.st_mode) and device_number(info) in devices:
                    raise Refusal("device-mounted")

    with (PROC / "swaps").open(encoding="utf-8", errors="surrogateescape") as swaps:
        if next(swaps, "").split() != ["Filename", "Type", "Size", "Used", "Priority"]:
            raise Refusal("swap-status-unavailable")
        for line in swaps:
            fields = line.split()
            if len(fields) != 5:
                raise Refusal("swap-status-unavailable")
            info = kernel_path(fields[0]).stat()
            if stat.S_ISBLK(info.st_mode):
                used = device_number(info)
            elif stat.S_ISREG(info.st_mode):
                used = f"{os.major(info.st_dev)}:{os.minor(info.st_dev)}"
            else:
                raise Refusal("swap-status-unavailable")
            if used in devices:
                raise Refusal("device-has-active-swap")


@dataclass(frozen=True)
class Target:
    node: str
    number: str
    diskseq: int
    capacity: int
    sector: int
    transport: str
    hardware: str
    topology: str
    boot_id: str

    def token(self, sha, size):
        encoded = json.dumps([asdict(self), sha, size], sort_keys=True).encode("ascii")
        return hashlib.sha256(encoded).hexdigest()


def target_details(requested, image_size):
    # Resolve an explicitly supplied /dev alias once, then use the canonical
    # whole-device node. Device and media identity are checked on the open fd.
    path = Path(requested)
    if not path.is_absolute() or not path.is_relative_to(DEV):
        raise Refusal("explicit-device-path-required")
    node = path.resolve(strict=True)
    if node.parent != DEV:
        raise Refusal("not-a-block-device")
    info = node.stat()
    if not stat.S_ISBLK(info.st_mode):
        raise Refusal("not-a-block-device")
    number = device_number(info)
    disk = (SYS / "dev/block" / number).resolve(strict=True)
    if (disk / "partition").exists():
        raise Refusal("target-is-a-partition")
    if (disk.name != node.name or not disk.is_relative_to(SYS / "devices")
            or (SYS / "block" / disk.name).resolve(strict=True) != disk
            or (disk / "dev").read_text(encoding="ascii").strip() != number):
        raise Refusal("whole-device-identity-unavailable")
    if sys_number(disk / "removable") != 1:
        raise Refusal("device-not-removable")
    if sys_number(disk / "ro") != 0:
        raise Refusal("device-read-only")

    device = (disk / "device").resolve(strict=True)
    if not device.is_relative_to(SYS / "devices"):
        raise Refusal("device-transport-unavailable")
    if re.fullmatch(r"mmcblk[0-9]+", disk.name):
        if (device / "type").read_text(encoding="ascii").strip() != "SD":
            raise Refusal("native-media-is-not-sd")
        hardware = (device / "cid").read_text(encoding="ascii").strip()
        if not re.fullmatch(r"[0-9a-fA-F]{32}", hardware) or int(hardware, 16) == 0:
            raise Refusal("sd-card-identity-unavailable")
        transport = "mmc-sd"
    else:
        usb = next((p for p in (device, *device.parents) if
                    (p / "subsystem").resolve() == SYS / "bus/usb" and
                    (p / "idVendor").is_file() and (p / "idProduct").is_file()), None)
        if usb is None:
            raise Refusal("device-is-not-usb-or-native-sd")
        hardware = ":".join((usb / name).read_text(encoding="ascii").strip()
                            for name in ("idVendor", "idProduct"))
        if not re.fullmatch(r"[0-9a-fA-F]{4}:[0-9a-fA-F]{4}", hardware):
            raise Refusal("usb-device-identity-unavailable")
        transport = "usb"

    capacity = sys_number(disk / "size") * 512
    sector = sys_number(disk / "queue/logical_block_size")
    if capacity <= 0 or capacity < image_size:
        raise Refusal("insufficient-device-capacity")
    if sector < 512 or sector > CHUNK or sector & (sector - 1) or image_size % sector:
        raise Refusal("image-not-aligned-to-device")
    diskseq = sys_number(disk / "diskseq")
    boot_id = (PROC / "sys/kernel/random/boot_id").read_text(encoding="ascii").strip()
    if not diskseq or not re.fullmatch(r"[a-f0-9-]{36}", boot_id):
        raise Refusal("media-generation-unavailable")
    check_inactive(disk, number)
    return Target(str(node), number, diskseq, capacity, sector, transport, hardware,
                  str(disk.relative_to(SYS)), boot_id)


def confirmed_target(device, sha, size, token):
    target = target_details(device, size)
    if not hmac.compare_digest(target.token(sha, size), token):
        raise Refusal("target-identity-does-not-match-inspection")
    return target


def verify_claim(fd, target):
    info = os.fstat(fd)
    if not stat.S_ISBLK(info.st_mode) or device_number(info) != target.number:
        raise Refusal("opened-device-identity-changed")
    diskseq = struct.unpack("=Q", fcntl.ioctl(fd, BLKGETDISKSEQ, bytes(8)))[0]
    if diskseq != target.diskseq or os.lseek(fd, 0, os.SEEK_END) != target.capacity:
        raise Refusal("opened-media-identity-or-capacity-changed")
    os.lseek(fd, 0, os.SEEK_SET)


def flash(image, sha, size, device, token):
    evidence(phase="worker-image")
    info = os.fstat(image.fileno())
    if not stat.S_ISREG(info.st_mode) or info.st_size != size or size <= 0:
        raise Refusal("invalid-image-descriptor", 4)
    check_sha(digest(image, size), sha)
    image.seek(0)

    evidence(phase="claim")
    target = confirmed_target(device, sha, size, token)
    fd = os.open(target.node, os.O_RDWR | os.O_EXCL | os.O_CLOEXEC | os.O_NOFOLLOW)
    try:
        # The kernel rejects an exclusive claim on an in-use block device,
        # including filesystems mounted in another namespace.
        if confirmed_target(device, sha, size, token) != target:
            raise Refusal("target-identity-changed")
        verify_claim(fd, target)

        evidence(phase="write")
        remaining = size
        while remaining:
            data = memoryview(image.read(min(CHUNK, remaining)))
            if not data:
                raise Refusal("image-ended-during-write", 5)
            remaining -= len(data)
            while data:
                written = os.write(fd, data)
                if not written:
                    raise Refusal("short-device-write", 5)
                data = data[written:]
        evidence(written_bytes=size)

        evidence(phase="flush")
        os.fsync(fd)
        # Invalidate host block caches before reading back from this same fd.
        fcntl.ioctl(fd, BLKFLSBUF)
        verify_claim(fd, target)

        evidence(phase="readback")
        observed = hashlib.sha256()
        remaining = size
        while remaining:
            data = os.read(fd, min(CHUNK, remaining))
            if not data:
                raise Refusal("short-device-readback", 6)
            observed.update(data)
            remaining -= len(data)
        evidence(readback_sha256=observed.hexdigest(), readback_bytes=size)
        if not hmac.compare_digest(observed.hexdigest(), sha):
            raise Refusal("readback-checksum-mismatch", 6)
        verify_claim(fd, target)
    finally:
        os.close(fd)
    evidence(verdict="verified")


def image_stream(path, owner=None):
    # Check an O_PATH descriptor first so even an unexpected device passed as
    # the image never gets opened for block I/O. Reopen exactly that inode.
    flags = os.O_PATH | os.O_CLOEXEC
    if owner is None:
        flags |= os.O_NOFOLLOW
    pinned = os.open(path, flags)
    try:
        info = os.fstat(pinned)
        if not stat.S_ISREG(info.st_mode) or not info.st_size:
            raise Refusal("expected-nonempty-regular-image", 4)
        if owner is not None and (info.st_uid != owner or info.st_nlink or
                                  stat.S_IMODE(info.st_mode) != 0o600):
            raise Refusal("invalid-image-descriptor", 4)
        stream = open(f"/proc/self/fd/{pinned}", "rb")
        return stream, info.st_size
    finally:
        os.close(pinned)


def worker_image(pid, descriptor):
    # Open the caller's already-open anonymous file. Passing image bytes via
    # sudo's stdin could relay them through pipes or an I/O logging plugin.
    uid = os.environ.get("SUDO_UID", "")
    if (not re.fullmatch(r"[1-9][0-9]{0,9}", uid) or
            not re.fullmatch(r"[1-9][0-9]{0,9}", pid) or
            not re.fullmatch(r"[0-9]{1,10}", descriptor)):
        raise Refusal("invalid-image-descriptor", 4)
    process = PROC / pid
    if process.stat().st_uid != int(uid):
        raise Refusal("invalid-image-descriptor", 4)
    stream, _ = image_stream(process / "fd" / descriptor, owner=int(uid))
    return stream


def invoke_worker(staged, sha, size, device, token):
    evidence(phase="elevation")
    print("Authorized destructive write. Keep the card connected through readback.",
          file=sys.stderr)
    command = ["/usr/bin/sudo", "--", "/usr/bin/python3", "-I", "-B", str(Path(__file__).resolve()),
               "--worker", sha, str(size), device, token, str(os.getpid()), str(staged.fileno())]
    result = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, check=False)
    records = result.stdout.decode("ascii", errors="replace").splitlines()
    for record in records:
        if WORKER_RECORD.fullmatch(record):
            print(record, flush=True)
    status = result.returncode if result.returncode >= 0 else 128 - result.returncode
    evidence(worker_exit=status)
    if status == 0 and (any(not WORKER_RECORD.fullmatch(record) for record in records) or
                        records.count("verdict=verified") != 1 or records[-1] != "verdict=verified"):
        raise Refusal("missing-or-invalid-worker-verdict", 6)
    return status


def caller(proof, mode, image_path, sha, device, *consent):
    evidence(phase="arguments")
    require_digest(sha)
    if mode == "--write":
        require_digest(consent[0])
        if os.geteuid() == 0:
            raise Refusal("launch-write-as-unprivileged-caller", 2)
    evidence(mode=mode[2:], phase="image")
    image, size = image_stream(image_path)
    with image:
        check_sha(digest(image, size), sha)
        evidence(image_sha256=sha, image_bytes=size, phase="target")
        target = target_details(device, size)
        token = target.token(sha, size)
        evidence(target=target.node, device_number=target.number, diskseq=target.diskseq,
                 capacity_bytes=target.capacity, sector_bytes=target.sector,
                 transport=target.transport, removable=1, inspection_token=token)
        print(f"{target.node} ({target.number}), {target.capacity} bytes, "
              f"{target.transport} removable, disk sequence {target.diskseq}", file=sys.stderr)
        print(f"Identity: {target.hardware} at {target.topology}", file=sys.stderr)

        if mode == "--inspect":
            print(f"Inspection token: {token}", file=sys.stderr)
            evidence(verdict="inspection-passed")
            return 0
        evidence(phase="authorization")
        if not hmac.compare_digest(token, consent[0]):
            raise Refusal("target-identity-does-not-match-inspection")

        evidence(phase="snapshot")
        image.seek(0)
        with tempfile.TemporaryFile(dir=proof) as snapshot:
            check_sha(digest(image, size, snapshot), sha)
            snapshot.flush()
            # Keep an anonymous read-only fd and close the writable handle.
            source = os.open(f"/proc/self/fd/{snapshot.fileno()}", os.O_RDONLY | os.O_CLOEXEC)
        with os.fdopen(source, "rb") as staged:
            return invoke_worker(staged, sha, size, device, token)


def main():
    args = sys.argv[1:]
    try:
        if args[:1] == ["--worker"]:
            if os.geteuid() != 0 or len(args) != 7:
                raise Refusal("invalid-privileged-invocation", 2)
            _, sha, size, device, token, pid, descriptor = args
            require_digest(sha)
            require_digest(token)
            if not re.fullmatch(r"[1-9][0-9]{0,18}", size):
                raise Refusal("invalid-image-size", 4)
            with worker_image(pid, descriptor) as image:
                flash(image, sha, int(size), device, token)
            return 0
        return caller(*args)
    except Refusal as error:
        evidence(reason=error)
        print(f"FLASH-IMAGE: {error}", file=sys.stderr)
        return error.status
    except OSError as error:
        evidence(reason="os-error", errno=error.errno or 0)
        print(f"FLASH-IMAGE: {error}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        evidence(reason="interrupted")
        return 130


if __name__ == "__main__":
    raise SystemExit(main())
