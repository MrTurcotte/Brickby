#!/bin/sh
# Populate vendor/cores with the libretro cores TortOS redistributes, and
#
# That is the whole of it. TortOS carries no third-party runtime libraries;
# measurement says nothing needs them:
#
#   the cores need  libc libm librt libstdc++ libgcc_s ld-linux
#   tortos.elf needs libSDL2 libSDL2_image libSDL2_ttf libm libdl libc
#
# Every one of those is in plastron's system, under /usr/lib. Settings are
# TortOS's own code in src/device/, against each device's ALSA controls and
# display.
#
# Cores come from scutes (github.com/ericreinsmidt/scutes), which keeps the
# exact files on its v1 release, pinned by sha256 - the same hashes Diatom's
# CORES.md verifies, because they are the same binaries. What each was built
# from is in THIRD-PARTY-LICENSES.md here and in scutes' LICENSE.
#
# They don't change. A save state records the version of the core that wrote
# it and Diatom refuses any other, so a new core would cost players every state
# for that console. A core changes only to fix a bug players hit, as the same
# source plus the fix, the way mGBA's was.
#
# Usage: mk/fetch-vendor.sh
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
VENDOR=${BRICKBY_VENDOR_DIR:-"$ROOT/vendor"}
DL=${1:-/tmp/tortos-vendor}
SCUTES=https://github.com/ericreinsmidt/scutes/releases/download/v1

command -v curl   > /dev/null || { echo "need curl" >&2; exit 1; }
command -v shasum > /dev/null || { echo "need shasum" >&2; exit 1; }

mkdir -p "$DL" "$VENDOR/cores"

fetch_core() { # name sha256
	f=${1}_libretro.so
	if [ -f "$VENDOR/cores/$f" ] &&
	   [ "$(shasum -a 256 "$VENDOR/cores/$f" | cut -d' ' -f1)" = "$2" ]; then
		echo "  ok      $1"
		return
	fi
	curl -sSfL -o "$DL/$f" "$SCUTES/$f"
	GOT=$(shasum -a 256 "$DL/$f" | cut -d' ' -f1)
	if [ "$GOT" != "$2" ]; then
		rm -f "$DL/$f"
		echo "  MISMATCH $1" >&2
		echo "    want $2" >&2
		echo "    got  $GOT" >&2
		echo "  scutes' v1 files can't change (its releases are immutable): find" >&2
		echo "  out why before trusting it." >&2
		exit 1
	fi
	mv "$DL/$f" "$VENDOR/cores/$f"
	echo "  fetched $1"
}

fetch_core fceumm            1b13b00d4680394dad8000d5175f97be727107e0945bc9b412da91d70c07b267
fetch_core snes9x2010        3933890f520abb9dbb0e5276460785b20ce54d25f552b369cafeca270b9dd44c
# mGBA is our own build, not the buildbot's: mk/build-mgba-bridge.sh builds
# libretro/mgba e31759b plus mGBA's own fix 543a1975, without which every MBC2
# Game Boy cartridge segfaults (Kirby's Pinball Land, Wave Race, Golf, X, both
# Final Fantasy Legends; mgba-emu/mgba#3859). The script stays as the record of
# how this file was made.
if [ -n "${BRICKBY_MGBA:-}" ]; then
	: "${BRICKBY_MGBA_SHA256:?set the expected SHA-256 of the custom mGBA binary}"
	if [ "$(shasum -a 256 "$BRICKBY_MGBA" | cut -d' ' -f1)" != "$BRICKBY_MGBA_SHA256" ]; then
		echo "Custom mGBA checksum mismatch" >&2
		exit 1
	fi
	install -m 0644 "$BRICKBY_MGBA" "$VENDOR/cores/mgba_libretro.so"
else
	fetch_core mgba 1c180827774f1941565ac82a173633edf4553ac2809a4851c9eee627f2775ff9
fi
fetch_core genesis_plus_gx   3673a22b906509461e23a5a118b1d1bec15cbda105f260cbcbc08a16b2124e48
# Beetle PCE Fast's binary names no commit, unlike the others. It is
# beetle-pce-fast-libretro bebe2b13a840fbfd45cb501f5cd0efe01bdb1735: rebuilt from
# it on 2026-10-25 the way the buildbot built it (Ubuntu 20.04, GCC
# 12.5.0-8ubuntu2~20~ppa3 from ppa:ubuntu-toolchain-r/test, make platform=unix,
# then strip), it came out byte for byte this file
fetch_core mednafen_pce_fast aca90a14b18108c86398da2267ef40d5145eaddbc1c1b310614d745b258552b1
fetch_core mednafen_ngp      a2015668f9a9403b8bf6941b550fae2c618f37b79173e8ba27c95b95f96bdd99

# PCSX-ReARMed is built for the Brick from the revision in tools/build-pcsx.sh.
# Keep that core and its source archive paired in dist/brick.
stage_brick_artifact() {
	f=$1
	input=$ROOT/dist/brick/$f
	if [ ! -f "$input" ] || [ "$(shasum -a 256 "$input" | cut -d' ' -f1)" != "$3" ]; then
		echo "Missing or unexpected Brick distribution artifact: $f" >&2
		exit 1
	fi
	install -m 0644 "$input" "$VENDOR/$2"
}
stage_brick_artifact pcsx_rearmed_libretro.so cores/pcsx_rearmed_libretro.so \
	ae66942c83793294319eafb0f75b83560c800a3a92f9752510536ecf9831b3b1
stage_brick_artifact pico8-overlay.so pico8-overlay.so \
	8edcb8f9c377ff01d6bb98d8e3dcab26d06d1620174320f977586a77d0da05f8

echo "vendor/cores ready:"
ls "$VENDOR/cores"
