#!/bin/sh
# Assemble and verify the Brick card image before replacing the previous one.
set -eu

BOARD=$BR2_EXTERNAL_PX2_PATH/board/brick
KERNEL=${BRICK_KERNEL_IMAGES:-/work/brick-kernel/images}
export SOURCE_DATE_EPOCH=1791936000 LC_ALL=C TZ=UTC PYTHONDONTWRITEBYTECODE=1
export PATH="$HOST_DIR/bin:$HOST_DIR/sbin:$PATH"
umask 077

PUBLISHED=$BINARIES_DIR/sdcard.img
if [ -n "${BRICK_ARTIFACT_RUN:-}" ]; then
	PUBLISHED=$BRICK_ARTIFACT_RUN/verified/sdcard.img
fi
if ! WORK=$(mktemp -d "$BINARIES_DIR/.brick-image.XXXXXX"); then
	echo "brick post-image: cannot stage current image; any previous image is from an earlier build: $PUBLISHED" >&2
	exit 1
fi
cleanup() {
	status=$?
	trap - EXIT
	if ! rm -rf -- "$WORK"; then
		case "$status" in
		0|3) status=3
			echo "brick post-image: current image is published and synchronized at $PUBLISHED; workspace cleanup failed: $WORK; automatic export stopped" >&2 ;;
		*) echo "brick post-image: workspace cleanup failed: $WORK" >&2 ;;
		esac
	elif [ "$status" -eq 0 ]; then
		if [ -n "${BRICK_ARTIFACT_RUN:-}" ]; then
			message='brick post-image: current image verified; awaiting overall build success'
		else
			message='brick post-image: current verified image published and synced'
		fi
		if ! printf '%s: %s\n' "$message" "$PUBLISHED"; then
			echo "brick post-image: current image is published and synchronized at $PUBLISHED; success reporting failed; automatic export stopped" >&2
			status=3
		fi
	fi
	exit "$status"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

INPUT=$WORK/input
OUTPUT=$WORK/output
RAMFS=$WORK/initramfs

if ! (
	# This conditional group must check every command explicitly.
	mkdir -p "$INPUT" "$OUTPUT" "$RAMFS/dev" "$RAMFS/sys" "$RAMFS/root" "$WORK/root" || exit 1
	ROOT=$BINARIES_DIR/rootfs.squashfs
	[ -f "$ROOT" ] && [ -s "$ROOT" ] || {
		echo "brick post-image: missing, empty or non-regular root: $ROOT" >&2
		exit 1
	}
	size=$(stat -c %s -- "$ROOT") || exit 1
	[ "$size" -le 268435456 ] || {
		echo "brick post-image: root exceeds 256 MiB: $size bytes" >&2
		exit 1
	}
	cp -- "$ROOT" "$INPUT/rootfs.squashfs" || exit 1
	python3 "$BOARD/verify-brick-image.py" check-root "$INPUT/rootfs.squashfs" "$HOST_DIR" \
		--module-report "$WORK/modules.json" > "$WORK/root-checked.sha256" || exit 1

	for asset in "$BINARIES_DIR/rdinit" "$KERNEL/Image" "$KERNEL/brick.dtb" \
		"$BOARD/bootloader/u-boot-sunxi-with-spl.bin"; do
		[ -f "$asset" ] && [ -s "$asset" ] || {
			echo "brick post-image: missing, empty or non-regular input: $asset" >&2
			exit 1
		}
	done
	cp -- "$BINARIES_DIR/rdinit" "$RAMFS/rdinit" || exit 1
	cp -- "$BOARD/boot.cmd" "$WORK/boot.cmd" || exit 1
	chmod 0755 "$RAMFS/rdinit" "$RAMFS/dev" "$RAMFS/sys" "$RAMFS/root" || exit 1
	cp -- "$KERNEL/Image" "$KERNEL/brick.dtb" "$BOARD/bootloader/u-boot-sunxi-with-spl.bin" "$INPUT/" || exit 1
	find "$RAMFS" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} + || exit 1
	(
		cd "$RAMFS" || exit 1
		find . -print0 > "$WORK/cpio.list" || exit 1
		sort -z "$WORK/cpio.list" > "$WORK/cpio.sorted" || exit 1
		cpio --null -o -H newc --reproducible --owner=0:0 --quiet < "$WORK/cpio.sorted" > "$WORK/initramfs.cpio" || exit 1
	) || exit 1
	[ -s "$WORK/initramfs.cpio" ] || exit 1
	gzip -9 -n -c "$WORK/initramfs.cpio" > "$INPUT/initramfs.cpio.gz" || exit 1
	gzip -t "$INPUT/initramfs.cpio.gz" || exit 1
	"$HOST_DIR/bin/mkimage" -A arm64 -O linux -T script -C none -n "Brick boot" \
		-d "$WORK/boot.cmd" "$INPUT/boot.scr" > /dev/null || exit 1
	"$HOST_DIR/bin/lz4" -9 -f -q --no-frame-crc "$INPUT/Image" "$INPUT/Image.lz4" || exit 1
	for name in initramfs.cpio.gz boot.scr Image.lz4; do
		[ -f "$INPUT/$name" ] && [ -s "$INPUT/$name" ] || {
			echo "brick post-image: missing or empty generated boot asset: $name" >&2
			exit 1
		}
	done
	python3 "$BOARD/make-state-image.py" --host-dir "$HOST_DIR" "$INPUT/state.ext4" || exit 1
	state_digest=$(sha256sum < "$INPUT/state.ext4") || exit 1
	printf '%s\n' "${state_digest%% *}" > "$WORK/state-checked.sha256" || exit 1
	(
		cd "$WORK" || exit 1
		"$HOST_DIR/bin/genimage" --config "$BOARD/genimage.cfg" \
			--rootpath "$WORK/root" --tmppath "$WORK/genimage-tmp" \
			--inputpath "$INPUT" --outputpath "$OUTPUT"
	) || exit 1
); then
	echo "brick post-image: current assembly failed before publication; any previous image is from an earlier build: $PUBLISHED" >&2
	exit 1
fi

if [ -n "${BRICK_ARTIFACT_RUN:-}" ]; then
	python3 "$BR2_EXTERNAL_PX2_PATH/../scripts/brick-artifacts.py" verify "$WORK" "$HOST_DIR" "$BRICK_ARTIFACT_RUN"
else
	python3 "$BOARD/verify-brick-image.py" publish "$WORK" "$HOST_DIR" "$PUBLISHED"
fi
