/* What the two MENU-button menus contain. See src/sys_menu.h for why this is
 * a file of its own.
 *
 * No SDL, no device reads, no forks. Everything this needs arrives in sys_ui. */
#include <stdio.h>

#include "sys_menu.h"
#include "brickby_brand.h"

#include <string.h>

void sys_menu_auto_off_label(int seconds, char *out, size_t n)
{
	if (seconds <= 0)      snprintf(out, n, "never");
	else if (seconds < 60) snprintf(out, n, "%ds", seconds);
	else                   snprintf(out, n, "%dm", seconds / 60);
}

/* Three rows say the same thing when the radio is down, and they say it in
 * the value column rather than by vanishing: a row that disappears when it
 * cannot be used teaches nobody why. */
#define NEEDS_WIFI(on) ((on) ? NULL : "needs Wi-Fi")

int sys_menu_tortos_rows(const sys_ui *u, pm_row *out)
{
	int n = 0, r;

	for (r = 0; r < PM_ROWS; r++) {
		/* Everything that needs the network, including both sign-ins: an
		 * account nobody can reach is a row that can only fail. Audio Output
		 * stays, since a cable and the speaker are still two places. */
		if (u->no_wifi && (r == PM_WIFI || r == PM_SCRAPE ||
		                   r == PM_ACHIEVEMENTS || r == PM_SS ||
		                   r == PM_PORTS || r == PM_ROMM || r == PM_HOMEBREW || r == PM_SYNC))
			continue;
		/* Unless the files go over a cable, which needs no radio. */
		if (u->no_wifi && !u->cable_xfer && r == PM_XFER) continue;
		if (u->no_bt && r == PM_BT) continue;
#ifdef BRICK_NATIVE_UPDATER
		if (!u->updates_available && r == PM_UPDATES) continue;
#endif
		if (!u->devtools_have && r == PM_DEVTOOLS) continue;
		/* ChaOS: no ScreenScraper row until a build carries its key; Box
		 * Art uses libretro's thumbnails alone, and the menu says nothing of
		 * a service it cannot reach. */
		if (!u->ss_have && r == PM_SS) continue;
		/* ChaOS: Get PortMaster only until it is: then the Ports shelf has
		 * it, with its update and its uninstall */
		if (u->pm_have && r == PM_PORTS) continue;
		/* ChaOS: only with the ChaOS pixel themes, the ones that move */
		if (!u->name_speed && r == PM_SPEED) continue;
		if (u->native_theme && r == PM_DIR) continue;
		if (u->graphical_theme && r == PM_COLOR) continue;
		if (!u->list_view && r == PM_LISTVIEW) continue;
		/* ChaOS: the shelf's name is for the cards; the List says it */
		if (r == PM_SHELF_NAME && (!u->list_view || strcmp(u->list_view, "Normal"))) continue;
		if (!u->night_ok && r == PM_NIGHT) continue;
		/* ChaOS: the Wi-Fi & Bluetooth page only where there is a radio */
		if ((r == PM_NETPAGE || r == PM_SHOWLINKS) && u->no_wifi && u->no_bt) continue;
		/* The look rows live on the Appearance page, the shelf rows on Shelves, and ChaOS's RomM and
		 * Syncthing on the ROM Management page, Wi-Fi and Bluetooth on theirs
		 * and the device's own settings on System Settings; the menu has one
		 * row for each page */
		{
			bool look = r == PM_THEME || r == PM_DIR || r == PM_SPEED || r == PM_COLOR ||
			            r == PM_SHELVES;   /* Shelves opens from Appearance */
			bool shelf = r == PM_LISTVIEW || r == PM_SHELF_NAME || r == PM_SHELF_ORDER ||
			             r == PM_SHELF_ARRANGE || r == PM_SHELF_FAV || r == PM_RECENT ||
			             r == PM_SHELF_MUSE;
			bool roms = r == PM_ROMM || r == PM_HOMEBREW || r == PM_SYNC || r == PM_GBSORT ||
			            r == PM_DISCSETS;
			bool net  = r == PM_WIFI || r == PM_BT;
			bool sys  = r == PM_AUDIO || r == PM_CHANNELS || r == PM_NIGHT ||
			            r == PM_CLOCK || r == PM_SHOWCLOCK || r == PM_SHOWBATT || r == PM_SHOWLINKS || r == PM_BATTWARN ||
#ifdef BRICK_NATIVE_UPDATER
			            r == PM_UPDATES ||
#endif
			            r == PM_SLEEP;
			int page = look ? 1 : roms ? 2 : net ? 3 : sys ? 4 : shelf ? 5 : 0;
			/* Shelves first: it opens from Appearance, which is still open */
			int want = u->shelf_page ? 5 : u->appearance ? 1 : u->rom_page ? 2
			         : u->net_page ? 3 : u->sys_page ? 4 : 0;

			if (page != want) continue;
		}
		out[n++] = (pm_row)r;
	}
	return n;
}

int sys_menu_system_rows(const sys_ui *u, sm_row *out)
{
	int n = 0, r;

	for (r = 0; r < SM_ROWS; r++) {
		if (u->no_wifi && r == SM_BOXART) continue;
		if (!u->shader && r == SM_SHADER) continue;
		if (!u->color_correction && r == SM_CC) continue;
		if (!u->overscan && r == SM_OVERSCAN) continue;
		/* ChaOS: Overlay stays: one is drawn over PICO-8 too (res/pico8) */
		if (u->native && (r == SM_DISPLAY || r == SM_FILTER || r == SM_BUTTONS ||
		                  r == SM_REWIND || r == SM_BOXART))
			continue;
		out[n++] = (sm_row)r;
	}
	return n;
}

int sys_menu_muse_rows(bool books, bool both, bool no_wifi, sm_muse_row *out)
{
	int n = 0;

	out[n++] = SMM_COUNT;
	if (both) out[n++] = SMM_SHOW;
	out[n++] = SMM_SORT;
	out[n++] = SMM_LOCK;
	out[n++] = SMM_ACTIVITY;
	if (!books && !no_wifi) out[n++] = SMM_ART;
	out[n++] = SMM_RESCAN;
	return n;
}

int sys_menu_build(const sys_ui *u, menu_row *out, menu_bufs *b,
                   const char **heading)
{
	bool net = u->wifi == WIFI_CONNECTED;

	if (u->games) {
		snprintf(b->a, sizeof b->a, "%d", u->game_count);
		snprintf(b->b, sizeof b->b, "%s", u->sys_core ? u->sys_core : "");
		*heading = u->sys_name;
		/* A shelf of favorites gets the two rows that are true of it and
		 * nothing else - not even the enum's order, since Core sits between
		 * them and it has none. See SM_FAV_ROWS. */
		if (u->fav) {
			out[0] = (menu_row){ "Games",   b->a,                      false };
			out[1] = (menu_row){ "Sort By", u->sort ? u->sort : "Name", true, .cycles = true,
			                     .hint = "The order of the games on this shelf" };
			return SM_FAV_ROWS;
		}
		if (u->muse) {
			sm_muse_row ids[SM_MUSE_ROWS];
			int k, n = sys_menu_muse_rows(u->muse_books, u->muse_both,
			                              u->no_wifi, ids);

			for (k = 0; k < n; k++)
				switch (ids[k]) {
				case SMM_COUNT:
					out[k] = (menu_row){ u->muse_books ? "Books" : "Albums",
					                     b->a, false };
					break;
				case SMM_SHOW:
					out[k] = (menu_row){ "Show",
					                     u->muse_books ? "Audiobooks" : "Music", true,
					                     .cycles = true, .hint = "Music or audiobooks" };
					break;
				case SMM_SORT:
					out[k] = (menu_row){ "Sort By", u->sort ? u->sort
					                     : u->muse_books ? "Author" : "Artist", true,
					                     .cycles = true, .hint = "The order of the covers on this shelf" };
					break;
				case SMM_LOCK:
					out[k] = (menu_row){ "Pocket Lock",
					                     u->muse_playing ? NULL : "while playing",
					                     u->muse_playing,
					                     .hint = "Screen off; hold the unlock buttons to return" };
					break;
				case SMM_ACTIVITY:
					out[k] = (menu_row){ "Lock Activity",
					                     u->muse_activity ? NULL : "while playing",
					                     u->muse_activity,
					                     .hint = "Keep this album or book until unlocked" };
					break;
				case SMM_ART:
					out[k] = (menu_row){ "Album Art", NEEDS_WIFI(net), net,
					                     .hint = "Download covers for your albums" };
					break;
				case SMM_RESCAN:
					out[k] = (menu_row){ "Rescan Folder", NULL, true,
					                     .hint = "Look for music and books added to the card" };
					break;
				}
			return n;
		}
		menu_row full[SM_ROWS];

		full[SM_GAMES]   = (menu_row){ "Games",         b->a,        false };
		full[SM_CORE]    = (menu_row){ "Core",          b->b,        false };
		full[SM_SORT]    = (menu_row){ "Sort By",
		                              u->sort ? u->sort : "Name", true  };
		full[SM_DISPLAY] = (menu_row){ "Display Mode",
		                              u->dmode ? u->dmode : "Integer", true };
		full[SM_FILTER] = (menu_row){ "Interpolation", u->interpolation ? u->interpolation : "Nearest", true,
			.cycles = true, .hint = "Scaling when the shader is off" };
		full[SM_CC] = (menu_row){ "Color Correction", u->color_correction, true };
		full[SM_SHADER]  = (menu_row){ "Shader",        u->shader,   true, true };
		full[SM_OVERLAY] = (menu_row){ "Overlay",
		                              u->overlay ? u->overlay : "None", true };
		full[SM_OVERSCAN] = (menu_row){ "Crop Overscan",
		                               u->overscan ? u->overscan : "Off", true };
		/* Button Mapping is out until there is something behind it. Diatom
		 * supplies core button labels, so the hook is real - but a dead row
		 * in a menu of live ones is a promise the launcher is not keeping,
		 * and it has sat there unwired longer than it was ever going to be
		 * worth. Put the enum entry back with it when it is built.
		 *
		 * Show went with it on 2026-09-17, and it was the weaker of the two:
		 * Button Mapping at least named something the emulator can do, where
		 * Show read "All games" because that string was written here and
		 * nothing could ever change it. Games and Core are dead rows too and
		 * they stay, because what they report is true - the shelf's count and
		 * the core that will run it. The filter Show promised is on the shelf
		 * already: Y marks a favorite and Favorites is its own shelf. */
		/* ChaOS: built at last - see src/remap.h. Rewind beside it, the
		 * other thing about how a game is played here. */
		full[SM_BUTTONS] = (menu_row){ "Controls", NULL, true, true };
		full[SM_REWIND]  = (menu_row){ "Rewind", u->rewind ? "On" : "Off", true };
		/* Just this system. Needs the network like its counterpart in the
		 * TortOS menu, and says so rather than opening a screen that can only
		 * report the same thing. */
		full[SM_BOXART]  = (menu_row){ "Box Art",       NEEDS_WIFI(net), net, true };
		/* Live now that there is something behind it. It rescans the whole
		 * card rather than this one folder - the work is three directory reads
		 * and the shared parts (hiding a system that emptied, rebuilding
		 * Favorites) have to run anyway - but the folder you are standing in
		 * is the one you came here to refresh, so the name still describes
		 * what you asked for. */
		full[SM_RESCAN]  = (menu_row){ "Rescan Folder", NULL,        true  };
		/* ChaOS: what each row does, under the menu (menu_draw) */
		full[SM_SORT].hint    = "The order of the games on this shelf";
		full[SM_DISPLAY].hint = "How the picture fills the screen";
		full[SM_CC].hint = "Choose correction independently, or follow the shader";
		full[SM_SHADER].hint  = "A screen effect, like a CRT's or a Game Boy's LCD";
		full[SM_OVERLAY].hint = "A frame drawn around the picture";
		full[SM_OVERSCAN].hint = "Trim the edges an old TV hid";
		full[SM_BUTTONS].hint = "What each button does in this console's games";
		full[SM_REWIND].hint  = "Hold F1 to rewind. Costs a little speed";
		full[SM_BOXART].hint  = "Download box art for this console's games";
		full[SM_RESCAN].hint  = "Look for games added to the card";
		/* ChaOS: what left and right do (menu.h): go round the choices, or
		 * flip a switch */
		full[SM_SORT].cycles = full[SM_DISPLAY].cycles = full[SM_OVERLAY].cycles = true;
		full[SM_OVERSCAN].cycles = full[SM_CC].cycles = true;
		/* no overlay fits this Display Mode (Stretch, say): nothing to
		 * choose, and the row says so by being dim */
		if (u->no_overlays) full[SM_OVERLAY].live = full[SM_OVERLAY].cycles = false;
		full[SM_REWIND].toggle = true;
		/* ChaOS: Shader says On or Off and opens its page, where it is
		 * switched: one place for the switch */
		full[SM_SHADER].toggle = false;
		{
			sm_row ids[SM_ROWS];
			int k, n = sys_menu_system_rows(u, ids);

			for (k = 0; k < n; k++) out[k] = full[ids[k]];
			return n;
		}
	}

	menu_row full[PM_ROWS];

	*heading = u->shelf_page ? "Shelves" : u->appearance ? "Appearance"
	         : u->rom_page ? "ROM Management" : u->net_page ? "Wi-Fi & Bluetooth"
	         : u->sys_page ? "System Settings" : BRICKBY_NAME;
	/* The network's name, not its address. A settings row should say what the
	 * setting IS; the address is a fact about the machine and lives on the
	 * About page with the other ones. */
	if (net && u->ssid && u->ssid[0])
		snprintf(b->b, sizeof b->b, "%s", u->ssid);
	else
		snprintf(b->b, sizeof b->b, "%s",
		         u->wifi == WIFI_CONNECTING ? "connecting" :
		         u->wifi == WIFI_IDLE       ? "not connected" : "off");
	full[PM_WIFI]         = (menu_row){ "Wi-Fi",     b->b,      true  };
	/* ChaOS: a page of two things says nothing of either on its row - "off"
	 * there could be Wi-Fi or Bluetooth; each says its own on the page */
	full[PM_NETPAGE] = (menu_row){ "Wi-Fi & Bluetooth", NULL, true };
	full[PM_SYSPAGE] = (menu_row){ "System Settings", NULL, true };
	full[PM_SHOWCLOCK] = (menu_row){ "Show Clock", u->show_clock ? u->show_clock : "On", true };
	full[PM_SHOWLINKS] = (menu_row){ "Show Connectivity", u->show_links ? u->show_links : "On", true };
	full[PM_SHOWBATT]  = (menu_row){ "Show Battery", u->show_batt ? u->show_batt : "Icon", true };
	/* ChaOS: its own page (battwarn_screen in main.c), so its row says
	 * nothing of what is on it */
	full[PM_BATTWARN]  = (menu_row){ "Battery Warnings", NULL, true };

	full[PM_SHOWCLOCK].toggle = full[PM_SHOWLINKS].toggle = true;
	full[PM_SHOWBATT].cycles = true;
	full[PM_BT]           = (menu_row){ "Bluetooth",
	                                   u->bluetooth == BT_READY && u->bt_name ?
	                                   u->bt_name : bt_state_label(u->bluetooth),
	                                   true  };
	/* Where the system's sound goes - not Diatom's, which is why the label says
	 * neither "game" nor "emulator": the audiobook and music player will read
	 * the same setting. See src/audioout.c for the rule.
	 *
	 * Auto names what it resolved to, because a row that reads only "Auto"
	 * makes the player guess which of three places they are about to hear. */
	if (u->audio_policy == AOUT_AUTO)
		snprintf(b->d, sizeof b->d, "auto (%s)", aout_dest_name(u->audio_dest));
	else
		snprintf(b->d, sizeof b->d, "%s", aout_dest_name(u->audio_dest));
	full[PM_AUDIO]        = (menu_row){ "Audio Output", b->d, true };
	/* Stereo, mono, or mono on one side, for a player who hears with one ear.
	 * On every device and with every output: the speaker makes plain mono of
	 * a side (src/audioout.h), and the row still says what was chosen. */
	full[PM_CHANNELS]     = (menu_row){ "Audio Channels",
	                                   aout_channels_name(u->audio_channels), true };
	/* Night Mode: eight rungs quieter at the bottom of the volume ladder, for
	 * quiet listening at night. Only where the device has the ladder to give. */
	full[PM_NIGHT]        = (menu_row){ "Night Mode", u->night, true };
	full[PM_NIGHT].toggle = true;
	/* Files onto and off the device over Wi-Fi: a small web server on the LAN
	 * that a phone or a laptop opens. Named for OTA, which is what everyone
	 * already calls this, and for the other half of the fable - the tortoise
	 * runs the system, the hare carries the files.
	 *
	 * Directly under Wi-Fi because it is useless without it, and reads as an
	 * answer to the row above rather than a separate idea.
	 *
	 * Over the USB cable, where a device does it that way, it is Down to the
	 * Wire, and the cable is always there to try. */
	full[PM_XFER]         = u->cable_xfer
	                      ? (menu_row){ XFER_NAME_CABLE, NULL, true }
	                      : (menu_row){ XFER_NAME_WIFI, NEEDS_WIFI(net), net };
	full[PM_STATS]        = (menu_row){ "Play Time",  NULL,      true  };
	/* On every device: the Brick takes its time from Wi-Fi, but the time zone
	 * is chosen here on both. */
	full[PM_CLOCK]        = (menu_row){ "Date & Time", u->clock,  true  };
#ifdef BRICK_NATIVE_UPDATER
	full[PM_UPDATES] = (menu_row){ "System Updates", NULL, true, .opens = true };
#endif
	full[PM_SLEEP]        = (menu_row){ "Auto Off",  b->c,      true  };
	/* Both change how the shelf looks and nothing about what is on it. They
	 * are what is left of that group: Text Size stood here until the band it
	 * offered turned out to be too narrow to matter - src/ui.c. */
	full[PM_THEME]        = (menu_row){ "UI Theme",  u->cards,     true };
	full[PM_DIR]          = (menu_row){ "UI Direction", u->cards_dir, true };
	/* ChaOS: how fast the pixel names form, for this direction alone */
	full[PM_SPEED]        = (menu_row){ "Transition Speed", u->name_speed, true };
	full[PM_LISTVIEW]     = (menu_row){ "Game List View", u->list_view, true };
	full[PM_APPEARANCE]   = (menu_row){ "Appearance", NULL, true };
	full[PM_SHELVES]      = (menu_row){ "Shelves", NULL, true };
	/* ChaOS: switches - whether each shelf that isn't a console shows on
	 * the systems row (each still only while it has something on it). Off,
	 * Muse is still on SELECT, and favorites are still kept. */
	full[PM_SHELF_FAV]    = (menu_row){ "Show Favorites", u->fav_shelf, true };
	full[PM_RECENT]       = (menu_row){ "Show Recently Played", u->recent, true };
	full[PM_SHELF_MUSE]   = (menu_row){ "Show Muse", u->muse_shelf, true };
	full[PM_SHELF_FAV].toggle = full[PM_RECENT].toggle = full[PM_SHELF_MUSE].toggle = true;
	/* ChaOS: the consoles' order on the systems row */
	full[PM_SHELF_ORDER]  = (menu_row){ "Shelf Order", u->shelf_order ? u->shelf_order : "Release Date", true };
	full[PM_SHELF_ORDER].cycles = true;
	full[PM_SHELF_ARRANGE] = (menu_row){ "Arrange Shelves", NULL, true, .opens = true };
	full[PM_SHELF_NAME]   = (menu_row){ "Show Shelf Name", u->shelf_name ? u->shelf_name : "On", true, .toggle = true };
	/* ChaOS: the menus' accent, beside the other two rows about the look. */
	full[PM_COLOR]        = (menu_row){ u->native_theme ? "List Accent" : "Menu Color", u->menu_color, true };
	/* Not "Sleep". The device has no suspend and is not getting one. This
	 * powers off, and resume-into-game brings you back where you were, which
	 * is what sleep would have been for. */
	sys_menu_auto_off_label(u->auto_off, b->c, sizeof b->c);
	full[PM_SCRAPE]       = (menu_row){ "Box Art",   NEEDS_WIFI(net), net };
	full[PM_ACHIEVEMENTS] = (menu_row){ "RetroAchievements",
	                                   u->ra_in ? u->ra_name : "sign in",
	                                   true };
	/* Beside Cheevos because it is the same kind of row: an account, named by
	 * the service it belongs to, reading "sign in" until there is one. Not
	 * beside Box Art, which is a job you run rather than a thing you are.
	 *
	 * Dead when the build has no developer key, because then there is nothing
	 * to sign into - and saying so is better than a row that opens a keyboard
	 * and refuses whatever is typed into it. */
	full[PM_SS]           = (menu_row){ "ScreenScraper",   /* hidden without a key */
	                                   !u->ss_have ? "not in this build"
	                                   : u->ss_in ? u->ss_name : "sign in",
	                                   u->ss_have };
	/* What every button does, per screen. Needs nothing of the device, which
	 * is the point: it is the page you reach when the thing you have forgotten
	 * is which button opens Muse. See src/controls.h. */
	/* ChaOS: a newer ChaOS, fetched and installed over Wi-Fi (src/update.h).
	 * Live without Wi-Fi too: a download already on the card installs
	 * without it, and the screen says what it needs. */
	full[PM_PORTS]        = (menu_row){ "Get PortMaster", NEEDS_WIFI(net), net };
	full[PM_ROMMGMT]      = (menu_row){ "ROM Management", NULL, true };
	full[PM_ROMM]         = (menu_row){ "RomM", u->romm ? u->romm : "sign in", true };
	full[PM_HOMEBREW]     = (menu_row){ "Get Homebrew", NULL, true };
	full[PM_SYNC]         = (menu_row){ "Syncthing", u->sync ? u->sync : "Off", true };
	full[PM_GBSORT]       = (menu_row){ "Sort Game Boy Games", NULL, true };
	full[PM_DISCSETS]     = (menu_row){ "Multi-Disc Games", NULL, true };
	full[PM_DEVTOOLS]     = (menu_row){ "Developer Tools", NULL, true, .opens = true,
	                                        .hint = "Remote SSH access and startup preference" };
	full[PM_CONTROLS]     = (menu_row){ "Controls",    NULL,   true  };
	full[PM_ABOUT]        = (menu_row){ "About Brickby", NULL,   true  };
	/* ChaOS: what each row does, shown under the menu while it is the one
	 * selected (menu_draw's description line) */
	full[PM_STATS].hint        = "How long you've played each game";
	full[PM_WIFI].hint         = "Join a network";
	full[PM_BT].hint           = "Pair headphones or a speaker";
	full[PM_AUDIO].hint        = "Speaker, headphones or Bluetooth";
	full[PM_CHANNELS].hint     = "Stereo, or mono for one ear";
	full[PM_NIGHT].hint        = "Extra-quiet volume steps for playing at night";
	full[PM_XFER].hint         = u->cable_xfer ? "Copy games and music over the USB cable"
	                                           : "Copy games and music from a phone or computer";
	full[PM_CLOCK].hint        = "The date, time, time zone and 12 or 24 hours";
	full[PM_NETPAGE].hint      = "Join a network, pair headphones";
	full[PM_SYSPAGE].hint      = "Sound, clock, battery and Auto Off";
	full[PM_SHOWCLOCK].hint    = "The time at the top of the menus";
	full[PM_SHOWLINKS].hint = "Wi-Fi and Bluetooth in menus and game status";
	full[PM_SHOWBATT].hint     = "The battery at the top of the menus";
	full[PM_BATTWARN].hint     = "When the low battery dot shows, and in games";
	full[PM_SLEEP].hint        = "Power off after this long with no buttons pressed";
	full[PM_APPEARANCE].hint   = "Theme, layout, menu color and the shelves";
	full[PM_SHELVES].hint      = "Which shelves show, their order and their games";
	full[PM_THEME].hint        = "The layout and look of the shelves";
	full[PM_DIR].hint          = "Which way the shelves move";
	full[PM_SPEED].hint        = "How fast the pixel names come together";
	full[PM_LISTVIEW].hint     = "Cards, a list, or a list with the game's art";
	full[PM_COLOR].hint        = u->native_theme ? "The selected row accent bar" : "The color of the menus";
	full[PM_SHELF_FAV].hint    = "Favorites on the systems row. Y still marks games";
	full[PM_RECENT].hint       = "Your last 12 games, as a shelf on the systems row";
	full[PM_SHELF_MUSE].hint   = "Muse on the systems row. SELECT always opens it";
	full[PM_SHELF_ORDER].hint  = "By release date, by name, by maker, or your own";
	full[PM_SHELF_ARRANGE].hint = "Move the consoles into your own order";
	full[PM_SHELF_NAME].hint   = "The console's name, briefly, on changing shelf";
	full[PM_SCRAPE].hint       = "Download box art for your games";
	full[PM_ACHIEVEMENTS].hint = "Sign in to earn achievements as you play";
	full[PM_SS].hint           = "Sign in for more box art and game info";
	full[PM_PORTS].hint        = "Add the Ports shelf: PC games rebuilt for handhelds";
	full[PM_ROMMGMT].hint      = "RomM, itch.io, Syncthing, and tidying games";
	full[PM_ROMM].hint         = "Your own RomM server: download games, sync saves, get BIOS";
	full[PM_HOMEBREW].hint     = "Games from itch.io: free, and ones you bought";
	full[PM_SYNC].hint         = "Saves, games and BIOS on all your devices";
	full[PM_GBSORT].hint       = "Each into Game Boy or Color, by its cartridge";
	full[PM_DISCSETS].hint     = "Combine games split across discs";
	full[PM_CONTROLS].hint     = "What every button does";
	full[PM_ABOUT].hint        = "Version, storage and this device";
	/* ChaOS: the rows A opens a screen from, marked so */
	full[PM_STATS].opens = full[PM_WIFI].opens = full[PM_BT].opens = true;
	full[PM_XFER].opens = full[PM_CLOCK].opens = full[PM_SCRAPE].opens = true;
	full[PM_ACHIEVEMENTS].opens = full[PM_SS].opens = true;
	full[PM_CONTROLS].opens = full[PM_ABOUT].opens = true;
	full[PM_PORTS].opens = full[PM_ROMM].opens = true;
	full[PM_ROMMGMT].opens = full[PM_SYNC].opens = full[PM_GBSORT].opens = true;
	full[PM_HOMEBREW].opens = full[PM_DISCSETS].opens = true;
	full[PM_APPEARANCE].opens = full[PM_SHELVES].opens = true;
	full[PM_NETPAGE].opens = full[PM_SYSPAGE].opens = true;
	/* ChaOS: the rows left and right go round (menu.h, cycles) */
	full[PM_AUDIO].cycles = full[PM_CHANNELS].cycles = full[PM_SLEEP].cycles = true;
	full[PM_THEME].cycles = full[PM_DIR].cycles = full[PM_SPEED].cycles = true;
	full[PM_LISTVIEW].cycles = full[PM_COLOR].cycles = true;
	{
		pm_row ids[PM_ROWS];
		int k, n = sys_menu_tortos_rows(u, ids);

		for (k = 0; k < n; k++) out[k] = full[ids[k]];
		return n;
	}
}
