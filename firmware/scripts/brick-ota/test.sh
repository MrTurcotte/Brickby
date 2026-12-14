#!/usr/bin/env bash
set -euo pipefail
if (( $# != 1 )); then
    printf 'usage: %s Brickby_checkout\n' "$0" >&2
    exit 2
fi
brick=$(cd -- "$1" && pwd -P)
plastron=$(cd -- "$(dirname -- "$0")/../.." && pwd -P)
ulimit -c 0
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
cc --version | sed -n '1p'
ota="$plastron/scripts/brick-ota"
update="$plastron/scripts/brick-update"
txn="$plastron/buildroot/package/brick-rootswitch/src"
wrap=(-Wl,--wrap=setsockopt,--wrap=recvmsg)
for mode in strict sanitized; do
    printf '\n%s\n' "$mode"
    flags=(-std=c11 -Wall -Wextra -Werror -O2)
    if [[ $mode == sanitized ]]; then
        flags=(-std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie)
        export ASAN_OPTIONS=detect_leaks=0
    fi
    cc "${flags[@]}" "$ota"/{test-discovery,policy}.c -o "$scratch/selector"
    timeout 20s "$scratch/selector"
    for public in 0 1; do
        printf '\nOTA_PUBLIC=%s\n' "$public"
        common=("${flags[@]}" -DOTA_PUBLIC="$public")
        cc "${common[@]}" "$ota"/{main,connector,transport,policy,confinement}.c -lcurl -lcrypto -o "$scratch/brickby-ota"
        cc "${common[@]}" "$ota"/{test-confinement,connector,policy,confinement}.c -lcurl -lcrypto -o "$scratch/canary"
        printf '%s\n' 'PASS production coordinator and target confinement canary compiled and linked'
        cc "${common[@]}" "$ota"/{test-coordinator-transfer,connector,policy,confinement,test-passcred}.c \
            "${wrap[@]}" -Wl,--wrap=poll -lcurl -lcrypto -o "$scratch/install"
        timeout 20s "$scratch/install"
        cc "${common[@]}" "$ota"/{test-coordinator-discovery,connector,policy,confinement,test-passcred}.c \
            "${wrap[@]}" -lcrypto -o "$scratch/discover"
        timeout 20s "$scratch/discover"
        cc "${common[@]}" "$ota"/{test-transport,policy}.c -lcurl -o "$scratch/transport"
        timeout 20s "$scratch/transport"
        cc "${common[@]}" "$ota"/{test-controller,connector,transport,policy,confinement}.c -lcurl -lcrypto -o "$scratch/controller"
        timeout 20s "$scratch/controller"
    done
    cc "${flags[@]}" -I"$txn" "$update"/{install,package,test-reconciliation}.c \
        -Wl,--wrap=bbup_authenticate,--wrap=bbup_prepare_bound,--wrap=bbup_close,--wrap=fsync \
        -lcrypto -lz -o "$scratch/reconciliation"
    timeout 20s "$scratch/reconciliation"
    cc "${flags[@]}" -I"$txn" "$update"/{install,package,test-native}.c -lcrypto -lz -o "$scratch/native"
    timeout 20s "$scratch/native"
    cc "${flags[@]}" '-DBRICK_OTA_EXECUTABLE="/proc/self/exe"' -I"$brick/src/brick_native" \
        "$brick"/{tools/updater-process-check.c,src/brick_native/updater.c} -o "$scratch/frontend"
    timeout 20s "$scratch/frontend"
    cc "${flags[@]}" '-DBRICK_UPDATE_EXECUTABLE="/proc/self/exe"' -I"$brick/src" \
        "$brick"/{tools/updater-local-check.c,src/brick_native/updater.c} -o "$scratch/local"
    timeout 20s "$scratch/local"
    cc "${flags[@]}" -Wno-missing-field-initializers -DBRICK_NATIVE_UPDATER=1 -I"$brick/src" \
        "$brick"/{tools/updates-menu-check.c,src/brick_native/updates_menu.c,src/sys_menu.c,src/menu.c,src/audioout.c} -o "$scratch/menu"
    timeout 20s "$scratch/menu"
    cc "${flags[@]}" -DOTA_TEST_PASSCRED_WRAP "$ota"/{test-connector,policy,confinement,test-passcred}.c \
        "${wrap[@]}" -o "$scratch/connector"
    timeout 25s "$scratch/connector"
done
