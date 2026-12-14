from hashlib import sha256
from pathlib import Path
import runpy
import os
import subprocess
import stat
import sys

board, decoder, directory = map(Path, sys.argv[1:])
sys.path.insert(0, str(board))
from payload_identity import identity

content = runpy.run_path(str(board / 'brick_image_content.py'))
record = content['RECORD']
extent = content['EXTENT']
entry = content['ENTRY_FIELDS']
version = content['APP_VERSION']

def snapshot(image):
    with subprocess.Popen([decoder, '-pf-binary-v1', '-', image], stdout=subprocess.PIPE) as process:
        stream = process.stdout
        read = lambda size: content['read_exact'](stream, size)
        assert read(len(content['BINARY_MAGIC'])) == content['BINARY_MAGIC']
        metadata, groups, hashes = {}, {}, {}
        while True:
            tag, size = record.unpack(read(record.size))
            if (tag, size) == (2, 0):
                break
            assert tag == 1
            body = read(size)
            inode, mode, uid, gid, mtime, length = entry.unpack_from(body)
            end = entry.size + length
            path = body[entry.size:end]
            assert path not in metadata
            metadata[path] = (mode, uid, gid, mtime, body[end:])
            groups.setdefault(inode, []).append(path)
        while True:
            tag, size = record.unpack(read(record.size))
            if tag == 6:
                assert size == 0 and not stream.read(1)
                break
            if tag == 5:
                inode, = content['INTEGER'].unpack(read(size))
                hashes.setdefault(inode, sha256())
                continue
            assert tag in (3, 4)
            inode, offset, count = extent.unpack(read(extent.size))
            hashes.setdefault(inode, sha256()).update(read(count) if tag == 3 else bytes(count))
        assert process.wait() == 0
    digests = {path: h.hexdigest() for inode, h in hashes.items() for path in groups[inode]}
    hardlinks = sorted(tuple(sorted(paths)) for paths in groups.values() if len(paths) > 1)
    return metadata, digests, hardlinks

a, b = (directory / name for name in ('slot-a.partition', 'slot-b-root.squashfs'))
root, marker = content['APP_SEED'], content['APP_MARKER']
diatom = root + b'/diatom'
fault = os.environ.get('BRICK_TRIAL_FAULT') == '1'
info_a, info_b = {}, {}
modules = content['verify_root_contents'](a, decoder, payload_result=info_a)
ma, ha, la = snapshot(a)
new_version = (info_a['version'] + ('-health-fail' if fault else '-health-b')).encode() + b'\n'
if len(new_version) > 129:
    raise ValueError("trial application version is too long")

if not b.exists():
    changes = {version: (info_a['version'].encode()+b'\n', new_version)}
    if fault:
        original_diatom = subprocess.check_output([decoder, '-cat', a, diatom.decode()])
        old, new = b'HEALTH_PONG\tnonce=%s', b'HEALTH_FAIL\tnonce=%s'
        if original_diatom.count(old) != 1 or len(old) != len(new):
            raise ValueError("cannot create the controlled missing-pong fixture")
        changes[diatom] = original_diatom, original_diatom.replace(old,new)
    inventory = {}
    for path, (mode, _, _, _, extra) in ma.items():
        if path == marker or (path != root and not path.startswith(root+b'/')):
            continue
        body = bytes.fromhex(ha[path]) if stat.S_ISREG(mode) else extra[4:] if stat.S_ISLNK(mode) else b''
        if path in changes:
            body = sha256(changes[path][1]).digest()
        inventory[path[len(root)+1:]] = mode, body
    changes[marker] = info_a['payload'].encode()+b'\n', identity(inventory)
    separator = b'#\n# START OF DATA - DO NOT MODIFY\n#\n'
    meta, sep, original = (directory / 'slot-a.pseudo').read_bytes().partition(separator)
    assert sep
    data = bytearray(original)
    lines = meta.splitlines(keepends=True)
    for path, (old, new) in changes.items():
        index, = [i for i, line in enumerate(lines) if line.startswith(path+b' R ')]
        fields = lines[index].split()
        length, offset = map(int, fields[6:8])
        assert data[offset:offset+length] == old
        fields[6:8] = str(len(new)).encode(), str(len(data)).encode()
        lines[index] = b' '.join(fields)+b'\n'
        data.extend(new)
    (directory / 'slot-b.pseudo').write_bytes(b''.join(lines)+sep+data)
else:
    assert modules == content['verify_root_contents'](b, decoder, payload_result=info_b)
    mb, hb, lb = snapshot(b)
    assert ma.keys() == mb.keys() and ha.keys() == hb.keys() and la == lb
    assert {p for p in ma if ma[p] != mb[p]} == {version}
    assert ma[version][:-1] == mb[version][:-1]
    expected_changes = {version, marker}
    if fault:
        expected_changes.add(diatom)
        old = subprocess.check_output([decoder, '-cat', a, diatom.decode()])
        new = subprocess.check_output([decoder, '-cat', b, diatom.decode()])
        assert old.count(b'HEALTH_PONG\tnonce=%s') == 1
        assert new == old.replace(b'HEALTH_PONG\tnonce=%s', b'HEALTH_FAIL\tnonce=%s')
    assert {p for p in ha if ha[p] != hb[p]} == expected_changes
    assert hb[version] == sha256(new_version).hexdigest()
    print(f'{len(ma)} paths, {len(ha)} regular-file paths, {len(la)} hard-link groups; version-only fixture={not fault}')
    for name in (b'brickby.elf', b'diatom'):
        print(name.decode(), ha[root+b'/'+name])
    print('B_DIATOM', hb[diatom])
    for slot, fields in (('A',info_a), ('B',info_b)):
        for name, value in fields.items():
            print(f'{slot}_{name.upper()} {value}')
