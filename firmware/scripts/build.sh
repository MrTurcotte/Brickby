#!/bin/sh
# Runs inside the build container. /src is this repository (read-only);
# /work is a Docker volume, because Buildroot needs a case-sensitive
# filesystem and the Mac's isn't.
set -eu

BUILDROOT_VERSION=2026.02.3
BUILDROOT=/work/buildroot-$BUILDROOT_VERSION
# FLAVOR=tortos (the default) is the base system with TortOS on top;
# FLAVOR=base is the base system alone. Separate outputs, so switching
# never leaves one's files in the other. FLAVOR=brick is the TrimUI Brick's
# system, its own defconfig with its own toolchain.
FLAVOR=${FLAVOR:-tortos}
DEFCONFIG=px2_defconfig
EXTERNAL=/src/buildroot
case $FLAVOR in
tortos) OUTPUT=/work/output ;;
base) OUTPUT=/work/output-base ;;
brick) OUTPUT=/work/output-brick DEFCONFIG=brick_defconfig ;;
*) echo "unknown FLAVOR $FLAVOR" >&2; exit 1 ;;
esac
# A release builds in an empty output folder of its own (scripts/release.sh)
OUTPUT=${PLASTRON_OUTPUT:-$OUTPUT}

tarball=/work/dl/buildroot-$BUILDROOT_VERSION.tar.xz
mkdir -p /work/dl
if [ ! -d "$BUILDROOT" ]; then
	[ -f "$tarball" ] || wget -q -O "$tarball" "https://buildroot.org/downloads/buildroot-$BUILDROOT_VERSION.tar.xz"
	tar -C /work -xf "$tarball"
fi

if [ "$FLAVOR" != brick ]; then
	make -C "$BUILDROOT" O="$OUTPUT" BR2_EXTERNAL="$EXTERNAL" BR2_DL_DIR=/work/dl "$DEFCONFIG"
	if [ "$FLAVOR" = tortos ]; then
		"$BUILDROOT/support/kconfig/merge_config.sh" -m -O "$OUTPUT" \
			"$OUTPUT/.config" /src/buildroot/board/tortos/tortos.config >/dev/null
		make -C "$OUTPUT" olddefconfig >/dev/null
	fi
	exec make -C "$OUTPUT" "$@"
fi

ARTIFACTS=/src/scripts/brick-artifacts.py
mkdir -p "$OUTPUT"
BRICK_ARTIFACT_RUN=$(mktemp -d "$OUTPUT/.brick-run.XXXXXXXX")
export BRICK_ARTIFACT_RUN
trap 'rm -rf -- "$BRICK_ARTIFACT_RUN"' EXIT
trap 'exit 1' HUP INT TERM

if [ "${PLASTRON_RELEASE:-0}" = 1 ]; then
	python3 "$ARTIFACTS" capture "$BRICK_ARTIFACT_RUN" release || exit 1
	# Use a fresh copy of the checksum-pinned build scripts for release.
	printf '%s  %s\n' 5a59e7501b0b4ec52c41f4bfa79412320e0b37eae5f719605a258e8d0c6fc7fb "$tarball" |
		sha256sum -c - >/dev/null || exit 1
	mkdir "$BRICK_ARTIFACT_RUN/buildroot" || exit 1
	tar -C "$BRICK_ARTIFACT_RUN/buildroot" --strip-components=1 -xf "$tarball" || exit 1
	BUILDROOT=$BRICK_ARTIFACT_RUN/buildroot
	EXTERNAL=$BRICK_ARTIFACT_RUN/release-inputs/plastron/buildroot
	set -- BRICK_RELEASE_INPUTS="$BRICK_ARTIFACT_RUN/release-inputs" "$@"
elif [ "$#" = 0 ]; then
	python3 "$ARTIFACTS" capture "$BRICK_ARTIFACT_RUN" development || exit 1
fi

make -C "$BUILDROOT" O="$OUTPUT" BR2_EXTERNAL="$EXTERNAL" BR2_DL_DIR=/work/dl "$DEFCONFIG" || exit 1
make -C "$OUTPUT" "$@" || exit 1
if [ "${PLASTRON_RELEASE:-0}" = 1 ]; then
	python3 "$ARTIFACTS" finish "$BRICK_ARTIFACT_RUN" "$OUTPUT" "$tarball" "$BUILDROOT_VERSION" || exit $?
elif [ "$#" = 0 ]; then
	if [ -n "${BRICK_ARTIFACT_EXPORT:-}" ]; then
		python3 "$ARTIFACTS" finish "$BRICK_ARTIFACT_RUN" "$OUTPUT" "$tarball" "$BUILDROOT_VERSION" \
			--export "$BRICK_ARTIFACT_EXPORT" || exit $?
	else
		python3 "$ARTIFACTS" finish "$BRICK_ARTIFACT_RUN" "$OUTPUT" "$tarball" "$BUILDROOT_VERSION" || exit $?
	fi
fi
