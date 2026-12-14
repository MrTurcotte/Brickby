#!/usr/bin/env bash
# Reproduce the historical hardware-qualified Brickby initramfs.
set -Eeuo pipefail

[[ $# -eq 1 ]] || {
    echo "Usage: $0 OUTPUT.cpio.gz" >&2
    exit 2
}

source_dir=$(cd -- "$(dirname -- "$0")" && pwd)
output=$(realpath -m -- "$1")

[[ ! -e "$output" && ! -L "$output" ]]
[[ -d "$(dirname -- "$output")" ]]

toolchain=${TOOLCHAIN:-/work/output-brick/host/bin/aarch64-buildroot-linux-gnu}

export SOURCE_DATE_EPOCH=1791936000 LC_ALL=C TZ=UTC
umask 077

(
    cd "$source_dir/src"
    sha256sum -c ../SHA256SUMS
)

work=$(mktemp -d "$(dirname -- "$output")/.initramfs.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

mkdir -p "$work/root/"{dev,sys,root}

"$toolchain-gcc" -static -O2 -Wall -Wextra \
    -o "$work/root/rdinit" "$source_dir/src/rootswitch.c"

"$toolchain-strip" "$work/root/rdinit"

echo "167598f393368d93640292de2b4e36932457c7625f6679ea819b0b0c0d271238  $work/root/rdinit" |
    sha256sum -c -

chmod 0755 "$work/root/"{rdinit,dev,sys,root}

find "$work/root" \
    -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +

(
    cd "$work/root"
    find . -print0 |
        sort -z |
        cpio --null -o -H newc \
            --reproducible --owner=0:0 --quiet
) > "$work/initramfs.cpio"

gzip -9 -n -c "$work/initramfs.cpio" \
    > "$work/initramfs.cpio.gz"

echo "45daf15151d72fef4748e010ed911fa10a2066ef378de5963aaac4c01a36d895  $work/initramfs.cpio.gz" |
    sha256sum -c -

ln -- "$work/initramfs.cpio.gz" "$output"

sha256sum "$output"
