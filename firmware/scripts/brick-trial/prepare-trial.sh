#!/usr/bin/env bash
set -euo pipefail
bundle=$(cd -- "$(dirname -- "$0")" && pwd)
repo=$(cd -- "$bundle/../.." && pwd)
if [ "$#" -ne 2 ]; then
    echo "Usage: bash $0 VERIFIED_EXPORT_DIR PATCHED_SQUASHFS_BIN_DIR" >&2
    exit 2
fi
case "${BRICK_TRIAL_FAULT:-0}" in 0|1) ;; *) exit 2;; esac
export_dir=$(realpath -- "$1")
decoder=$(realpath -- "$2")
generation=$(readlink -f "$export_dir/.brick-sdcard-builds/current")
test -d "$generation"
image="$generation/sdcard.img"
manifest="$generation/manifest.json"
work=$(mktemp -d "${TMPDIR:-/tmp}/brick-ab09e4-trial.XXXXXXXX")
python3 - "$manifest" "$image" <<'PY'
import hashlib, json, pathlib, sys

manifest, image = map(pathlib.Path, sys.argv[1:])
record = json.loads(manifest.read_bytes())
assert record["build_succeeded"] is True
assert record["image"]["size"] == image.stat().st_size
with image.open("rb") as data:
    assert record["image"]["sha256"] == hashlib.file_digest(data, "sha256").hexdigest()
print("Verified freshly exported baseline", image)
PY
sfdisk --json "$image" > "$work/gpt.json"
python3 - "$work/gpt.json" <<'PY'
import json, sys
table = json.load(open(sys.argv[1]))["partitiontable"]
assert table["sectorsize"] == 512
assert [(p["name"], p["start"], p["size"]) for p in table["partitions"]] == [
    ("boot", 8192, 131072), ("plastron-root", 139264, 524288),
    ("plastron-root-b", 663552, 524288), ("plastron-state", 1187840, 32768)]
PY
dd if="$image" of="$work/slot-a.partition" bs=1M skip=68 count=256 status=none
dd if="$image" bs=1M skip=324 count=256 status=none | cmp "$work/slot-a.partition" -
dd if="$image" of="$work/boot.vfat" bs=1M skip=4 count=64 status=none
"$decoder/unsquashfs" -cat "$work/slot-a.partition" usr/share/tortos/card/Brickby/launch.sh > "$work/launch.sh"
grep -Fq '"$SDCARD/Brickby/ssh/keys"' "$work/launch.sh"
mkdir "$work/empty"
"$decoder/unsquashfs" -strict-errors -processors 2 -no-progress -pf "$work/slot-a.pseudo" "$work/slot-a.partition"
python3 "$bundle/verify-payload.py" "$repo/buildroot/board/brick" "$decoder/unsquashfs" "$work"
read -r slash type root_time root_mode root_uid root_gid < "$work/slot-a.pseudo"
test "$slash:$type" = '/:D'
"$decoder/mksquashfs" "$work/empty" "$work/slot-b-root.squashfs" -pf "$work/slot-b.pseudo" \
    -noappend -comp lz4 -Xhc -b 131072 -exports -processors 2 -no-progress \
    -root-time "$root_time" -root-mode "$root_mode" -root-uid "$root_uid" -root-gid "$root_gid"
python3 "$bundle/verify-payload.py" "$repo/buildroot/board/brick" "$decoder/unsquashfs" "$work" |
    tee "$work/payload-validation.txt"
test "$(wc -c < "$work/slot-b-root.squashfs")" -lt 268435456
cp --sparse=always "$work/slot-b-root.squashfs" "$work/slot-b.partition"
truncate -s 268435456 "$work/slot-b.partition"
gzip -1 -c "$work/slot-b.partition" > "$work/slot-b.partition.gz"
7z x -so "$work/boot.vfat" initramfs.cpio.gz > "$work/initramfs.cpio.gz"
gzip -dc "$work/initramfs.cpio.gz" | cpio -i --to-stdout --quiet rdinit > "$work/state-tool"
python3 - "$repo" "$bundle" "$work" "$manifest" "$image" <<'PY'
import hashlib, json, os, pathlib, runpy, sys
repo, bundle, work, manifest, image = map(pathlib.Path, sys.argv[1:])
sys.path.insert(0,str(repo / "buildroot/board/brick"))
runpy.run_path(str(repo / "buildroot/board/brick/brick_image_content.py"))["verify_initramfs"](
    work / "initramfs.cpio.gz", work / "state-tool")
table = json.loads((work / 'gpt.json').read_bytes())['partitiontable']
def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()
template = (bundle / "device-template.sh").read_text()
guide = (bundle / "runbook-template.md").read_text()
new_gpt = '\n'.join(f'{i} {p["start"]} {p["size"]} {p["uuid"].lower()} {p["name"]}'
                    for i, p in enumerate(table['partitions'], 1))
validation = dict(line.split() for line in (work / "payload-validation.txt").read_text().splitlines()[1:])
# Reject older shared boot images even if their application tree was edited.
assert b"BBAB2-health-v1" in (work / "state-tool").read_bytes()
mapping = {
    '@GPT_ROWS@': new_gpt,
    '@A_VERSION@': validation['A_VERSION'],
    '@B_VERSION@': validation['B_VERSION'],
    '@B_DIATOM@': validation['B_DIATOM'],
    '@FAULT@': os.environ.get('BRICK_TRIAL_FAULT') or '0',
    '@A_PAYLOAD@': validation['A_PAYLOAD'],
    '@B_PAYLOAD@': validation['B_PAYLOAD'],
    '@DISK_GUID@': table['id'].lower(),
    '@A_SHA@': sha(work / 'slot-a.partition'),
    '@B_SHA@': sha(work / 'slot-b.partition'),
    '@BOOT_SHA@': sha(work / 'boot.vfat'),
    '@TOOL_SHA@': sha(work / 'state-tool'),
    '@FRONTEND_SHA@': validation['brickby.elf'],
    '@DIATOM_SHA@': validation['diatom'],
    '@IMAGE_SHA@': sha(image),
    '@MANIFEST_SHA@': sha(manifest),
    '@GENERATION@': image.parent.name,
    '@B_ROOT_SHA@': sha(work / 'slot-b-root.squashfs'),
    '@B_ROOT_BYTES@': str((work / 'slot-b-root.squashfs').stat().st_size),
    '@BUNDLE@': str(work),
}
for old, new in mapping.items():
    template = template.replace(old, new)
    guide = guide.replace(old, new)
(work / 'brick-ab09e4.sh').write_text(template)
(work / 'HARDWARE-ACCEPTANCE.md').write_text(guide)
PY
sh -n "$work/brick-ab09e4.sh"
printf 'Trial bundle and runbook: %s\n' "$work"
