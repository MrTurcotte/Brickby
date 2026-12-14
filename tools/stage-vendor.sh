#!/usr/bin/env bash
# The canonical Brickby vendor path requires the custom mGBA build; no fallback.
set -Eeuo pipefail
umask 022
export LC_ALL=C GIT_NO_REPLACE_OBJECTS=1
unset CDPATH GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_COMMON_DIR
[[ $# == 2 && $(id -u) != 0 ]]
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
cd "$root"
[[ -z $(git status --porcelain -- cores/mgba) ]] || { echo 'Commit core changes before staging vendor inputs' >&2; exit 1; }
input=$(realpath -e -- "$1")
[[ -f "$input/mgba_libretro.so" && -f "$input/BUILD-INPUTS.txt" && -f "$input/SHA256SUMS" ]]
(cd "$input"; sha256sum -c --strict SHA256SUMS)
[[ $(grep -c '  mgba_libretro.so$' "$input/SHA256SUMS") == 1 ]]
[[ $(grep -c '  BUILD-INPUTS.txt$' "$input/SHA256SUMS") == 1 ]]
grep -Fxq "source_tree=$(git rev-parse HEAD:cores/mgba)" "$input/BUILD-INPUTS.txt"
recipe=$(sha256sum "$root/tools/mgba-inside.sh"); recipe=${recipe%% *}
grep -Fxq "recipe_sha256=$recipe" "$input/BUILD-INPUTS.txt"
sha=$(sha256sum "$input/mgba_libretro.so"); sha=${sha%% *}
[[ $sha == $(awk '$2 == "mgba_libretro.so" {print $1}' "$input/SHA256SUMS") ]]
out=$(realpath -m -- "$2")
[[ ! -e "$2" && ! -L "$2" && ! -e "$out" && ! -L "$out" ]]
mkdir -p -- "$(dirname -- "$out")"
mkdir -- "$out"
work=$(mktemp -d "${TMPDIR:-/tmp}/brickby-vendor.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
# Downloads and copies use a new isolated directory; the old vendor tree is untouched.
BRICKBY_VENDOR_DIR="$out" BRICKBY_MGBA="$input/mgba_libretro.so" \
    BRICKBY_MGBA_SHA256="$sha" sh "$root/frontend/mk/fetch-vendor.sh" "$work"
[[ $(sha256sum "$out/cores/mgba_libretro.so" | cut -d' ' -f1) == "$sha" ]]
cp "$input/BUILD-INPUTS.txt" "$out/MGBA-BUILD-INPUTS.txt"
(cd "$out"; sha256sum -- cores/*.so pico8-overlay.so MGBA-BUILD-INPUTS.txt > SHA256SUMS; sha256sum -c --strict SHA256SUMS)
printf 'Core vendor output: %s\n' "$out"
