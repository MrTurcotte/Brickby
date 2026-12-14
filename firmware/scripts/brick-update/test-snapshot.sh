#!/usr/bin/env bash
# Exercise the actual snapshot function inside a disposable enclosing Git checkout.
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
repo=$(cd -- "$here/../.." && pwd -P)
patch=${1:-"$repo/out/ab10.5/Plastron-AB10.5.patch"}
patch=$(realpath -- "$patch")
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
git init -q "$scratch/enclosing"
job="$scratch/enclosing/job"
mkdir -p "$job/source"
git -C "$repo" archive 31da2480ce6569ae3d7b08a0d4d19b26e57c0c3c | tar -x -C "$job/source"
test "$(git -C "$job/source" rev-parse --show-toplevel)" = "$scratch/enclosing"
test ! -e "$job/source/scripts/brick-update/factory.py"

# Source just the production function. The build entry point is never run.
source <(sed -n '/^snapshot_source() ($/,/^)$/p' "$here/ab10.5-on-valhalla.sh")
snapshot_source
cmp "$job/source/scripts/brick-update/factory.py" "$here/factory.py"
cmp "$job/source/buildroot/board/brick/make-state-image.py" "$repo/buildroot/board/brick/make-state-image.py"
test ! -e "$scratch/enclosing/scripts"
printf '%s\n' 'PASS: nested archive snapshot applies and reverses cleanly without touching its enclosing checkout'
