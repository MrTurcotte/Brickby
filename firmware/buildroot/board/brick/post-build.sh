#!/bin/sh
# Brickby SSH credentials belong to persistent runtime state,
# never to a development or release root filesystem.
set -eu

rm -rf "${TARGET_DIR:?}/root/.ssh"
rm -f "${TARGET_DIR:?}/etc/init.d/S50dropbear"

# TortOS's version, as a number, was used by the legacy card seeder.
# Remove its obsolete init entry from incremental Brick build output.
rm -f "${TARGET_DIR:?}/etc/init.d/tortos"

# Brickby identity: preserve Buildroot's version metadata.
OS_RELEASE="${TARGET_DIR:?}/usr/lib/os-release"

if [ ! -f "$OS_RELEASE" ] || [ -L "$OS_RELEASE" ]; then
    echo "brickby: invalid canonical os-release file" >&2
    exit 1
fi

if [ "$(readlink "$TARGET_DIR/etc/os-release")" != "../usr/lib/os-release" ]; then
    echo "brickby: unexpected os-release link" >&2
    exit 1
fi

OS_TEMP=$(mktemp "$OS_RELEASE.XXXXXX")

if ! awk '!/^OS_NAME=/ { print }
    END { print "OS_NAME=Brickby" }' "$OS_RELEASE" > "$OS_TEMP" ||
    ! chmod --reference="$OS_RELEASE" "$OS_TEMP" ||
    ! mv -f "$OS_TEMP" "$OS_RELEASE"; then
    rm -f "$OS_TEMP"
    echo "brickby: unable to set OS identity" >&2
    exit 1
fi

grep -Fx "OS_NAME=Brickby" "$OS_RELEASE"

# When this system was built, into datapart, which sets a clock that reads
# after 2070 (TrimUI's firmware's RTC year) to it on a fresh card's first boot
DATAPART=$TARGET_DIR/etc/init.d/datapart
sed -i "s/^BUILT=.*/BUILT=$(date +%s)/" "$DATAPART"
grep "^BUILT=" "$DATAPART"

# Finder leaves .DS_Store files in the overlay folders on a Mac
find "$TARGET_DIR" -name .DS_Store -delete

# The games partition's mount point, made here rather than at boot: on a
# squashfs root nothing can be made at boot, and datapart's mkdir would
# fail, leaving the card unmounted and TortOS with nowhere to start from
mkdir -p "$TARGET_DIR/mnt/SDCARD"

# Persistent state, mounted natively at /var/lib/state by brickby-state.
# Bluetooth's lasting state is stored here because the root is read-only: the
# pairings, the headsets' volumes, and the adapter's address (xr_bt.conf,
# which hciattach makes at the first attach). Everything else that changes at
# run time is already in the RAM filesystems (/var/run, /var/log, /var/lib/dbus)
mkdir -p "${TARGET_DIR:?}/var/lib/state"
rm -rf "${TARGET_DIR:?}/var/lib/bluetooth" "${TARGET_DIR:?}/var/lib/bluealsa"
ln -s state/bluetooth "$TARGET_DIR/var/lib/bluetooth"
ln -s state/bluealsa "$TARGET_DIR/var/lib/bluealsa"
ln -sfn ../../var/lib/state/xr_bt.conf "$TARGET_DIR/etc/bluetooth/xr_bt.conf"

# The licenses, on the card where a player can find them: a Licenses folder
# beside TortOS's, which the first boot and every TortOS update copy onto the
# card with it. plastron's notice and this image's package list, Diatom's
# notice, and TortOS's
SEED_CARD=$TARGET_DIR/usr/share/tortos/card
if [ -d "$SEED_CARD" ]; then
	L=$SEED_CARD/Licenses
	mkdir -p "$L"
	cp "$BR2_EXTERNAL_PX2_PATH/../THIRD-PARTY.md" "$L/plastron.md"
	cp "$BR2_EXTERNAL_PX2_PATH/board/brick/third-party-packages.md" "$L/plastron-packages.md"
	[ -f /diatom/THIRD-PARTY.md ] && cp /diatom/THIRD-PARTY.md "$L/Diatom.md"
	[ -f "$SEED_CARD/Brickby/THIRD-PARTY-LICENSES.md" ] && cp "$SEED_CARD/Brickby/THIRD-PARTY-LICENSES.md" "$L/TortOS.md"
	ls "$L"
fi

# Buildroot runs post-build after target stripping.
if [ -d "$SEED_CARD/Brickby" ]; then
	python3 "$BR2_EXTERNAL_PX2_PATH/board/brick/payload_identity.py" "$SEED_CARD/Brickby" || exit 1
fi
