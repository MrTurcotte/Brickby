#!/bin/sh
# PAL01: one-time seed and migration, using shared card storage only.
# The slot holds read-only originals; the visible directory belongs to the user.
set -eu
[ "$#" -eq 2 ] || exit 2
card=$1
seed=$2
app=$card/Brickby
dest=$app/palettes
marker=$app/.palettes-provisioned-v1
ensure_dir() {
    [ ! -L "$1" ] || return 1
    if [ ! -e "$1" ]; then mkdir "$1" || return 1; fi
    [ -d "$1" ] && [ ! -L "$1" ]
}
ensure_dir "$app"
ensure_dir "$dest"
# Never reintroduce removed files after successful initial provisioning.
if [ -e "$marker" ] || [ -L "$marker" ]; then
    [ -f "$marker" ] && [ ! -L "$marker" ]
    exit
fi
(cd "$seed" && sha256sum -c SHA256SUMS) >/dev/null
[ "$(wc -l < "$seed/SHA256SUMS")" -eq 9 ]
# Copy complete files via a temporary name on the same filesystem. -n is
# already used by the Brick's existing provisioning service. Never replace
# a destination, even if a previous interrupted run already copied it.
copy_one() {
    src=$1
    target=$2
    if [ -e "$target" ] || [ -L "$target" ]; then return 0; fi
    tmp=$(mktemp "$dest/.palette-seed.XXXXXX") || return 1
    if ! cp "$src" "$tmp" || ! mv -n "$tmp" "$target"; then
        rm -f "$tmp"
        return 1
    fi
    rm -f "$tmp"
}
# Migrate before seeding, so an existing user palette wins over a factory
# file of the same name. Keep the old copy for rollback and conflict recovery.
legacy=$card/.userdata/brickby-app/palettes
if [ ! -L "$card/.userdata" ] && [ ! -L "$card/.userdata/brickby-app" ] &&
   [ ! -L "$legacy" ] && [ -d "$legacy" ]; then
    for src in "$legacy/"*.[pP][aA][lL]; do
        [ -f "$src" ] && [ ! -L "$src" ] || continue
        name=${src##*/}
        target=$dest/$name
        if [ -e "$target" ] || [ -L "$target" ]; then
            if [ -L "$target" ] || ! [ -f "$target" ] || ! cmp -s "$src" "$target"; then
                # Preserve both versions, without changing the public name.
                # A repeated interrupted run recognizes an identical copy.
                stem=${name%.*}
                ext=${name##*.}
                i=1
                while :; do
                    target="$dest/$stem (previous-$i).$ext"
                    if [ ! -e "$target" ] && [ ! -L "$target" ]; then break; fi
                    if [ ! -L "$target" ] && [ -f "$target" ] && cmp -s "$src" "$target"; then break; fi
                    i=$((i + 1))
                    [ "$i" -le 256 ] || exit 1
                done
            fi
        fi
        copy_one "$src" "$target"
    done
fi
# Explicit file set: absence of any required palette is a provisioning error.
for rel in digby/Digby-Amber.pal digby/Digby-Dusk.pal \
    digby/Digby-Glacier.pal digby/Digby-Tidepool.pal \
    techdweeb/TechDweeb.pal techdweeb/TechDweeb_DMG_Dungeon.pal \
    techdweeb/TechDweeb_Hobbit.pal techdweeb/TechDweeb_Orange.pal \
    techdweeb/TechDweeb_RetroVibes.pal; do
    [ -f "$seed/$rel" ] && [ ! -L "$seed/$rel" ]
    copy_one "$seed/$rel" "$dest/${rel##*/}"
done
# Publish completion only after the copied data is flushed. This is a
# once-per-card migration, not a version-dependent boot operation.
sync
(set -C; : > "$marker")
sync
