#!/bin/sh
# Build the already patched working tree. Unlike the upstream bridge script,
# this does not check out the pin or overwrite libretro.c.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=${1:-"$HOME/Developer/Brickby-mgba"}
SRC=$(cd "$SRC" && pwd)
grep -q 'retro_brickby_palette_indices' "$SRC/src/platform/libretro/libretro.c"
grep -q '^project(mGBA C)$' "$SRC/CMakeLists.txt" || { echo "Expected the existing Brickby C-only CMakeLists" >&2; exit 1; }
docker image inspect mgba-xbuild >/dev/null 2>&1 || docker build -q -f "$ROOT/mk/mgba-bridge.Dockerfile" -t mgba-xbuild "$ROOT/mk" >/dev/null
docker run --rm -v "$SRC:/src" mgba-xbuild bash -lc '
set -e
HARD="-D_FORTIFY_SOURCE=2 -fstack-protector-strong -O2"
cmake -S /src -B /src/bl -DBUILD_LIBRETRO=ON -DSKIP_LIBRARY=ON \
  -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
  -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_AR=/usr/bin/aarch64-linux-gnu-gcc-ar-10 \
  -DCMAKE_RANLIB=/usr/bin/aarch64-linux-gnu-gcc-ranlib-10 \
  -DCMAKE_C_FLAGS="$HARD" \
  -DCMAKE_DISABLE_FIND_PACKAGE_ZLIB=ON -DZLIB_LIBRARIES=zlibstatic \
  -DUSE_FFMPEG=OFF -DUSE_PNG=OFF -DUSE_LIBZIP=OFF -DUSE_SQLITE3=OFF \
  -DUSE_ELF=OFF -DUSE_EPOXY=OFF -DUSE_DISCORD_RPC=OFF -DUSE_LZMA=OFF \
  -DBUILD_QT=OFF -DBUILD_SDL=OFF >/dev/null
cmake --build /src/bl -j$(nproc) >/dev/null
for symbol in retro_brickby_palette_indices retro_brickby_palette_colors; do
  aarch64-linux-gnu-nm -D --defined-only /src/bl/mgba_libretro.so | grep -q " $symbol$" || { echo "Missing preview export: $symbol" >&2; exit 1; }
done
aarch64-linux-gnu-strip --strip-unneeded /src/bl/mgba_libretro.so
# Never ship one that cannot load. Two cores were deployed and called "tested"
# before anyone noticed they had never linked at all.
[ "$(aarch64-linux-gnu-nm -D -u /src/bl/mgba_libretro.so | grep -c crc32)" = 0 ] \
  || { echo "!! undefined crc32 - zlib did not link" >&2; exit 1; }
[ "$(aarch64-linux-gnu-nm -D -u /src/bl/mgba_libretro.so | grep -cE "__stack_chk|_chk@")" -ge 9 ] \
  || { echo "!! not hardened - the official build has 9 such symbols" >&2; exit 1; }
'
mkdir -p "$ROOT/build-brick"
cp "$SRC/bl/mgba_libretro.so" "$ROOT/build-brick/mgba_libretro.so"
echo "Built Brickby preview core: $ROOT/build-brick/mgba_libretro.so"
