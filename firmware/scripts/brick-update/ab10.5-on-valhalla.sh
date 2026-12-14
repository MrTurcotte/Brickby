#!/usr/bin/env bash
# Owner-authorized development bootstrap. No device or production operations.
set -euo pipefail
umask 077
snapshot_source() (
    export GIT_CEILING_DIRECTORIES="$job"
    cd "$job/source"
    git apply --check "$patch"
    git apply "$patch"
    git apply --reverse --check "$patch"
    for file in AB10.5.md ab10.5-on-valhalla.sh bootstrap.py factory-receipt.c factory.py test-factory.py test-snapshot.sh; do
        test -s "scripts/brick-update/$file"
    done
)

repo=$(cd -- "$(dirname -- "$0")/../.." && pwd -P)
cd "$repo"
base=31da2480ce6569ae3d7b08a0d4d19b26e57c0c3c
accepted="$repo/out/ab09e5d/initramfs-ownership/repack.LlCrwvbN/export/.brick-sdcard-builds/generation-07423e54b91d480f820a73af12915c6b"
decoder="$repo/out/ab09e4-checkpoint-20261204/squashfs-tools-4.6.1/unsquashfs"
patch="$repo/out/ab10.5/Plastron-AB10.5.patch"
baseline_volume=brick-ab09e5d-zK9r48yN
builder=plastron-builder
test "$(git rev-parse HEAD)" = "$base"
test -f "$patch"
(cd "$(dirname "$patch")" && sha256sum --check --strict Plastron-AB10.5.sha256)
for tool in docker git openssl cc python3 7z; do command -v "$tool" >/dev/null; done
test -x "$decoder"
job=$(mktemp -d "$repo/out/ab10.5/build.XXXXXXXX")
volume=brick-ab105-${job##*.}
mkdir "$job/source" "$job/public" "$job/tools"
git archive "$base" | tar -x -C "$job/source"
snapshot_source
docker version --format '{{.Server.Version}}'
docker image inspect "$builder" --format '{{.Id}}'
docker volume inspect "$baseline_volume" >/dev/null
test -z "$(docker ps -q --filter "volume=$baseline_volume")"
source_dir="$job/source"
public="$job/public"
tools="$source_dir/scripts/brick-update"
python3 "$tools/bootstrap.py" prepare "$accepted" "$public"
printf 'Build evidence: %s\nIsolated volume: %s\n' "$job" "$volume"

# The key directory is outside all repositories and every Docker bind mount.
key_directory=$(mktemp -d "$HOME/brickby-ab105-signing.XXXXXXXX")
key="$key_directory/development-ed25519.pem"
openssl genpkey -algorithm Ed25519 -out "$key"
openssl pkey -in "$key" -pubout -out "$public/development.pub"
printf 'Private development key retained outside builder mounts at %s\n' "$key_directory"
PYTHONDONTWRITEBYTECODE=1 PYTHONPATH="$tools" python3 - "$public" <<'PY'
from pathlib import Path
from produce import raw_public
import sys
path = Path(sys.argv[1])
public = raw_public(path / "development.pub").hex()
for name,index in (("A",1),("B",2)):
    (path / f"trust-{name}").write_text(
        f"BBTRUST2\nkey=ab105-dev\npublic={public}\nstate=ab105-dev-v1\norder={index:010d}\n")
PY
docker volume create "$volume" >/dev/null
docker run --rm --pull=never --network none --user 0     --mount "type=volume,src=$baseline_volume,dst=/baseline,readonly"     --mount "type=volume,src=$volume,dst=/work" "$builder" sh -eu -c '
    test -x /baseline/output-ab09c14c4/host/bin/aarch64-buildroot-linux-gnu-gcc
    need=$(du -sk /baseline | cut -f1)
    free=$(df -Pk /work | awk "NR == 2 { print \$4 }")
    test "$free" -gt "$((need + 2097152))"
    cp -a --reflink=auto /baseline/. /work/
    chown --reference=/baseline /work
'
run_builder() {
    local builder_user=$1
    shift
    docker run --rm --pull=never --network none --user "$builder_user"         --env "EXPORT_UID=$(id -u)" --env "EXPORT_GID=$(id -g)"         --mount "type=volume,src=$volume,dst=/work"         --mount "type=bind,src=$source_dir,dst=/src,readonly"         --mount "type=bind,src=$public,dst=/job" "$builder" "$@"
}
run_builder "$(id -u):$(id -g)" sh -eu -c '
    output=/work/output-ab09c14c4
    host=$output/host
    br=/work/buildroot-2026.02.3
    test "$(sha256sum /work/dl/buildroot-2026.02.3.tar.xz | cut -d " " -f1)" = "$1"
    test "$(sha256sum "$output/.config" | cut -d " " -f1)" = "$2"
    cp "$output/.config" /job/buildroot-before.config
    sed -i "/^# BR2_PACKAGE_BRICK_UPDATE is not set$/d; /^BR2_PACKAGE_BRICK_UPDATE=/d" "$output/.config"
    printf "\nBR2_PACKAGE_BRICK_UPDATE=y\n" >> "$output/.config"
    make -C "$br" O="$output" BR2_EXTERNAL=/src/buildroot olddefconfig
    cp "$output/.config" /job/buildroot.config
    python3 - /job/buildroot-before.config /job/buildroot.config <<'"'"'PY'"'"'
from pathlib import Path
import sys
def values(path):
    return {line for line in Path(path).read_text().splitlines()
            if line.startswith("BR2_") or line.startswith("# BR2_") and line.endswith(" is not set")}
old, new = map(values, sys.argv[1:])
allowed = lambda x: x.startswith("BR2_EXTERNAL_PX2_VERSION=") or x in {
    "BR2_PACKAGE_BRICK_UPDATE=y", "# BR2_PACKAGE_BRICK_UPDATE is not set"}
if any(not allowed(x) for x in old ^ new) or "BR2_PACKAGE_BRICK_UPDATE=y" not in new:
    raise SystemExit("unexpected Buildroot config difference: " + repr(sorted(old ^ new)))
PY
    make -C "$br" O="$output" BR2_EXTERNAL=/src/buildroot brick-update-dirclean
    make -C "$br" O="$output" BR2_EXTERNAL=/src/buildroot brick-update
    "$host/bin/aarch64-buildroot-linux-gnu-gcc" --version > /job/compiler.txt
    grep -q "15.2.0" /job/compiler.txt
    install -m0755 "$output/target/usr/sbin/brickby-update" /job/brickby-update
    "$host/bin/aarch64-buildroot-linux-gnu-strip" /job/brickby-update
    "$host/bin/aarch64-buildroot-linux-gnu-readelf" -h -l -d -V /job/brickby-update > /job/installer-elf.txt
    grep -q "AArch64" /job/installer-elf.txt
    for lib in libcrypto.so.3 libz.so.1 libc.so.6 ld-linux-aarch64.so.1; do
        grep -Fq "[$lib]" /job/installer-elf.txt
    done
    test "$(grep -c "(NEEDED)" /job/installer-elf.txt)" -eq 4
' sh "$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["buildroot_archive"]["sha256"])' "$accepted/manifest.json")"     055eecb8c6128e3df1afdcf1ad8c4392105ef54c89e906c12fd8ed4658acae34 2>&1 | tee "$job/arm64-build.log"
run_builder 0 sh -eu -c '
    host=/work/output-ab09c14c4/host
    root=$(mktemp -d /work/ab105-root.XXXXXXXX)
    "$host/bin/unsquashfs" -d "$root/tree" /job/accepted-root.squashfs
    tree=$root/tree
    app=$tree/usr/share/tortos/card/Brickby
    test "$(cat "$app/VERSION")" = 2.2.0
    install -m0755 /job/brickby-update "$tree/usr/sbin/brickby-update"
    install -m0644 /src/buildroot/board/brick/rootfs-overlay/etc/inittab "$tree/etc/inittab"
    for name in A B; do
        install -D -m0444 "/job/trust-$name" "$tree/usr/share/brickby/update-policy"
        if test "$name" = B; then
            printf "2.2.0-ab105-b\n" > "$app/VERSION"
            python3 /src/buildroot/board/brick/payload_identity.py "$app"
        fi
        cp "$app/VERSION" "/job/version-$name"
        cp "$app/PAYLOAD-ID" "/job/payload-$name"
        "$host/bin/mksquashfs" "$tree" "/job/root-$name.squashfs" -noappend -comp lz4 -Xhc -b 131072
    done
    chown "$EXPORT_UID:$EXPORT_GID" /job/buildroot-before.config /job/buildroot.config /job/compiler.txt         /job/brickby-update /job/installer-elf.txt /job/root-*.squashfs /job/version-* /job/payload-*
' 2>&1 | tee "$job/root-packaging.log"

cc -std=c11 -O2 -Wall -Wextra -Werror "$tools/package.c" "$tools/verify.c" -lcrypto -lz -o "$job/tools/bbup-verify"
boot=$(cat "$public/boot-profile")
for slot in A B; do
    if [[ $slot == A ]]; then sequence=0000000001; else sequence=0000000002; fi
    release=r$sequence-ab105-${slot,,}
    PYTHONDONTWRITEBYTECODE=1 python3 "$tools/produce.py" pack --decoder "$decoder"         --key "$key" --key-id ab105-dev --hardware brick-ab-v1 --boot-profile "$boot"         --state-compat ab105-dev-v1 --release-id "$release" --version "$(cat "$public/version-$slot")"         --payload-id "$(cat "$public/payload-$slot")" "$public/root-$slot.squashfs" "$public/slot-$slot.bbup"
    "$job/tools/bbup-verify" "$public/development.pub" ab105-dev brick-ab-v1 "$boot" ab105-dev-v1         "$public/slot-$slot.bbup" > "$public/slot-$slot.verified"
    "$decoder" -cat "$public/root-$slot.squashfs" usr/sbin/brickby-update > "$job/installer-$slot"
    cmp "$job/installer-$slot" "$public/brickby-update"
    "$decoder" -s "$public/root-$slot.squashfs" > "$job/root-superblock-$slot.txt"
    grep -Fq "High Compression option specified (-Xhc)" "$job/root-superblock-$slot.txt"
    "$decoder" -ll "$public/root-$slot.squashfs" > "$job/root-list-$slot.txt"
    for lib in libcrypto.so.3 libz.so.1 libc.so.6 ld-linux-aarch64.so.1; do
        grep -F "$lib" "$job/root-list-$slot.txt" > "$job/$lib-$slot.txt"
    done
    core=usr/share/tortos/card/Brickby/cores/mgba_libretro.so
    core_sha=$("$decoder" -cat "$public/root-$slot.squashfs" "$core" | sha256sum | cut -d " " -f1)
    [[ $core_sha == a90169278fabddfdec77fb65f08191dd9711cee9bbcff749388659c56772c6b5 ]]
done
# Only public artifacts and signed data cross into the builder.
run_builder 0 sh -eu -c '
    host=/work/output-ab09c14c4/host
    cc -std=c11 -O2 -Wall -Wextra -Werror -I/src/buildroot/package/brick-rootswitch/src         /src/scripts/brick-update/factory-receipt.c -o /tmp/ab105-factory-codec
    PYTHONDONTWRITEBYTECODE=1 python3 /src/scripts/brick-update/factory.py --decoder "$host/bin/unsquashfs"         --codec /tmp/ab105-factory-codec --host-dir "$host" --public /job/development.pub         --root /job/root-A.squashfs --package /job/slot-A.bbup --key-id ab105-dev         --boot-profile "$(cat /job/boot-profile)" --state-compat ab105-dev-v1         --release-id r0000000001-ab105-a --version "$(cat /job/version-A)"         --payload-id "$(cat /job/payload-A)" /job/state.ext4
    sha256sum /job/state.ext4 | cut -d " " -f1 > /job/state.sha256
    chown "$EXPORT_UID:$EXPORT_GID" /job/state.ext4 /job/state.sha256
'
python3 "$tools/bootstrap.py" assemble "$accepted" "$public"
python3 - "$public" <<'PY'
from pathlib import Path
import sys
directory = Path(sys.argv[1])
source = (directory / "slot-B.bbup").read_bytes()
corrupt = source[:-8] + bytes([source[-8] ^ 1]) + source[-7:]
(directory / "slot-B-bad-crc.bbup").write_bytes(corrupt)
(directory / "slot-B-truncated.bbup").write_bytes(source[:-1])
PY
for fixture in slot-B-bad-crc slot-B-truncated; do
    if "$job/tools/bbup-verify" "$public/development.pub" ab105-dev brick-ab-v1 "$boot" ab105-dev-v1         "$public/$fixture.bbup" > "$public/$fixture.rejected" 2>&1; then
        echo "Malformed fixture was accepted: $fixture" >&2
        exit 1
    fi
done
python3 - "$patch" "$base" "$accepted/manifest.json" "$public" <<'PY'
from pathlib import Path
import hashlib
import json
import sys
patch, revision, accepted, public = sys.argv[1:]
old = json.loads(Path(accepted).read_text())
root = Path(public)
record = {
    "plastron_base": revision,
    "qualification_patch_sha256": hashlib.sha256(Path(patch).read_bytes()).hexdigest(),
    "reused_compiled_inputs": old["checkout_observations"],
    "reused_kernel": old["kernel"]["selected_outputs"],
    "buildroot_version": old["buildroot_version"],
    "buildroot_archive": old["buildroot_archive"],
    "before_config_sha256": hashlib.sha256((root / "buildroot-before.config").read_bytes()).hexdigest(),
    "installer_config_sha256": hashlib.sha256((root / "buildroot.config").read_bytes()).hexdigest(),
    "compiler": (root / "compiler.txt").read_text().splitlines()[0],
}
(root / "source-provenance.json").write_text(json.dumps(record,sort_keys=True,indent=2)+"\n")
PY
(cd "$public" && sha256sum bootstrap.img bootstrap-provenance.json source-provenance.json *.bbup *.verified *.rejected     development.pub trust-? version-? payload-? state.ext4 root-?.squashfs brickby-update     installer-elf.txt compiler.txt buildroot*.config boot-profile state.sha256 > SHA256SUMS && sha256sum -c SHA256SUMS)
printf 'Qualified artifacts: %s\n' "$public"
