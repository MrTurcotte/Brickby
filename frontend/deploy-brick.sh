#!/usr/bin/env bash
# Deploy Brickby to the personal Brick, using the existing SSH alias.
set -euo pipefail

remote=/mnt/SDCARD/Brickby
ssh_cmd=(ssh -o BatchMode=yes brickby)
case ${1:-launcher} in
    launcher) names=(brickby.elf); files=("$HOME/Developer/Brickby/build-brick/brickby.elf");;
    diatom) names=(diatom); files=("$HOME/Developer/Brickby-diatom/build/arm64/diatom");;
    both) names=(brickby.elf diatom); files=("$HOME/Developer/Brickby/build-brick/brickby.elf" "$HOME/Developer/Brickby-diatom/build/arm64/diatom");;
    palettes) names=(brickby.elf cores/mgba_libretro.so); files=("$HOME/Developer/Brickby/build-brick/brickby.elf" "$HOME/Developer/Brickby/build-brick/mgba_libretro.so");;
    *) echo 'Usage: deploy-brick.sh [launcher|diatom|both|palettes]' >&2; exit 2;;
esac
for file in "${files[@]}"; do
    test -s "$file" || { echo "Missing build: $file" >&2; exit 1; }
done
[[ $("${ssh_cmd[@]}" hostname) == brick ]] || { echo 'Unexpected remote hostname' >&2; exit 1; }
# All uploads and checks must pass before replacing any installed file.
for i in "${!names[@]}"; do
    name=${names[i]}; file=${files[i]}
    echo "Uploading $name"
    scp -O -B "$file" "brickby:$remote/$name.new"
    local_hash=$(sha256sum "$file" | awk '{print $1}')
    remote_hash=$("${ssh_cmd[@]}" "sha256sum '$remote/$name.new'" | awk '{print $1}')
    [[ $local_hash == "$remote_hash" ]] || { echo "Checksum mismatch: $name" >&2; exit 1; }
    echo "Verified $name: $local_hash"
done
# Back up all requested files before replacing any one.
for name in "${names[@]}"; do
    "${ssh_cmd[@]}" "cd '$remote' && cp '$name' '$name.previous.new' && mv -f '$name.previous.new' '$name.previous' && sync"
done
for name in "${names[@]}"; do
    "${ssh_cmd[@]}" "cd '$remote' && mv -f '$name.new' '$name' && sync"
    echo "Installed $name (backup: $name.previous)"
done
echo 'Deployment complete. Reboot the Brick from the shelf to activate the new binaries.'
