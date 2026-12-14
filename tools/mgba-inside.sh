#!/usr/bin/env bash
# Runs in the pinned Debian ARM64 cross-compilation image, offline.
set -Eeuo pipefail
export LC_ALL=C
cmake -S /src -B /src/bl -DBUILD_LIBRETRO=ON -DSKIP_LIBRARY=ON -DSKIP_GIT=ON \
  -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
  -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_AR=/usr/bin/aarch64-linux-gnu-gcc-ar-10 \
  -DCMAKE_RANLIB=/usr/bin/aarch64-linux-gnu-gcc-ranlib-10 \
  -DCMAKE_C_FLAGS="-D_FORTIFY_SOURCE=2 -fstack-protector-strong -O2" \
  -DCMAKE_SKIP_RPATH=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_ZLIB=ON -DZLIB_LIBRARIES=zlibstatic \
  -DUSE_FFMPEG=OFF -DUSE_PNG=OFF -DUSE_LIBZIP=OFF -DUSE_SQLITE3=OFF \
  -DUSE_ELF=OFF -DUSE_EPOXY=OFF -DUSE_DISCORD_RPC=OFF -DUSE_LZMA=OFF \
  -DBUILD_QT=OFF -DBUILD_SDL=OFF
cmake --build /src/bl --target mgba_libretro -j"$(nproc)"
cp /src/bl/mgba_libretro.so /output/mgba_libretro.so
aarch64-linux-gnu-strip --strip-unneeded --remove-section=.comment /output/mgba_libretro.so
aarch64-linux-gnu-readelf -W -h -d -V /output/mgba_libretro.so > /output/elf.txt
aarch64-linux-gnu-nm -D /output/mgba_libretro.so > /output/symbols.txt
grep -q 'Machine:.*AArch64' /output/elf.txt
if grep -Eq '\((RPATH|RUNPATH)\)' /output/elf.txt || grep -qE ' U crc32(@|$)' /output/symbols.txt; then
    echo 'Unexpected runtime search path or unresolved crc32' >&2; exit 1
fi
for sym in retro_brickby_sgb_frame retro_brickby_sgb_preview retro_brickby_palette_indices retro_brickby_palette_colors retro_brickby_raw_frame retro_brickby_correct_preview; do
    grep -E " T $sym$" /output/symbols.txt
done
