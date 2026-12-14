#!/usr/bin/env bash
set -euo pipefail
frontend=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
if (( $# > 1 )); then
    printf 'usage: %s [Plastron_checkout]\n' "$0" >&2
    exit 2
fi
ulimit -c 0
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
cc --version | sed -n '1p'

awk '/^static bool updates_restricted\(/ { body=1 } /^static bool updates_screen_hold\(/ { exit } body' \
    "$frontend/src/main.c" > "$scratch/startup-outcome.inc"
awk '/^static bool activity_restore_game\(/ { body=1 } /^static void restore_place\(/ { exit } body' \
    "$frontend/src/main.c" > "$scratch/activity-restore.inc"
awk '/^static bool activity_clear_record\(/ { body=1 } /^static bool activity_restore_game\(/ { exit } body' \
    "$frontend/src/main.c" > "$scratch/activity-clear.inc"
awk '/^static bool activity_begin_game\(/ { body=1 } /^\/\* Muse Activity Lock is a modal/ { exit } body' \
    "$frontend/src/main.c" > "$scratch/activity-game.inc"
awk '/^static void activity_muse_run\(app \*a, bool restore\)$/ { body=1 } /^\/\* ---- Cheats/ { exit } body' \
    "$frontend/src/main.c" > "$scratch/activity-muse.inc"
awk '/^    bool malformed_cleared = false;/ { body=1 }
    body && /cf_reset\(&a.cf_sys, a.sys_cursor\);/ { exit } body' \
    "$frontend/src/main.c" > "$scratch/startup-lock-apply.inc"
awk '/^    if \(g_activity_problem && a.running\) \{/ { body=1 }
    body { print; if ($0 == "    }") exit }' \
    "$frontend/src/main.c" > "$scratch/startup-lock-warning.inc"
test -s "$scratch/startup-lock-apply.inc" && test -s "$scratch/startup-lock-warning.inc"
awk '/^static menu_exit menu_run_body\(/ { body=1 } /^\/\* One screen, one loop\./ { exit } body' \
    "$frontend/src/main.c" > "$scratch/menu-run-body.inc"
awk '/^static bool confirm_panel_ex\(/ { body=1 } /^\/\* ---- the menu runner/ { exit } body' \
    "$frontend/src/main.c" > "$scratch/confirm-panel.inc"

src="$frontend/src"
tools="$frontend/tools"
for mode in strict sanitized; do
    printf '\n=== %s host checks ===\n' "$mode"
    flags=(-std=c11 -Wall -Wextra -Werror -O2)
    if [[ $mode == sanitized ]]; then
        flags=(-std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie)
        export ASAN_OPTIONS=detect_leaks=0
    fi
    cc "${flags[@]}" -std=gnu11 -DBRICK_NATIVE_UPDATER=1 -I"$src" -I"$scratch" \
        "$tools/activity-services-check.c" "$src/activity_lock.c" "$src/atomic.c" "$tools/tortos-update/sha256.c" \
        -o "$scratch/activity-services"
    timeout 20s "$scratch/activity-services" "$scratch/activity.lock"
    for public in 0 1; do
        printf 'Native distribution mode %s\n' "$public"
        cc "${flags[@]}" -std=gnu11 -DBRICK_NATIVE_UPDATER=1 -DBRICK_NATIVE_OTA_PUBLIC="$public" \
            -I"$src" -I"$scratch" "$tools/update-outcome-check.c" "$src/brick_native/updates_menu.c" \
            "$src/activity_lock.c" "$src/atomic.c" "$tools/tortos-update/sha256.c" -o "$scratch/outcome"
        timeout 20s "$scratch/outcome" "$scratch/activity.lock"
        cc "${flags[@]}" '-DBRICK_UPDATE_EXECUTABLE="/proc/self/exe"' -DBRICK_NATIVE_OTA_PUBLIC="$public" \
            -I"$src" "$tools/updater-local-check.c" "$src/brick_native/updater.c" -o "$scratch/local"
        timeout 20s "$scratch/local"
    done
    cc "${flags[@]}" '-DBRICK_OTA_EXECUTABLE="/proc/self/exe"' -I"$src/brick_native" \
        "$tools/updater-process-check.c" "$src/brick_native/updater.c" -o "$scratch/process"
    timeout 20s "$scratch/process"
    cc "${flags[@]}" -Wno-missing-field-initializers -DBRICK_NATIVE_UPDATER=1 -I"$src" \
        "$tools/updates-menu-check.c" "$src/brick_native/updates_menu.c" \
        "$src"/{sys_menu,menu,audioout}.c -o "$scratch/menu"
    timeout 20s "$scratch/menu"
    cc "${flags[@]}" -Wno-missing-field-initializers -DBRICK_NATIVE_UPDATER=1 -I"$src" -I"$scratch" \
        "$tools/updates-lifecycle-check.c" "$src/brick_native/updates_menu.c" "$src/menu.c" -o "$scratch/lifecycle"
    timeout 20s "$scratch/lifecycle"
done

check="$frontend"
mkdir -- "$scratch/mk"
cp -- "$frontend/mk/notes.sh" "$scratch/mk/"
if (( $# == 1 )); then
    overlay=$(cd -- "$1/buildroot/package/tortos/native" && pwd -P)
    mkdir -p -- "$scratch/sd/brick"
    cp -- "$frontend/sd/brick/launch.sh" "$scratch/sd/brick/"
    cp -r -- "$frontend/src" "$scratch/"
    check="$scratch"
    (
        cd "$check"
        patch -F0 --batch --forward -p1 < "$overlay/brick-native-app.patch"
        patch -F0 --batch --forward -p1 < "$overlay/boot-history-readiness.patch"
        cp "$overlay"/boot_history.{c,h} src/
    )
fi
version=2.2.0
if (( $# == 1 )); then version=$(cat "$overlay/cohort-version"); fi
sh "$scratch/mk/notes.sh" "$scratch/notes.h"
printf '#define SS_DEVID ""\n#define SS_DEVPASS ""\n' > "$scratch/ss_creds.h"
sdl_flags=$(pkg-config --cflags sdl2 SDL2_image SDL2_ttf)
read -r -a sdl <<<"$sdl_flags"
host=(-O2 -std=gnu11 -D_GNU_SOURCE '-DCHAOS_VERSION="check"' "-DTORTOS_VERSION=\"$version\"" -I"$scratch"
      -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers "${sdl[@]}")
(
    cd "$check"
    cc "${host[@]}" -DBRICK_NATIVE_UPDATER=1 -DBRICK_NATIVE_OTA_PUBLIC=1 -c src/main.c -o "$scratch/public.o"
    units=(src/main.c)
    if (( $# == 1 )); then units+=(src/boot_history.c); fi
    cc "${host[@]}" -DBRICK_NATIVE_UPDATER=1 -DBRICK_NATIVE_OTA_PUBLIC=0 -fsyntax-only "${units[@]}"
)
cc "${host[@]}" -c "$src/main.c" -o "$scratch/ordinary.o"
nm "$scratch/ordinary.o" > "$scratch/ordinary.symbols"
if grep -Eq '[[:space:]](updater_|updates_(startup|outcome|hold|suppress_startup)|startup_(update|trial))' "$scratch/ordinary.symbols"; then
    printf '%s\n' 'ordinary frontend retained a native updater symbol' >&2
    exit 1
fi
printf '%s\n' 'PASS public native object, private native syntax and ordinary symbol separation'
