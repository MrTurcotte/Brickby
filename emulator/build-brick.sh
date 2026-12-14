#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$(realpath "$0")")"

# The existing Brickby builder already has the ARM64 SDL2 headers and libs.
# Supply their paths explicitly instead of querying the host pkg-config database.
sudo docker run --rm \
    --user "$(id -u):$(id -g)" \
    -v "$PWD:/src" -w /src \
    -e CFLAGS='-I/usr/include/SDL2 -D_REENTRANT' \
    -e LDFLAGS='-L/usr/lib/aarch64-linux-gnu -Wl,-rpath-link,/usr/lib/aarch64-linux-gnu -lSDL2' \
    brickby-builder:latest \
    make -j4 PORT=brick BUILD=build/arm64 CC=aarch64-linux-gnu-gcc PKG_CONFIG=true

file build/arm64/diatom
sha256sum build/arm64/diatom
