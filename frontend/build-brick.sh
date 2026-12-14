#!/usr/bin/env bash

set -euo pipefail

cd "$(dirname "$(realpath "$0")")"

mkdir -p build-brick

sudo docker run --rm \
    --user "$(id -u):$(id -g)" \
    -v "$PWD:/src" \
    -w /src \
    brickby-builder:latest \
    bash -c '
        set -e

        make -f mk/cross.mk \
            BUILD=build-brick \
            creds

        make -f mk/cross.mk \
            BUILD=build-brick \
            DEVICE=brick \
            VERSION="$(cat TORTOS_BASE)" \
            CC=aarch64-linux-gnu-gcc \
            SYSROOT=/ \
            LDFLAGS="-L/usr/lib/aarch64-linux-gnu -Wl,-rpath-link,/usr/lib/aarch64-linux-gnu" \
            build-brick/tortos.elf
    '

echo
echo "Brickby compilation successful."
echo

file build-brick/tortos.elf
ls -lh build-brick/tortos.elf
sha256sum build-brick/tortos.elf
