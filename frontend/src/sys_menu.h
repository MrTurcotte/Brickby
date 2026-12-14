/* The two menus behind the MENU button, as rows rather than as pixels.
 *
 * MENU has two menus behind it, chosen by where it was pressed. From the
 * systems row it is about the firmware. From inside a system it is about THAT
 * system, because a menu that repeated the firmware's settings while a shelf
 * of NES games sat behind it would be answering a question nobody asked.
 *
 * Split out of main.c so that what these menus CONTAIN can be checked on a
 * build machine. Nothing here may include SDL: tools/menu-check.c links this
 * file without it, and that is the whole point.
 *
 * The caller reads the device and fills a sys_ui; this file turns that into
 * rows. Wi-Fi state in particular is asked for by the caller because asking
 * costs a fork - see menu_wifi in main.c - and this file must not care. */
#ifndef SYS_MENU_H
#define SYS_MENU_H

#include <stdbool.h>
#include <stddef.h>

#include "bt.h"

#include "menu.h"
#include "config.h"
#include "wifi.h"
#include "audioout.h"

/* The TortOS menu, in the order it is read.
 *
 * Play Time leads because it is the only row here anyone opens twice. Wi-Fi,
 * Bluetooth and Audio Output are setup: you use them when something is wrong
 * or new, and then never again. A menu ordered by what a device needs on its
 * first day puts the thing you actually come back to five rows down. */
/* Controls and About are the two rows you only read, so they sit together at
 * the end, after everything that changes something. */
/* Date & Time is setup too, so it ends that group: on the Pixel 2, which has
 * no network to take the time from, it is the first thing to set. */
/* Audio Channels directly under Audio Output: the two together are how the
 * sound reaches you, where it goes and which ears hear what. */
typedef enum {
	PM_STATS, PM_XFER,
	/* ChaOS: two pages of their own, as Appearance is: Wi-Fi & Bluetooth
	 * (net_page), and System Settings (sys_page) - the sound, the clock, the
	 * status line's clock and battery, Auto Off */
	PM_NETPAGE, PM_WIFI, PM_BT,
	PM_SYSPAGE, PM_AUDIO, PM_CHANNELS, PM_NIGHT, PM_CLOCK, PM_SHOWCLOCK, PM_SHOWBATT, PM_SHOWLINKS, PM_BATTWARN,
	PM_SLEEP,
#ifdef BRICK_NATIVE_UPDATER
	PM_UPDATES,
#endif
	PM_APPEARANCE, PM_THEME, PM_DIR, PM_SPEED, PM_COLOR,
	/* ChaOS: Shelves, a page of its own under Appearance: how a shelf of games
	 * shows, and which shelves there are and in what order */
	PM_SHELVES, PM_LISTVIEW, PM_SHELF_NAME,
	/* ChaOS: which of the shelves that aren't consoles are on the systems row */
	PM_SHELF_FAV, PM_RECENT, PM_SHELF_MUSE, PM_SHELF_ORDER, PM_SHELF_ARRANGE,
	PM_SCRAPE, PM_ACHIEVEMENTS, PM_SS,
	/* ChaOS: PortMaster's ports, browsed and installed (src/pmcat.h) */
	PM_PORTS,
	/* ChaOS: ROM Management, a page of its own (rom_page) for the ways games
	 * and saves come and go: RomM, a self-hosted game library (src/romm.h),
	 * and Syncthing, folders kept the same across devices (src/sync.h), and
	 * Sort Game Boy Games (src/gbsort.h), and Get Homebrew, games from
	 * itch.io (src/itchdl.h) */
	PM_ROMMGMT, PM_ROMM, PM_HOMEBREW, PM_SYNC, PM_GBSORT, PM_DISCSETS,
	PM_DEVTOOLS, PM_CONTROLS, PM_ABOUT, PM_ROWS
} pm_row;

/* The system menu. Games and Core carry real values rather than invented ones,
 * because a placeholder that lies about the machine it is describing is worse
 * than no row. The rest name capabilities that already exist on the emulator
 * side - Diatom has per-system display modes and core-supplied button labels -
 * so these are hooks waiting to be wired, not wishes. */
typedef enum {
	SM_GAMES, SM_CORE, SM_SORT,
	/* ChaOS: how the console's games fill the screen (Integer, Aspect or
	 * Stretch), its shader, which opens its settings, and its overlay.
	 * Shader is left out for a console with no shader made for it. */
	SM_DISPLAY, SM_FILTER, SM_CC, SM_SHADER, SM_OVERLAY,
	/* ChaOS: Crop Overscan (overscan.h), only where the emulator can */
	SM_OVERSCAN,
	/* ChaOS: what each of the Brick's buttons presses (src/remap.h), and
	 * whether F1 can step the game back */
	SM_BUTTONS, SM_REWIND, SM_BOXART, SM_RESCAN, SM_ROWS
} sm_row;

/* What the Favorites shelf's menu is, which is two of those rows.
 *
 * Favorites is not a system: build_favorites_shelf memsets one and fills in a
 * name, a tag, a card and an accent, leaving no core, no folder and no
 * extensions. Four of the six rows have nothing to work with - Core is blank,
 * Box Art and Rescan have no folder to scrape or sweep, and Display Mode is
 * worse than blank, because launch() resolves a game's CORE through its owner
 * and its display mode through the shelf it was started from. Setting one here
 * would give a game a different aspect depending on which shelf launched it.
 *
 * Games and Sort By are both true of a shelf of favorites, so those are what
 * it gets. Eric's call, 2026-09-17. */
#define SM_FAV_ROWS 2

/* What Muse's shelf menu is: how many albums, Show - music or audiobooks,
 * the two kinds its one shelf holds - Sort By - by artist or by album, its own
 * two orders, where a console's shelf has four - Album Art to fetch covers for
 * the albums that have none or only a small one, and Rescan Folder for music
 * copied onto the card while the Brick was on. Muse has no core, no ROM folder
 * and no display mode. Album order was Eric's, 2026-09-19; Show, 2026-09-27.
 *
 * On books the count is Books, Sort By is by author or title, and Album Art is
 * not there: MusicBrainz knows records. Show is there only when the card has
 * both kinds, since with one there is nothing to choose between. So the rows
 * move, and which one is where is sys_menu_muse_rows's to say.
 *
 * Pocket Lock is the pocket lock, the way to find it without knowing
 * L3+R3 held: live while music plays, and saying so when it does not. */
typedef enum { SMM_COUNT, SMM_SHOW, SMM_SORT, SMM_LOCK, SMM_ACTIVITY, SMM_ART, SMM_RESCAN } sm_muse_row;
#define SM_MUSE_ROWS 7

/* Muse's rows in order, for the kind its shelf shows and whether the card has
 * both. Returns how many. The build and the key handler both ask this, so the
 * two cannot disagree about what row 2 is. */
int sys_menu_muse_rows(bool books, bool both, bool no_wifi, sm_muse_row *out);

#define MENU_MAX_ROWS 43

/* The array every caller declares must hold every row a build can produce, and
 * on 2026-09-16 it stopped: PM_ROWS went to 13 against a cap of 12 when the
 * ScreenScraper row landed, so sys_menu_build wrote one past the end of the
 * caller's stack array. The launcher aborted on its first frame and
 * tools/menu-check.c passed, because it overflows identically and nothing
 * there was watching that memory.
 *
 * A number that has to be kept in step with an enum, by hand, in another file.
 * Now it is the compiler's job.
 *
 * _Static_assert and not #if: PM_ROWS is an enum constant, and the
 * preprocessor reads an identifier it does not know as 0 - so `#if
 * MENU_MAX_ROWS < PM_ROWS` is `13 < 0`, false forever, a guard that compiles
 * and protects nothing. Written that way first, and only caught by putting the
 * cap back to 12 and watching the build succeed. */
_Static_assert(MENU_MAX_ROWS >= PM_ROWS, "MENU_MAX_ROWS < PM_ROWS");
_Static_assert(MENU_MAX_ROWS >= SM_ROWS, "MENU_MAX_ROWS < SM_ROWS");

/* The file server's two names, one per way the files travel: over the air,
 * Over The Hare; over the USB cable (the GKD Pixel 2), Down To The Wire.
 * Eric's, 2026-10-05. Only what people see takes the cable name; the code
 * and the server stay the hare's, one for both. */
/* ChaOS: one name, over Wi-Fi and over the cable alike. */
#define XFER_NAME_WIFI  "Brickby Transfer"
#define XFER_NAME_CABLE "Brickby Wire"

/* Where the built rows' text lives. A row holds pointers, not copies, so the
 * strings a build formats have to outlive the build; the caller owns this and
 * keeps it alive as long as it keeps the rows. */
typedef struct { char a[24], b[CFG_STR], c[16], d[40]; } menu_bufs;

/* Everything either menu needs to know about the device, gathered by the
 * caller. A struct rather than a dozen arguments so that adding a fact to a
 * row does not change every call site, and so a check can state a device's
 * whole situation in one initializer. */
typedef struct {
	#ifdef BRICK_NATIVE_UPDATER
	bool updates_available;
#endif
	bool games;              /* the system menu, rather than TortOS's own */
	bool fav;                /* and that shelf is Favorites; see SM_FAV_ROWS */
	bool muse;               /* or Muse's; see SM_MUSE_ROWS */
	bool muse_books;         /* and it shows books rather than music */
	bool muse_both;          /* and the card has both kinds */
	bool muse_playing;       /* and music is playing, so it can lock */
	bool muse_activity;      /* active queue, not over a game */

	/* What the device HAS, rather than what state it is in. A radio that is
	 * merely off keeps its rows, saying "needs Wi-Fi", because turning it on
	 * is the fix; a device with no radio at all loses them, because nothing
	 * is. False means present, so a caller or a check that says nothing about
	 * it gets the Brick. */
	bool        no_wifi;
	bool        no_bt;
	/* Files move over the USB cable rather than Wi-Fi (plat_cable_link), so
	 * the transfer row stays without a radio, under its cable name. */
	bool        cable_xfer;
	bool        devtools_have; /* installed Brickby SSH service */

	wifi_state  wifi;        /* already cached by the caller; see menu_wifi */
	const char *ssid;        /* the network's name when connected, else NULL */

	/* The TortOS menu */
	bool        ra_in;
	const char *ra_name;     /* only read when ra_in */
	/* The ScreenScraper account, which needs one more fact than the
	 * RetroAchievements one: whether this build can reach them at all. The
	 * developer key comes from the environment at build time and a build
	 * without it cannot sign anybody in, so the row has three states rather
	 * than two - see src/ss.h. */
	bool        ss_have;     /* this build carries a developer key */
	bool        pm_have;     /* ChaOS: PortMaster is installed (Get PortMaster goes) */
	const char *romm;        /* ChaOS: RomM's row's value: who, or "sign in" */
	bool        ss_in;
	const char *ss_name;     /* only read when ss_in */
	const char *cards;       /* the showing card set's name, from CARD_SETS */
	const char *cards_dir;   /* which way the shelves run, from CARD_DIRS */
	bool native_theme;       /* Brickby List owns its direction */
	bool graphical_theme;    /* Brickby graphical themes have fixed palettes */
	/* ChaOS Pixel Names' Transition Speed for that direction; NULL for no
	 * row, with any other theme */
	const char *name_speed;
	/* ChaOS: Game List View, Normal or List; NULL for no row (Cubic, which
	 * never opens a list) */
	const char *list_view;
	/* ChaOS: the shelves that aren't consoles, each "On" or "Off" on the
	 * systems row (Appearance); Muse still opens on SELECT when it's off */
	const char *fav_shelf;
	const char *recent;
	const char *muse_shelf;
	const char *shelf_order;   /* ChaOS: Shelf Order's value */
	const char *shelf_name;    /* ChaOS: Show Shelf Name, "On" or "Off" */
	const char *night;       /* ChaOS: night volume, "On" or "Off" */
	bool        night_ok;    /* the device has a night ladder to offer */
	/* ChaOS: the Appearance page, not the menu. It holds the look rows and
	 * the menu holds Appearance in their place; the row list and the key
	 * mapping read this the same way, so they cannot disagree. */
	bool        appearance;
	bool        shelf_page;    /* ChaOS: the Shelves page */
	/* ChaOS: the ROM Management page, as appearance is the Appearance one */
	bool        rom_page;
	/* ChaOS: the Wi-Fi & Bluetooth page, and the System Settings page */
	bool        net_page;
	bool        sys_page;
	const char *show_clock;  /* ChaOS: the status line's clock, "On" or "Off" */
	const char *show_links;  /* Brickby: pause / requested status connectivity */
	const char *show_batt;   /* ChaOS: its battery, "Icon", "Percent", "Both", "Off" */
	const char *sync;        /* ChaOS: Syncthing's state, sync_row_value */
	const char *menu_color;  /* ChaOS: the menus' accent's name, from theme.h */

	bool        rewind;      /* ChaOS: this console keeps states to rewind to */
	const char *overscan;    /* ChaOS: Crop Overscan's choice, NULL for no row */
	/* ChaOS: a shelf whose games run outside the emulator (PICO-8): none
	 * of its rows about the picture, the buttons, rewind or box art */
	bool        native;
	int         auto_off;    /* seconds, 0 for off */
	const char *clock;       /* the local date and time, "Oct 3, 6:12 AM" */
	/* Where sound goes: the policy the player set, and where it actually ends
	 * up under that policy. Both, because the row has to name a place - "Auto"
	 * on its own is a rule, not somewhere you can hear. */
	aout_policy audio_policy;
	aout_dest   audio_dest;
	/* Which ears hear what, as chosen. The row names the choice, not what a
	 * speaker makes of it: "mono left" stays mono left with the cable out. */
	aout_channels audio_channels;

	/* Bluetooth stack state and optional connected headset name. */
	bt_state bluetooth;
	const char *bt_name;

	/* The system menu */
	const char *sys_name;
	const char *sys_core;
	int         game_count;
	/* ChaOS. The shader's state, "On" or "Off", or NULL for a console with
	 * no shader made for it, which then has no Shader row. The overlay's
	 * name, or NULL for none. */
	const char *shader;
	const char *interpolation;
	const char *color_correction; /* NULL for unsupported systems */
	const char *overlay;
	const char *dmode;      /* ChaOS: Display Mode's label, "Integer" */
	bool no_overlays;       /* ChaOS: none fits the Display Mode: Overlay dims */
	/* The label of the shelf's sort order. A label rather than an index: this
	 * file must not know the table, or a check that links it would have to
	 * link the table too. */
	const char *sort;
} sys_ui;

/* The TortOS menu's rows and the system menu's, in order, for what the device
 * has - see no_wifi in sys_ui. Return how many. The build and the key handler
 * both ask, so the two cannot disagree about what row 3 is, the same reason
 * sys_menu_muse_rows exists. */
int sys_menu_tortos_rows(const sys_ui *u, pm_row *out);
int sys_menu_system_rows(const sys_ui *u, sm_row *out);

/* Seconds to the label a row shows. Pure, and here rather than in main.c so
 * the check can hold it to "never", "30s" and "2m" without a device. */
void sys_menu_auto_off_label(int seconds, char *out, size_t n);

/* Build whichever menu u->games calls for. Returns the row count, so the input
 * loop never needs to know which of the two it is driving. */
int sys_menu_build(const sys_ui *u, menu_row *out, menu_bufs *b,
                   const char **heading);

#endif
