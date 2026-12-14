# Canonical Brickby build guide

Use the root Makefile from a clean committed checkout, on a regular Linux
user account with Docker access. Required host tools include Git, GNU Make,
Bash, coreutils, tar, curl and shasum. Do not use sudo for the root Makefile.
Checkout and mount paths must not contain whitespace, colons or commas.

## Inputs

Verify the exact external hardware files using [the dependency manifest](dependencies/README.md).
The default directories are `~/brick-runtime/gpu-ddk-1.11` and
`~/brick-runtime/xr829`. Override `BRICK_GPU` and `BRICK_XR829` consistently
if using different verified locations.

The canonical vendor stage fetches five pinned upstream cores, stages the
committed PCSX-ReARMed and PICO-8 overlay artifacts, and requires the locally
built custom mGBA core. It cannot silently fall back to upstream mGBA.

## Build

From the repository root, choose new output paths (they must not exist):

```sh
make mgba-builder
make mgba MGBA_OUTPUT="$PWD/out/mgba"
make vendor MGBA_OUTPUT="$PWD/out/mgba" VENDOR_OUTPUT="$PWD/out/vendor"
make firmware-plan VENDOR_OUTPUT="$PWD/out/vendor"
make firmware-kernel VENDOR_OUTPUT="$PWD/out/vendor"
make firmware-image VENDOR_OUTPUT="$PWD/out/vendor"
```

The default work volume is `brickby-canonical-work`. Use a fresh named
`FIRMWARE_VOLUME` for an independent work-volume build, and keep the same
volume and vendor path for both firmware targets. Never delete a previous
volume to obtain a clean build. The successful development image and its
manifest are exposed under `firmware/out/.brick-sdcard-builds/current`.

The mGBA builder recipe uses a digest-pinned Debian base and dated package
snapshot. `MGBA_IMAGE` can instead select a verified preserved image ID.
The firmware and kernel builders have tested local image identities; their
recipes are not yet fully pinned at the package-repository level. Restoring a
preserved builder is distinct from reconstructing it from upstream inputs.
See [release source information](../RELEASE-SOURCE.md) for scope.

## Artifact types and release authority

| Artifact | Purpose | Authority |
| --- | --- | --- |
| Development SD image | Build and integration testing | Unsigned; not approved for deployment |
| Prepared SquashFS root | Deterministic release-root preparation | Public trust metadata only |
| BBUP1 `.bbup` | Authenticated root update | Explicit approved signing key, release ID and target boot profile |
| Factory `.img` | Full authenticated installation | Verified signed root, matching boot template, enrolled factory state |

The tools are in `firmware/scripts/brick-update/`:

1. `prepare-root.py --help`: run in the matching builder with the SDK,
   an explicit development image directory, public key and release metadata,
   and a new empty output directory. No private key needed.
2. `produce.py pack --help`: sign only an explicitly approved release and
   independently verify it using the host verifier built from `package.c`
   and `verify.c`. Keep signing keys outside source and builder mounts in
   real releases. The disposable-key qualification is not a production recipe.
3. `assemble-factory.py --help`: use the verified package, public key,
   root, matching template and SDK, host verifier and factory receipt codec.
   It refuses existing output paths and verifies both root slots and state.

The existing legacy monorepo release-packaging guard remains in effect.
No build target allocates release sequences or implicitly signs or writes a device.

## Boot compatibility

A23 hardware qualification applies to boot profile
`c26b1044303e065b595e9f1228af5c84f18787db522179eb9b6f6f7454f5244f`.
The tested reconstructed development image has profile
`a6c19e22c259240a33c6570ffe3786c9350a5f567dd6a171dbf0f41a95376fe9`.
These are not interchangeable. Historical A23 initramfs source and an exact
reconstruction recipe are under `firmware/compat/ab09e5d/`. The modern boot profile has completed development hardware
qualification and a fresh production installation. A boot digest alone does not
establish kernel, state, payload or update compatibility.

## Validation and maintenance

The root Makefile is the supported host entry point. Nested component workflows,
legacy card deployment, image packaging and old standalone release recipes
are historical or other-platform paths, not canonical Brick instructions.
See [project decisions](decisions.md) before reopening settled risk decisions.
Matching source and notice verification for distributed artifacts, independent
builder reconstruction and second-host recovery remain separate work.

ROM01, automatic external IPS patch application, is a future
development feature and is not part of Brickby 1.0.0.

## SSH01 backlog

Provide SSH public-key management through Brickby Transfer. Require explicit
local authorization on the Brick before any key is added or removed. Persist
authorized public keys through the existing state-backed SSH service at
`/var/lib/state/brickby-ssh/authorized_keys`, with bounded parsing, atomic
updates and service ownership checks. Keep listener state, SSH-at-boot
preference and Activity Lock behavior independent of key management. Scope
the feature to public keys and preserve the device's existing host identity.

## Console artwork release requirement

Modernize the console artwork before public release. Use the owner's Game
Boy reference as the first example of the Brickby Signature visual language.
Keep an approved SVG master for each illustration and derive theme variants
from it through maintained tooling. Preserve geometry and attribution and
review the derived artwork in the intended themes before release.

The ART01 masters live in `branding/shelves/`. Run `make shelf-art` with
Python 3.11 or later and rsvg-convert 2.63.4 to produce the Signature, Light
and Space Hunter PNGs. `make check-shelf-art` renders again and verifies the
file inventory, PNG bytes and the frozen Classic/Fancy manifest. The canonical `make firmware-image` entry point
runs this check before invoking the builder. The runtime loads the same PNG
format as the inherited shelves.

See [shelf artwork provenance](../branding/shelves/README.md) for the
original drawing subjects and model references. Plain Jane, Fancy Pants,
the ChaOS Pixel modes and Brickby List retain their existing artwork paths
and rendering.

The modernized console artwork is included in the Brickby 1.0.0
production candidate.
