# Brickby by Digby

**Every feature must earn its footprint.**

Brickby is a lightweight gaming operating system for the TrimUI Brick,
descended from ChaOS, TortOS, Plastron and Diatom.

Brickby aims to combine the simplicity of a dedicated gaming appliance
with the flexibility of a small Linux computer.

## Highlights

- Native immutable SquashFS operating system.
- Authenticated A/B firmware updates.
- Automatic recovery from failed update trials.
- Restoration of eligible previously confirmed firmware.
- Customizable interface themes and console artwork.
- Advanced per-button turbo controls.
- Game Boy palettes and independent display interpolation.
- Activity Lock.
- Wi-Fi, Bluetooth, file transfer and optional SSH access.
- Integrated music and audiobook playback.

## Installation

Use the official Brickby release downloads:

https://github.com/MrTurcotte/brickby-releases

Write the appropriate factory image to a microSD card using an imaging
utility that supports verification.

Back up the card first. Installing a factory image replaces its contents.

Previous development releases are not interchangeable with the production
firmware. Owners of development installations should back up their personal
files and perform a fresh installation.

## Building Brickby

- [Build instructions](docs/build.md)
- [External dependencies](docs/dependencies/README.md)
- [Release source information](RELEASE-SOURCE.md)

| Directory | Purpose |
| --- | --- |
| frontend/ | Launcher, interface, themes and controls |
| firmware/ | Native operating system and Buildroot integration |
| emulator/ | Diatom emulation runtime |
| cores/mgba/ | Customized mGBA core |
| branding/ | Brickby artwork and branding |
| tools/ | Canonical build entry points |

This repository is a curated source snapshot. Original component origins
are recorded in SOURCE-MANIFEST.tsv. Component copyright notices and
licenses remain applicable.

## Credits and licensing

Brickby builds upon the work of:

- [ChaOS](https://github.com/SkyWalker541/ChaOS)
- [TortOS](https://github.com/ericreinsmidt/TortOS)
- [Plastron](https://github.com/ericreinsmidt/plastron)
- [ChaOS-diatom](https://github.com/SkyWalker541/ChaOS-diatom)
- [Diatom](https://github.com/ericreinsmidt/diatom)
- [mGBA](https://github.com/mgba-emu/mgba)

See the component LICENSE files, third-party notices, artwork provenance
and accompanying release source materials.

Brickby does not relicense its third-party components. In particular,
Snes9x 2010 and Genesis Plus GX carry non-commercial restrictions.
The complete firmware distribution is intended for non-commercial use.

Commercial games, console BIOS files and the proprietary PICO-8
application are not supplied as user content.

## AI Contributions

The following ChatGPT AI Contributors were involved in the development of Brickby:

- Bit
- Byte
- Dot
- Nibble
- Goblin
- Nix
- Hex
- Sprocket
- Latch
- Flint
- Rivet
- Keel

### AUTHOR'S NOTE

While AI is currently controversial, the previous work of ChaOS and TortOS explicitly used AI from Claude.  For Brickby, AI contributors exponentially increase development speed and accuracy.  Every line of code is inspected.  Every feature is thoroughly tested.  THOROUGHLY TESTED.  The number of times Brickby was intentionally broken to ensure it was resilient as possible came very close to breaking my brain.  The code has been thoroughly examined.  

Brickby is the most solid and resilient OS for the TrimUI Brick I've found.

## Special Thanks

Special thanks to my son, a special tester.  He picked up a Brick, turned it on, and launched a game of Tetris.  

Thank you for your help testing.  You're my guy!

See also [supplemental release notices](RELEASE-NOTICES.md).
