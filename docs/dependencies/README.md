# External TrimUI Brick dependencies

Brickby requires certain hardware-specific external files
that are not maintained as part of its source code.

## PowerVR GPU

- Component: PowerVR DDK 1.11@5516664
- Hardware: Imagination Technologies GE8300
- Local default: ~/brick-runtime/gpu-ddk-1.11
- Build variable: BRICK_GPU
- Checksums: brick-gpu.sha256

## XR829 wireless firmware

- Component: XRadio XR829 Wi-Fi and Bluetooth firmware
- Local default: ~/brick-runtime/xr829
- Build variable: BRICK_XR829
- Checksums: brick-xr829.sha256

## Upstream origin

The inherited firmware third-party notices identify Creality's
Sonic Pad SDK as the upstream source of both components:

https://github.com/CrealityTech/sonic_pad_os

The inherited package definitions pin Sonic Pad SDK revision
7f37a7f and identify these upstream directories:

### PowerVR libraries and firmware

https://github.com/CrealityTech/sonic_pad_os/tree/7f37a7f/package/libs/libgpu/ge8300/fbdev/glibc

Preserve the required files under lib64/, including firmware/.
The 13 Khronos headers belong under include/, maintaining their
EGL, GLES, GLES2, GLES3 and KHR directory structure.

DDK 1.19 from TrimUI is not interchangeable with DDK 1.11.
The userspace components must match the kernel GPU driver.

### XR829 firmware

https://github.com/CrealityTech/sonic_pad_os/tree/7f37a7f/package/firmware/linux-firmware/xr829

The Bluetooth firmware and SDD configuration must match the
Brick's 24 MHz crystal.

### Acceptance

The checksum manifests define the exact accepted files.
Do not substitute newer versions merely because their filenames
match.

These origins are documented by the inherited Buildroot package
definitions. Independent acquisition from upstream, including
identification of the exact Khronos header revision, remains
unqualified.

Both proprietary Buildroot packages declare REDISTRIBUTE = NO.

## Verify local inputs

Run from the canonical repository root:

    repo="$PWD"

    (cd "$HOME/brick-runtime/gpu-ddk-1.11" &&
        sha256sum -c "$repo/docs/dependencies/brick-gpu.sha256")

    (cd "$HOME/brick-runtime/xr829" &&
        sha256sum -c "$repo/docs/dependencies/brick-xr829.sha256")

All 26 files matched the observed inputs of the successful
canonical firmware build on 2026-12-11.

## Preservation and redistribution

Preserve verified local dependency copies outside the source
repository and historical development directories.

The presence of these files in an upstream SDK does not
establish unrestricted redistribution rights.

PowerVR components remain subject to their applicable terms.
The inherited notices identify no explicit XR829 firmware
license. Redistribution requires separate review.

The checksum manifests establish file identity, not licensing
permission or independent source reproducibility.

## Owner decision

ADR-001 in [the project decision register](../decisions.md) records the
accepted risk for the existing PowerVR and XR829 distribution scope.
The underlying notices and legal-info exclusions are unchanged.
