<p align="center">
  <img src="docs/plastron-card.png" alt="plastron: a minimal Linux for handhelds" width="100%">
</p>

a minimal Linux for handhelds, built to boot fast and run
[TortOS](https://github.com/ericreinsmidt/TortOS). It runs on two: the GKD
Pixel 2 (Rockchip RK3326S, which Linux calls PX30S) and the TrimUI Brick and
Brick Hammer (Allwinner A133).

On both, the card is the whole system, and plastron is as little as it takes
to boot fast and run TortOS and [diatom](https://github.com/ericreinsmidt/diatom),
its emulator. Nothing is written to a device's own storage: the Brick starts
from the card ahead of its own system, and boots that again without the card.
A plastron is the underside of a turtle's shell, the part TortOS sits on.

## Status

TortOS runs on both. The shelf is up about 2.2 s from power on on the
Pixel 2, and about 1.9 s on the Brick.

The Pixel 2's hardware all works: the display (Panfrost, with the panel's
colors corrected in the display controller's gamma table), sound with
headphone switching and USB-C headphone adapters, every button, power,
brightness and battery. It has no radio of its own; a USB Wi-Fi adapter on
Linux's rtl8xxxu driver gives it Wi-Fi while it's plugged in.

The Brick's does too: the display (Imagination's PowerVR GE8300, through its
closed libraries), sound with headphone switching, every button, power,
brightness, battery, and Wi-Fi and Bluetooth on its XR829 chip. Neither device
has rumble in plastron.

Both reach a computer over the USB cable as a network device (NCM), which
TortOS's Down To The Wire serves its files over; Windows 11, macOS and Linux
need no driver.

The Pixel 2's kernel is kernel.org 7.1.2 with ROCKNIX's patches, config and
device tree from their 20260901 release, the config cut down to what the
Pixel 2 uses, and the patches cut down to the ones it needs: PX30S support,
the panel and joypad drivers, and a few fixes, 19 in all. The Brick's is
Allwinner's Linux 4.9.191 for the A133, from Creality's Sonic Pad SDK, with
plastron's patches: mainline Linux's exFAT driver, the SDK's charger driver,
and the Brick's own changes.

The Pixel 2's bootloader is put together by `make bootloader`: U-Boot
(`buildroot/board/px2/u-boot/`) and TF-A's BL31, both built from source, with
Rockchip's DDR init and miniloader, which are prebuilt blobs, fetched from
Rockchip's rkbin at a pinned commit and checked by sha256. U-Boot records its
own timings in the device tree it hands Linux (bootstage), so where the
bootloader spends its time can be read on the running device under
`/proc/device-tree/bootstage`, with no serial console. The Brick's,
`make brick-bootloader`, is U-Boot with plastron's patches for the A133 and
the Brick, and TF-A's BL31, all built from source.

[THIRD-PARTY.md](THIRD-PARTY.md) says where every part comes from.

## Installing

The card images come with each [TortOS release](https://github.com/ericreinsmidt/TortOS/releases),
one per device. Write one to a card with the TortOS installer, or with any
program that writes disk images. It erases the whole card.

The first boot adds an exFAT partition over the rest of the card, for games,
saves and music, which a Mac or PC can read and write (labeled TORTOS).

## Building

Needs Docker. Everything else - the cross-compilers included - Buildroot
builds from source inside the container. TortOS and diatom are built from
their own checkouts, mounted into the container (see the Makefile).

```sh
make                # out/sdcard.img: TortOS on the Pixel 2's base system
make base           # out/sdcard-base.img: the Pixel 2's base system alone
make linux-rebuild  # just the Pixel 2's kernel, after changing its config or patches
make bootloader     # U-Boot -> buildroot/board/px2/bootloader/u-boot-px2.bin
make brick-kernel   # the Brick's kernel and modules, from all its patches
make brick          # out/brick-sdcard.img: TortOS on the Brick's system
make brick-bootloader  # U-Boot -> buildroot/board/brick/bootloader/
make release        # both devices' release images and sources -> out/release
make third-party    # the package lists, from the last release build
make shell          # a shell in the build container
```

When reusing a Brick build output created before binary SquashFS
verification, run `make brick BRICK_TARGET=host-squashfs-dirclean` once, then
run `make brick`. This clears the cached host SquashFS package so Buildroot
applies the Brick patch on the next build. The verifier requires the patched
decoder and stops publication if the host decoder is stale.

Brick development exports use `out/brick-sdcard.img` and
`out/brick-sdcard.manifest.json`. The manifest records the exact image
digest and the verified boot and root inputs. Incremental checkout and
vendor observations describe the build environment, with cached binary
origins marked unverified. A clean Brick release builds from committed
source snapshots and a hashed snapshot of the vendor inputs it uses.

The image and manifest are compatibility symlinks through the current
generation. Pair readers should resolve the image symlink once and read
both `sdcard.img` and `manifest.json` in that directory. Brick keeps the
current and immediately preceding successful generations. Initial
migration retains existing regular images and populated release and
kernel directories as `legacy-*` entries in the corresponding hidden
generation directory. Directory migration requires Linux atomic exchange
support on the output filesystem. An exchange failure leaves the legacy
directory in place.

`make brick-export-previous` can explicitly export the last completed
Brick image without rebuilding. Use `GENERATION=previous` for its immediate
predecessor. These exports use `out/brick-previous.img` and
`out/brick-previous.manifest.json`. The command reports the selected
invocation and hash and leaves the normal export in place.

### Native Brickby application and rollback

Each Brick slot carries one application payload at
`/usr/share/tortos/card/Brickby` in its read-only root. The `brickby` service
runs that slot's frontend, Diatom, Muse and Bluetooth player; the frontend
uses the same root for cores, system definitions, fonts, card artwork,
overlays, transfer pages, CA certificates and PICO-8 integration. The
bundle's `VERSION` is logged at startup. The verified root and image hashes
identify the exact bytes even when two builds share a version string.
Native boot has no application extraction, legacy updater or shared
executable fallback. Pixel 2 and legacy SD installations retain their
existing package paths.

| Kind | Location and behavior |
| --- | --- |
| User data | `/mnt/SDCARD`: ROMs and their artwork, BIOS, saves and states, cheats, custom overlays, licensed PICO-8 files, music and audiobooks stay shared. Custom overlays take precedence over slot overlays. Settings, logs and PICO-8's home stay in the existing `.userdata` paths. Bluetooth bonds and SSH keys stay in persistent system state. |
| App-local user data | Native cards use `Brickby/palettes/` for imported and preinstalled palettes. `.userdata/brickby-app` remains the default for activity markers and the SSH boot preference. A card with an existing `Brickby/` directory uses that directory for these items until a dedicated native directory exists. Legacy app directories remain intact. |
| Writable cache | Existing user-area artwork and derived metadata caches stay writable. Temporary emulator images, runtime sockets, PIDs and radio markers stay under `/tmp` or `/run`. |
| Provisioning | Create missing card directories and license notices only. Keep the `BRICKBY` filesystem label and the existing `tortos` GPT identifier. When only the old `.userdata/tg3040` settings directory exists, use it in place. |

AB-09d keeps the existing settings schema, SRAM paths and Diatom state
format and reuses the accepted core inputs. Diatom checks core identity on
state load; future core changes must also account for writes to the same
state filename and for SRAM compatibility. Before pairing incompatible
payloads, require compatible reads and writes in both directions or design
a separate, reversible compatibility policy. A slot rollback does not
revert user-data writes. A card first provisioned by this milestone already has
`Brickby/ssh/keys/` and the AB-09c.15 seeder expects an absent application
directory. Native-to-native trial rollback uses the slot-local application.

Native startup creates `/mnt/SDCARD/Brickby/ssh/keys/` when missing.
On a desktop, place OpenSSH `.pub` files in `BRICKBY/Brickby/ssh/keys/`.
Choose **Developer Tools → Import Keys**, check the fingerprint and
authorize each key on the device. Both SSH switches default to off.
Authorized keys and the host key stay in `/var/lib/state/brickby-ssh`
across slots. The shared boot preference retains its existing location.

For an existing Brick development output, run `tortos-dirclean` once in the
same Buildroot output, then rerun the ordinary Brick build with the same
kernel, Diatom and vendor inputs. Use a separate export directory to
retain the AB-09c.15 artifact. The Brick package applies its native
adaptation to the private source copy after rsync.

The first build takes a while: it builds the whole toolchain. After that,
Buildroot only rebuilds what changed.

The Brick's build needs its two closed parts, which plastron doesn't include:
Imagination's GPU libraries, in `BRICK_GPU`, and XRadio's XR829 firmware, in
`BRICK_XR829`. `buildroot/package/pvr-ge8300/Config.in` and
`buildroot/package/xr829-firmware/Config.in` say which files they are. Both
come from Creality's Sonic Pad SDK: the GPU libraries from
[`package/libs/libgpu/ge8300/fbdev/glibc`](https://github.com/CrealityTech/sonic_pad_os/tree/7f37a7f/package/libs/libgpu/ge8300/fbdev/glibc)
and the firmware from
[`package/firmware/linux-firmware/xr829`](https://github.com/CrealityTech/sonic_pad_os/tree/7f37a7f/package/firmware/linux-firmware/xr829).
Only those copies match the checksums the build checks them against.

To get SSH access, put a public key in `local/authorized_keys` before
building. `local/` is not tracked. A release build carries no key and starts
no SSH server.

## On the device

Write the card image to a card from sector 0. On the device, the card's exFAT
partition is mounted at `/mnt/SDCARD` (labeled TORTOS, or PIXEL2 on the
Pixel 2's base image).

With the USB cable plugged into a computer, each device appears as a network
interface, and gives the computer an address:

| | Device | Computer | Shell, in a development build |
|---|---|---|---|
| Pixel 2 | 10.42.0.1 | 10.42.0.2 | `ssh root@10.42.0.1`, with the key above |
| Brick | 10.55.0.2 | 10.55.0.1 | `ssh root@10.55.0.2`, with the key above |

## Layout

```
buildroot/                  a Buildroot external tree (BR2_EXTERNAL)
  configs/px2_defconfig     the base Pixel 2 system: boots, display, sound,
                            buttons, power, nothing TortOS-specific
  configs/brick_defconfig   the Brick's system, TortOS included
  board/tortos/             TortOS on the Pixel 2's base: tortos.config
                            (merged into the base config) and its rootfs
                            overlay
  package/                  our packages (splash, Panfrost, jackswitch, the
                            Brick's GPU, firmware and kernel modules, ...)
  board/px2/
    linux.config            kernel config, derived from ROCKNIX's RK3326
                            one by scripts/kernel-config.sh
    patches/linux/          kernel patches, numbered in the order they apply
    dts/                    the Pixel 2 device tree (ROCKNIX's)
    bootloader/             the bootloader written at sector 64: ROCKNIX's,
                            and ours with U-Boot rebuilt (u-boot-px2.bin)
    u-boot/                 U-Boot's patches, ROCKNIX's sources, our config
    boot.cmd                the U-Boot boot script
    genimage.cfg            the card layout
    rootfs-overlay/         files added to the root filesystem
  board/brick/
    linux/patches/          patches to Allwinner's Linux 4.9
    dts/                    the Brick's device tree (Allwinner's, cut down)
    bootloader/             the bootloader, made by make brick-bootloader
    u-boot/patches/         U-Boot's patches for the A133 and the Brick
    boot.cmd, genimage.cfg, rootfs-overlay/    as for the Pixel 2
docker/                     the build containers: Buildroot's, and the
                            Brick's kernel and bootloader
scripts/build.sh            runs Buildroot inside it
scripts/release.sh          builds a release, image and sources
scripts/third-party.py      writes the package lists from the release build
scripts/make-logo.py        draws docs/plastron.svg and the card above
```

## License

plastron's own files are free software under the GNU General Public License,
version 3 or any later version ([LICENSE](LICENSE)); they were MIT until
2026-10-25. The kernel and U-Boot patches, the device trees and the boot
loaders keep their own licenses; [THIRD-PARTY.md](THIRD-PARTY.md) lists them.
The card image carries the licenses and sources of everything in it, which
Buildroot collects with `make legal-info`.
