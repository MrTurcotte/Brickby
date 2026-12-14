"""Brick boot and SquashFS policy checks without extracting filesystem trees."""

import hashlib
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import zlib

from payload_identity import identity, MARKER


MIB = 1024 * 1024
SMALL_FILE = 64 * 1024
ARM64 = 183
# The Brick's ARM64 4.9 kernel uses 4 KiB pages and a 39-bit user VA.
PAGE_SIZE = 4096
TASK_SIZE = 1 << 39
# boot.cmd gives unlz4 a 0x2000000 output buffer.
KERNEL_LIMIT = 32 * MIB
ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
ELF_SEGMENT = struct.Struct("<IIQQQQQQ")
UBOOT_HEADER = struct.Struct(">7I4B32s")
ARCHIVE_MODES = {b".": 0o40700, b"dev": 0o40755, b"sys": 0o40755,
                 b"root": 0o40755, b"rdinit": 0o100755}
OS_RELEASE = b"usr/lib/os-release"
INITTAB = b"etc/inittab"
UPDATE_TRUST = b"usr/share/brickby/update-policy"
INSTALLER = b"usr/sbin/brickby-update"
SSH_SERVICE = b"etc/init.d/brickby-ssh"
STATE_SERVICE = b"etc/init.d/brickby-state"
APP_SERVICE = b"etc/init.d/brickby"
OVERLAY = Path(__file__).resolve().with_name("rootfs-overlay")
PVR_FIRMWARE = b"lib/firmware/rgx.fw.22.102.54.38"
PVR_CHECKSUMS = OVERLAY.parents[2] / "package/pvr-ge8300/files.sha256"
STATE = b"var/lib/state"
SEED = b"usr/share/tortos/card"
APP_SEED = SEED + b"/Brickby"
APP_LAUNCH = APP_SEED + b"/launch.sh"
APP_EXECUTABLE = APP_SEED + b"/brickby.elf"
APP_ROOT = b"/" + APP_SEED
APP_VERSION = APP_SEED + b"/VERSION"
APP_MARKER = APP_SEED + b"/" + MARKER
BINARY_MAGIC = b"SQFSBIN\0\1\0"
RECORD = struct.Struct("<BI")
ENTRY_FIELDS = struct.Struct("<QIIIqI")
EXTENT = struct.Struct("<QQQ")
INTEGER = struct.Struct("<Q")
ENTRY, METADATA_END, DATA, HOLE, FILE_END, STREAM_END = range(1, 7)
METADATA_LIMIT = 16 * MIB
ENTRY_LIMIT = 131072
CONTENT_PATHS = (UPDATE_TRUST, OS_RELEASE, INITTAB, SSH_SERVICE, STATE_SERVICE, APP_SERVICE, APP_LAUNCH, APP_VERSION, APP_MARKER)
KEY_NAME = re.compile(rb"(?:authorized_keys2?|known_hosts2?|id_(?:rsa|dsa|ecdsa|ed25519)(?:_sk)?(?:\.pub)?|"
                      rb"ssh_host_.*_key(?:\.pub)?|dropbear_.*_host_key(?:\.pub)?)")


def bounded_file(path, limit):
    with path.open("rb") as source:
        data = source.read(limit + 1)
    if not data or len(data) > limit:
        raise ValueError(f"empty or oversized boot input: {path.name}")
    return data


def arm64_rdinit(data):
    if len(data) < ELF_HEADER.size or data[:7] != b"\x7fELF\x02\x01\x01":
        raise ValueError("initramfs rdinit is not little-endian ELF64")
    (_, kind, machine, version, entry, phoff, _, flags, ehsize, phsize,
     count, _, _, _) = ELF_HEADER.unpack_from(data)
    if (kind not in (2, 3) or machine != ARM64 or version != 1 or ehsize != ELF_HEADER.size
            or flags or phsize != ELF_SEGMENT.size or not count or phoff < ehsize
            or count * phsize > PAGE_SIZE or entry % 4
            or phoff + count * phsize > len(data)):
        raise ValueError("initramfs rdinit has invalid ARM64 executable headers")

    executable_entry = False
    previous_end = 0
    for offset in range(phoff, phoff + count * phsize, phsize):
        segment, flags, start, address, _, size, memory, align = ELF_SEGMENT.unpack_from(data, offset)
        if segment == 3:
            raise ValueError("initramfs rdinit requires an ELF interpreter")
        if segment == 1:
            if (size > memory or start + size > len(data)
                    or address < previous_end or address + memory > TASK_SIZE
                    or (address - start) % PAGE_SIZE
                    or (align > 1 and (align & (align - 1) or (address - start) % align))):
                raise ValueError("initramfs rdinit has an invalid load segment")
            previous_end = address + memory
            if memory and address // PAGE_SIZE <= entry // PAGE_SIZE <= (previous_end - 1) // PAGE_SIZE:
                # A later LOAD can replace a shared page's mapping.
                executable_entry = bool(flags & 1 and address <= entry and entry + 4 <= address + size)
    if not executable_entry:
        raise ValueError("initramfs rdinit has no executable entry point")


def verify_initramfs(path, rdinit):
    expected = bounded_file(rdinit, 8 * MIB)
    limit = len(expected) + 4096
    compressed = bounded_file(path, limit + SMALL_FILE)
    decoder = zlib.decompressobj(31)
    try:
        data = decoder.decompress(compressed, limit + 1)
    except zlib.error as error:
        raise ValueError("invalid initramfs gzip stream") from error
    if len(data) > limit or not decoder.eof or decoder.unused_data:
        raise ValueError("truncated, oversized or trailing initramfs gzip data")

    seen = set()
    offset = 0
    while offset + 110 <= len(data):
        if data[offset:offset + 6] != b"070701":
            raise ValueError("invalid initramfs newc magic")
        fields = data[offset + 6:offset + 110]
        if not re.fullmatch(rb"[0-9a-fA-F]{104}", fields):
            raise ValueError("invalid initramfs newc numeric field")
        _, mode, uid, gid, links, _, size, _, _, rmajor, rminor, namesize, checksum = (
            int(fields[index:index + 8], 16) for index in range(0, len(fields), 8)
        )
        name_start = offset + 110
        name_end = name_start + namesize
        payload = (name_end + 3) & ~3
        end = payload + size
        next_offset = (end + 3) & ~3
        if (not 2 <= namesize <= 32 or next_offset > len(data)
                or data[name_end - 1] != 0 or b"\0" in data[name_start:name_end - 1]
                or any(data[name_end:payload]) or any(data[end:next_offset])
                or checksum or rmajor or rminor):
            raise ValueError("invalid initramfs newc entry bounds or padding")
        name = data[name_start:name_end - 1]
        if name == b"TRAILER!!!":
            if (size or mode or links != 1 or seen != ARCHIVE_MODES.keys()
                    or len(data) - next_offset > 511 or any(data[next_offset:])):
                raise ValueError("incomplete initramfs or unexpected newc trailing content")
            return
        if name not in ARCHIVE_MODES or name in seen or mode != ARCHIVE_MODES[name]:
            raise ValueError(f"unexpected initramfs path, type, mode or duplicate: {name!r}")
        if uid != 0 or gid != 0:
            raise ValueError(f"initramfs entry is not owned by numeric root: {name!r} (uid={uid}, gid={gid})")
        seen.add(name)
        if name == b"rdinit":
            if links != 1 or data[payload:end] != expected:
                raise ValueError("initramfs rdinit differs from the staged target executable")
            arm64_rdinit(expected)
        elif size or not links:
            raise ValueError("invalid initramfs directory")
        offset = next_offset
    raise ValueError("initramfs newc trailer missing")


def verify_script(path, boot_cmd):
    expected = bounded_file(boot_cmd, SMALL_FILE)
    script = bounded_file(path, UBOOT_HEADER.size + 8 + SMALL_FILE)
    if len(script) < UBOOT_HEADER.size + 8:
        raise ValueError("short U-Boot script")
    (magic, header_crc, _, size, load, entry, data_crc, os_id, arch, kind, compression,
     _) = UBOOT_HEADER.unpack_from(script)
    header = script[:UBOOT_HEADER.size]
    payload = script[UBOOT_HEADER.size:]
    if (magic != 0x27051956 or (os_id, arch, kind, compression) != (5, 22, 6, 0)
            or load or entry or size != len(payload)
            or header_crc != zlib.crc32(header[:4] + bytes(4) + header[8:])
            or data_crc != zlib.crc32(payload)):
        raise ValueError("invalid U-Boot script header or checksum")
    if payload != struct.pack(">II", len(expected), 0) + expected:
        raise ValueError("U-Boot script differs from snapshotted boot.cmd")


def compare_kernel(boot, lz4):
    image_path = boot / "Image"
    compressed_path = boot / "Image.lz4"
    if not 0 < image_path.stat().st_size <= KERNEL_LIMIT:
        raise ValueError("boot Image exceeds the U-Boot decode bounds or is empty")
    with compressed_path.open("rb") as frame:
        length = os.fstat(frame.fileno()).st_size
        header = frame.read(7)
        # The Brick recipe emits one standard frame with independent blocks
        # and no dictionary, optional size field or checksums beyond the header.
        if (not 7 <= length <= 64 * MIB
                or len(header) != 7 or header[:5] != b"\x04\x22\x4d\x18\x60"
                or header[5] not in (0x40, 0x50, 0x60, 0x70)):
            raise ValueError("unexpected kernel LZ4 frame format")
        block_limit = 1 << (8 + 2 * (header[5] >> 4))
        while True:
            field = frame.read(4)
            if len(field) != 4:
                raise ValueError("kernel LZ4 decoding failed: missing end mark or truncated block")
            block = int.from_bytes(field, "little")
            if block == 0:
                if frame.read(1):
                    raise ValueError("trailing data after kernel LZ4 frame")
                break
            size = block & 0x7fffffff
            if not 0 < size <= block_limit or frame.tell() + size + 4 > length:
                raise ValueError("kernel LZ4 decoding failed: invalid block extent")
            frame.seek(size, os.SEEK_CUR)
    with subprocess.Popen([lz4, "-d", "-c", compressed_path], stdout=subprocess.PIPE) as decoder:
        try:
            with image_path.open("rb") as image:
                for block in iter(lambda: image.read(MIB), b""):
                    if decoder.stdout.read(len(block)) != block:
                        raise ValueError("decoded Image.lz4 differs from boot Image")
            if decoder.stdout.read(1):
                raise ValueError("decoded Image.lz4 is longer than boot Image")
            if decoder.wait():
                raise ValueError("Image.lz4 decoding failed")
        finally:
            if decoder.poll() is None:
                decoder.kill()


def verify_boot_contents(boot, work, host):
    verify_initramfs(boot / "initramfs.cpio.gz", work / "initramfs/rdinit")
    verify_script(boot / "boot.scr", work / "boot.cmd")
    compare_kernel(boot, host / "bin/lz4")


def read_exact(stream, count):
    data = stream.read(count)
    if len(data) != count:
        raise EOFError("truncated SquashFS binary stream")
    return data


def verify_entry_path(path):
    parts = path.split(b"/")
    if b"\0" in path or (path and any(part in (b"", b".", b"..") for part in parts)):
        raise ValueError("invalid SquashFS entry path")
    name = parts[-1]
    if (b".ssh" in parts or KEY_NAME.fullmatch(name)
            or name in (b".screenscraper.env", b"tortos-ss.env", b"ss_creds.h", b"brickby-state-tool")
            or path == b"etc/init.d/S50dropbear"
            or (path.startswith(SEED + b"/") and name.lower() == b"ssh.enabled")):
        raise ValueError(f"forbidden credential, host-tool or startup path: {path!r}")
    if path.startswith(STATE + b"/"):
        raise ValueError("unexpected contents in persistent state mount point")
    if path in (SEED + b"/TortOS", SEED + b"/ChaOS", b"etc/init.d/tortos",
                APP_SEED + b"/tortos.elf", b"usr/sbin/tortos-update"):
        raise ValueError(f"legacy application path in native image: {path!r}")


def pvr_firmware_digest():
    vendor_path = b"lib64/firmware/rgx.fw.22.102.54.38"
    for line in bounded_file(PVR_CHECKSUMS, SMALL_FILE).splitlines():
        fields = line.split()
        if len(fields) == 2 and fields[1] == vendor_path and re.fullmatch(rb"[0-9a-f]{64}", fields[0]):
            return fields[0].decode("ascii")
    raise ValueError("missing pinned PowerVR firmware checksum")


def binary_metadata(stream, path_inodes=None):
    entries = {}
    inodes = {}
    files = {}
    metadata_size = 0
    while True:
        tag, length = RECORD.unpack(read_exact(stream, RECORD.size))
        if (tag, length) == (METADATA_END, 0):
            break
        metadata_size += RECORD.size + length
        if (tag != ENTRY or not ENTRY_FIELDS.size <= length <= 128 * 1024
                or metadata_size > METADATA_LIMIT or len(entries) >= ENTRY_LIMIT):
            raise ValueError("invalid or oversized SquashFS binary metadata")
        body = read_exact(stream, length)
        inode, mode, uid, gid, mtime, path_len = ENTRY_FIELDS.unpack_from(body)
        end = ENTRY_FIELDS.size + path_len
        if not 0 < inode <= ENTRY_LIMIT or end > length:
            raise ValueError("invalid SquashFS entry fields")
        path = body[ENTRY_FIELDS.size:end]
        extra = body[end:]
        verify_entry_path(path)
        if path in entries:
            raise ValueError("duplicate SquashFS entry")
        if path and stat.S_IFMT(entries.get(path.rpartition(b"/")[0], (0, b""))[0]) != stat.S_IFDIR:
            raise ValueError("SquashFS entry lacks a directory parent")
        kind = stat.S_IFMT(mode)
        if path == UPDATE_TRUST and (mode != (stat.S_IFREG | 0o444) or uid or gid):
            raise ValueError("invalid immutable Brickby trust file metadata")
        if path == PVR_FIRMWARE and kind != stat.S_IFREG:
            raise ValueError("PowerVR firmware must be a regular file")
        if kind == stat.S_IFLNK:
            if len(extra) < 4 or int.from_bytes(extra[:4], "little") != len(extra) - 4:
                raise ValueError("invalid SquashFS symlink length")
        elif kind in (stat.S_IFREG, stat.S_IFBLK, stat.S_IFCHR):
            if len(extra) != 8:
                raise ValueError("invalid SquashFS file size or device number")
        elif kind not in (stat.S_IFDIR, stat.S_IFIFO, stat.S_IFSOCK) or extra:
            raise ValueError("unsupported SquashFS binary entry type")
        metadata = (mode, uid, gid, mtime, extra)
        if inodes.setdefault(inode, metadata) != metadata:
            raise ValueError("inconsistent SquashFS hard-link metadata")
        entries[path] = mode, extra
        if path_inodes is not None:
            path_inodes[path] = inode
        if kind == stat.S_IFREG:
            files.setdefault(inode, []).append(path)

    for path, kind in ((b"", stat.S_IFDIR), (STATE, stat.S_IFDIR), (OS_RELEASE, stat.S_IFREG),
                       (INITTAB, stat.S_IFREG), (SSH_SERVICE, stat.S_IFREG),
                       (STATE_SERVICE, stat.S_IFREG), (APP_SERVICE, stat.S_IFREG),
                       (APP_VERSION, stat.S_IFREG), (APP_SEED, stat.S_IFDIR), (APP_SEED + b"/cores", stat.S_IFDIR)):
        if stat.S_IFMT(entries.get(path, (0, b""))[0]) != kind:
            raise ValueError(f"missing or incorrectly typed SquashFS entry: {path!r}")
    expected_target = b"../usr/lib/os-release"
    expected_link = len(expected_target).to_bytes(4, "little") + expected_target
    if entries.get(b"etc/os-release") != (stat.S_IFLNK | 0o777, expected_link):
        raise ValueError("invalid SquashFS etc/os-release symlink")
    for path in (SSH_SERVICE, STATE_SERVICE, APP_SERVICE, INSTALLER, APP_LAUNCH, APP_EXECUTABLE,
                 APP_SEED + b"/diatom", APP_SEED + b"/muse", APP_SEED + b"/btplayer"):
        mode = entries.get(path, (0, b""))[0]
        if stat.S_IFMT(mode) != stat.S_IFREG or not mode & stat.S_IXUSR:
            raise ValueError(f"missing or non-executable Brickby service or application: {path!r}")
    return files, inodes, entries


def active_inittab(data):
    return [line for line in data.split(b"\n") if line.strip() and not line.lstrip().startswith(b"#")]


def verify_file_content(path, head):
    if path == OS_RELEASE:
        names = [line for line in head.splitlines() if line.startswith(b"OS_NAME=")]
        if names != [b"OS_NAME=Brickby"]:
            raise ValueError("invalid canonical Brickby OS identity")
    elif path == INITTAB:
        if active_inittab(head) != active_inittab(bounded_file(OVERLAY / "etc/inittab", SMALL_FILE)):
            raise ValueError("invalid Brickby state, SSH or installer startup hooks")
    elif path in (SSH_SERVICE, STATE_SERVICE, APP_SERVICE):
        if head != bounded_file(OVERLAY / os.fsdecode(path), SMALL_FILE):
            raise ValueError(f"unexpected Brickby service content: {path!r}")
    elif path == APP_VERSION:
        if not re.fullmatch(rb"[0-9A-Za-z][0-9A-Za-z.+_-]{0,127}\n", head):
            raise ValueError("invalid Brickby application VERSION")
    elif path == APP_LAUNCH:
        lines = head.splitlines()
        if ([line for line in lines if line.startswith(b"TORTOS_DIR=")] != [b"TORTOS_DIR=" + APP_ROOT]
                or b'LOG=$LOGS_PATH/brickby.log' not in lines
                or b'\t./brickby.elf >> "$LOG" 2>&1' not in lines
                or b'cd "$TORTOS_DIR" || {' not in lines):
            raise ValueError("inconsistent native Brickby launcher path contract")


def verify_root_stream(stream, host_binary, require_payload=False, payload_result=None, *, inventory_result=None):
    if stream.read(len(BINARY_MAGIC)) != BINARY_MAGIC:
        raise EOFError("missing or unsupported SquashFS binary stream header")
    path_inodes = {} if inventory_result is not None else None
    files, inodes, entries = binary_metadata(stream, path_inodes)
    file_hashes = {}
    inventory = {}
    marker = version = trust = None
    if require_payload:
        marker_meta = entries.get(APP_MARKER)
        if not marker_meta or stat.S_IFMT(marker_meta[0]) != stat.S_IFREG:
            raise ValueError("missing regular PAYLOAD-ID")
        inventory[b""] = entries[APP_SEED][0], b""
        for path, (mode, extra) in entries.items():
            if path.startswith(APP_SEED + b"/") and path != APP_MARKER and not stat.S_ISREG(mode):
                inventory[path[len(APP_SEED)+1:]] = mode, extra[4:] if stat.S_ISLNK(mode) else b""
    zeroes = bytes(MIB)
    current, offset, records = None, 0, 0
    modules = {}
    while True:
        tag, length = RECORD.unpack(read_exact(stream, RECORD.size))
        if (tag, length) == (STREAM_END, 0):
            if files or current is not None or stream.read(1):
                raise ValueError("incomplete or trailing SquashFS binary stream")
            if require_payload and (marker != identity(inventory) or version is None):
                raise ValueError("embedded PAYLOAD-ID does not match application inventory")
            if payload_result is not None:
                payload_result.update(version=version.decode().strip(), payload=marker.decode().strip())
                if trust is not None:
                    payload_result["trust"] = trust
            if inventory_result is not None:
                links = {}
                for path, inode in sorted(path_inodes.items()):
                    links.setdefault(inode, []).append(path)
                aliases = {inode: tuple(paths) for inode, paths in links.items()}
                inventory_result.update({
                    path: (inodes[inode], aliases[inode], file_hashes.get(inode))
                    for path, inode in path_inodes.items()
                })
            return modules

        if (tag, length) == (FILE_END, INTEGER.size):
            inode, = INTEGER.unpack(read_exact(stream, length))
            count = 0
        elif tag in (DATA, HOLE) and EXTENT.size <= length <= EXTENT.size + MIB:
            inode, begin, count = EXTENT.unpack(read_exact(stream, EXTENT.size))
            records += 1
            if (records > 8388608 or begin != offset or not 0 < count <= MIB
                    or length != EXTENT.size + (count if tag == DATA else 0)):
                raise ValueError("invalid SquashFS binary file extent")
        else:
            raise ValueError("invalid SquashFS binary payload record")

        if inode not in files or (current is not None and inode != current):
            raise ValueError("unknown, duplicate or interleaved SquashFS file payload")
        if current is None:
            current = inode
            paths = files[inode]
            size, = INTEGER.unpack(inodes[inode][-1])
            frontend = APP_EXECUTABLE in paths
            root_token = APP_ROOT + b"\0"
            root_found = False
            token_tail = b""
            firmware = PVR_FIRMWARE in paths
            if firmware and (paths != [PVR_FIRMWARE] or not 0 < size <= MIB):
                raise ValueError("invalid PowerVR firmware size or hard-link alias")
            policy_paths = [path for path in paths if path in CONTENT_PATHS]
            inspect = size if policy_paths else min(size, 64)
            if inspect > SMALL_FILE:
                raise ValueError("oversized SquashFS identity or startup file")
            head = bytearray()
            module_paths = [path for path in paths if path.startswith(b"usr/lib/brick/")
                            and path.endswith(b".ko") and path.count(b"/") == 3]
            if module_paths and size > 64 * MIB:
                raise ValueError("oversized Brick kernel module")
            host_size_match = host_binary is not None and size == host_binary[0]
            app_paths = [path for path in paths if require_payload and path.startswith(APP_SEED + b"/")
                         and path != APP_MARKER]
            checksum = (hashlib.sha256()
                        if firmware or module_paths or host_size_match or app_paths or inventory_result is not None
                        else None)

        if tag == FILE_END:
            if offset != size:
                raise ValueError("incomplete SquashFS binary file payload")
            for path in policy_paths:
                verify_file_content(path, head)
                if path == APP_MARKER:
                    if paths != [APP_MARKER] or not re.fullmatch(rb"[a-f0-9]{64}\n", head):
                        raise ValueError("invalid PAYLOAD-ID file")
                    marker = bytes(head)
                elif path == UPDATE_TRUST:
                    if paths != [UPDATE_TRUST]:
                        raise ValueError("immutable Brickby trust file has hard-link aliases")
                    trust = bytes(head)
                elif path == APP_VERSION:
                    version = bytes(head)
            for path in app_paths:
                inventory[path[len(APP_SEED)+1:]] = inodes[inode][0], checksum.digest()
            if inventory_result is not None:
                file_hashes[inode] = checksum.digest()
            if frontend and (not head.startswith(b"\x7fELF") or not root_found):
                raise ValueError("Brickby executable lacks its compiled native application path")
            if INSTALLER in paths and not head.startswith(b"\x7fELF"):
                raise ValueError("Brickby installer is not an ARM64 ELF")
            if firmware and checksum.hexdigest() != pvr_firmware_digest():
                raise ValueError("PowerVR firmware differs from its pinned checksum")
            if not firmware and head.startswith(b"\x7fELF") and (
                    len(head) < 20 or head[4:7] != b"\x02\x01\x01"
                    or int.from_bytes(head[18:20], "little") != ARM64):
                raise ValueError(f"unexpected non-ARM64 ELF in SquashFS: {paths[0]!r}")
            if host_size_match and checksum.digest() == host_binary[1]:
                raise ValueError(f"host state utility in SquashFS: {paths[0]!r}")
            for path in module_paths:
                modules[os.fsdecode(path.rsplit(b"/", 1)[1])] = {"size": size, "sha256": checksum.hexdigest()}
            del files[inode]
            current, offset = None, 0
        else:
            if offset + count > size:
                raise ValueError("SquashFS binary file extent exceeds inode size")
            take = min(count, inspect - len(head))
            if tag == DATA:
                block = read_exact(stream, count)
            else:
                block = memoryview(zeroes)[:count if checksum is not None or frontend else take]
            if frontend and not root_found:
                window = token_tail + bytes(block)
                root_found = root_token in window
                token_tail = window[-(len(root_token) - 1):]
            head.extend(block[:take])
            if checksum is not None:
                checksum.update(block)
            offset += count


def verify_root_contents(root, unsquashfs, host_tool=None, require_payload=False, payload_result=None, *,
                         inventory_result=None):
    require_payload = require_payload or payload_result is not None
    host_binary = None
    if host_tool is not None:
        checksum = hashlib.sha256()
        with host_tool.open("rb") as source:
            for block in iter(lambda: source.read(MIB), b""):
                checksum.update(block)
            host_binary = (os.fstat(source.fileno()).st_size, checksum.digest())
    with subprocess.Popen([unsquashfs, "-pf-binary-v1", "-", root], stdout=subprocess.PIPE) as decoder:
        try:
            modules = verify_root_stream(decoder.stdout, host_binary, require_payload, payload_result,
                                         inventory_result=inventory_result)
            if decoder.wait():
                raise ValueError("unsquashfs exited unsuccessfully")
            return modules
        except EOFError as error:
            if "header" in str(error):
                raise ValueError("unsquashfs exited without a valid binary stream header. "
                                 "If the Brick host decoder is outdated, run host-squashfs-dirclean "
                                 "and rebuild the Brick output.") from error
            raise ValueError(f"unsquashfs exited before stream completion: {error}") from error
        finally:
            if decoder.poll() is None:
                decoder.kill()
