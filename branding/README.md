# Brickby Atomic

`Brickby-Atomic.svg` is the byte-for-byte owner-approved master of the
Brickby by Digby Atomic artwork. Its SHA-256 is
`63583af2dddab9599a81aceff7527d4bf6e0b3fb1b75e828ccd1354b5461ccee`.
Only the master should be edited when an approved replacement is supplied.

Run from the repository root:

```sh
python3 -I -B branding/generate.py web --check
python3 -I -B branding/generate.py splash --check --preview /tmp/brickby-splash.png
python3 -I -B branding/tests/test-atomic.py
```

Omit `--check` to regenerate the tracked assets. Transfer and Wire use
`frontend/res/web/mark.svg` for the full lockup. The favicon and watermark
use the master's existing `atomic-dpad` group. The viewports, gold and purple
fills are derived here. Paths, transforms and fill rules are preserved. The
browser keeps the existing `chaos` protocol field for compatibility. Preserve
the previous Over The Hare, TortOS and ChaOS attribution.

The Brick splash uses
`firmware/buildroot/package/splash/atomic-brick.zlib`. The generator renders
the same 3:1 artwork once, centered on the 1024×768 panel. It stores just the
864×288 XRGB8888 artwork rectangle, compressed with zlib. The boot program
fills the panel's remaining area black. Generation needs Python, Pillow
and librsvg on the build host. The checked raster was produced with
`rsvg-convert 2.63.4`. A renderer or compression-library version change may
affect bytes and requires a reviewed preview and new checksums. Buildroot
installs the checked asset without rendering it or adding libraries.

The native Brick splash is started by the active root's inittab. Both
`/usr/bin/splash` and its artwork live in that SquashFS root. BBBOOT1 covers
Image, Image.lz4, boot.scr, brick.dtb and initramfs.cpio.gz. The initramfs
contains rdinit and its mount scaffolding. This change leaves those sources
untouched. Check the profile from the eventual image before signing an OTA.
The splash waits only for the existing EGL/launcher handoff, preserving
the early framebuffer page ownership and the splash-process contract used
by the clock and radio services.

The original Brick animation players and art remain attributable to
Plastron/TortOS and ChaOS. The active native Brick animation payload and
fallback file have been removed. Pixel 2 still uses its DRM animation.
Historical ChaOS media and the original message-screen watermark retain
their provenance.

## Goodbye shutdown splash

`Brickby-Goodbye.svg` is the authoritative shutdown master. The gold lettering
uses outlined Lobster Regular, the typeface named by the approved Atomic
master's wordmark path. The font is by Pablo Impallari and The Lobster Project
Authors under SIL OFL 1.1. The outline source is Google Fonts' Lobster 2.100,
Git blob `f30b6f66cea410dac2227c04daf40e64c6a8ae4f`, SHA-256
`d6568e697fd50cedc0be04d8aae4127fe95add607e7bff954ca88604be80c205`.
The SVG stores the shaped paths and renders independently of installed fonts.
[Lobster provenance](https://github.com/google/fonts/blob/main/ofl/lobster/METADATA.pb)

```sh
python3 -I -B branding/generate.py goodbye --check --preview /tmp/brickby-goodbye.png
python3 -I -B branding/tests/test-goodbye.py
```

Omit `--check` to regenerate `frontend/src/brickby_goodbye_art.h`. The
generator saves a lossless indexed PNG of the centered lettering and the
launcher clears the full logical panel to black before placing it. The test
uses Python, Pillow, a host C compiler and the SDL2 and SDL2_image development
packages. The launcher uses its existing SDL2_image decoder.

The launcher presents one frame before normal shutdown bookkeeping. The
request flag, backlight control, database close, launcher-script sync and
poweroff run in their established order. Display time follows that work.
The launcher contains this asset in the updatable root filesystem.
