# TortOS. The device builds, for the TrimUI Brick and the GKD Pixel 2, are
# plastron's (github.com/ericreinsmidt/plastron): its Buildroot builds the
# launcher and Muse with mk/cross.mk and lays out the card with mk/payload.sh,
# and the version below is read from here. What this Makefile does is the rest:
# the offline checks, a host build of the launcher, the cores, and the assets.
# docs/building.md says how to work on a device.

.PHONY: all clean native vendor boot chaosboot checkmark \
        check check-cheevos check-hare check-httpd check-idle check-rahash \
        check-raset check-xfer check-menus check-artscrape check-artrun check-audioout \
        check-db check-stats check-sort check-bt check-ss check-asan check-theme-render \
        check-itch check-itchdl check-hbcat check-discset check-cover check-ports check-pmcat check-libpack check-romm check-cheats check-overscan check-pico8 check-syncthing check-gamecore check-gbsort check-lbox

all: check

# Everything offline, in one command. There was no umbrella target: every check
# had to be remembered by name, which is a suite in the same sense that a list
# of good intentions is a plan. A check nobody runs is a check that does not
# exist, and check-menus was about to join eight others in that state.
CHECKS = check-pocket-lock check-activity-lock check-ssh-keys check-developer-tools check-system-status check-cheevos check-hare check-httpd check-idle check-rahash \
         check-raset check-xfer check-menus check-artscrape check-artrun check-audioout \
         check-db check-stats check-sort check-bt check-ss \
         check-muselib check-musequeue check-museart check-controls check-logpack \
         check-clock check-remap check-shots check-pixfont \
         check-itch check-itchdl check-hbcat check-discset check-cover check-ports check-pmcat check-libpack check-romm check-cheats check-overscan check-pico8 check-syncthing check-gamecore check-gbsort check-menu-keys

check: check-sevenz
	@fail=0; for c in $(CHECKS); do \
		printf '\n=== %s ===\n' "$$c"; \
		$(MAKE) --no-print-directory "$$c" || fail=1; \
	done; \
	if [ $$fail -ne 0 ]; then printf '\nsome checks FAILED\n' >&2; exit 1; fi; \
	printf '\nok: every check passed\n'

# The same checks, built with AddressSanitizer and UndefinedBehaviorSanitizer,
# so an overrun, a use after free or undefined behavior fails a check instead
# of passing it. Not part of `check`: it takes about 20 s where `check` takes a
# few. Run it before a release and after touching a parser. Leaks aren't
# caught: macOS's AddressSanitizer has no leak detection. The binaries land in
# build-native/ as usual, and the next `make check` rebuilds them plain.
SANITIZE = -fsanitize=address,undefined -fno-omit-frame-pointer \
           -fno-sanitize-recover=undefined
check-asan:
	@$(MAKE) --no-print-directory check CC="$(CC) $(SANITIZE)"

# One version number: plastron reads it from here for the card and the About
# page (its package/tortos/tortos.mk).
VERSION ?= 2.2.0

# The ScreenScraper developer pair, from .screenscraper.env in this directory
# (gitignored, never committed). A value already in the environment wins, and
# no file is still a supported build: the defines come out empty and art falls
# back to libretro. plastron's build reads the same file for the devices.
SS_ENV := .screenscraper.env
ss_value = $(shell [ -f $(SS_ENV) ] && sed -n 's/^$(1)=//p' $(SS_ENV) | head -1)
SS_DEVID ?= $(call ss_value,SS_DEVID)
SS_DEVPASS ?= $(call ss_value,SS_DEVPASS)
export SS_DEVID SS_DEVPASS

# The check binaries are rebuilt every time, deliberately.
#
# They take about a second each, and make's mtime comparison is second-granular
# - so editing a source and re-running a check inside the same second silently
# tests the PREVIOUS binary. That is not theoretical: it happened three times on
# 2026-08-30 while checking whether a check actually catches the bug it claims
# to, and each time a clean source read as a failing one.
#
# A check that quietly tests the wrong binary is worse than no check.
FORCE:

# The achievement half, checked on the host. It parses a file and filters a
# list - no SDL, no device, no emulator - and every one of its claims fails
# invisibly on hardware, which is the argument for checking it here.
check-cheevos: build-native/cheevos-check
	@./build-native/cheevos-check

build-native/cheevos-check: tools/cheevos-check.c src/cheevos.c src/cheevos.h \
                            src/atomic.c src/atomic.h src/db.c src/db.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/cheevos-check.c src/cheevos.c src/atomic.c src/db.c -lsqlite3

# Hare's routes: is anything reachable without the PIN? check-xfer proves a
# path cannot climb out of a root; this proves the routes actually ask it, and
# that they are behind the lock - separate claims, and the ones that regress
# when an endpoint is added.
check-hare: build-native/hare-check
	@./build-native/hare-check

build-native/hare-check: tools/hare-check.c src/hare.c src/httpd.c src/xfer.c src/muselib.c \
                         src/rajson.c src/net.c src/atomic.c FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-unused-parameter -D_GNU_SOURCE -O1 -g \
	      -DTORTOS_VERSION='"check"' \
	      -o $@ tools/hare-check.c src/hare.c src/httpd.c src/xfer.c src/muselib.c \
	      src/rajson.c src/net.c src/atomic.c

# Hare's transport, driven by a real client over a real socket. An HTTP parser
# is where "looks right" and "is right" part company: every browser sends the
# well-formed case, and only the interesting failures send anything else.
check-httpd: build-native/httpd-check
	@./build-native/httpd-check

build-native/httpd-check: tools/httpd-check.c src/httpd.c src/httpd.h src/xfer.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-unused-parameter -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/httpd-check.c src/httpd.c

# Hare's path safety: can a browser on the LAN climb out of the three roots?
# Every other check in here protects a feature; this one protects the device.
check-xfer: build-native/xfer-check
	@./build-native/xfer-check

# What a menu contains, for a given state. The point of the menu design: a
# screen's build function takes state and produces rows with no renderer and
# no device, so this is answerable here instead of by looking at a handheld.
# Every menu defect this screen has had was some form of "nobody noticed the
# list was wrong", and every one of them needed a device to see.
#
# It links the pure halves of the screens and NOT SDL. If it ever needs SDL to
# link, the menu design has failed - reopen it rather than adding the flag.
check-menus: build-native/menu-check
	@./build-native/menu-check

# Opt-in renderer check. Requires SDL's offscreen backend and Python Pillow.
check-theme-render: native
	python3 -B tools/theme-render-check.py build-native/tortos

# Where sound goes, given a cable, a headset and a setting. Eight combinations
# and a five-line rule, which is exactly the kind of thing that is obviously
# right until a headset connects mid-game and it is not.
check-audioout: build-native/audioout-check
	@./build-native/audioout-check

build-native/audioout-check: tools/audioout-check.c src/audioout.c \
                            src/audioout.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/audioout-check.c src/audioout.c

# What MENU > Controls says: every button on exactly one page, and rows short
# enough to sit still. The page is the device's own copy of the controls list,
# so what it omits is invisible until somebody goes looking for a button.
# ChaOS: Button Mapping's tables
# ChaOS: the pixel names' letters and layout (src/pixfont.c)
check-pixfont: build-native/pixfont-check
	@./build-native/pixfont-check

build-native/pixfont-check: tools/pixfont-check.c src/pixfont.c src/pixfont.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -O1 -g -o $@ tools/pixfont-check.c src/pixfont.c

# ChaOS: screenshots, per game (src/shots.c)
# ChaOS: the ChaOS menu's every page, in both Game List Views and every UI
# Direction, built and keyed by the launcher itself: a key must land on the
# row drawn (2.7.0's Shelves page didn't). Needs the native build; an empty
# card in a scratch folder.
check-menu-keys: native
	@t=$$(mktemp -d) && mkdir -p $$t/root $$t/roms $$t/card $$t/ud && cp config/systems.cfg $$t/root/ && \
	TORTOS_ROOT=$$t/root TORTOS_ROMS=$$t/roms TORTOS_CARD=$$t/card TORTOS_USERDATA=$$t/ud \
	TORTOS_SHARED=$$t/root TORTOS_FONT=res/fonts/menu.ttf SDL_VIDEODRIVER=offscreen \
	./build-native/tortos --shot $$t/x.png --menu-ids 2>/dev/null > $$t/out; r=$$?; \
	grep -c "ok " $$t/out | sed 's/^/menu keys: pages checked: /'; grep FAIL $$t/out; rm -rf $$t; \
	if [ $$r -ne 0 ]; then echo "menu keys: FAILED" >&2; exit 1; fi; echo "ok: every key lands on its row"

check-shots: build-native/shots-check
	@./build-native/shots-check

build-native/shots-check: tools/shots-check.c src/shots.c src/shots.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/shots-check.c src/shots.c

check-remap: build-native/remap-check
	@./build-native/remap-check

build-native/remap-check: tools/remap-check.c src/remap.c src/remap.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/remap-check.c src/remap.c

check-controls: build-native/controls-check
	@./build-native/controls-check

build-native/controls-check: tools/controls-check.c src/controls.c \
                            src/controls.h src/menu.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/controls-check.c src/controls.c

build-native/menu-check: tools/menu-check.c src/wifi_menu.c src/wifi.c \
                        src/sys_menu.c src/menu.c src/game_menu.c \
                        src/audioout.c src/wifi_menu.h src/sys_menu.h \
                        src/game_menu.h src/menu.h src/audioout.h \
                        src/look.c src/look.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g -o $@ \
	      tools/menu-check.c src/wifi_menu.c src/wifi.c src/sys_menu.c \
	      src/menu.c src/game_menu.c src/audioout.c src/look.c -lm

build-native/xfer-check: tools/xfer-check.c src/xfer.c src/xfer.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/xfer-check.c src/xfer.c

# Auto Off's clock. It has broken five times, once in this arithmetic and four
# times in wiring; this covers the arithmetic, and `grep -n idle_due src/main.c`
# covers the wiring by listing every screen that honors it.
check-idle: build-native/idle-check
	@./build-native/idle-check

build-native/idle-check: tools/idle-check.c src/idle.c src/idle.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/idle-check.c src/idle.c

# Date & Time: each row moving only itself, the 12-hour words, and the zone
# list running west to east - see tools/clock-check.c.
check-clock: build-native/clock-check
	@./build-native/clock-check

build-native/clock-check: tools/clock-check.c src/clock.c src/clock.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/clock-check.c src/clock.c

# ChaOS: multi-disc games found and made playlists, on a card made in /tmp;
# see src/discset.h.
check-discset: build-native/discset-check
	@./build-native/discset-check

build-native/discset-check: tools/discset-check.c src/discset.c src/discset.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -g -Isrc -o $@ tools/discset-check.c src/discset.c

# ChaOS: itch.io's download pages read and a game's file chosen, from pages in
# itch.io's format (tools/fixtures/itch); no network - see src/itchdl.h.
check-itchdl: build-native/itchdl-check
	@./build-native/itchdl-check

build-native/itchdl-check: tools/itchdl-check.c src/itchdl.c src/itchdl.h src/net.c src/rajson.c \
                           src/urlenc.c FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -g -DTORTOS_VERSION='"check"' \
	      -DCHAOS_VERSION='"check"' -Isrc -o $@ tools/itchdl-check.c src/itchdl.c src/net.c \
	      src/rajson.c src/urlenc.c

# ChaOS: itch.io's feeds read, titles matched and the card's list kept, from a
# feed page itch.io served (tools/fixtures/itch); no network - see src/itch.h.
check-itch: build-native/itch-check
	@./build-native/itch-check

build-native/itch-check: tools/itch-check.c src/itch.c src/itch.h src/artscrape.c src/net.c build-native/7z.o \
                         src/urlenc.c FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -g -DTORTOS_VERSION='"check"' \
	      -DCHAOS_VERSION='"check"' -Isrc -o $@ tools/itch-check.c src/itch.c src/artscrape.c build-native/7z.o \
	      src/net.c src/urlenc.c

# ChaOS: Get Homebrew's catalogue (src/hbcat.h): its view, a game's page,
# content warnings; no network.
check-hbcat: build-native/hbcat-check
	@./build-native/hbcat-check

build-native/hbcat-check: tools/hbcat-check.c src/hbcat.c src/hbcat.h src/itch.c src/rajson.c \
                          src/artscrape.c src/net.c src/urlenc.c FORCE build-native/7z.o
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -g -DTORTOS_VERSION='"check"' \
	      -DCHAOS_VERSION='"check"' -Isrc -o $@ tools/hbcat-check.c src/hbcat.c src/itch.c \
	      src/rajson.c src/artscrape.c src/net.c src/urlenc.c build-native/7z.o

# ChaOS: ports (src/ports.h): the Ports shelf's scan, the scripts refused,
# and PortMaster fetched from a file:// zip and put in place; no network.
check-ports: build-native/ports-check
	@./build-native/ports-check

build-native/ports-check: tools/ports-check.c src/ports.c src/ports.h src/library.c src/pico8.c src/net.c \
                          src/urlenc.c FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -g -DTORTOS_VERSION='"check"' \
	      -DCHAOS_VERSION='"check"' -Isrc -o $@ tools/ports-check.c src/ports.c src/library.c src/pico8.c \
	      src/net.c src/urlenc.c

# ChaOS: PortMaster's catalog (src/pmcat.h): a small one of its own, and
# PMCAT_JSON=/path/to/ports.json for the real one
check-pmcat: build-native/pmcat-check
	@./build-native/pmcat-check $(PMCAT_JSON)

build-native/pmcat-check: tools/pmcat-check.c src/pmcat.c src/pmcat.h src/rajson.c FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -g -Isrc -o $@ tools/pmcat-check.c \
	      src/pmcat.c src/rajson.c

# ChaOS: what a port's programs need that the device hasn't (src/libpack.h)
check-libpack: build-native/libpack-check
	@LIBPACK_PORT=$(LIBPACK_PORT) LIBPACK_HAVE=$(LIBPACK_HAVE) ./build-native/libpack-check

build-native/libpack-check: tools/libpack-check.c src/libpack.c src/libpack.h src/rajson.c FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -g -Isrc -o $@ tools/libpack-check.c \
	      src/libpack.c src/rajson.c

# ChaOS: RomM (src/romm.h) against a stand-in server (tools/romm-mock.py)
check-overscan:
	@mkdir -p build-native
	@$(CC) -std=gnu11 -Wall -Wextra -O1 -Isrc -o build-native/overscan-check tools/overscan-check.c src/overscan.c
	@./build-native/overscan-check

# ChaOS: PICO-8 (src/pico8.h): the folder's files judged, a download's zip
# taken apart, and its carts on the shelf
# ChaOS: Syncthing (src/syncthing.h): its REST answers read and its folders
# written. STH_LIVE=<x86 syncthing> build-native/syncthing-check also runs two
# real ones paired and syncing, by hand.
build-native/syncthing-check: tools/syncthing-check.c src/syncthing.c src/syncthing.h src/rajson.c \
                              src/net.c src/urlenc.c tools/tortos-update/sha256.c FORCE
	@mkdir -p build-native
	@$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -g -DTORTOS_VERSION='"check"' \
	      -DCHAOS_VERSION='"check"' -Isrc -o $@ tools/syncthing-check.c src/syncthing.c src/rajson.c \
	      src/net.c src/urlenc.c tools/tortos-update/sha256.c

check-syncthing: build-native/syncthing-check
	@./build-native/syncthing-check

# ChaOS: Game Boy games into their folders (src/gbsort.h)
check-gbsort: build-native/7z.o
	@mkdir -p build-native
	@$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -Isrc -o build-native/gbsort-check tools/gbsort-check.c src/gbsort.c src/gamecore.c build-native/7z.o -lz
	@./build-native/gbsort-check

# ChaOS: one game's core options (src/gamecore.h)
check-gamecore: build-native/7z.o
	@mkdir -p build-native
	@$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -Isrc -o build-native/gamecore-check tools/gamecore-check.c src/gamecore.c build-native/7z.o -lz
	@./build-native/gamecore-check

check-pico8:
	@mkdir -p build-native
	@$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -Isrc -o build-native/pico8-check tools/pico8-check.c src/pico8.c src/library.c
	@./build-native/pico8-check

check-cheats: build-native/cheats-check
	@./build-native/cheats-check

build-native/cheats-check: tools/cheats-check.c src/cheats.c src/cheats.h src/artscrape.c src/net.c src/urlenc.c FORCE build-native/7z.o
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g -Isrc \
	      -DTORTOS_VERSION='"check"' -DCHAOS_VERSION='"check"' \
	      -o $@ tools/cheats-check.c src/cheats.c src/artscrape.c src/net.c src/urlenc.c build-native/7z.o

check-romm: build-native/romm-check
	@./build-native/romm-check

build-native/romm-check: tools/romm-check.c src/romm.c src/romm.h src/net.c src/urlenc.c src/rajson.c \
                         tools/romm-mock.py FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -g -DCHAOS_VERSION='"check"' -Isrc -o $@ \
	      tools/romm-check.c src/romm.c src/net.c src/urlenc.c src/rajson.c

# ChaOS: a game's cover from ChaOS Transfer's page (src/cover.c), on a card
# in /tmp; CHAOS_NET_CHECKS=1 make check-cover follows real links too.
check-cover: build-native/cover-check
	@./build-native/cover-check

build-native/cover-check: tools/cover-check.c src/cover.c src/cover.h src/net.c FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -O1 -g -DTORTOS_VERSION='"check"' \
	      -DCHAOS_VERSION='"check"' -Isrc $$(pkg-config --cflags SDL2_image) -o $@ \
	      tools/cover-check.c src/cover.c src/net.c $$(pkg-config --libs SDL2_image)

# The device's title matcher against the host tool's. A drift here does not
# fail, it just finds fewer games - see tools/artscrape-check.c.
check-artscrape: build-native/artscrape-check
	@ART_SCORING=1 ./build-native/artscrape-check
	@python3 tools/artscrape-check.py

build-native/artscrape-check: tools/artscrape-check.c src/artscrape.c src/artscrape.h src/urlenc.c build-native/7z.o
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g -Isrc \
	      -DTORTOS_VERSION='"check"' \
	      -o $@ tools/artscrape-check.c src/artscrape.c src/net.c src/urlenc.c build-native/7z.o

# Replace fetches over a cover rather than deleting it first. The real scraper
# against a stubbed network, so a hit and a miss are both pinned with no device
# and no download - see tools/artrun-check.c.
check-artrun: build-native/artrun-check
	@./build-native/artrun-check

build-native/artrun-check: tools/artrun-check.c src/artscrape.c src/artscrape.h src/urlenc.c FORCE build-native/7z.o
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g -Isrc -DSS_BUSY_WAIT=0 -DART_QUIET \
	      -o $@ tools/artrun-check.c src/artscrape.c src/urlenc.c build-native/7z.o

# The two hashers - one C for the device, one Python for the host tools - over
# every ROM in the library. A wrong rule does not crash; it produces a hash RA
# has never seen, which is indistinguishable from a game RA does not know.
check-rahash: build-native/rahash-check
	@python3 tools/rahash-check.py

# ChaOS: libchdr, for a .chd's hash (src/rahash_disc.c), built once
# ChaOS: .7z ROMs, read as a .zip is (lib/7z)
check-sevenz: build-native/7z.o
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -O1 -Ilib/7z -o build-native/sevenz-check tools/sevenz-check.c build-native/7z.o -lz
	@build-native/sevenz-check

# ChaOS: LaunchBox's pages read for box art (src/lbox.h), against saved copies
check-lbox:
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -O1 -Isrc -o build-native/lbox-check tools/lbox-check.c src/lbox.c
	@build-native/lbox-check

# ChaOS: 7-Zip's C decoder, for .7z ROMs (lib/7z/sevenz.h)
build-native/7z.o: lib/7z/chaos_7z.c lib/7z/sevenz.h
	@mkdir -p build-native
	$(CC) -c -O2 -w -o $@ $<

build-native/chd.o: lib/libchdr/chaos_chd.c
	@mkdir -p build-native
	$(CC) -c -O2 -w -DCHDR_SYSTEM_ZLIB -Ilib/libchdr/include -o $@ $<

build-native/rahash-check: tools/rahash-check.c src/rahash.c src/rahash_disc.c src/rahash.h build-native/chd.o build-native/7z.o FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/rahash-check.c src/rahash.c src/rahash_disc.c build-native/chd.o build-native/7z.o -lz

# The two set converters - one C on the device, one Python in the bulk tool -
# over real RetroAchievements responses. Needs credentials and a network;
# skips cleanly without them.
check-raset: build-native/raset-check
	@python3 tools/raset-check.py

build-native/raset-check: tools/raset-check.c src/rafetch.c src/rajson.c src/rahash.c src/rahash_disc.c src/net.c src/atomic.c src/db.c build-native/chd.o build-native/7z.o FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g -DTORTOS_VERSION='"check"' \
	      -o $@ tools/raset-check.c src/rafetch.c src/rajson.c src/rahash.c src/rahash_disc.c src/net.c src/atomic.c src/db.c build-native/chd.o build-native/7z.o -lsqlite3 -lz

# Whether this build can reach ScreenScraper, and whether an account survives
# a restart. The live half needs a network and .screenscraper.env, and skips
# cleanly without them - the same bargain check-raset makes.
check-ss: build-native/ss-check
	@./build-native/ss-check

build-native/ss-check: tools/ss-check.c src/ss.c src/ss.h src/ssfetch.c src/ssfetch.h src/db.c src/net.c src/urlenc.c src/rajson.c FORCE
	@mkdir -p build-native
	@$(MAKE) -f mk/native.mk creds
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g -Ibuild-native \
	      -DTORTOS_VERSION='"check"' \
	      -o $@ tools/ss-check.c src/ss.c src/ssfetch.c src/db.c src/net.c src/urlenc.c src/rajson.c -lsqlite3

# Host build of the launcher, for working on how the shelf looks.
native:
	$(MAKE) -f mk/native.mk VERSION=$(VERSION)

# The libretro cores TortOS redistributes, hash-pinned, from scutes
# (github.com/ericreinsmidt/scutes). Needed once, before the first payload. No
# runtime libraries: the cores need only what the device's firmware already has.
vendor:
	./mk/fetch-vendor.sh

# Assets in res/ are committed ready to ship; nothing needs generating to build.
#
# The boot animation still has a generator. The system cards no longer do: they
# are drawn by hand, gencards.py could not reproduce any of the nine, and its
# only remaining effect would have been to overwrite three of them. Their accent
# rule is kept in step with config/systems.cfg by tools/recolor-cards.py.
boot:
	python3 tools/genboot.py

# ChaOS's boot (plastron's splash frames) and the shutdown's squares
chaosboot:
	python3 tools/genchaosmotion.py

# Fourteen config files became two databases, so properties that used to be
# obvious from looking at a text file now need asserting - chiefly that a
# shipped default never overwrites a choice, which is a bug this project
# already shipped once.
check-db: build-native/db-check
	@./build-native/db-check

build-native/db-check: tools/db-check.c src/db.c src/db.h src/atomic.c FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/db-check.c src/db.c src/atomic.c -lsqlite3

# Play time. The assertion that earns this its place is that a LAUNCH writes
# nothing: that is a claim about a path nobody watches, and it stops being true
# one reasonable-looking write at a time.
check-stats: build-native/stats-check
	@./build-native/stats-check

build-native/stats-check: tools/stats-check.c src/stats.c src/stats.h src/db.c src/atomic.c FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/stats-check.c src/stats.c src/db.c src/atomic.c -lsqlite3

# What order a shelf ends up in. Two of the four orders read the session rows,
# so this links stats and the database - but not library.c: game_entry is a
# struct in the header and nothing here scans a directory.
check-sort: build-native/sort-check
	@./build-native/sort-check

build-native/sort-check: tools/sort-check.c src/sort.h src/library.h src/stats.c \
                         src/stats.h src/db.c src/atomic.c FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/sort-check.c src/stats.c src/db.c src/atomic.c -lsqlite3

# Bluetooth. A device NAME is arbitrary bytes chosen by whoever owns the
# headset, arriving over the air into a process running as root; an ADDRESS is
# the one value handed back to bluetoothctl. This checks the boundary between
# them.
check-bt: build-native/bt-check
	@./build-native/bt-check

build-native/bt-check: tools/bt-check.c src/bt.c src/bt.h src/bt_menu.c src/bt_menu.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/bt-check.c src/bt.c src/bt_menu.c

# Muse's view of the Music folder: the two shapes it reads, the litter a Mac
# leaves beside every track, and where an album's cover is kept.
check-muselib: build-native/muselib-check
	@./build-native/muselib-check

build-native/muselib-check: tools/muselib-check.c src/muselib.c src/muselib.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/muselib-check.c src/muselib.c

# The logs pack: names and Bluetooth addresses masked, and a whole pack
# unpacked with the same tar and read back.
check-logpack: build-native/logpack-check
	@./build-native/logpack-check

build-native/logpack-check: tools/logpack-check.c src/logpack.c src/logpack.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/logpack-check.c src/logpack.c

# The play modes: the last track, the first, a shuffle running out, a track
# that will not open, and a mode changed under a playing track.
check-musequeue: build-native/musequeue-check
	@./build-native/musequeue-check

build-native/musequeue-check: tools/musequeue-check.c src/musequeue.c src/musequeue.h FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/musequeue-check.c src/musequeue.c

# Album covers from MusicBrainz: the rule that picks the record, against what
# MusicBrainz said about the first card's albums, and a run on stubbed network.
check-museart: build-native/museart-check
	@./build-native/museart-check

build-native/museart-check: tools/museart-check.c src/museart.c src/museart.h \
                            src/urlenc.c src/rajson.c tools/fixtures/musicbrainz/*.json FORCE
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -D_GNU_SOURCE -O1 -g \
	      -o $@ tools/museart-check.c src/museart.c src/urlenc.c src/rajson.c

# src/main.c hand-keeps a copy of the mark that C cannot import from
# tools/markdef.py. Run it before a release, for the same reason payload.sh
# refuses a card whose systems.cfg names cores vendor/ does not have: the
# failure is silent otherwise, and it ships.
checkmark:
	python3 tools/checkmark.py

clean:
	rm -rf build build-native out

.PHONY: check-system-status
check-system-status:
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Werror -o build-native/system-status-check tools/system-status-check.c src/system_status.c
	@./build-native/system-status-check

.PHONY: check-developer-tools
check-developer-tools:
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Werror -o build-native/developer-tools-check tools/developer-tools-check.c src/developer_tools.c
	@./build-native/developer-tools-check

.PHONY: check-ssh-keys
check-ssh-keys:
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Werror -o build-native/ssh-keys-check tools/ssh-keys-check.c src/ssh_keys.c tools/tortos-update/sha256.c
	@./build-native/ssh-keys-check

.PHONY: check-activity-lock
check-activity-lock:
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Werror -o build-native/activity-lock-check tools/activity-lock-check.c src/activity_lock.c src/atomic.c tools/tortos-update/sha256.c
	@./build-native/activity-lock-check

.PHONY: check-activity-game
check-activity-game:
	@mkdir -p build-native
	$(CC) -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -Werror -o build-native/activity-game-check tools/activity-game-check.c src/game_menu.c
	@./build-native/activity-game-check

.PHONY: check-pocket-lock
check-pocket-lock:
	@mkdir -p build-native
	$(CC) -std=c11 -Wall -Wextra -Werror -o build-native/pocket-lock-check tools/pocket-lock-check.c
	@./build-native/pocket-lock-check
