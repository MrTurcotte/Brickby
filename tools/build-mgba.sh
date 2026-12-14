#!/usr/bin/env bash
# Compile a committed core tree. Outputs must be new; no previous output overwritten.
set -Eeuo pipefail
umask 022
export LC_ALL=C GIT_NO_REPLACE_OBJECTS=1
unset CDPATH GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_COMMON_DIR
[[ $# == 2 && $(id -u) != 0 ]]
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
cd "$root"
[[ -z $(git status --porcelain -- cores/mgba) ]] || { echo 'Commit core changes before building' >&2; exit 1; }
revision=$(git rev-parse HEAD)
tree=$(git rev-parse "$revision:cores/mgba")
image=$(docker image inspect "$1" --format '{{.Id}}')
[[ $image =~ ^sha256:[0-9a-f]{64}$ ]]
# Explicit output, never erase or reuse an existing artifact directory.
out=$(realpath -m -- "$2")
[[ ! -e "$2" && ! -L "$2" && ! -e "$out" && ! -L "$out" ]]
mkdir -p -- "$(dirname -- "$out")"
mkdir -- "$out"
work=$(mktemp -d "${TMPDIR:-/tmp}/brickby-mgba.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/source"
git archive "$revision:cores/mgba" | tar -xf - -C "$work/source"
# Capture the recipe actually used, even during a review of staged changes.
cp "$root/tools/mgba-inside.sh" "$work/recipe.sh"
recipe=$(sha256sum "$work/recipe.sh"); recipe=${recipe%% *}
docker run --rm --pull=never --network none --user "$(id -u):$(id -g)" \
    --mount "type=bind,src=$work/source,dst=/src" \
    --mount "type=bind,src=$work/recipe.sh,dst=/recipe.sh,readonly" \
    --mount "type=bind,src=$out,dst=/output" \
    --entrypoint /bin/bash "$image" /recipe.sh
{
    printf 'source_commit=%s\nsource_tree=%s\nbuilder_image=%s\nrecipe_sha256=%s\n' "$revision" "$tree" "$image" "$recipe"
} > "$out/BUILD-INPUTS.txt"
(cd "$out"; sha256sum -- mgba_libretro.so elf.txt symbols.txt BUILD-INPUTS.txt > SHA256SUMS; sha256sum -c --strict SHA256SUMS)
printf 'Custom mGBA output: %s\n' "$out"
