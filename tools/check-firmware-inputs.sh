#!/usr/bin/env bash
set -Eeuo pipefail
export LC_ALL=C GIT_NO_REPLACE_OBJECTS=1
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
cd "$root"
case "${1:-}" in
source)
    [[ $# == 1 && $(id -u) != 0 ]]
    [[ -z $(git status --porcelain --untracked-files=all) ]] || { echo 'Commit changes before firmware builds' >&2; exit 1; }
    [[ ! -e firmware/local && ! -L firmware/local ]] || { echo 'Refusing historical local firmware inputs' >&2; exit 1; }
    # Inherited Docker Makefile uses unquoted mount expansion.
    [[ $root != *[[:space:]:,]* ]] || { echo 'Unsupported checkout path' >&2; exit 1; }
    ;;
vendor)
    [[ $# == 2 ]]
    input=$(realpath -e -- "$2")
    [[ $input != *[[:space:]:,]* ]]
    [[ -f "$input/SHA256SUMS" && -f "$input/MGBA-BUILD-INPUTS.txt" ]]
    # Only the exact staged inventory is permitted; no additional cores.
    expected=$(printf '%s\n' MGBA-BUILD-INPUTS.txt pico8-overlay.so cores/{fceumm,genesis_plus_gx,mednafen_ngp,mednafen_pce_fast,mgba,pcsx_rearmed,snes9x2010}_libretro.so | sort)
    [[ $(awk '{print $2}' "$input/SHA256SUMS" | sort) == "$expected" ]]
    [[ $(cd "$input"; find cores -mindepth 1 -printf '%p\n' | sort) == $(printf '%s\n' "$expected" | grep '^cores/') ]]
    [[ -z $(find "$input" -type l -print -quit) ]]
    (cd "$input"; sha256sum -c --strict SHA256SUMS)
    grep -Fxq "source_tree=$(git rev-parse HEAD:cores/mgba)" "$input/MGBA-BUILD-INPUTS.txt"
    recipe=$(sha256sum tools/mgba-inside.sh); recipe=${recipe%% *}
    grep -Fxq "recipe_sha256=$recipe" "$input/MGBA-BUILD-INPUTS.txt"
    ;;
*) exit 2 ;;
esac
