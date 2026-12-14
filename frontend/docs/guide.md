> **Historical upstream guide:** this describes the inherited standalone layout, not the supported native Brickby installation, update or build procedure. For canonical builds see [docs/build.md](../../docs/build.md).

# ChaOS guide

> Adapted from [TortOS](https://github.com/ericreinsmidt/TortOS)'s guide by Eric Reinsmidt (GPL-3.0-or-later), with ChaOS's changes. Parts about the GKD Pixel 2 are TortOS's: ChaOS runs on the TrimUI Brick only. The [website](https://skywalker541.github.io/ChaOS/) has the short version.

The [README](../README.md) keeps each topic short. This is the long version:
every control, menu row and setting, and the reasons behind them.

## Installing

The [ChaOS Installer](https://github.com/SkyWalker541/ChaOS-Installer/releases/latest)
does all of this for either device. By hand, each device's card is a disk
image written over the whole card, as the [README](../README.md#install) says.

The image is [plastron](https://github.com/ericreinsmidt/plastron), the small
Linux both devices run ChaOS on: a boot partition and the system itself,
read-only, and on the Brick a small partition for what the system keeps, like
the Bluetooth pairings. The first boot turns the rest of the card into TORTOS,
an exFAT partition, and puts ChaOS on it. That is where games, music, saves
and settings go, and the part a computer opens.

Nothing is written to the device itself. The Brick starts from the card ahead
of its own system, so **taking the card out is enough to get the stock system
back**; [Undoing it](#undoing-it) has the rest.

Copying from macOS leaves `._name` metadata files beside everything. They are
harmless - the launcher skips every name beginning with a dot, so they never
show up as games - and `dot_clean /Volumes/TORTOS` removes them if they
bother you.

Building it yourself instead is in [building.md](building.md).

BIOS files go **loose in `Bios/`**, not in a folder per system - that directory
is handed to the core as its system directory, and a core asks for a filename
inside it:

```
Bios/syscard3.pce             TurboGrafx-16 CD games (.chd, .cue, .m3u ...)
```

That one is required: a PC Engine CD will not start without it, and ChaOS says
so by name rather than letting the core refuse the disc. HuCards on the same
shelf need nothing and are unaffected.

Nothing else on the shelf needs a BIOS. mGBA has a built-in one, so Game Boy
Advance runs without the real thing; if you want the original it is
`Bios/gba_bios.bin`, and the difference is the boot animation.

The consoles on the shelf come from `systems.cfg`, so the list in the README is
the shipped one rather than a fixed one: a line removed from the config takes
its shelf with it, and a system whose folder is empty is hidden until there is
something in it.

### Undoing it

On the Brick, take the card out: ChaOS writes nothing to the device, so its
own system starts as it always did. On the Pixel 2 the card is the system, and
another card with another system replaces it.

Everything ChaOS keeps is on the card: battery saves in `Saves/`; settings,
states and achievements in `.userdata/`; the Wi-Fi networks and their
passwords in `.userdata/brick/wifi/` (`pixel2` on the Pixel 2); and the
Brick's Bluetooth pairings on its small system partition. Reformatting the
card takes all of it with it, and nothing is left behind anywhere else, so a
card is the thing to wipe before it goes to anyone else.

## Controls and menus

| | |
|---|---|
| **Left/Right** | move along the row, when the shelf runs horizontally. In `Cubic`, always the games |
| **Up/Down** | move along the shelf when it runs vertically - **up advances**. In `Cubic`, always the systems |
| **the other axis** | on a game shelf, the shelf before or after, panned across (Muse is passed over); in card view its name comes up for a moment (Appearance > Shelves > Show Shelf Name turns it off). Not in `Cubic`, where both axes are taken; L2 and R2 jump by letter |
| **L1/R1** | jump a screenful (games) |
| **A** | open a system, or start a game. In `Cubic`, start it |
| **B** | back to the systems row. In `Cubic`, this system's menu |
| **X** | game info for the card under the cursor |
| **Y** | favorite it - Favorites is a shelf of its own. Nothing on Muse's shelf |
| **Volume rocker** | volume, everywhere, including in game |
| **MENU+Volume** | brightness, everywhere, including in games and ports |
| **MENU** (on the systems row) | the main menu - settings that are about the firmware |
| **MENU** (inside a system) | that system's menu, below |
| **MENU** (in `Cubic`) | always the main menu; B is the system's |
| **MENU** (in game) | the in-game menu: Continue, Save, Load, Display, Cheats, RetroAchievements, Reset, Quit. It opens when you let go, so MENU can be held for its chords |
| **F2** (in game) | fast forward: 2x, 3x, 4x, then back to normal |
| **F1** (in game, held) | rewind, when it's on for the console |
| **MENU+SELECT** (in game) | save and quit, back to the shelf |
| **MENU** (inside any menu) | closes the whole menu, however deep in it you are. B goes back one screen |
| **SELECT** | Muse, the music and audiobook player, from anywhere but a running game - the in-game menu included. Again to close it |
| **POWER** | powers off. In a game, the game is saved first |

**On the Pixel 2:**

| | |
|---|---|
| **FUNCTION** | MENU: opens the menu when pressed, and works as a modifier when held |
| **FUNCTION+volume up/down** | brighter / dimmer, everywhere, including in game: the Pixel 2 has no brightness keys of its own |
| **FUNCTION+both volume keys**, held a second | Muse's lock, while music plays |
| **L2+R2** (outside a game) | flash the battery level on the side lights, below |

**The Pixel 2's four side lights show the battery:**

| | |
|---|---|
| **charging** | a bar fills up from the bottom, starting from a light for each full quarter it already has: at 50% the bottom two stay lit and the other two fill in. A full battery holds all four, still |
| **below 10%**, on the battery | the bottom light flashes red every five seconds |
| **L2+R2** (outside a game) | the level, flashed four times: all four lights at 75% and up, three at 50, two at 25, one at 10, the bottom light red below that |
| **the rest of the time** | dark |

MENU means three different menus depending on where you are, and each one is
about the thing you are looking at: the firmware on the systems row, one
console inside it, the running game in a game. Inside any of them MENU closes
the whole menu at once - from Play Time or Wi-Fi straight back to where you
were, or back into the game - and B goes back one screen at a time.

**The device carries this table itself**, under **MENU > Controls**: five pages
that left and right step through - moving, the shelf, the menus (ChaOS's: A,
B, left and right to change a setting, and Y held in the in-game menu to see
the game behind it), Muse, and the buttons that work anywhere. ChaOS calls it
Main Menu Controls; a game's buttons are on its console's own Controls (GB
Controls, Genesis Controls), from the in-game menu and the console's menu,
with Button Mapping under it. It is the copy that is always to hand, and the one
that follows your UI Direction, so the page shows the axes as they are on your
device rather than all three at once. This guide is the long version of the
same thing.

The main menu opens from the systems row and is about the device rather
than any one console:

| | |
|---|---|
| **Play Time** | per game or per system, by day, week, month, year or all time |
| **ChaOS Transfer** | the file server; needs Wi-Fi and says so when there is none. While a computer is on the USB cable it is **ChaOS Wire** instead, always at `10.55.0.2` on the Brick and `10.42.0.1` on the Pixel 2. Everything on the card stays yours to change, but before you delete or rename something ChaOS relies on (a console's folder or PortMaster) it says what it's for and asks first. Over Wi-Fi its first page also says when a ChaOS update is out, on your Update Channel, and can download and install it: **Install and Restart** asks on the device before it restarts. |
| **Wi-Fi & Bluetooth** | a page with both, each showing its own state there |
| **Wi-Fi** (Wi-Fi & Bluetooth) | the network's name when connected, or why it is not. WPA2 and WPA3 networks both join, whatever is in the name |
| **Bluetooth** (Wi-Fi & Bluetooth) | the connected headset, or `not connected` - pair, connect and forget |
| **System Settings** | a page of the device's own settings: the sound, the clock, the status line and Auto Off |
| **Audio Output** (System Settings) | `Auto` or `Speaker`, and where Auto landed - see **Audio** below |
| **Audio Channels** (System Settings) | `stereo`, `mono`, `mono left` or `mono right` - see **Audio** below |
| **Night Mode** (System Settings) | `On` or `Off`, on the Brick only - eight quieter volume steps under the floor (its hint reads "quieter volume"), see **Night Mode** below |
| **Date & Time** (System Settings) | the clock, the time zone and 12- or 24-hour, set with left and right - see below |
| **Show Clock** (System Settings) | `On` or `Off` - the time at the top of every menu |
| **Show Battery** (System Settings) | `Icon`, `Percent`, `Icon and percent` or `Off` - the battery at the top of every menu |
| **Battery Warnings** (System Settings) | when the low battery dot shows (5% to 30%, 10% to start) and when it starts to blink (Auto, which goes by the battery itself, or a percentage under the first), and whether each shows over your games too, and when ChaOS saves your game and turns off: Auto (when the battery says it's empty, about the gauge's 2%) or 3% to 10% |
| **Update Available Dot** (System Settings) | `On` or `Off` - a dot beside **Updates** while a newer ChaOS is waiting |
| **Update Channels** (About ChaOS) | `Public Release` or `Pre-Release` (asked first) - Pre-Release is the same as Public Release, plus the Brick Pro support still being tested, in builds numbered like `2.7.0-test13`. On Public Release, only releases. Switching back takes nothing back: the Brick keeps its test build until the next release |
| **Auto Off** (System Settings) | how long without a button before the device powers itself down |
| **Appearance** | the look settings on their own page: UI Theme, UI Direction, Transition Speed, Menu Color, and Shelves |
| **Shelves** (Appearance) | the shelf settings on their own page: Game List View, Show Shelf Name, Shelf Order, Arrange Shelves, Show Favorites, Show Recently Played and Show Muse |
| **UI Theme** | `Plain Jane`, `Fancy Pants`, `ChaOS Pixel Cards`, `ChaOS Pixel Names`, `ChaOS Pixel Burst`, `Brickby List`, `Brickby Signature`, `Brickby Light` or `Space Hunter` - which art the shelves wear, and with Pixel Burst the look of every screen. On the Appearance page |
| **UI Direction** | `Horizontal`, `Vertical` or `Cubic` - see below |
| **Show Favorites** (Shelves) | `On` or `Off` - whether the Favorites shelf appears on the systems row. Off, Y still marks favorites, and they come back when it's on |
| **Show Recently Played** (Shelves) | `On` or `Off` - whether the Recently Played shelf appears on the systems row. It lists the last twelve games played, across every system, and is hidden until something has been played |
| **Show Muse** (Shelves) | `On` or `Off` - whether Muse's shelf appears on the systems row. SELECT opens Muse either way |
| **Shelf Order** (Shelves) | `Release Date` (as `systems.cfg` lists them), `A to Z`, or `By Maker` (NEC, Nintendo, Sega, SNK, Sony; each maker's home consoles, then its handhelds, so the Game Boys sit together), or `Custom`. Favorites, Recently Played and Muse keep their places, and Ports is last unless Custom puts it elsewhere |
| **Game List View** (Shelves) | `Normal` (the cards), `List`, `List + Art Left` or `List + Art Right`: the list beside the selected game's cover, as big as the list's height allows and at most 42% of the screen wide, keeping its shape; the names take the rest, with a gap before the art. A name too long for its room is cut with an ellipsis, and the selected one slides |
| **Show Shelf Name** (Shelves, under Game List View, with Normal only) | On: in card view, the console's name comes up for a moment after the other axis turns to its shelf. Off: just the pan |
| **Arrange Shelves** (Shelves) | Your own order: A picks a console up, up and down move it, A puts it down. Leaving sets Shelf Order to `Custom`. A console that gets its first games later goes at the end |
| **Box Art** | fetch what the whole library is missing |
| **RetroAchievements** | the account, or `sign in` |
| **Updates** | a newer ChaOS, and installing it; a dot beside it while one is waiting (unless **Update Available Dot** is off) |
| **Controls** | every button and what it does, a page per place |
| **About ChaOS** | version, address, battery, uptime |

On the Pixel 2, which has no radio of its own, the rows that need Wi-Fi are
there only while a USB Wi-Fi adapter is plugged in: Wi-Fi, Box Art, RetroAchievements
and ChaOS Transfer here (ChaOS Wire stays, with a computer
on the cable), Box Art in a console's menu, and Album Art in Muse's. Bluetooth
is never there.

Date & Time has a row for each part of the clock and one for the time zone,
each changed with left and right and set the moment it changes, so the time
holds through a power-off. The zones are one or two cities per hour of offset,
west to east. Wi-Fi sets the clock again whenever it connects, so with it the
screen is mostly for the zone; a Pixel 2 without an adapter has no network to
take the time from, so set it there once.

Under the clock rows, three more set the **status bar**: **Clock** (on or off,
top left), **12h/24h Clock** (12h or 24h) and **Battery** (Off, Icon,
Percent, or Icon and percent, top right). The status bar sits over every menu
and shelf, so you can see the time and the charge without opening anything.
The low-battery dot is still drawn when the charge runs low; with the battery
shown it moves in beside it, so the two don't overlap.

**Show Connectivity** adds the Wi-Fi and Bluetooth status to menu headings,
Brickby's native shelf headers, the pause menu and MENU+Up game status. Turning
it off hides the connectivity labels without changing either radio's state.
Legacy shelves retain their original artwork layout.

ChaOS Transfer and Box Art need a network, and go quiet without one rather than
disappearing - a row that vanishes teaches nobody why. RetroAchievements stays reachable
either way, because signing in is the thing you go there to do, and Bluetooth
and Play Time need no network at all.

On the Play Time screen, **left and right** change the window - all time, this
year, this month, this week, today - and **Y** switches between one row per
game and one per system. The row under the cursor gets its own line at the
bottom: how many times it has been launched, its longest single session, when
it was last played, and how many of those sessions ended in a flat battery or
a crash rather than a quit. That last number only appears when it is not zero.

On the Wi-Fi screen, **Y** rescans and **X** forgets the network under the
cursor, behind a confirm. Forgetting the one you are connected through is
allowed - refusing would leave a row that is visibly saved and visibly
un-forgettable, which is worse to explain than the consequence.

The system menu opens on a shelf of games and applies to that system alone:

| | |
|---|---|
| **Games** | how many the shelf found |
| **Core** | which libretro core runs them |
| **Sort By** | left/right; `Name`, `Play Time`, `Last Played` or `Recently Added` |
| **Display Mode** | left/right cycles `Integer`, `Aspect` and `Stretch`; saved the moment it changes |
| **Crop Overscan** (ChaOS) | NES, TurboGrafx-16 and Master System only - trims the edges an old TV hid; see below |
| **Box Art** | fetch what this system is missing, and nothing else |
| **Rescan Folder** | read the card again, for ROMs that arrived since boot |

On Favorites the menu is only Games and Sort By. The rest is about one
console, and a game there takes its console's Display Mode wherever it was
started from.

### Game Boy and Game Boy Color (ChaOS)

The two folders take each other's files: `Roms/Game Boy` lists `.gbc` and
`.cgb` as well as `.gb` and `.dmg`, and `Roms/Game Boy Color` the same the
other way round, so a GB Studio color game shipped as `.gb` shows wherever
you put it. The folder decides the shelf's shader, overlay, buttons and
settings. The game itself decides the machine, as a real cartridge does: one
made only for Color runs on Game Boy Color. Brickby recognizes SGB-enhanced
monochrome games and runs them on Super Game Boy without a border. Dual-mode
SGB/CGB cartridges run in SGB mode on the Game Boy shelf and CGB mode on the
Game Boy Color shelf. Other monochrome cartridges use ordinary Game Boy.
A `.zip` or `.7z` is looked into for this.

**Native SGB palettes.** On an SGB game, GB Palette includes Native SGB,
which displays the game's own regional and changing colors. Use the usual
palette menu or MENU+Left/Right to switch to a built-in or imported palette
and back. A display override does not stop the game sending native SGB palette
commands. Native/custom selection is remembered separately from the ordinary
Game Boy palette choice. Paused previews work with stateless color correction;
temporal blending is still not previewable. Existing DMG-mode save states can
restore the older machine mode: save in the game first, then Reset to initialize
SGB commands from power-on. SGB borders and SNES sound are not part of this feature.

**Sorting them.** ChaOS also looks, now and then, for games in the other
folder for their cartridge: once after the update that brings this, after
ChaOS Transfer sends anything, and once a week, in the background and
never while a game plays (it remembers what it has read, so a look reads
only new files). When it finds some, the shelf asks *"N Game Boy games are
in the wrong folder for their cartridge. Move them, saves and all?"*, with
**Move Them** and **Not Now**. Not Now is remembered, and those games aren't
asked about again. **MENU > ROM Management > Sort Game Boy Games** lists every
one, whether asked about or not: A on a game moves it, **Move All** moves them
all. A game moves with its box art, save states, cheats, favorite, play time,
Recently Played place, scraped info and RomM record; its saves are already in
the one Saves folder. A game whose name the other folder already has is shown
as **Name taken** and left for you to move by hand.

### Shader presets (Brickby)

Open **Shader** in the console options or in-game menu. Turn the shader off
without losing your settings, or open **Preset** to apply Recommended (the
console's existing default) or Lightweight (lcd3x for Game Boy systems,
simple scanlines for CRT systems). Lightweight is not offered where there
is no alternate renderer. These are existing renderers, not a new GPU
backend; actual speed depends on the game, display mode and hardware.

Applying a preset enables the shader and replaces that console's shader
parameters. Existing custom configurations are not changed on upgrade.
**Custom** indicates manually tuned parameters; **Advanced Settings** retains
all of the original style and parameter controls. The current shader and
preset are saved per console. Display Mode, Interpolation, explicit Color
Correction settings, GB Palette and Overlay remain separate. Shader-linked
color correction and interframe blending still follow the selected shader
as before. In a game, the existing paused preview and speed estimates remain
available; resume gameplay to measure actual frame timing. Hold Y to peek.

**LCD Dot (experimental):** With Integer display scaling and PT SkyWalker541
selected, open Shader > Advanced Settings > Pixels > Pixel Effect and select
LCD Dot. Dot size, softness, gap strength and minimum brightness can be tuned.
Grid remains the recommended default. Aspect and Stretch do not draw either
pixel effect. LCD Dot may cost more CPU time; use Grid or Lightweight if needed.

### PT SkyWalker541 and the emulator (ChaOS)

PT SkyWalker541 is tuned with the emulator set a certain way, and ChaOS sets
it whenever PT is the shader a Game Boy, Color or Advance game plays with,
by the shader's Game System:

| Game System | Color correction | Interframe blending | |
|---|---|---|---|
| Game Boy | off | off | grayscale palette, no colorization |
| Game Boy Color | GBC | off | |
| GBA SP | GBA | Smart | |
| GBA | GBA | LCD ghosting | |
| Manual | left as they are | | |

With PT off, or its lcd3x style, they're back at the emulator's own (off, and
the shelf's palette). A change in the in-game menu shows at once; nothing
needs restarting.

Game System **Game Boy** covers both the original Game Boy (DMG) and the
Game Boy Pocket. The backing that goes with each:

| Console | Game System | Backing Color | (PT's name for it) |
|---|---|---|---|
| Game Boy (DMG) or Pocket | Game Boy | DMG / Pocket | Pocket |
| Game Boy Color | Game Boy Color | GBC / GBA | Grey |
| Game Boy Advance | GBA | GBC / GBA | Grey |
| Game Boy Advance SP (front-lit) | GBA SP | GBA SP | White |

Every shader setting says what it does in the line under the menu when it's
picked, and Game System and Backing Color say which console they suit.

Display Mode is per-system, because a Game Boy and a Genesis do not want the
same answer. Set here it applies from the next launch; the same row in the
in-game menu changes the running game as you press it, which is the one to use
when you want to see the difference rather than guess at it. Either way it is
written the moment it changes - there is no confirm step to hang the save off.

### Crop Overscan (ChaOS)

A television hid the outer edge of the picture behind its bezel, and some
games left junk there: flickering tiles at the top and bottom of NES games,
seams down the side where a game scrolls, a blank column at the left of many
Master System games. **Crop Overscan** trims it, per console, from the
console's menu (MENU on its shelf) or the in-game menu. In a game it shows the
moment the game goes on again.

| Console | Choices |
|---|---|
| NES | `Off`, `Top & Bottom` (the default, as the NES has always looked here), `All Sides` |
| TurboGrafx-16 | `Off` (the default), `On` - 8 lines off the top and bottom |
| Master System | `Off` (the default), `Left`, `Both Sides` - `Both Sides` keeps the picture centered |

The row is only there for those three. Genesis already hides its borders, and
the handhelds and SNES show only what they should. The choice is kept with the
console's core options, so it stays through updates.

Sort By is per-system for the same reason. Alphabetical is the only sane way
to find a title you can name, and no help at all when you are coming back to
the two or three you are actually playing, which on a large shelf are
scattered through the alphabet. Play Time and Last Played read the same
session rows the Play Time screen does; Recently Added is the ROM's timestamp
on the card. Whichever order you pick, games it knows nothing about sort to
the bottom rather than into the middle, and two games it cannot tell apart
fall back to name - a shelf that reshuffles itself when nothing has changed
reads as broken even when the top of it is right.

Rescan Folder is what makes a ROM that arrived after boot appear without a
restart. ChaOS Transfer already does it for you on the way out of the transfer
screen; this is the same thing by hand, for a card written some other way.

**In a game, X and Y are turbo A and turbo B** - hold one down and it presses
the button repeatedly for you instead of you mashing it. It applies to a whole
system rather than to one game.

Nine of the twelve have it: **NES, Master System, TurboGrafx-16, Game Boy, Game
Boy Color, Game Boy Advance, Game Gear, Neo Geo Pocket and Neo Geo Pocket
Color**. Those consoles had two face buttons,
so X and Y are spare and turbo can have them. Genesis, SNES and PlayStation
are left out because their pads use X and Y for real buttons.

Diatom does the pulsing, not the emulator core, which is why it works the same
on all nine rather than only on the one core that happens to implement turbo.

**On Game Boy Advance, L2 and R2 are turbo L and turbo R.** That one is the
emulator's own turbo rather than ChaOS's, so it is only there on Game Boy
Advance; on Game Boy and Game Boy Color, which have no L and R, they do nothing.

**Fast forward** is F2 in a game. Each press steps the speed to 2x, 3x,
4x and back to normal, and says so at the bottom of the screen. The game is
silent while it's fast, and the picture moves in steps rather than smoothly,
because the Brick draws every other frame to give the game more time. Each
game starts at normal speed, and the speed stays where you left it through the
in-game menu.

The speed is as fast as the game can go, up to the step. NES games reach it,
and Genesis comes close. A heavy SNES or Game Boy Advance game tops out at
about 2.5x, so there 3x and 4x both mean as fast as that game can go.

Volume and brightness draw the same thin line across the top of the screen in
the launcher, in a game, and in the in-game menu. One firmware, one piece of
feedback - tinted by which of the two it is, warm for brightness and cyan for
volume, so the line says what it is without a glyph or a number on it.

## Audio

Sound can come out of four places, and ChaOS picks in a fixed order:

**a USB-C headphone adapter, then wired headphones, then Bluetooth, then the
speaker.**

The adapter is the Pixel 2's, whose USB-C port takes one the moment it is
plugged in; the Brick's port does not. Bluetooth is the Brick's; the Pixel 2
has none.

A cable wins outright, in every setting. Someone who physically plugged
something in has said what they want more plainly than any menu can, and a
headset that merely happens to be connected has not said anything at all.

The **Audio Output** row has two positions rather than three. `Auto` follows
the rule above; `Speaker` refuses Bluetooth and nothing else - a cable still
works through it. There is no third "Headset" position because it would do
nothing `Auto` does not already do: `Auto` takes a headset whenever one is
connected, and neither setting can route to one that is not there. The row
shows where the sound actually went - `auto (wired)` - because `Auto` on its
own names a rule, not a place you can hear.

The **Audio Channels** row is for anyone who hears with one ear. `mono` plays
the two channels as one in both ears, so nothing a game or a song puts on one
side alone is lost. `mono left` and `mono right` put that sound in one ear
only, with the other silent, on headphones, a Bluetooth headset or a USB-C
adapter. On the speaker they play as `mono`, since a speaker is not on one
ear. It covers games and Muse alike, and takes effect as you change it.

**Night Mode** adds eight steps under the quietest level of the volume scale,
for listening late without the speaker's floor being too loud. The steps are
the same size as the normal ones, so the scale grows downward. Switching it on
or off keeps the loudness you have, so nothing jumps. On headphones the floor
is the register's own limit, so the extra steps there are finer rather than
quieter. It is on the Brick only.

The wired jack has its own volume range, not the speaker's. The two are about
9 dB apart, and the level is re-mapped the moment a cable goes in or out, so
plugging in mid-game does not arrive at nine decibels louder than you left it.

### Bluetooth

A paired headset reconnects by itself at boot and mid-session, and game audio
follows it without relaunching anything. The bond survives a reboot.

**Pairing is on the Bluetooth screen.** Put the headset in pairing mode, press
**Y** to search, **A** to pair and connect, **X** to forget. The toggle at the
top turns the radio on and off. Connecting a headset there disconnects any
other, because choosing one is the point; a headset that reconnects by itself
never pushes another off.

Only devices that advertise a name are listed. A scan in an ordinary room finds
a dozen BLE beacons and somebody's television, and BlueZ names everything it
cannot identify after its own address - so the list would otherwise be
unusable. A device you have already paired is always shown, named or not.

**Forget means forget.** The bond, the ALSA PCM and BlueZ's cached copy of the
device all go. Scanning leaves a cache entry for everything in range, so
leaving the screen sweeps the ones you never paired with.

The one thing that matters underneath is the agent: headsets pair "Just Works"
and need `NoInputNoOutput`. With the default agent every attempt fails with an
authentication error that looks like a broken key, a broken chip, or broken
headphones, and is none of them.

**A headset paired now carries sound straight away**, a running game's
included.

**The volume keys set the headset's own volume**, through its absolute volume
control, so there is still one volume and not two in series. The headset's
volume buttons move the Brick's level the other way. On a few headsets, the
Brick's buttons set only the starting volume; after that, change it on the
headset itself. In a game, a press on the headset changes the level without
showing the bar.

**The headset's play, pause and skip buttons control Muse**, wherever you are,
a game included.

One thing behaves differently on a Bluetooth sink and is not a bug:

- **there is roughly 100-150 ms of latency**, from SBC, the radio and the
  headset's own buffer. That is what Bluetooth audio costs on any device and
  nothing here can tune it away.

If a headset is switched off or walks out of range mid-game, sound falls back
to the speaker within a second or two and the game keeps running. It never ends
a game to report an audio problem. That fallback is the emulator's own - it
does not wait for the launcher to notice the headset is gone.

## Muse

Muse plays the music and the audiobooks on the card. Its card at the end of
the shelf opens Muse,
the same as SELECT does: Now Playing when something is playing or paused, and
otherwise a shelf of album covers, the way a console's opens onto its games -
in all three layouts, with the other axis jumping from one initial to the
next. A on an
album opens its tracks. MENU, anywhere in Muse, has the album count, Show,
Sort By, Album Art (below), and Rescan Folder for music copied on while the
Brick was running.

**Show** switches the shelf between music and audiobooks, and is there only
when the card has both. Muse opens on whichever you left it on, except that
SELECT with a book playing lands on the books, on that book.

**Sort By** puts the shelf in order by artist, the way the folders are, or by
album title, two of the same title going in their artists' order. The jump
goes by the initial of whichever it is: an artist's, or an album's.

**SELECT** opens Muse from anywhere that is not a running game: the
shelf, every menu, and the in-game menu, where the game waits paused
underneath. SELECT again closes it from any screen in Muse, and the music keeps
playing. B goes back one screen: Now Playing to the album's tracks, the tracks
to the shelf, and the shelf out of Muse. The exceptions are ChaOS Transfer and a
Box Art fetch, which only keep working while they are on screen.

Albums go in `Music/`, a folder per artist and one inside it per album:
`Music/Radiohead/The Bends/01 Planet Telex.mp3`. A folder of
tracks straight under `Music/` is filed under its artist when its tags say
clearly who that is
(the album artist, or the artist every track agrees on), moving to
`Music/<artist>/<album>/` with its cover; one with no clear answer - a
podcast, a mix - stays an album of its own. Songs straight in `Music/`, in no
folder at all, are moved into `Music/Singles/` the next time the shelf is
read, a name already there getting " (2)", and Singles has a cover of its own
at `Music/.media/Singles.png` until you replace it. ChaOS Transfer
reaches `Music/` too, and albums sent that way are on the shelf when you leave
its screen. MP3, M4A, M4B, MP4, AAC, FLAC, Ogg, Opus and WAV play. Tracks play in
file-name order, and the number at the front of a file name is left off the
name shown.

**Audiobooks** go in `Audiobooks/`, in the same two shapes: an author's folder
with a folder per book, or a book's folder on its own. A book is one M4B or a
folder of files, which play in name order. A on a book goes straight to Now
Playing and carries on where you left it: its place is kept every thirty
seconds while it plays, whenever it pauses or moves to the next file, and when
the Brick turns off. B from there is the book's files, and A on one starts it
from its beginning. A book played to its end says Finished under its cover,
and A on it starts it over. Books always play in order, so on their Now
Playing Y changes the speed instead of the play mode, and on books Sort By is
by author or by title and there is no Album Art. A book's cover is the one its files carry, or the picture in its
folder: one named cover or folder, or the only one there.

**Tidy names** puts the names the shelf shows on the card itself. It is a
button on ChaOS Transfer's and ChaOS Wire's page, in any folder inside
`Music/` or `Audiobooks/`. Dots and underscores between words become spaces,
so `03.Used.To.Be.mp3` becomes `03 Used To Be.mp3`, and the folder's own name
loses an artist's name at its front, a release year and anything after it,
and words like FLAC, WEB or 320kbps. Every rename is listed first, the old name
above the new, and nothing changes until you press Rename all. A name that
would land on one already there is skipped, never overwritten. An album keeps
its cover and a book its place. It doesn't shorten a long name: one too long
for the screen scrolls there instead.

**Pocket Lock**, for the Brick in a pocket: hold **L3+R3** together for a
second anywhere in Muse while music is playing, or pick Pocket Lock in Muse's
menu. The screen goes dark, which on a book playing measured about 6 hours of
listening becoming 10, and every button is ignored except the volume keys,
power, and a Bluetooth headset's play, pause and skip. Hold L3+R3 again to
unlock. On the Brick, MENU + both volume keys held for a second also works.
On the Pixel 2, it is FUNCTION with both volume
keys, held for a second, to lock and to unlock. Power still turns the Brick
off, with a book's place saved, and if the music stays paused past Auto Off
the Brick turns itself off the same way.

**Activity Lock with background music:** if Muse is playing when a game is
locked, Brickby restores the game and the current music track together after a
restart. The track and position are checkpointed during play and at orderly
shutdown. Paused or finished music does not start by itself. Missing music
never prevents the locked game from starting. The existing play mode and book
speed are retained; shuffled queues are rebuilt on restart.

With something playing or paused, SELECT goes straight to **Now Playing**: the
cover, the track, where in it you are, and what comes next.

| | |
|---|---|
| **A** | pause, or play |
| **L1/R1** | previous / next track, or chapter in a book that has them. More than three seconds in, L1 starts the track or chapter over |
| **Left/Right** | back or ahead ten seconds; held, a minute a step after a second and five minutes after three |
| **Y** | the play mode for music; the speed for a book, 1x to 2x and 0.75x, kept for each book |
| **B** | the album's tracks |
| **MENU** | Muse's menu |
| **SELECT** | close Muse |

**Y changes the play mode on Now Playing**, and only there: in order, then
repeat all, then repeat one, then shuffle, and round again. Its mark sits
beside the track count on that screen, which is the one place a mode is shown -
so the mode is set where it can be read. Shuffle starts from the track you
chose and plays the rest in a random order, and when
it runs out it shuffles again and carries on - never starting the new round
with the song that ended the last. The mode is kept across restarts.

**While music plays, a running game is silent.** Only the game's own sound:
the music, the volume keys and the mute switch all carry on as before. Pause
the music, or let the album end, and the game is heard again within a tenth of
a second. SELECT in the in-game menu is how to switch between them mid-game.

An album's tracks are a list over its shelf, with what is playing under a rule
at the foot. A on a track plays the album from there and opens Now Playing; on
the track already playing it just opens Now Playing. The shoulders and the
d-pad's sides do what they do on Now Playing. Auto Off waits while music plays,
the way it does on the charger.

Covers come from the music. The first time an album is shown, Muse takes the
picture its files carry and keeps it beside the album, in
`Music/<artist>/.media/`, the way box art sits in `Roms/<system>/.media`. An
album whose files carry none gets a generated card.

**Album Art**, in MENU on Muse's shelf, fetches covers over Wi-Fi for every
album with none, or with one smaller than the shelf draws it - 461px. It asks
MusicBrainz which record the album is, from the artist and album folder names
and the number of tracks - the track count is what tells a same-named single,
or another band, from the album - and takes that record's front cover from
the Cover Art Archive at 500px. An album it has supplied is remembered and not
asked about again; one it could not find is asked about on every run, since a
cover may be added later. MusicBrainz takes a request a second, so a large
library takes a while: seven albums took a minute on the Brick.

## The shelf

A single row of cards in perspective, with reflections - Cover Flow, carried
over from an earlier project by the same author and retuned. The focused card
sits in a soft glow tinted with its system's color, and the whole background
carries a wash of that color that eases as you move between systems.

Two things about that are yours to choose, and they are independent.

**UI Theme** picks the art. `Plain Jane` is a drawn card per system, with the
name on it. `Fancy Pants` is a photograph of the console itself, background
removed, and because a photograph does not name itself the shelf writes the
name underneath. `ChaOS Pixel Cards` (ChaOS) is each system's name in the
logo's pixel letters, its last word in the system's colour; the name under
the cursor flies together pixel by pixel, and the one you leave scatters. `ChaOS Pixel Names` (ChaOS) is the same name with no card at all, large
in the middle of the screen with a glow and drop shadow in the system's
colour. `ChaOS Pixel Burst` (ChaOS) takes the logo's look to the whole of
ChaOS: the consoles are their names on framed cards, and every menu, list and
notice is drawn in pixel fonts (Pixelify Sans, and Tiny5 for headings, which
between them have every accented, Greek and Cyrillic letter) with cut
corners, a cream bar on what you've picked that sheds a few orange and cyan
pixels, block switches (orange off, cyan on), a block battery and dashed
lines. It is drawn like Pixel Cards, so it has no Cubic.

**Brickby Signature** is the default on new installations. It uses a black ground, gold (#F3B61F) titles, deep purple (#36013F) accents and white text. **Brickby Light** uses the previous gold (#D6BC85) and muted purple (#7F5A83) palette. **Space Hunter** uses orange (#FF951F), red (#A62128) and visor green (#62E66B) on black. All three graphical themes default to Vertical when there is no saved graphical direction. They share any explicitly saved Horizontal or Vertical preference, independently of the legacy themes.

The console indicator runs in a bottom row in Horizontal and a left column in Vertical. In Vertical, Down advances through consoles and albums in their existing order. The console indicator begins at the top and moves down. Album shelves retain graphical cover navigation. Game shelves show a scrolling list on the left and the selected cover with its reflection on the right. Up/Down selects games, Left/Right switches shelves, A launches and B returns in either orientation. Legacy vertical themes keep their original bottom-up convention.

**Brickby List** is a native, white-on-black, text-only vertical shelf with inverted selections and a narrow accent bar. Change List Accent in Appearance; Sunflower (#F3B61F) is its default, saved separately from the legacy Menu Color. Choose it under MENU > Appearance > UI Theme. Up and Down select a console, Right or A opens it, and Left opens its options. In a game list, Up and Down select a game, Right or A launches it, and Left or B returns. X opens details and Y toggles favorites as before. L1/R1 page through long lists, L2/R2 jump by letter in game and album lists. Muse uses the same list navigation for albums; playback controls are unchanged. There are no cards, rails, reflections or cube animations on these shelves. UI Direction, Transition Speed and Game List View are not needed here; their previous legacy values are kept for switching back to a legacy theme (subject to that theme's usual direction restrictions).

**UI Direction** picks how you move. `Horizontal` is the row above.

`Vertical` is that row stood on its end. The cards slide up and down instead
of left and right, flat and unrotated and all one size, with the one under the
cursor filling most of the screen and its neighbors pushed off the top and
bottom edges. It is laid out the way `Horizontal` is and moves at the row's
pace; only `Cubic` turns a solid.

`Cubic` turns that cube both ways and merges the two shelves into one surface.
It is not offered with the ChaOS pixel themes, and ChaOS Pixel Names is
`Horizontal` only; a theme that cannot show the direction in use goes back to
`Horizontal` when chosen.

`Cubic` turns that cube both ways and merges the two shelves into one surface.
**Up and down change system, left and right move through that system's
games.** There is no entering and no going back, because what you are looking
at is already the thing you can act on - so B, which has nothing to return to,
opens the system's menu instead, and MENU is always the firmware's.

Every face is a game. Turning to another system shows the game you were last
on in it: each system keeps its own place, so glancing at one costs you
nothing. Two rails, because there are two positions to be in - systems down
the left, games along the bottom - with `n / total` and the system's name on
the bottom line.

Vertically the shelf runs **A at the bottom to Z at the top**, and up
advances. The origin is the bottom left and the index grows with x and with
y, which is the same rule the horizontal row has always followed; a list that
numbers downward is the screen's convention, not this one's. The position
rail moves to the left edge and runs bottom-up with it, and on the games
shelf the `n / total` sits in the bottom left beside it, stationary, rather
than turning away with the face.

Card art comes from, in order:

1. box art in `Roms/<system>/.media/<name>.png`, whether you put it there or
   the Box Art row fetched it. The fetch asks libretro's thumbnail
   collection: by file name, and where no name matches, by checksum: a zip or 7z
   records its ROM's CRC, which names the game in No-Intro's list - the catalog
   libretro files its covers under - so a file still carrying an older name
   finds its box anyway. On the main card that found 29 more, every one the
   right game. Fetched art is shrunk to the size it is drawn at - libretro
   ships covers at its own resolution, which on some systems is two to three
   times the pixels this screen can show, and every one of those pixels is
   decode time on every scroll past. Art you put there yourself is never
   touched, whatever size it is - only what the fetch brings in;
2. **the autosave preview** - the frame you were looking at when you stopped,
   which for a game in progress is a better card than any box;
3. a generated slab: the system's color, the title, and the title's first
   letter enormous and barely there behind it.

(ChaOS) The game's name over the shelf is shown only for a card with a
picture on it. A generated slab already says the name, so it isn't said twice.

### Cheats (ChaOS)

**Cheats** in the in-game menu is offered for a game with a cheat file on the
card, or one libretro's cheat database
([libretro-database](https://github.com/libretro/libretro-database), `cht/`,
CC BY-SA 4.0) has. Which games those are is known with no network: each
console's list of cheat files is kept in `.userdata/brick/cheats/`, fetched in
the background on the shelf, never during a game, at most once a week, from
the website (`cheats/<collection>.txt`, made by `pages.yml` with
`tools/cheat-index.py`). Before any list has been fetched, the row is offered
for every game, so Get Cheats can go and look.

**Get Cheats** matches the game's name to the list as box art is matched,
region and revision set aside, and lists the files that fit, the best first,
then **Show All** for the console's whole list, L2 and R2 jumping by letter.
The file chosen is fetched from libretro's repository at the commit the list
was made from, and kept as `Cheats/<console>/<game>.cht`. Fetching another
keeps on whichever cheats of the same name were on.

Each cheat is a switch, applied to the paused game at once. Which are on is
kept in the `.cht` itself (`cheatN_enable`), as RetroArch keeps it, so the
file means the same in RetroArch. A game's cheats that are on go to the
emulator with the game when it starts. Codes (Game Genie, Pro Action Replay,
GameShark, Code Breaker) are decoded by the core, through `retro_cheat_set`;
RetroArch's memory cheats (`handler = 1`) are written by ChaOS-diatom after
every frame. Beetle NeoPop decodes no codes, so the Neo Geo Pockets take
memory cheats only. A cheat that asks for a number of the player's (`??`) is
shown as Can't use, and files that only drive a controller's rumble are left
out of the lists.

While any cheat has been on, achievements are paused for the rest of that
game, as RetroAchievements requires, and the menu says **Paused**: the set is
unloaded, and one arriving later is not loaded. Starting the game again with
the cheats off brings them back. Your own `.cht` files go in
`Cheats/<console>/`, named as the game is; ChaOS Transfer reaches the folder.

### PlayStation (ChaOS)

PlayStation games run on PCSX-ReARMed, built for the Brick's Cortex-A53
(`tools/build-pcsx.sh`), with the CRT shaders, overlays, cheats, achievements,
save states and button mapping every console has. Games go in
`Roms/PlayStation`: `.chd` (the best choice, about half the size), `.cue` with
its `.bin` beside it, `.pbp`, `.iso`, `.img` or `.ccd`. A `.bin` never shows on
the shelf on its own.

- **No BIOS needed.** PCSX-ReARMed has its own; a real one in `Bios/`
  (`scph5501.bin`, `scph1001.bin`, `scph7001.bin`) runs a few more games, and
  is used when it's there.
- **Memory cards** are `Saves/<game>.srm`, as every console's saves are.
- **Achievements** for `.chd`, `.cue`/`.bin`, `.iso`, `.img`, `.ccd` and
  `.m3u`: ChaOS reads the disc's boot program the way RetroAchievements
  hashes it. A `.pbp` plays, but has none.
- **The buttons** are the pad's: Cross, Circle, Square, Triangle, L1, R1, L2,
  R2. The Brick has no analog sticks, so the few games that need them (Ape
  Escape) don't play well.
- **Settings** made for the Brick: frameskip only while fast-forwarding,
  drawing on a second core, no second memory card in `Bios/`, and none of the
  core's own messages over the game.

#### Changing discs

A game on more than one disc is a folder of its discs and an `.m3u`, a text
file naming them one per line, and is one game on the shelf:

```
Roms/PlayStation/Final Fantasy VII/
  Final Fantasy VII.m3u
  Final Fantasy VII (Disc 1).chd
  Final Fantasy VII (Disc 2).chd
  Final Fantasy VII (Disc 3).chd
```

In the game, **MENU > Disc** says which is loaded ("Disc 1 loaded"). **A**
lists the discs, the loaded one marked; pick another, then:

| | When | Examples |
|---|---|---|
| **Swap Disc** | the game asks for the next disc - the tray opens and closes, and the game carries on | Final Fantasy VII, VIII and IX, Metal Gear Solid, Chrono Cross: each says "Please insert Disc 2" partway through |
| **Restart With This Disc** | a disc you want to start from - like turning the console on with it in | Resident Evil 2's disc 2, Claire's story, starts on its own. Most other games show their title and ask for a save; a few ask for disc 1, and Swap Disc puts it back |

Either goes back to the game; **B** leaves everything as it was. Nothing on
a disc says which kind of game it is, so ChaOS doesn't guess: Restart With
This Disc always does exactly what the console would.

### PICO-8 (ChaOS)

PICO-8 is Lexaloffle's fantasy console, and ChaOS runs the player's own copy:
nothing of it is in ChaOS. From a Lexaloffle account, download the Raspberry
Pi version, `pico-8_<version>_raspi.zip`, and put it in the card's `PICO-8`
folder (ChaOS Transfer has a **PICO-8** place, or use a card reader). At the
next start, or as soon as ChaOS Transfer's screen is left, ChaOS takes out the
two files it needs - `pico8_64`, the program for 64-bit ARM, and `pico8.dat`
- and the zip can go. Copying just those two works too. The folder has a
`README.txt` saying the same. A `pico8_64` that isn't the 64-bit ARM one (the
Windows, Mac or Linux download's) is refused, with that said in the log.

With both there, a **PICO-8** shelf appears after the other consoles. Its first
card is **Splore**, PICO-8's browser of shared carts, which needs Wi-Fi; the
carts it downloads and your favourites are kept by PICO-8 itself. Your own
carts, `.p8` and `.p8.png`, go in `Roms/PICO-8` (a plain `.png` there is not a
cart and is left off), and a `.p8.png` is its own cover. Play time and Recently
Played count carts as games; Splore isn't one.

It runs as a port does (`res/pico8/run.sh`): the whole device handed over,
Select + Start held to quit, Power to Resume, Close or Power Off. B and A are
PICO-8's O and X, Y and X are the same two again and so are L1 and R1; Start
and MENU open its pause menu. Its settings (`config.txt`), cart saves and
Splore's files are in `.userdata/brick/pico-8/`, where updates leave them, and
what it printed last is `.userdata/brick/pico-8/last.log`. Its screenshots
(F6 in its own terms) go to `Screenshots/PICO-8`.

Splore fetches carts with `wget`, and the Brick's is BusyBox's, which can't
speak https. `run.sh` puts a `wget` of ChaOS's first on PICO-8's path that
hands the call to curl with the certificates ChaOS keeps (spruceUI's approach),
and sets `use_wget 1` in PICO-8's `config.txt` before every start.

The shelf's menu has Games, Core, Sort By, Overlay and Rescan Folder: the
other picture rows, buttons, rewind and box art are the emulator's, and PICO-8
isn't run by it. An overlay of your own (a PNG in `Overlays/PICO-8`, the
screen's size, with a 768x768 window in the middle, where PICO-8 draws) is
drawn over PICO-8's own picture by a small helper `run.sh` loads into it
(`res/pico8/overlay.c`). PICO-8 can't save states: it's Lexaloffle's own
program, which has no way to hand its moment over.

### Ports (ChaOS)

The Ports shelf lists the scripts in `Roms/Ports/` - each port is one, with
its game's files in a folder beside it - and starting one hands it the whole
device: the launcher lets go of the screen, Muse pauses, and the idle emulator
is stopped, all of it put back when the port ends. A port is ended by Select
+ Start, as the whole of what it started (`plat_run_port`); the volume buttons
work throughout. Power doesn't end a port: a press freezes it (SIGSTOP to its
process group) and the launcher asks Resume, Close Port or Power Off in its
own panel,
drawn by SDL's software renderer into the framebuffer page on show
(`port_power_prompt`), with the pad grabbed so the answer never reaches the
port. Where that can't be drawn, the screen goes off instead, the next press
resumes, and power held three seconds powers off. A port that stops on a
library the Brick hasn't got says which.

PortMaster's own files say what device a port is on and how to run it.
**MENU > Get PortMaster** downloads them into `Roms/Ports/PortMaster/`, and
nothing about ports is on the card before that; the PortMaster card on the
Ports shelf then browses its catalog, installs ports with their runtimes and
libraries, and removes them, keeping their saves if asked. A copy already there with no `control.txt` is kept,
renamed `PortMaster.old-<time>`, not deleted. ChaOS's part is small:
`/bin/bash` and `/roms` in the system (PortMaster's standard places, so its
ports run unmodified), and `mod_ChaOS.txt`, put back into PortMaster's folder
before every port, which gives the Brick's screen (1024x768) and its pad, laid
out by position as an Xbox pad is. What a port prints is in
`.userdata/brick/ports/last.log`.


**Choosing a cover (ChaOS).** X on a game, then **Get Box Art** or **Replace
Box Art**, offers **Find Automatically** (the fetch above, for that game),
**Search LaunchBox** (the LaunchBox Games Database: type a name, choose the
game, then its box front, 3D box, cartridge or title screen; it has romhacks
and homebrew, and ChaOS Transfer has the same search under **Cover**),
**Search itch.io** (most new homebrew is published there, and libretro's
No-Intro-based collection has little of it: the console's itch.io list is read
onto the card the first time, from its tag feeds, and caught up once a day) and
**Use a Screenshot** (your own, MENU + X while playing; no network). The
candidates are shown one at a time - left and right to look, A to use one - and
the one chosen is written beside the old cover and renamed over it once whole.

**A cover from the phone (ChaOS).** In ChaOS Transfer, a game in a console's
folder has **Cover**: **Choose a picture** sends one from the phone (shrunk in
the browser to 640 pixels on the long side first), and **Use a link** has the
Brick fetch one over Wi-Fi - a picture's address, an itch.io game's page (the
cover its developer chose, from the page's data.json) or a Google Images result
(the picture it shows, from its imgurl). The Brick checks it is a picture,
writes it as the game's cover and shrinks it like any other.

**Adding a cover by hand.** Some games have no cover anywhere the fetch looks -
fan translations, homebrew, a dump no catalog lists. Put one in yourself over
ChaOS Transfer: open `Roms/<system>/.media/` in its file browser and upload a
PNG named exactly like the ROM file, with `.png` in place of its extension -
`Black Castle.gb` wants `Black Castle.png`. Box Art never overwrites a cover
that is already there, and Replace only swaps yours out when
libretro has a cover to put in its place. Keep it near 512 pixels on the long
side: a cover you add is drawn as it is and never resized, so a 2000-pixel scan
is decoded at full size whenever its card comes into view.

Pressing A on a game with an autosave does not start it, it continues it.

## ROM Management (ChaOS)

**MENU > ROM Management** is a page of its own, for the ways games and saves
reach the Brick and for tidying them: RomM, Get Homebrew, Syncthing, Sort Game
Boy Games and Multi-Disc Games. RomM, Get Homebrew and Syncthing need Wi-Fi.

**RomM** is a game library you run on your own computer or NAS
(https://romm.app): sign in, browse its games by console and download them onto
their shelves with RomM's covers, sync saves and save states for the games you
got from it (a state either side changed goes to the other; when both did, the
newer wins and the other is kept in `Saves/.romm-backup/States`), and
fetch BIOS files. It runs only when you choose something.

### Get Homebrew

New games for old consoles, from itch.io: NES, Master System, Game Boy,
Genesis, TurboGrafx-16, Game Gear, SNES, Game Boy Color, Game Boy Advance and
PICO-8. Its catalogue, game pages, content warnings and much of how it sorts
games into consoles follow [NextUI-Itchio-Pak](https://github.com/carroarmato0/NextUI-Itchio-Pak)
by Christophe Vanlancker.

| Row | |
|---|---|
| **Browse Games** | every console's games in one list (the number is how many) |
| **Manage Downloads** | what you've downloaded: check for updates, open, delete |
| **Content Warnings** | ask before showing a game with some tags |
| **itch.io Key** | for games you bought |
| **Refresh Game Lists** | read every console's list from itch.io again |
| **Clear Image Cache** | delete the covers and screenshots kept (they come back as they're shown) |

The first look reads each console's whole list from itch.io (a minute or two
for Game Boy, which has about 2,000), then only what's new, once a day. **B**
stops it and keeps what's read. It is the same list **Search itch.io** box art
uses. A game tagged for two consoles is shown once, under the more specific one,
in the pak's order: Game Boy Color, Game Boy, Game Boy Advance, NES, Genesis,
PICO-8, then the rest.

| In the list | |
|---|---|
| A | the game's page |
| X | Filter & Search: console, what's shown, the sort, the search |
| Y | search by title or author (empty clears it) |
| L1, R1 | the previous or next console (or all) |
| L2, R2 | the previous or next letter (A-Z, Z-A), else a page |
| Left, Right | a page |
| B | back |

- **Show**: All Games, Free, Paid, Owned (with a key: the games your account
  owns) or On This Brick. **Sort**: Popular (itch.io's own order), Newest (by
  the date each was published), A-Z, Z-A, or Downloaded First (updates and
  removed games first). Kept between visits.
- Each row has the console (when every console is shown) and a tag: **On
  Brick**, **Update**, **Removed**, **Owned**, or its price. Beside the list:
  the cover, the author, the price, the console and the game's itch.io tags.
- A list from before 2.6.0 has no dates: Newest puts those games after the
  dated ones until **Refresh Game Lists** reads them again.

| On a game's page | |
|---|---|
| A | download it (or again) |
| X | delete it from this Brick (its saves stay) |
| Y | a QR code of its itch.io page, to open on a phone |
| L1, R1 (Left, Right) | its cover and screenshots |
| Up, Down; L2, R2 | scroll the description; a page |
| B | back |

- The page shows the cover and screenshots, the author, what it costs (free,
  name your own price and what's suggested, a sale), whether it's on this
  Brick, its tags, and the description as itch.io has it.
- **Content Warnings**: a game tagged with one of a category's tags asks before
  its page shows. Adult Content, Heavy Themes and Drugs and Alcohol, each on
  or off; **Choose Tags** turns single tags off.
- A download picks the game's file for the Brick: a file with that console's
  extension first (a Game Boy game's Color version before its plain one, and a
  PICO-8 cart as a `.p8.png` before a `.p8`, as the pak chooses), then a zip,
  then a file named only by its label (itch.io often shows "My Game (GB Rom)",
  not a file name), which ChaOS identifies by its first bytes. A file for the
  web, another handheld, a manual, a map or a soundtrack comes last or not at
  all. When two files look equally right, it asks which.
- A zip is unpacked and its game taken out. The game is named for its title on
  itch.io, goes onto the shelf its bytes say (a Game Boy Color game found under
  Game Boy goes to Game Boy Color; a PICO-8 cart by its first line, or a
  picture 128 pixels wide), and gets its itch.io cover as box art.
- The same game on the card already, under any name (the same size and MD5),
  isn't kept twice: ChaOS says where you have it.
- **Manage Downloads**: **Check for Updates** asks itch.io about each game
  downloaded: a newer file shows **Update**, a game itch.io no longer has
  shows **Removed** (the game stays). A game downloaded before 2.6.0 has its
  file noted at its first check. A opens a game's page, X deletes it, and
  **Delete All** deletes them all; saves always stay.
- **itch.io Key**: for games you bought. Make a key on itch.io (Settings, API
  keys), then type it here or paste it on ChaOS Transfer's first page. It's
  checked with itch.io, kept in ChaOS's userdata (only ChaOS can read it) and
  never shown or logged. With a key, free games come through itch.io's API too.
- Without a key, free games download the way itch.io's Download button works.
  It's itch.io's web page, not an API, so a change there can stop it until
  ChaOS is updated.

### Multi-Disc Games

A game on more than one disc is one game on the shelf when it's a folder with
an `.m3u` (see Changing discs). Discs copied in loose aren't, so ChaOS looks
for them on the PlayStation and TurboGrafx-16 shelves: after ChaOS Transfer
sends anything, once a week, and the first time after the update that brings
this. If it finds any, it asks **Combine** or **Not Now** (remembered).

- Loose discs of one game (`Final Fantasy VII (USA) (Disc 1).chd`, `(Disc 2)`,
  `(Disc 3)`) go into a folder named for it (`Final Fantasy VII (USA)`), each
  `.cue` with the `.bin` files it names, and the folder gets
  `Final Fantasy VII (USA).m3u` listing them in disc order.
- A game's folder with its discs but no `.m3u` gets one, named for the folder.
- The save is copied to the name the game plays as now, and the first disc's
  save states, box art, favorite, play time and game info go with it.
- A disc is told by its name: *Disc 2*, *Disk 2 of 3*, *CD2*, *Disc B*. One disc
  alone, or two copies of the same disc (a USA and a Europe disc 1), are left
  alone, and so is a game whose folder name is already taken.
- **MENU > ROM Management > Multi-Disc Games** lists them any time: A combines
  one, **Combine All** the lot.

### Syncthing

Syncthing (https://syncthing.net) keeps folders the same on your devices, over
your own network, with no server between them. It isn't in the image: **Get
Syncthing** downloads its own release for 64-bit ARM (about 13 MB) from GitHub,
checks it against the SHA-256 ChaOS has for that version, and turns it on. It
lives in `.userdata/brick/syncthing/` with its keys, settings and database, so
updates leave your pairings and folders as they were.

**Nothing runs while you play.** Starting a game, a port or a PICO-8 cart stops
Syncthing outright (SIGSTOP: no CPU at all) and it carries on when you're back
on the shelf, picking up what changed. Syncthing writes into temporary files
and renames them, so a stop never leaves half a file under a save's name. On
the shelf it runs at low priority on two cores at most.

The screen:

| Row | |
|---|---|
| **Syncthing** | on or off. On, it starts with ChaOS |
| **Web Page** | the address of Syncthing's own page, on port 8384; A shows it with the user (`chaos`) and the password ChaOS made. Everything the Brick's screen doesn't do is there: ignore patterns, file versioning, folders of your own |
| **This Brick** | its device ID, short; A shows all of it |
| *name* **wants to pair** | a device asking: A pairs and shares your folders with it, X ignores it |
| **Saves**, **Games**, **BIOS** | ChaOS's three folders - `Saves/` (saves and states), `Roms/` and `Bios/` - each on or off, then **Up to date**, **Syncing nn%**, or a count of problems. Saves is on from the start |
| *each paired device* | Connected or Not here; A forgets it |

A folder that's on is shared with every paired device. Their IDs are fixed
(`chaos-saves`, `chaos-roms`, `chaos-bios`), so two Bricks share each other's
with nothing to set up. Turning one off removes it from Syncthing only; the
files stay.

**Pairing with a computer.** Run Syncthing on the computer, on the same
network. There, **Add Remote Device** lists the Brick among the nearby devices:
pick it and save. The Brick shows *"<computer> wants to pair"* - A, then Pair.
The computer is then offered the Brick's folders and asks where to keep each.
ChaOS's saves are `Saves/<game>.srm`, one folder for every console, which is
how RetroArch keeps them when it isn't sorting saves into a folder per core;
to share them with RetroArch, point the Saves folder there. Save states are in
`Saves/States/<console>/` with their pictures, so they go with the saves, to
another ChaOS device ready to load (a state loads only in the emulator that
made it, so RetroArch can't use them, and leaves them be). Until 2.7.3 they
were in `.userdata/shared/.tortos/`; the first start of 2.7.3 moved them,
never over a file already there.

Turning on **Games** shares all of `Roms/`, which can be many gigabytes, and
ChaOS asks first. Games that arrive are on their shelves after **Rescan
Folder** or the next start. Syncthing's log is `.userdata/brick/syncthing/syncthing.log`.

## Brickby development branding

Brickby by Digby uses its own preview version (0.1.0-dev), logo, and About screen. The upstream version identifiers and ChaOS data paths are intentionally retained for compatibility. Automatic ChaOS firmware updates and firmware upload/install via Transfer/Wire are disabled in the launcher until Brickby has its own release channel. File transfers remain available. The Brick boot splash uses the approved Atomic artwork. Its static asset is installed in the active firmware root.
