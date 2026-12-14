# Brickby shelf artwork

ART01-C contains one self-contained SVG drawing for each of the 17 Brickby
shelves. The checked-in masters use Signature colors. `make shelf-art` reads
the existing theme definitions and renders the same geometry for Signature,
Light and Space Hunter using rsvg-convert 2.63.4. `make check-shelf-art` verifies
the complete packaged PNG sets against those masters. Each PNG is 384×384 with
transparency. The device reads PNGs through its existing texture loader.

The masters and their rendered derivatives are original project artwork under
the project art terms in `frontend/THIRD-PARTY-LICENSES.md` (GPL-3.0-or-later).
The illustrations use simplified outlines, original vector paths and generic
controls. Manufacturer names identify the represented systems. Exact labels
are drawn by the launcher. No reference photographs form part of these SVGs.

| Master | Drawing subject | Model reference |
| --- | --- | --- |
| NES | Original North American NES controller | [Evan Amos](https://commons.wikimedia.org/wiki/File:NES-Controller-Flat.jpg) |
| SMS | Flat Master System gamepad | [Evan Amos](https://commons.wikimedia.org/wiki/File:Sega-Master-System-Controllers.jpg) |
| GB | Original Game Boy | ART01-A hardware inventory and accepted ART01-B direction |
| GENESIS | Three-button Genesis pad | [Evan Amos](https://commons.wikimedia.org/wiki/File:Sega-Genesis-Mod3-Set.jpg) |
| PCE | North American TurboPad | [Evan Amos](https://commons.wikimedia.org/wiki/File:NEC-TurboGrafx-16-Controller-FL.jpg) |
| GG | Game Gear handheld | ART01-A hardware inventory |
| SNES | North American SNES pad | [Evan Amos](https://commons.wikimedia.org/wiki/File:Nintendo-Super-NES-Controller.jpg) |
| PS | Original PlayStation digital pad | [Evan Amos](https://commons.wikimedia.org/wiki/File:PSX-Original-Controller.jpg) |
| NGP | Monochrome Neo Geo Pocket | [Commons model reference](https://commons.wikimedia.org/wiki/File:NeoGeoPocketMonochrome.jpg) |
| GBC | Game Boy Color | [Evan Amos](https://commons.wikimedia.org/wiki/File:Nintendo-Game-Boy-Color-FL.jpg) |
| NGPC | Neo Geo Pocket Color | [Evan Amos](https://commons.wikimedia.org/wiki/File:Neo_Geo_Pocket_Color_Front.jpg) |
| GBA | Original horizontal Game Boy Advance | [Evan Amos](https://commons.wikimedia.org/wiki/File:Nintendo-Game-Boy-Advance-Purple-FL.jpg) |
| PICO8 | Fantasy-console cart with a pixel cross | ART01-B special-case concept |
| PORTS | Terminal window | ART01-B special-case concept |
| FAVORITES | Solid heart | ART01-B special-case concept |
| RECENT | Clock | ART01-B special-case concept |
| MUSE | Headphones | ART01-B special-case concept |

The inherited source and photo notices under `frontend/res/cards/fancy` remain
the authority for that artwork.
