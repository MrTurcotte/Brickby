/* What does a menu contain, for a given state?
 *
 * This check is the point of the menu design. A screen's build function takes
 * state and produces rows, touching no renderer and no device, so the answer
 * can be had here rather than by looking at a handheld. Every menu defect this
 * project has had was some form of "nobody noticed the list was wrong", and
 * every one of them needed a device to see.
 *
 * If this file ever needs SDL to link, the menu design has failed. Do not add
 * it - reopen the design instead.
 */
#include "../src/wifi_menu.h"
#include "../src/sys_menu.h"
#include "../src/cards.h"
#include "../src/theme.h"
#include "../src/game_menu.h"
#include "../src/controls.h"
#include "../src/look.h"

#include <stdio.h>
#include <stdbool.h>
#include <string.h>

static int fails;

static void ck(int cond, const char *what)
{
	if (!cond) { printf("  FAIL %s\n", what); fails++; }
}

static int live_count(const menu_row *r, int n)
{
	int i, k = 0;
	for (i = 0; i < n; i++) if (r[i].live) k++;
	return k;
}

static int rule_at(const menu_row *r, int n)
{
	int i;
	for (i = 0; i < n; i++) if (!r[i].label) return i;
	return -1;
}

/* Every screen must be able to say "nothing here" without offering a row that
 * does nothing when pressed. The radio-off case is the one that used to draw a
 * selectable placeholder. */
static void off_state(void)
{
	wifi_ui w;
	menu_row rows[64];
	const char *heading;
	int n;

	memset(&w, 0, sizeof w);
	w.on = false;
	n = wifi_build(&w, rows, 64, &heading);

	printf("radio off:\n");
	ck(heading && !strcmp(heading, "Wi-Fi"), "the screen names itself");
	ck(n == 3, "switch, rule, note");
	ck(rows[0].live, "the switch is live");
	ck(!strcmp(rows[0].label, "Wi-Fi"), "row 0 is the switch");
	ck(!strcmp(rows[0].value, "off"), "the switch reads off");
	ck(rule_at(rows, n) == 1, "the rule separates the footer");
	ck(ROW_IS_NOTE(rows[2]), "the footer is a note");
	ck(!rows[2].live, "the footer is not selectable");
	ck(live_count(rows, n) == 1, "only the switch can be chosen");
}

/* The state the async scan produces on entry: saved networks up immediately,
 * the footer saying what is happening, nothing claiming a signal it has not
 * measured. */
static void scanning_state(void)
{
	wifi_ui w;
	menu_row rows[64];
	const char *heading;
	int n;

	memset(&w, 0, sizeof w);
	w.on = true;
	w.scanning = true;
	w.scanned = false;
	w.n = 2;
	snprintf(w.nets[0].ssid, sizeof w.nets[0].ssid, "ReinFi");
	w.nets[0].known = true;
	snprintf(w.nets[1].ssid, sizeof w.nets[1].ssid, "Transport");
	w.nets[1].known = true;
	wifi_label(&w);
	n = wifi_build(&w, rows, 64, &heading);

	printf("scanning, two saved networks:\n");
	ck(n == 5, "switch, two networks, rule, note");
	ck(live_count(rows, n) == 3, "switch and both networks are choosable");
	ck(!strcmp(rows[1].label, "ReinFi"), "the first saved network is listed");
	ck(!strcmp(rows[1].value, "saved"), "no signal word before the scan lands");
	ck(rule_at(rows, n) == 3, "rule after the networks");
	ck(!strcmp(rows[4].label, "Scanning..."), "footer says what is happening");
	ck(ROW_IS_NOTE(rows[4]), "the progress line is a note");
}

/* After results land the footer becomes the key legend, and the legend only
 * offers forget when there is something to forget. */
static void scanned_state(void)
{
	wifi_ui w;
	menu_row rows[64];
	const char *heading;
	int n;

	memset(&w, 0, sizeof w);
	w.on = true;
	w.scanned = true;
	w.n = 1;
	snprintf(w.nets[0].ssid, sizeof w.nets[0].ssid, "Cafe");
	w.nets[0].known = false;
	w.nets[0].secured = true;
	w.nets[0].signal = -55;
	wifi_label(&w);
	n = wifi_build(&w, rows, 64, &heading);

	printf("scan done, one unsaved network:\n");
	ck(n == 4, "switch, network, rule, note");
	ck(!strcmp(rows[1].value, "strong"), "-55 dBm reads as strong");
	ck(!strcmp(rows[3].label, "Y: rescan"), "no forget offered with nothing saved");

	w.nets[0].known = true;
	wifi_label(&w);
	n = wifi_build(&w, rows, 64, &heading);
	ck(!strcmp(rows[3].label, "Y: rescan   X: forget"), "forget offered once saved");
	ck(!strcmp(rows[1].value, "strong - saved"), "a saved network in range shows both");
}

/* The bands are a judgment on a measured number and the boundary is not
 * validated. Pinned here so it cannot move by accident. */
static void strength_words(void)
{
	printf("signal words:\n");
	ck(!strcmp(wifi_strength(-40), "strong"), "-40 strong");
	ck(!strcmp(wifi_strength(-60), "strong"), "-60 is the strong boundary");
	ck(!strcmp(wifi_strength(-61), "good"),   "-61 good");
	ck(!strcmp(wifi_strength(-72), "good"),   "-72 is the good boundary");
	ck(!strcmp(wifi_strength(-73), "weak"),   "-73 weak, the measured cliff");
}

/* A build must never write past what it was given. */
static void respects_max(void)
{
	wifi_ui w;
	menu_row rows[4];
	const char *heading;
	int n, i;

	memset(&w, 0, sizeof w);
	w.on = true;
	w.scanned = true;
	w.n = WIFI_MAX_NETS;
	for (i = 0; i < WIFI_MAX_NETS; i++)
		snprintf(w.nets[i].ssid, sizeof w.nets[i].ssid, "net%d", i);
	wifi_label(&w);
	n = wifi_build(&w, rows, 4, &heading);

	printf("a small buffer:\n");
	ck(n <= 4, "never returns more rows than it was offered");
}


/* ---------- the two MENU-button menus ------------------------------------- */

static const char *val(const menu_row *r) { return r->value ? r->value : ""; }

/* A device with no network. Three rows depend on one, and all three have to
 * say so rather than silently doing nothing: Over The Hare, Box Art, and Box
 * Art's counterpart in the system menu. */
static bool has_label(const menu_row *rows, int n, const char *label);
/* The top level is shorter than the list of rows by the Appearance page's: the
 * five look rows and the three shelf switches are on that page, and the menu
 * holds one row for it. */
#define PAGE_ROWS 5   /* with Shelves, which opens from it */
/* ChaOS: and the Shelves page's seven: Game List View, Show Shelf Name,
 * Shelf Order, Arrange Shelves and the three shelf switches */
#define SHELF_ROWS 7
/* ChaOS: and the ROM Management page's two, RomM and Syncthing */
#define ROM_ROWS 5
/* ChaOS: and the Wi-Fi & Bluetooth page's two, and System Settings' eight
 * (Audio Output, Audio Channels, Night Mode, Date & Time, Show Clock, Show
 * Battery, Auto Off) */
#define NET_ROWS 2
#define SYS_ROWS 9
#define TOP_ROWS (PM_ROWS - PAGE_ROWS - ROM_ROWS - NET_ROWS - SYS_ROWS - SHELF_ROWS - 1) /* SSH service absent */
/* (the page's description line is drawn by menu_draw, not a row) */
#define PAGE_NOTE 0
static const menu_row *by_id(const sys_ui *u, const menu_row *rows, int n, pm_row id);

static void tortos_menu_offline(void)
{
	sys_ui u;
	menu_bufs b;
	menu_row rows[MENU_MAX_ROWS];
	const char *heading;
	int n;

	memset(&u, 0, sizeof u);
	u.ss_have = true;   /* the full menu; its hiding is checked on its own */
	u.night = "Off";
	u.night_ok = true;
	u.name_speed = "Normal";
	u.list_view = "Normal";
	u.wifi = WIFI_OFF;
	u.cards = "Plain Jane";
	u.cards_dir = "Horizontal";
	u.menu_color = "ChaOS Orange";
	u.auto_off = 120;
	u.clock = "Oct 3, 6:12 AM";
	u.night = "Off";
	u.night_ok = true;
	n = sys_menu_build(&u, rows, &b, &heading);

	printf("ChaOS menu, radio off:\n");
	ck(n == TOP_ROWS, "every row is filled");
	ck(!strcmp(heading, "Brickby"), "heading");
	/* The look rows, on their own page under Appearance */
	u.appearance = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(n == PAGE_ROWS + PAGE_NOTE && !strcmp(heading, "Appearance"),
	   "the Appearance page holds the look rows, under its own heading");
	ck(!strcmp(val(by_id(&u, rows, n, PM_COLOR)), "ChaOS Orange") && (*by_id(&u, rows, n, PM_COLOR)).live,
	   "Menu Color names the accent, and is reachable offline");
	u.appearance = false;
	/* ChaOS: Shelves, the same way */
	u.shelf_page = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(n == SHELF_ROWS && !strcmp(heading, "Shelves") && has_label(rows, n, "Game List View") &&
	   has_label(rows, n, "Shelf Order") && has_label(rows, n, "Show Muse"),
	   "the Shelves page holds the shelf rows, under its own heading");
	u.shelf_page = false;
	/* ChaOS: ROM Management, the same way: its page, and one row for it */
	u.rom_page = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(n == ROM_ROWS && !strcmp(heading, "ROM Management") && has_label(rows, n, "RomM") &&
	   has_label(rows, n, "Syncthing") && !strcmp(val(by_id(&u, rows, n, PM_SYNC)), "Off") &&
	   has_label(rows, n, "Sort Game Boy Games") && has_label(rows, n, "Get Homebrew"),
	   "the ROM Management page holds RomM, Get Homebrew, Syncthing and Sort Game Boy Games, under its own heading");
	u.rom_page = false;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(has_label(rows, n, "ROM Management") && !has_label(rows, n, "RomM") && !has_label(rows, n, "Syncthing"),
	   "the menu has ROM Management in their place");
	ck(has_label(rows, n, "Appearance") && !has_label(rows, n, "UI Theme"),
	   "the menu holds Appearance in their place, not the look rows");
	ck(!strcmp(val(by_id(&u, rows, n, PM_WIFI)), "off"), "Wi-Fi reads off");
	ck(!strcmp(val(by_id(&u, rows, n, PM_XFER)), "needs Wi-Fi"), "OTH says why it is dead");
	ck(!(*by_id(&u, rows, n, PM_XFER)).live, "OTH is not selectable offline");
	ck(!strcmp(val(by_id(&u, rows, n, PM_SCRAPE)), "needs Wi-Fi"), "Box Art says why");
	ck(!(*by_id(&u, rows, n, PM_SCRAPE)).live, "Box Art is not selectable offline");
	ck(!strcmp(val(by_id(&u, rows, n, PM_ACHIEVEMENTS)), "sign in"), "Cheevos invites a sign in");
	ck((*by_id(&u, rows, n, PM_ACHIEVEMENTS)).live, "Cheevos is reachable signed out");
	ck(!strcmp(val(by_id(&u, rows, n, PM_SLEEP)), "2m"), "120s reads as 2m");
	ck(!strcmp((*by_id(&u, rows, n, PM_CLOCK)).label, "Date & Time") &&
	   !strcmp(val(by_id(&u, rows, n, PM_CLOCK)), "Oct 3, 6:12 AM"), "Date & Time reads the time");
	ck((*by_id(&u, rows, n, PM_CLOCK)).live, "and opens with no network: it is how the Pixel gets one");
	u.appearance = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_THEME)), "Plain Jane"), "the card set names itself");
	ck(!strcmp(val(by_id(&u, rows, n, PM_DIR)), "Horizontal"), "and so does the direction");
	ck((*by_id(&u, rows, n, PM_DIR)).live, "UI Direction is reachable offline too");
	ck((*by_id(&u, rows, n, PM_THEME)).live, "UI Theme is reachable offline, being a look and not a service");
	u.appearance = false;
	n = sys_menu_build(&u, rows, &b, &heading);
	/* Live since 2026-09-06, when the pairing screen landed. The row used to
	 * be dead and read "not yet", which was true of the screen and false of
	 * the feature - game audio had been going to a headset for three days. */
	ck((*by_id(&u, rows, n, PM_BT)).live, "Bluetooth is reachable now that pairing exists");
	/* A connected name cached from an earlier On must not hide a later state. */
	u.bt_name = "Test headset";
	u.bluetooth = BT_POWERED_OFF;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_BT)), "off"), "Wireless shows explicit off");
	u.bluetooth = BT_STARTING;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_BT)), "starting"), "Wireless shows starting");
	u.bluetooth = BT_UNAVAILABLE;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_BT)), "unavailable"), "Wireless shows failure");
	u.bluetooth = BT_READY;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_BT)), "Test headset"), "Wireless shows connected headset");
	u.bt_name = NULL;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_BT)), "on"), "Wireless shows on without a headset");
	/* Always reachable, even with no radio and no cable: it is the row you go
	 * to in order to say "not Bluetooth", so it must not vanish with the thing
	 * it refuses. */
	ck((*by_id(&u, rows, n, PM_AUDIO)).live, "Audio Output is reachable offline");
	ck(!strcmp(val(by_id(&u, rows, n, PM_AUDIO)), "auto (speaker)"),
	   "and Auto names where it landed rather than only saying Auto");
	/* Directly under it, and as reachable: someone who hears with one ear
	 * needs it with no radio and no cable as much as with both. */
	ck(PM_CHANNELS == PM_AUDIO + 1, "Audio Channels sits under Audio Output");
	ck(!strcmp((*by_id(&u, rows, n, PM_CHANNELS)).label, "Audio Channels") && (*by_id(&u, rows, n, PM_CHANNELS)).live,
	   "Audio Channels is reachable offline");
	ck(!strcmp(val(by_id(&u, rows, n, PM_CHANNELS)), "stereo"), "and reads stereo until it is set");
}

/* The row names the choice, not what a speaker makes of it: mono left stays
 * mono left with the cable out, where the speaker plays it as mono. */
static void channels_row(void)
{
	sys_ui u;
	menu_bufs b;
	menu_row rows[MENU_MAX_ROWS];
	const char *heading;
	int n;
	static const char *const want[AOUT_CHANNELS_COUNT] = {
		"stereo", "mono", "mono left", "mono right",
	};
	int c;

	memset(&u, 0, sizeof u);
	printf("the Audio Channels row:\n");
	u.audio_dest = AOUT_SPK;
	for (c = 0; c < AOUT_CHANNELS_COUNT; c++) {
		u.audio_channels = (aout_channels)c;
		n = sys_menu_build(&u, rows, &b, &heading);
		ck(!strcmp(val(by_id(&u, rows, n, PM_CHANNELS)), want[c]), "each choice names itself");
	}
}

/* The row has to say a PLACE. "Auto" alone makes the player guess which of
 * three they are about to hear. */
static void audio_row(void)
{
	sys_ui u;
	menu_bufs b;
	menu_row rows[MENU_MAX_ROWS];
	const char *heading;
	int n;

	memset(&u, 0, sizeof u);
	printf("the Audio Output row:\n");

	u.audio_policy = AOUT_AUTO;
	u.audio_dest = AOUT_WIRED;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_AUDIO)), "auto (wired)"), "auto, on a cable");

	u.audio_dest = AOUT_BT;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_AUDIO)), "auto (bluetooth)"), "auto, on a headset");

	/* Pinned says the place with no "auto", because there is no rule left to
	 * describe - it is just where the sound is. */
	u.audio_policy = AOUT_SPEAKER;
	u.audio_dest = AOUT_SPK;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_AUDIO)), "speaker"), "pinned reads as the place");

	/* Pinned to Speaker with a cable in is still the cable: the pin refuses
	 * Bluetooth, never the jack. */
	u.audio_dest = AOUT_WIRED;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_AUDIO)), "wired"),
	   "and a cable still shows through the Speaker pin");
}

/* Connected and signed in. The Wi-Fi row shows the network's NAME - a settings
 * row says what the setting is, and the address lives on the About page. */
static void tortos_menu_online(void)
{
	sys_ui u;
	menu_bufs b;
	menu_row rows[MENU_MAX_ROWS];
	const char *heading;
	int n;

	memset(&u, 0, sizeof u);
	u.ss_have = true;   /* the full menu; its hiding is checked on its own */
	u.night = "Off";
	u.night_ok = true;
	u.name_speed = "Normal";
	u.list_view = "Normal";
	u.wifi = WIFI_CONNECTED;
	u.ssid = "kitchen";
	u.ra_in = true;
	u.ra_name = "eric";
	u.auto_off = 0;
	n = sys_menu_build(&u, rows, &b, &heading);

	ck(n == TOP_ROWS, "row count does not depend on the network");
	printf("ChaOS menu, connected:\n");
	ck(!strcmp(val(by_id(&u, rows, n, PM_WIFI)), "kitchen"), "Wi-Fi shows the network name");
	ck((*by_id(&u, rows, n, PM_XFER)).live && !(*by_id(&u, rows, n, PM_XFER)).value, "OTH is live and unqualified");
	ck((*by_id(&u, rows, n, PM_SCRAPE)).live, "Box Art is live");
	ck(!strcmp(val(by_id(&u, rows, n, PM_ACHIEVEMENTS)), "eric"), "Cheevos shows the account");
	ck(!strcmp(val(by_id(&u, rows, n, PM_SLEEP)), "never"), "0s reads as never");

	/* THE SCREENSCRAPER ROW HAS THREE STATES, one more than the Cheevos row
	 * beside it: the developer key comes from the environment at build time,
	 * so a build can exist that cannot sign anyone in at all. That state is
	 * the one worth pinning - a row that opens a keyboard and then refuses
	 * whatever is typed would look like a rejected password. */
	/* Recently Played is a switch like the Wi-Fi and audio ones: always there,
	 * since it is the shelf that is hidden, not the setting. */
	printf("Shelf switches:\n");
	u.shelf_page = true;
	u.recent = "On";
	u.fav_shelf = "On";
	u.muse_shelf = "Off";
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(has_label(rows, n, "Show Recently Played") && (*by_id(&u, rows, n, PM_RECENT)).toggle &&
	   !strcmp(val(by_id(&u, rows, n, PM_RECENT)), "On"), "Show Recently Played, a switch that says On");
	ck(has_label(rows, n, "Show Favorites") && (*by_id(&u, rows, n, PM_SHELF_FAV)).toggle,
	   "Show Favorites, a switch");
	ck(has_label(rows, n, "Show Muse") && (*by_id(&u, rows, n, PM_SHELF_MUSE)).toggle &&
	   !strcmp(val(by_id(&u, rows, n, PM_SHELF_MUSE)), "Off") &&
	   by_id(&u, rows, n, PM_SHELF_MUSE)->hint &&
	   strstr(by_id(&u, rows, n, PM_SHELF_MUSE)->hint, "SELECT"),
	   "Show Muse, whose description says SELECT still opens Muse");
	ck(has_label(rows, n, "Shelf Order") && by_id(&u, rows, n, PM_SHELF_ORDER)->cycles &&
	   !strcmp(val(by_id(&u, rows, n, PM_SHELF_ORDER)), "Release Date"),
	   "Shelf Order, Release Date unless chosen, and it goes round");
	ck(has_label(rows, n, "Arrange Shelves") && by_id(&u, rows, n, PM_SHELF_ARRANGE)->opens &&
	   by_id(&u, rows, n, PM_SHELF_ARRANGE)->hint,
	   "Arrange Shelves, beside it, opens its own screen");
	ck(has_label(rows, n, "Show Shelf Name") && by_id(&u, rows, n, PM_SHELF_NAME)->toggle &&
	   !strcmp(val(by_id(&u, rows, n, PM_SHELF_NAME)), "On") && by_id(&u, rows, n, PM_SHELF_NAME)->hint,
	   "Show Shelf Name, a switch, on unless turned off, with its note");
	u.recent = "Off";
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_RECENT)), "Off"), "and Off when it is turned off");
	u.shelf_page = false;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!has_label(rows, n, "Show Recently Played") && !has_label(rows, n, "Show Muse"),
	   "on the Shelves page, not the menu");
	ck(!has_label(rows, n, "Shelves"), "nor a Shelves row on the menu itself");
	u.appearance = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(has_label(rows, n, "Shelves") && by_id(&u, rows, n, PM_SHELVES)->opens,
	   "Appearance has the Shelves row that opens it");
	u.shelf_page = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(heading, "Shelves") && n == SHELF_ROWS, "and opened from there, it is Shelves");
	u.shelf_page = u.appearance = false;
	u.recent = u.fav_shelf = u.muse_shelf = NULL;
	/* Night Mode: a switch on a device with a night ladder, gone without one */
	u.night = "On";
	u.show_links = "Off";
	u.sys_page = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(has_label(rows, n, "Show Connectivity") && by_id(&u, rows, n, PM_SHOWLINKS)->toggle &&
	   !strcmp(val(by_id(&u, rows, n, PM_SHOWLINKS)), "Off"), "connectivity is a persistent-display switch");
    u.show_links = "On";
    n = sys_menu_build(&u, rows, &b, &heading);
    ck(!strcmp(val(by_id(&u, rows, n, PM_SHOWLINKS)), "On") &&
       strstr(by_id(&u, rows, n, PM_SHOWLINKS)->hint, "menus"),
       "connectivity shows On and describes menu status");
	u.sys_page = false;
	{
		int k, at = -1;
		for (k = 0; k < n; k++) if (!strcmp(rows[k].label, "Night Mode")) at = k;
		ck(at >= 0 && rows[at].toggle && !strcmp(val(&rows[at]), "On"), "Night Mode is a switch that says On");
	}
	u.night_ok = false;
	u.sys_page = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!has_label(rows, n, "Night Mode") && n == SYS_ROWS - 1, "no Night Mode row where there is no night ladder");
	u.sys_page = false;
	u.night_ok = true;
	u.night = NULL;
	printf("Game List View:\n");
	u.shelf_page = true;
	u.list_view = NULL;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(n == SHELF_ROWS - 2 && !has_label(rows, n, "Game List View") &&
	   !has_label(rows, n, "Show Shelf Name"), "not there in Cubic, nor Show Shelf Name");
	u.list_view = "List";
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(has_label(rows, n, "Game List View") && !strcmp(val(by_id(&u, rows, n, PM_LISTVIEW)), "List"),
	   "there otherwise, saying which");
	ck(!has_label(rows, n, "Show Shelf Name"), "Show Shelf Name only with Normal: the List names its shelf");
	u.list_view = "Normal";
	n = sys_menu_build(&u, rows, &b, &heading);
	{
		int lv = -1, sn = -1, k;
		for (k = 0; k < n; k++) {
			if (rows[k].label && !strcmp(rows[k].label, "Game List View")) lv = k;
			if (rows[k].label && !strcmp(rows[k].label, "Show Shelf Name")) sn = k;
		}
		ck(lv >= 0 && sn == lv + 1, "and right under Game List View");
	}

	u.shelf_page = false;
	printf("Transition Speed:\n");
	u.appearance = true;
	u.name_speed = NULL;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(n == PAGE_ROWS + PAGE_NOTE - 1 && !has_label(rows, n, "Transition Speed"),
	   "not there with a theme that does not move");
	u.name_speed = "Fast";
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(n == PAGE_ROWS + PAGE_NOTE && has_label(rows, n, "Transition Speed") &&
	   !strcmp(val(by_id(&u, rows, n, PM_SPEED)), "Fast"), "there with ChaOS Pixel Names, saying its speed");

	printf("the ScreenScraper account row:\n");
	u.appearance = false;
	u.ss_have = false;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(n == TOP_ROWS - 1 && !has_label(rows, n, "ScreenScraper"),
	   "a build with no key has no ScreenScraper row at all");

	u.ss_have = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_SS)), "sign in"), "a key with no account invites one");
	ck((*by_id(&u, rows, n, PM_SS)).live, "and opens");

	u.ss_in = true;
	u.ss_name = "someone";
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_SS)), "someone"), "an account shows its name");
	ck((*by_id(&u, rows, n, PM_SS)).live, "and stays open, to change it");
	ck(n == TOP_ROWS, "and none of that changes the row count");

	/* Controls needs nothing of the device - no network, no account, no
	 * card - so it is live in every state this menu can be in, and it sits
	 * with About at the end where the rows you only read live. */
	printf("the Controls row:\n");
	ck(!strcmp((*by_id(&u, rows, n, PM_CONTROLS)).label, "Controls"), "it is there");
	ck((*by_id(&u, rows, n, PM_CONTROLS)).live, "and live with the radio down and nobody signed in");
	ck(!(*by_id(&u, rows, n, PM_CONTROLS)).value, "and says nothing in the value column");
	ck(PM_CONTROLS == PM_ABOUT - 1, "and sits just above About TortOS");
}

/* Connecting and idle are not the same as off, and the row must not flatten
 * them: "not connected" and "connecting" answer different questions. */
static void wifi_row_wording(void)
{
	sys_ui u;
	menu_bufs b;
	menu_row rows[MENU_MAX_ROWS];
	const char *heading;
	int n;

	memset(&u, 0, sizeof u);
	printf("the Wi-Fi row's three off states:\n");

	u.wifi = WIFI_CONNECTING;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_WIFI)), "connecting"), "connecting");

	u.wifi = WIFI_IDLE;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(!strcmp(val(by_id(&u, rows, n, PM_WIFI)), "not connected"), "up but unassociated");

	/* Connected with no name yet: better to say nothing useful than to print
	 * an empty value where a network name belongs. */
	u.wifi = WIFI_CONNECTED;
	u.ssid = "";
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(val(by_id(&u, rows, n, PM_WIFI))[0] != 0, "connected with no SSID still says something");
}

/* The system menu. Games and Core carry real values, so a wrong count here is
 * a row lying about the machine it describes. */
static void system_menu(void)
{
	sys_ui u;
	menu_bufs b;
	menu_row rows[MENU_MAX_ROWS];
	const char *heading;
	int n;

	memset(&u, 0, sizeof u);
	u.ss_have = true;   /* the full menu; its hiding is checked on its own */
	u.night = "Off";
	u.night_ok = true;
	u.name_speed = "Normal";
	u.list_view = "Normal";
	u.games = true;
	u.wifi = WIFI_CONNECTED;
	u.sys_name = "Game Boy";
	u.sys_core = "gambatte";
	u.color_correction = "GBC";
	u.interpolation = "Sharp Bilinear";
	u.game_count = 412;
	u.shader = "On";
	u.overlay = "Clean Frame";
	u.overscan = "Top & Bottom";
	n = sys_menu_build(&u, rows, &b, &heading);

	printf("system menu:\n");
	ck(n == SM_ROWS, "every row is filled");
	ck(!strcmp(heading, "Game Boy"), "heading is the system, not TortOS");
	ck(!strcmp(val(&rows[SM_GAMES]), "412"), "the count is the real one");
	ck(!strcmp(val(&rows[SM_CORE]), "gambatte"), "the core is the real one");
	ck(rows[SM_FILTER].cycles && !strcmp(val(&rows[SM_FILTER]), "Sharp Bilinear"), "independent interpolation");
	ck(rows[SM_CC].cycles && !strcmp(val(&rows[SM_CC]), "GBC"), "independent color correction");
	ck(!strcmp(val(&rows[SM_SHADER]), "On"), "the shader's state is passed through");
	ck(!strcmp(val(&rows[SM_OVERLAY]), "Clean Frame"), "and the overlay's name");
	ck(rows[SM_SHADER].live && rows[SM_OVERLAY].live && rows[SM_RESCAN].live,
	   "the rows that do something are live");
	ck(!rows[SM_GAMES].live && !rows[SM_CORE].live, "reported facts are not rows to press");
	ck(rows[SM_BOXART].live, "Box Art is live on a network");
	ck(!strcmp(rows[SM_OVERSCAN].label, "Crop Overscan") && !strcmp(val(&rows[SM_OVERSCAN]), "Top & Bottom")
	   && rows[SM_OVERSCAN].cycles, "Crop Overscan carries its choice, and goes round them");

	/* The same menu with the radio down. Only Box Art changes. */
	u.wifi = WIFI_OFF;
	sys_menu_build(&u, rows, &b, &heading);
	ck(!rows[SM_BOXART].live, "Box Art dies with the radio");
	ck(!strcmp(val(&rows[SM_BOXART]), "needs Wi-Fi"), "and says why");
	ck(rows[SM_RESCAN].live, "Rescan does not need a network");

	/* Favorites, which is not a system: no core and no folder, so four of the
	 * six rows have nothing to describe and one of them - Display Mode -
	 * would give a game a different aspect depending on the shelf it was
	 * launched from. */
	{
		sys_ui f = u;
		menu_row frows[MENU_MAX_ROWS];
		menu_bufs fb;
		const char *fhead = NULL;
		int fn, k;

		f.fav = true;   /* by what it has: no core, no folder */
		f.sys_name = "Favorites";
		f.sys_core = "";
		fn = sys_menu_build(&f, frows, &fb, &fhead);
		printf("the Favorites shelf's menu:\n");
		ck(fn == SM_FAV_ROWS, "two rows and a count, not six");
		ck(!strcmp(frows[0].label, "Games"), "how many are on it");
		ck(!strcmp(frows[1].label, "Sort By"), "and what order they are in");
		for (k = 0; k < fn; k++) {
			ck(strcmp(frows[k].label, "Core") != 0, "no Core: it has none");
			ck(strcmp(frows[k].label, "Display Mode") != 0,
			   "no Display Mode: the owner's system decides that");
			ck(strcmp(frows[k].label, "Box Art") != 0, "no Box Art: no folder");
			ck(strcmp(frows[k].label, "Rescan Folder") != 0, "and nothing to rescan");
		}
	}

	/* Muse, which is not a system either: no core, no ROM folder, no display
	 * mode. What it does have is a folder of music, two orders to see it in,
	 * and Rescan Folder for music copied in. */
	{
		sys_ui m = u;
		menu_row mrows[MENU_MAX_ROWS];
		menu_bufs mb;
		const char *mhead = NULL;
		int mn, k;

		m.muse = true;
		m.sys_name = "Muse";
		m.sys_core = "";
		m.game_count = 7;
		m.sort = NULL;
		m.wifi = WIFI_CONNECTED;     /* the case above left the radio down */
		mn = sys_menu_build(&m, mrows, &mb, &mhead);
		printf("Muse's shelf menu:\n");
		ck(mn == 6, "six rows with only music");
		ck(!strcmp(mrows[0].label, "Albums") && !strcmp(val(&mrows[0]), "7"),
		   "how many albums");
		ck(!strcmp(mrows[1].label, "Sort By") && mrows[1].live &&
		   !strcmp(val(&mrows[1]), "Artist"),
		   "Sort By, and by artist when nothing says otherwise");
		ck(!strcmp(mrows[2].label, "Pocket Lock") && !mrows[2].live &&
		   !strcmp(val(&mrows[2]), "while playing"),
		   "Pocket Lock, dead and saying why with nothing playing");
		ck(!strcmp(mrows[4].label, "Album Art") && mrows[4].live,
		   "covers to fetch, on a network");
		ck(!strcmp(mrows[5].label, "Rescan Folder") && mrows[5].live,
		   "and a rescan that works");
		ck(!strcmp(mrows[3].label,"Lock Activity") && !mrows[3].live, "activity cannot lock with no queue");
		m.muse_playing = true;
        m.muse_activity = true;
		sys_menu_build(&m, mrows, &mb, &mhead);
		ck(mrows[2].live && !val(&mrows[2])[0], "Pocket Lock live while music plays");
		ck(mrows[3].live, "activity lock available with active queue");
        m.muse_activity = false;
        m.muse_playing = false;
		m.sort = "Album";
		m.wifi = WIFI_OFF;
		sys_menu_build(&m, mrows, &mb, &mhead);
		ck(!strcmp(val(&mrows[1]), "Album"), "the order it is in");
		ck(!mrows[4].live && !strcmp(val(&mrows[4]), "needs Wi-Fi"),
		   "Album Art says why it cannot, off the network");
		ck(mrows[1].live && mrows[5].live,
		   "and neither Sort By nor Rescan Folder needs one");
		for (k = 0; k < mn; k++) {
			ck(strcmp(mrows[k].label, "Core") != 0, "no Core: it has none");
			ck(strcmp(mrows[k].label, "Display Mode") != 0, "no Display Mode");
		}

		/* Music and books on one card: Show, between the count and the
		 * order, and on books no Album Art and the orders a book goes by. */
		m.sort = NULL;
		m.wifi = WIFI_CONNECTED;
		m.muse_both = true;
		mn = sys_menu_build(&m, mrows, &mb, &mhead);
		ck(mn == SM_MUSE_ROWS, "seven rows with both kinds");
		ck(!strcmp(mrows[1].label, "Show") && mrows[1].live &&
		   !strcmp(val(&mrows[1]), "Music"), "Show, on music");
		ck(!strcmp(mrows[2].label, "Sort By") && !strcmp(mrows[3].label, "Pocket Lock") &&
		   !strcmp(mrows[4].label, "Lock Activity") && !strcmp(mrows[5].label, "Album Art"), "Sort By, both locks, then Album Art");
		m.muse_books = true;
		m.game_count = 2;
		mn = sys_menu_build(&m, mrows, &mb, &mhead);
		ck(mn == 6, "six rows on books");
		ck(!strcmp(mrows[0].label, "Books") && !strcmp(val(&mrows[0]), "2"),
		   "how many books");
		ck(!strcmp(val(&mrows[1]), "Audiobooks"), "Show, on books");
		ck(!strcmp(val(&mrows[2]), "Author"), "by author when nothing says otherwise");
		for (k = 0; k < mn; k++)
			ck(strcmp(mrows[k].label, "Album Art") != 0,
			   "no Album Art on books: MusicBrainz knows records");
		{
			sm_muse_row ids[SM_MUSE_ROWS];

			ck(sys_menu_muse_rows(true, false, false, ids) == 5 && ids[1] == SMM_SORT &&
			   ids[2] == SMM_LOCK,
			   "books alone: the count, Sort By, Pocket Lock and Rescan Folder");
		}
	}
}

/* The labels, on their own. A row that reads "90s" for a minute and a half
 * would be wrong in a way no screenshot makes obvious. */
static void auto_off_words(void)
{
	char s[16];
	struct { int sec; const char *want; } t[] = {
		{ 0, "never" }, { 30, "30s" }, { 60, "1m" },
		{ 120, "2m" }, { 300, "5m" }, { 600, "10m" },
	};
	size_t i;

	printf("auto off labels:\n");
	for (i = 0; i < sizeof t / sizeof t[0]; i++) {
		sys_menu_auto_off_label(t[i].sec, s, sizeof s);
		ck(!strcmp(s, t[i].want), t[i].want);
	}
}


/* ---------- where the cursor can go --------------------------------------- */

/* Walk the whole menu and collect every row the cursor can actually rest on.
 * A row that is drawn but cannot be selected is fine; a row that CAN be
 * selected and then does nothing when pressed is the defect. */
static int reachable(const menu_row *rows, int n, int *out, int max)
{
	int sel = 0, k = 0, i;

	if (!rows[0].live) sel = menu_step_sel(rows, n, 0, +1);
	if (!rows[sel].live) return 0;      /* nothing live at all */
	for (i = 0; i < n && k < max; i++) {
		out[k++] = sel;
		sel = menu_step_sel(rows, n, sel, +1);
		if (sel == out[0]) break;       /* wrapped */
	}
	return k;
}

static bool holds(const int *v, int n, int want)
{
	int i;
	for (i = 0; i < n; i++) if (v[i] == want) return true;
	return false;
}

/* Is the row with this id among the reachable ones? `got` holds positions in
 * the build, so each is turned into its id with the list the build came from. */
static bool holds_id(const sys_ui *u, const int *got, int k, pm_row id)
{
	pm_row ids[PM_ROWS];
	int i, cnt = sys_menu_tortos_rows(u, ids);

	for (i = 0; i < k; i++)
		if (got[i] >= 0 && got[i] < cnt && ids[got[i]] == id) return true;
	return false;
}

/* Is a row with this label among the ones the cursor reaches? By label,
 * because a console without a shader has one row fewer and the rest move. */
static bool reaches(const menu_row *rows, const int *got, int k, const char *label)
{
	int i;
	for (i = 0; i < k; i++) if (!strcmp(rows[got[i]].label, label)) return true;
	return false;
}

/* The migration of the system menu onto the runner changed this on purpose:
 * the cursor used to walk every row, including the four that only report a
 * fact. Now it visits what can be pressed. */
static void cursor_reaches(void)
{
	sys_ui u;
	menu_bufs b;
	menu_row rows[MENU_MAX_ROWS];
	const char *heading;
	int got[MENU_MAX_ROWS], n, k;

	memset(&u, 0, sizeof u);
	u.ss_have = true;   /* the full menu; its hiding is checked on its own */
	u.night = "Off";
	u.night_ok = true;
	u.name_speed = "Normal";
	u.list_view = "Normal";
	u.games = true;
	u.wifi = WIFI_CONNECTED;
	u.sys_name = "NES"; u.sys_core = "nestopia";
	u.game_count = 3;
	n = sys_menu_build(&u, rows, &b, &heading);
	k = reachable(rows, n, got, MENU_MAX_ROWS);

	printf("system menu, what the cursor can reach:\n");
	ck(k == 8, "eight live rows including interpolation");
	ck(reaches(rows, got, k, "Display Mode") && !strcmp(val(&rows[SM_DISPLAY]), "Integer"),
	   "Display Mode, Integer when nothing says otherwise");
	ck(!reaches(rows, got, k, "Shader"), "no Shader: nothing is made for the NES yet");
	ck(n == SM_ROWS - 3 && !strcmp(rows[SM_CC].label, "Overlay"),
	   "and Overlay moves up into its place");
	ck(!reaches(rows, got, k, "Crop Overscan"), "no Crop Overscan where nothing can crop");
	/* Live since sorting stopped being alphabetical-only. It was a
	 * placeholder for long enough that this check counted three. */
	ck(reaches(rows, got, k, "Sort By"), "Sort By");
	ck(reaches(rows, got, k, "Overlay"), "Overlay");
	ck(reaches(rows, got, k, "Box Art"), "Box Art");
	ck(reaches(rows, got, k, "Rescan Folder"), "Rescan Folder");
	ck(reaches(rows, got, k, "Controls") && reaches(rows, got, k, "Rewind"),
	   "Controls (Button Mapping under it) and Rewind");
	ck(!holds(got, k, SM_GAMES) && !holds(got, k, SM_CORE),
	   "the reported facts are not stops");

	/* ChaOS: PICO-8, which runs outside the emulator */
	u.sys_name = "PICO-8"; u.sys_core = "pico8"; u.native = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	k = reachable(rows, n, got, MENU_MAX_ROWS);
	ck(n == 5 && k == 3 && reaches(rows, got, k, "Sort By") && reaches(rows, got, k, "Rescan Folder") &&
	   reaches(rows, got, k, "Overlay") && !reaches(rows, got, k, "Display Mode"),
	   "PICO-8: Games, Core, Sort By, Overlay and Rescan Folder, and nothing else about the picture");
	u.native = false; u.sys_name = "NES"; u.sys_core = "nestopia";

	memset(&u, 0, sizeof u);
	u.ss_have = true;   /* the full menu; its hiding is checked on its own */
	u.night = "Off";
	u.night_ok = true;
	u.name_speed = "Normal";
	u.list_view = "Normal";
	u.wifi = WIFI_OFF;
	n = sys_menu_build(&u, rows, &b, &heading);
	k = reachable(rows, n, got, MENU_MAX_ROWS);

	printf("TortOS menu offline, what the cursor can reach:\n");
	/* No network needed to pair a headset, so it stays reachable offline -
	 * unlike the three rows above, which do need one. */
	ck(holds_id(&u, got, k, PM_NETPAGE), "Wi-Fi & Bluetooth is reachable with no network");
	ck(!holds_id(&u, got, k, PM_XFER), "OTH is skipped with no network");
	ck(!holds_id(&u, got, k, PM_SCRAPE), "Box Art is skipped with no network");
	ck(holds_id(&u, got, k, PM_SYSPAGE), "System Settings is reachable offline");
	ck(holds_id(&u, got, k, PM_ABOUT), "About is reachable");
	/* Play Time reads what is already stored and asks nothing of the network,
	 * so it stays reachable when everything else is grayed out. */
	ck(holds_id(&u, got, k, PM_STATS), "Play Time is reachable offline");
}

/* The row for `id` in a build. Rows come out in list order with the hidden
 * ones left out, so an enum index is only a position while nothing above it is
 * hidden; this asks the list which row is which. A row not shown reads as a
 * blank one, which says nothing and so cannot pass a check by accident. */
static const menu_row *by_id(const sys_ui *u, const menu_row *rows, int n, pm_row id)
{
	static const menu_row none;
	static menu_row page[MENU_MAX_ROWS];
	static menu_bufs pb;
	pm_row ids[PM_ROWS];
	int k, cnt = sys_menu_tortos_rows(u, ids);

	for (k = 0; k < cnt && k < n; k++)
		if (ids[k] == id) return &rows[k];
	/* ChaOS: a row on a page of its own (Wi-Fi & Bluetooth, System
	 * Settings): looked for on that page, as a player would open it */
	if (!u->net_page && !u->sys_page && !u->appearance && !u->rom_page) {
		int p;
		for (p = 0; p < 2; p++) {
			sys_ui v = *u;
			const char *h;
			int m;

			if (p == 0) v.net_page = true; else v.sys_page = true;
			m = sys_menu_build(&v, page, &pb, &h);
			cnt = sys_menu_tortos_rows(&v, ids);
			for (k = 0; k < cnt && k < m; k++)
				if (ids[k] == id) return &page[k];
		}
	}
	return &none;
}

static bool has_label(const menu_row *rows, int n, const char *label)
{
	int i;

	for (i = 0; i < n; i++)
		if (rows[i].label && !strcmp(rows[i].label, label)) return true;   /* a rule has none */
	return false;
}

/* A device with no radio at all, which is not the same as one whose radio is
 * off. Off keeps every row and says "needs Wi-Fi", because turning it on is
 * the fix; with no radio there is no fix, so the rows go. And a device that
 * has both radios, which is the Brick, must get every row in today's order,
 * or the build and the key handler would be reading two different menus. */
static void radio_less(void)
{
	sys_ui u;
	menu_bufs b;
	menu_row rows[MENU_MAX_ROWS];
	pm_row pm[PM_ROWS];
	sm_row sm[SM_ROWS];
	sm_muse_row mu[SM_MUSE_ROWS];
	const char *heading;
	int n, k, i;
	bool ok;

	memset(&u, 0, sizeof u);
	u.ss_have = true;   /* the full menu; its hiding is checked on its own */
	u.night = "Off";
	u.night_ok = true;
	u.name_speed = "Normal";
	u.list_view = "Normal";
	u.wifi = WIFI_OFF;
	u.cards = "Plain Jane";
	u.cards_dir = "Horizontal";
	u.menu_color = "ChaOS Orange";
	u.shader = "On";
	printf("a device with both radios:\n");
	k = sys_menu_tortos_rows(&u, pm);
	for (i = 1, ok = true; i < k; i++) if (pm[i] <= pm[i - 1]) ok = false;
	for (i = 0; i < k; i++)
		if (pm[i] == PM_THEME || pm[i] == PM_DIR || pm[i] == PM_SPEED ||
		    pm[i] == PM_LISTVIEW || pm[i] == PM_COLOR || pm[i] == PM_SHELF_FAV ||
		    pm[i] == PM_RECENT || pm[i] == PM_SHELF_MUSE || pm[i] == PM_SHELF_ORDER || pm[i] == PM_SHELF_ARRANGE || pm[i] == PM_SHELF_NAME || pm[i] == PM_ROMM || pm[i] == PM_HOMEBREW ||
		    pm[i] == PM_SYNC || pm[i] == PM_GBSORT || pm[i] == PM_DISCSETS || pm[i] == PM_WIFI ||
		    pm[i] == PM_BT || pm[i] == PM_AUDIO || pm[i] == PM_CHANNELS ||
		    pm[i] == PM_NIGHT || pm[i] == PM_CLOCK || pm[i] == PM_SHOWCLOCK ||
		    pm[i] == PM_SHOWBATT || pm[i] == PM_SHOWLINKS || pm[i] == PM_BATTWARN || pm[i] == PM_SLEEP) ok = false;
	/* The top level, in the enum's order, with the Appearance rows on their page
	 * and Appearance in their place */
	ck(k == TOP_ROWS && ok, "every TortOS row, in the enum's order");
    n = sys_menu_build(&u, rows, &b, &heading);
    ck(!has_label(rows, n, "Developer Tools"), "no Developer Tools without SSH service");
    u.devtools_have = true;
    n = sys_menu_build(&u, rows, &b, &heading);
    ck(n == TOP_ROWS + 1 && has_label(rows, n, "Developer Tools") &&
       by_id(&u, rows, n, PM_DEVTOOLS)->live && by_id(&u, rows, n, PM_DEVTOOLS)->opens,
       "Developer Tools opens when service installed");
    u.devtools_have = false;
    n = sys_menu_build(&u, rows, &b, &heading);
    ck(n == TOP_ROWS && !has_label(rows, n, "Updates"), "Brickby hides upstream updates");
    for (int service = 0; service <= 1; service++) {
        u.devtools_have = service != 0;
        n = sys_menu_build(&u, rows, &b, &heading);
        k = sys_menu_tortos_rows(&u, pm);
        ck(n == k, "drawn and keyed row counts agree");
        ck(n >= 2 && k == n && pm[n - 2] == PM_CONTROLS && pm[n - 1] == PM_ABOUT &&
           !strcmp(rows[n - 2].label, "Controls") && !strcmp(rows[n - 1].label, "About Brickby"),
           "Controls and About align with their own action IDs");
        if (service)
            ck(n >= 3 && k == n && pm[n - 3] == PM_DEVTOOLS &&
               !strcmp(rows[n - 3].label, "Developer Tools"), "Developer Tools retains its own action");
    }
    u.devtools_have = false;
    u.sys_page = true;
    n = sys_menu_build(&u, rows, &b, &heading);
    k = sys_menu_tortos_rows(&u, pm);
    ck(n == k && !has_label(rows, n, "Update Available Dot"), "Brickby hides upstream update dot");
    u.sys_page = false;

	u.overscan = "Off";
	u.color_correction = "Shader";
	k = sys_menu_system_rows(&u, sm);
	for (i = 0, ok = true; i < k; i++) if (sm[i] != (sm_row)i) ok = false;
	ck(k == SM_ROWS && ok, "every system row, in the enum's order");

	/* ChaOS: Get PortMaster until it is installed, then not */
	{
		pm_row ids2[PM_ROWS];
		int had = sys_menu_tortos_rows(&u, ids2), j, found = 0;

		for (j = 0; j < had; j++) if (ids2[j] == PM_PORTS) found = 1;
		ck(found, "Get PortMaster is there before it is installed");
		u.pm_have = true;
		k = sys_menu_tortos_rows(&u, ids2);
		for (j = 0, found = 0; j < k; j++) if (ids2[j] == PM_PORTS) found = 1;
		ck(!found && k == had - 1, "and gone once it is");
		u.pm_have = false;
	}
	u.no_wifi = true;
	u.no_bt = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	k = sys_menu_tortos_rows(&u, pm);
	printf("ChaOS menu, no radio at all:\n");
	ck(n == k && n == TOP_ROWS - 6, "six network-dependent rows fewer");
	ck(!has_label(rows, n, "Wi-Fi") && !has_label(rows, n, "Bluetooth"),
	   "no Wi-Fi, no Bluetooth");
	ck(!has_label(rows, n, XFER_NAME_WIFI) && !has_label(rows, n, XFER_NAME_CABLE) &&
	   !has_label(rows, n, "Box Art"),
	   "no ChaOS Transfer or ChaOS Wire, no Box Art");
	ck(!has_label(rows, n, "RetroAchievements") && !has_label(rows, n, "ScreenScraper"),
	   "and no sign-ins");
	ck(!has_label(rows, n, "Updates"), "and no Updates, which come over Wi-Fi");
	ck(has_label(rows, n, "System Settings") && has_label(rows, n, "Play Time") &&
	   has_label(rows, n, "Controls") && has_label(rows, n, "About Brickby") &&
	   !has_label(rows, n, "Wi-Fi & Bluetooth"),
	   "the rest is all there, System Settings with it, and no Wi-Fi & Bluetooth page");
	u.sys_page = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	ck(has_label(rows, n, "Audio Output") && has_label(rows, n, "Date & Time") &&
	   has_label(rows, n, "Show Clock") && has_label(rows, n, "Show Battery") &&
	   !has_label(rows, n, "Show Connectivity") &&
	   !has_label(rows, n, "Update Available Dot") && has_label(rows, n, "Battery Warnings") &&
	   !strcmp(heading, "System Settings"),
	   "System Settings holds the sound, the clock and the status line");
	u.sys_page = false;
	n = sys_menu_build(&u, rows, &b, &heading);
	k = sys_menu_tortos_rows(&u, pm);
	ck(pm[n - 1] == PM_ABOUT && !strcmp(rows[n - 1].label, "About Brickby") &&
	   pm[0] == PM_STATS && !strcmp(rows[0].label, "Play Time"),
	   "and the list names the rows the build drew, first to last");

	/* The GKD Pixel 2: no radio, and its files go over the USB cable. */
	u.cable_xfer = true;
	n = sys_menu_build(&u, rows, &b, &heading);
	k = sys_menu_tortos_rows(&u, pm);
	printf("ChaOS menu, no radio, files over the cable:\n");
	ck(n == k && n == TOP_ROWS - 5, "five rows fewer: the transfer row stays");
	for (i = 0; i < k && pm[i] != PM_XFER; i++) { }
	ck(i < k && !strcmp(rows[i].label, XFER_NAME_CABLE),
	   "as ChaOS Wire, where the list says it is");
	ck(i < k && rows[i].live && !rows[i].value, "live, and not asking for Wi-Fi");

	memset(&u, 0, sizeof u);
	u.ss_have = true;   /* the full menu; its hiding is checked on its own */
	u.night = "Off";
	u.night_ok = true;
	u.name_speed = "Normal";
	u.list_view = "Normal";
	u.games = true;
	u.no_wifi = true;
	u.sys_name = "NES"; u.sys_core = "nestopia";
	u.game_count = 3; u.shader = "Off"; u.overscan = "All Sides";
	n = sys_menu_build(&u, rows, &b, &heading);
	k = sys_menu_system_rows(&u, sm);
	printf("system menu, no radio at all:\n");
	ck(n == k && n == SM_ROWS - 2, "Box Art and unsupported correction go");
	ck(!has_label(rows, n, "Box Art"), "no Box Art");
	ck(sm[n - 1] == SM_RESCAN && !strcmp(rows[n - 1].label, "Rescan Folder"),
	   "Rescan Folder moves up into its place");

	k = sys_menu_muse_rows(false, false, true, mu);
	for (i = 0, ok = true; i < k; i++) if (mu[i] == SMM_ART) ok = false;
	ck(ok, "Muse loses Album Art too");
}

/* The bound is the point. An all-dead menu must terminate, not spin. */
static void step_terminates(void)
{
	menu_row dead[3];
	int i;

	for (i = 0; i < 3; i++) dead[i] = (menu_row){ "x", NULL, false };
	printf("a menu with nothing live:\n");
	ck(menu_step_sel(dead, 3, 1, +1) == 1, "forward stays put");
	ck(menu_step_sel(dead, 3, 1, -1) == 1, "backward stays put");
	ck(menu_step_sel(dead, 0, 0, +1) == 0, "an empty menu is survivable");
}

/* Walking down a list and back must end up looking at the top of it again.
 *
 * The list here is the game info screen as a scraped game builds it: Cheevos
 * and Year lead, and neither is a stop for the cursor. On the device on
 * 2026-09-16, one walk down to Favorite scrolled both off the top and nothing
 * afterwards brought them back - the window moved only when the CURSOR would
 * leave it, and no cursor can ever be up there.
 *
 * Walked rather than asserted at one position, because every single frame of
 * that walk was correct on its own. */
static void window_returns(void)
{
	menu_row rows[9];
	int vis = 8, first = 0, sel, i;

	for (i = 0; i < 9; i++) rows[i] = (menu_row){ "row", NULL, false };
	rows[2].live = rows[7].live = rows[8].live = true;   /* Synopsis, art, fav */

	printf("a list whose first two rows cannot be selected:\n");
	sel = menu_step_sel(rows, 9, 0, +1);
	ck(sel == 2, "opens on the first row that can be");
	first = menu_window_first(rows, 9, sel, vis, first);
	ck(first == 0, "and shows the rows above it");

	sel = menu_step_sel(rows, 9, sel, +1);
	first = menu_window_first(rows, 9, sel, vis, first);
	sel = menu_step_sel(rows, 9, sel, +1);
	first = menu_window_first(rows, 9, sel, vis, first);
	ck(sel == 8 && first == 1, "walking to the bottom scrolls the top away");

	sel = menu_step_sel(rows, 9, sel, -1);
	first = menu_window_first(rows, 9, sel, vis, first);
	ck(sel == 7 && first == 1, "one step back does not move the window");

	sel = menu_step_sel(rows, 9, sel, -1);
	first = menu_window_first(rows, 9, sel, vis, first);
	ck(sel == 2 && first == 0, "reaching the top row brings the top back");

	/* The cursor still wins when what is above it cannot fit. */
	for (i = 0; i < 9; i++) rows[i].live = false;
	rows[8].live = true;
	ck(menu_window_first(rows, 9, 8, 4, 0) == 5, "a cursor is never pushed off");
	ck(menu_window_first(rows, 9, 8, 9, 0) == 0, "a list that fits never scrolls");

	/* ChaOS: and below. Appearance ends in a rule and a note no cursor can
	 * reach: on the last row that can be chosen, they come into view. */
	for (i = 0; i < 9; i++) rows[i].live = i < 7;
	ck(menu_window_first(rows, 9, 6, 8, 0) == 1, "the note under the last row comes with it");
	ck(menu_window_first(rows, 9, 5, 8, 1) == 1, "and stays while the cursor is near it");
	ck(menu_window_first(rows, 9, 6, 2, 0) == 6, "but never pushes the cursor off");
}


/* What scrolls, and what is cut short.
 *
 * The rule reads "the row under the cursor, and rows the cursor can never
 * reach" - and it used to infer the second half from `live`, which is right
 * everywhere except the one list that uses `live` for something else. There
 * `live` means EARNED, so a long achievement title scrolled or was cut
 * depending on whether the player had it. Reported from the device
 * 2026-09-16. */
static void what_scrolls(void)
{
	menu_row live_row = { "a long label", "v", true };
	menu_row dead_row = { "a long label", "v", false };

	printf("which rows scroll:\n");
	ck(menu_row_moves(live_row, true, false), "the row under the cursor does");
	ck(!menu_row_moves(live_row, false, false), "one the cursor left does not");
	ck(menu_row_moves(dead_row, false, false),
	   "a row the cursor cannot reach does, having no other way to be read");

	/* A list whose cursor visits every row: `live` is about color there, so
	 * only the cursor decides. */
	ck(menu_row_moves(live_row, true, true), "with visits_all, the cursor still does");
	ck(menu_row_moves(dead_row, true, true), "and an unearned row under it does too");
	ck(!menu_row_moves(dead_row, false, true),
	   "but an unearned row elsewhere is cut like any other");
	ck(!menu_row_moves(live_row, false, true), "exactly like an earned one");
}


/* ---------- the game info screen ------------------------------------------ */

/* Five rows at most: the three that describe the game, then the two that do
 * something about it. The order reversed on 2026-09-17 - it used to lead with
 * what the cursor could act on - so it is asserted rather than assumed, which
 * is also how the old order got pinned and had to be unpinned here.
 *
 * What is NOT here is as deliberate as what is: no File, no Size, no Box Art
 * byte count, no Favorite, which Y does from the shelf, and no Saves, which
 * the carousel shows with the frames themselves. A row is easy to put back by
 * habit. */
static void info_rows(void)
{
	game_info gi;
	menu_row rows[GI_MAX];
	int got[GI_MAX], n, k, i;

	memset(&gi, 0, sizeof gi);
	snprintf(gi.cheevos, sizeof gi.cheevos, "12 of 78");
	gi.has_cheevos = true;
	gi.has_art = true;

	n = gi_rows(rows, &gi, true);
	printf("game info, nothing scraped, art present and a network:\n");
	ck(n == 4, "Cheevos and the art action, then ChaOS's favorite note under a rule");
	ck(!strcmp(rows[3].label, "Y on the shelf: add to Favorites"),
	   "the note says how to favorite it");
	ck(!strcmp(rows[0].label, "RetroAchievements"), "Cheevos leads when nothing describes the game");
	ck(!strcmp(val(&rows[0]), "12 of 78"), "and carries the count");
	ck(rows[0].live, "and opens the set, the way the in-game row does");
	ck(!strcmp(rows[1].label, "Replace Box Art"), "art present offers a replace");
	for (i = 0; i < n; i++) {
		if (!rows[i].label) continue;          /* the rule */
		ck(strcmp(rows[i].label, "File") != 0, "no File row");
		ck(strcmp(rows[i].label, "Size") != 0, "no Size row");
		ck(strcmp(rows[i].label, "Box Art") != 0, "no Box Art row");
		ck(strcmp(rows[i].label, "Favorite") != 0, "no Favorite row");
		ck(strcmp(rows[i].label, "Saves") != 0, "no Saves row");
	}
	k = reachable(rows, n, got, GI_MAX);
	ck(k == 2, "two stops: the set and the action");

	gi.has_cheevos = false;
	snprintf(gi.cheevos, sizeof gi.cheevos, "none");
	gi.has_art = false;
	n = gi_rows(rows, &gi, false);
	printf("game info, no set, no art and no network:\n");
	ck(!rows[0].live, "a game with no set has nothing to open");
	ck(!strcmp(rows[1].label, "Get Box Art"), "no art offers a get, not a replace");
	/* ChaOS: open offline too - a screenshot as the cover needs no network,
	 * and the choices inside say which do */
	ck(rows[1].live && !rows[1].value, "and opens offline, saying nothing");
	gi.is_fav = true;
	n = gi_rows(rows, &gi, false);
	ck(!strcmp(rows[n - 1].label, "Y on the shelf: remove from Favorites"),
	   "a favorite's note says how to take it off");
	gi.is_fav = false;
	k = reachable(rows, n, got, GI_MAX);
	ck(k == 1, "the art action is the one thing to choose");

	/* Scraped, which adds the three rows ABOVE Cheevos and nowhere else. The
	 * shapes below are the whole of what a scrape can leave behind. */
	gi.has_cheevos = true;
	snprintf(gi.cheevos, sizeof gi.cheevos, "12 of 78");
	gi.has_art = true;
	gi.scraped = true;
	gi.has_synopsis = true;
	snprintf(gi.year, sizeof gi.year, "1995");
	snprintf(gi.genre, sizeof gi.genre, "Platform,Shoot'em Up");
	n = gi_rows(rows, &gi, true);
	printf("game info, scraped with a year, a genre and prose:\n");
	ck(n == GI_MAX, "three rows more than an unscraped game");
	ck(!strcmp(rows[0].label, "Synopsis"), "what the game IS leads");
	ck(rows[0].live, "and opens, because the prose does not fit on a row");
	ck(!strcmp(rows[1].label, "Year") && !strcmp(val(&rows[1]), "1995"),
	   "then when it came out");
	ck(!strcmp(rows[2].label, "Genre") && !strcmp(val(&rows[2]), "Platform,Shoot'em Up"),
	   "then what kind, as the scrape joined it");
	ck(!strcmp(rows[3].label, "RetroAchievements"),
	   "then what there is to shoot for, which is worth seeing before starting");
	ck(!strcmp(rows[4].label, "Replace Box Art"), "and the action last");
	k = reachable(rows, n, got, GI_MAX);
	ck(k == 3, "three stops: the synopsis, the set and the action");

	gi.has_synopsis = false;
	n = gi_rows(rows, &gi, true);
	printf("game info, scraped with no prose:\n");
	ck(!strcmp(val(&rows[0]), "none"), "Synopsis says none");
	ck(!rows[0].live, "and does nothing, the way the in-game Cheevos row does");

	gi.year[0] = '\0';
	gi.has_synopsis = true;
	n = gi_rows(rows, &gi, true);
	printf("game info, scraped with no year:\n");
	ck(n == GI_MAX - 1, "the Year row is simply absent");
	ck(!strcmp(rows[0].label, "Synopsis"), "and Synopsis still leads");
	ck(!strcmp(rows[1].label, "Genre"), "with the genre where the year was");

	gi.genre[0] = '\0';
	n = gi_rows(rows, &gi, true);
	printf("game info, scraped with neither year nor genre:\n");
	ck(n == GI_MAX - 2, "both are simply absent");
	ck(!strcmp(rows[1].label, "RetroAchievements"), "leaving the prose and the two actions");
}


/* ---------- the in-game menu ---------------------------------------------- */

/* Cheevos is the only row that can be dead, and it is dead exactly when the
 * game has no set. Everything else is always something A does. */
static void ingame_rows(void)
{
	gm_ui u;
	gm_bufs b;
	menu_row rows[GM_SHOWN];
	int got[GM_SHOWN], n, k;

	memset(&u, 0, sizeof u);
	u.shader = "On"; u.overlay = NULL; u.earned = 12; u.total = 40;
	u.palette = "DMG Green";
	u.color_correction = "Off";
	u.interpolation = "Bilinear";
	u.shots = 3; u.shot_said = NULL;
	n = gm_rows(&u, rows, &b);

	printf("in-game menu, a game with a set:\n");
	ck(n == GM_SHOWN, "thirteen rows, then a rule and a note");
	ck(!strcmp(rows[GM_SHOT].label, "Take Screenshot") && rows[GM_SHOT].live,
	   "Take Screenshot is always there");
	ck(!strcmp(val(&rows[GM_SHOTS]), "3") && rows[GM_SHOTS].live,
	   "Screenshots counts this game's, and opens them");
	ck(ROW_IS_NOTE(rows[GM_ROWS + 1]) && !strcmp(rows[GM_ROWS + 1].label, "Hold " CTL_PEEK_NAME " to see the game"),
	   "the note names the button that shows the game");
	ck(!strcmp(rows[GM_CONTINUE].label, "Continue"), "Continue leads");
	ck(rows[GM_FILTER].cycles && !strcmp(val(&rows[GM_FILTER]), "Bilinear"), "interpolation is independently selectable");
	ck(rows[GM_CC].cycles && !strcmp(val(&rows[GM_CC]), "Off"), "correction is independent of shader");
	ck(!strcmp(val(&rows[GM_SHADER]), "On"), "Shader carries its state");
	ck(!strcmp(val(&rows[GM_OVERLAY]), "None"), "Overlay says None with none chosen");
	ck(!strcmp(val(&rows[GM_CHEEVOS]), "12 / 40"), "Cheevos counts the set");
	ck(rows[GM_CHEEVOS].live, "and is reachable");
	ck(!strcmp(rows[GM_CHEATS].label, "Cheats") && !strcmp(val(&rows[GM_CHEATS]), "Off")
	   && rows[GM_CHEATS].opens, "Cheats says Off, and opens");
	k = reachable(rows, n, got, GM_ROWS);
	ck(k == GM_ROWS, "all pause rows are reachable");
	ck(!strcmp(val(&rows[GM_PALETTE]), "DMG Green") && rows[GM_PALETTE].opens &&
	   !rows[GM_PALETTE].cycles, "GB palette displays its value and opens its own page");
	{
		menu_row pal[GP_ROWS];
		ck(gp_rows(pal, "DMG Green", "2", false) == GP_ROWS, "three palette page rows");
		ck(pal[GP_SELECT].live && pal[GP_SELECT].cycles && !strcmp(val(&pal[GP_SELECT]), "DMG Green"),
		   "palette cycles on its own page");
		ck(pal[GP_IMPORT].live && !strcmp(val(&pal[GP_IMPORT]), "2"), "import and count on palette page");
		ck(!pal[GP_REMOVE].live && !pal[GP_REMOVE].opens, "built-ins cannot be removed");
		gp_rows(pal, "Digby-Dusk", "2", true);
		ck(pal[GP_REMOVE].live && pal[GP_REMOVE].opens, "imported palette can be removed");
	}
	u.palette = NULL;
	gm_rows(&u, rows, &b);
	ck(!rows[GM_PALETTE].live && !rows[GM_PALETTE].opens, "no palette for non-DMG games");
	u.palette = "DMG Green";

	u.cheats_on = 2; u.cheated = true;
	n = gm_rows(&u, rows, &b);
	printf("in-game menu, with cheats on:\n");
	ck(!strcmp(val(&rows[GM_CHEATS]), "2 On"), "Cheats counts those on");
	ck(!strcmp(val(&rows[GM_CHEEVOS]), "Paused") && rows[GM_CHEEVOS].live,
	   "achievements say Paused, and can still be looked at");
	u.cheats_on = 0; u.cheated = false;

	u.earned = 0; u.total = 0; u.shots = 0;
	n = gm_rows(&u, rows, &b);
	printf("in-game menu, a game with no set and no screenshots:\n");
	ck(!strcmp(val(&rows[GM_CHEEVOS]), "none"), "Cheevos says none");
	ck(!rows[GM_CHEEVOS].live, "and does nothing");
	ck(!strcmp(val(&rows[GM_SHOTS]), "none") && !rows[GM_SHOTS].live,
	   "Screenshots says none, and does nothing");
	k = reachable(rows, n, got, GM_ROWS);
	ck(k == GM_ROWS - 2, "cursor skips both unavailable rows");

	u.no_overlays = true;
	n = gm_rows(&u, rows, &b);
	ck(!rows[GM_OVERLAY].live && !rows[GM_OVERLAY].cycles,
	   "no overlay fits the Display Mode: Overlay is dim, with nothing to choose");
	ck(!holds(got, k, GM_SHOTS), "never resting on Screenshots");
	ck(!holds(got, k, GM_CHEEVOS), "and never rests on it");
	ck(holds(got, k, GM_QUIT) && holds(got, k, GM_CONTINUE),
	   "the rows either side of it still work");
}

/* The save slots, and the one constant that survived a rename by being written
 * out as a number.
 *
 * The carousel's Auto entry mapped to a hardcoded 9 - MinUI's number for the
 * resume slot. When it was renamed to "auto" on 2026-08-27 every use of the
 * CONSTANT was updated and the literal was missed, so Load -> Auto asked for a
 * `.9.state` that could not exist. Ten days later that turned into a wedged
 * device, because the rejection it caused was misread as a dead emulator.
 *
 * Cheap to assert, and it is the assertion that was missing. */
static void slots(void)
{
	int i;

	printf("save slots:\n");
	ck(gm_slot_at(0) == SLOT_AUTO, "the carousel's first entry is the resume slot");
	ck(gm_slot_at(0) != 9, "and is not MinUI's number for it");
	for (i = 1; i <= GM_SLOTS; i++)
		ck(gm_slot_at(i) == i, "a numbered slot maps to itself");

	/* The resume slot must not collide with one the player can pick, or a
	 * save to the last slot would overwrite the state the exit funnel owns. */
	ck(SLOT_AUTO > GM_SLOTS, "the resume slot is outside the numbered range");
}

/* Where Save lands. A double-tap of A used to overwrite slot 1 every time,
 * which is the slot most likely to hold something wanted. */
static void save_slot(void)
{
    bool have[GM_SLOTS + 1] = { false };
    struct timespec modified[GM_SLOTS + 1] = { 0 };
    int i;

    printf("rotating save slots:\n");

    ck(gm_save_slot(have, modified) == SLOT_ROT_FIRST,
       "starts at Rotating 1");

    ck(gm_latest_slot(have, modified) == 0,
       "nothing available to quick load");

    have[SLOT_MANUAL] = true;
    modified[SLOT_MANUAL].tv_sec = 1;

    ck(gm_save_slot(have, modified) == SLOT_ROT_FIRST,
       "manual save does not affect rotation");

    for (i = SLOT_ROT_FIRST; i <= SLOT_ROT_LAST; i++) {
        ck(gm_save_slot(have, modified) == i,
           "fills empty rotating slots in order");

        have[i] = true;
        modified[i].tv_sec = 100 + i;
    }

    ck(gm_save_slot(have, modified) == SLOT_ROT_FIRST,
       "full rotation returns to oldest save");

    ck(gm_latest_slot(have, modified) == SLOT_ROT_LAST,
       "quick load selects most recent save");

    for (i = SLOT_ROT_FIRST; i <= SLOT_ROT_LAST; i++) {
        ck(gm_save_slot(have, modified) == i,
           "rotation continues when full");

        modified[i].tv_sec = 200 + i;

        ck(gm_latest_slot(have, modified) == i,
           "most recent save follows rotation");
    }

    have[4] = false;

    ck(gm_save_slot(have, modified) == 4,
       "empty rotating slot used before overwrite");

    printf("manual and Auto protection:\n");

    have[SLOT_MANUAL] = false;

    ck(gm_save_slot(have, modified) >= SLOT_ROT_FIRST,
       "even an empty manual slot is protected");

    have[0] = true;

    ck(gm_save_slot(have, modified) != SLOT_AUTO,
       "Auto is never selected");

    /* Exercise every possible occupancy pattern. */
    for (int mask = 0; mask < (1 << GM_SLOTS); mask++) {
        for (i = 1; i <= GM_SLOTS; i++)
            have[i] = (mask >> (i - 1)) & 1;

        int slot = gm_save_slot(have, modified);

        ck(slot >= SLOT_ROT_FIRST &&
           slot <= SLOT_ROT_LAST,
           "automatic save stays within rotation");
    }
}
/* Card sets. The rules are in cards.h so they can be checked without a
 * renderer, a device or a directory to read. */
static void card_sets(void)
{
	int i, j, ok;

	printf("card sets:\n");
	ck(CARD_SET_COUNT >= 2, "there is something to switch between");
	ck(CARDS_SIGNATURE(cards_index(CARDS_DEFAULT)), "Signature is the default");
    ck(!strcmp(CARD_SETS[cards_index("classic")].dir, CARDS_FALLBACK_ART), "classic art remains the fallback");
	/* Anything that falls back lands on the default set, so that set is the one
	 * that must never leave a card unnamed. */
	ck(CARD_SETS[cards_index("classic")].labeled, "fallback art names its systems");

	for (i = 0, ok = 1; i < CARD_SET_COUNT; i++) {
		/* a drawn set (ChaOS Pixel Names) has no directory, and says so */
		if (!CARD_SETS[i].id[0] || (!CARD_SETS[i].dir[0] && !CARDS_DRAWN(i) && !CARDS_NATIVE(i)) ||
		    !CARD_SETS[i].name[0])
			ok = 0;
		/* The directory goes into a path. A separator in it would build a
		 * path nobody meant. */
		if (strchr(CARD_SETS[i].dir, '/') || strchr(CARD_SETS[i].dir, '\\')) ok = 0;
	}
	ck(ok, "every set has a non-empty id, dir and name, and no separators");
	for (i = 0, ok = 0; i < CARD_SET_COUNT; i++)
		if (!strcmp(CARD_SETS[i].id, "pixel") && CARDS_DRAWN(i) && CARD_SETS[i].labeled &&
		    !strcmp(CARD_SETS[i].name, "ChaOS Pixel Cards") && !CARDS_BIG(i)) ok++;
	ck(ok == 1, "ChaOS Pixel Cards is a drawn set whose cards name their systems");
	for (i = 0, ok = 0; i < CARD_SET_COUNT; i++)
		if (CARDS_BIG(i) && CARDS_DRAWN(i) && CARD_SETS[i].labeled &&
		    !strcmp(CARD_SETS[i].name, "ChaOS Pixel Names")) ok++;
	ck(ok == 1, "ChaOS Pixel Names is the names alone, drawn");

	/* Ids and names must be unique - one is what gets written down and the
	 * other is what gets read off the row. Directories must NOT have to be:
	 * a preset is art and presentation together, so two of them drawing the
	 * same folder a different way is the point, not a mistake. */
	for (i = 0, ok = 1; i < CARD_SET_COUNT; i++)
		for (j = 0; j < i; j++) {
			if (!strcmp(CARD_SETS[i].id, CARD_SETS[j].id)) ok = 0;
			if (!strcmp(CARD_SETS[i].name, CARD_SETS[j].name)) ok = 0;
		}
	ck(ok, "no two sets share an id or a name");

	printf("Brickby List viewport and legacy isolation:\n");
    {
        int native = cards_index("brickby-list");
        ck(CARDS_NATIVE(native) && !CARDS_DRAWN(native) && !CARDS_PIXEL_UI(native),
           "native is neither a legacy card nor a pixel theme");
        ck(cards_dir_fit(native, 2) == 0 && !cards_dir_allowed(native, 1),
           "native parks legacy directions");
        ck(brickby_list_first(0, 0, 8) == 0 && brickby_list_first(3, 2, 8) == 0,
           "empty and short lists fit");
        for (int at = 0; at < 10000; at++) {
            int first = brickby_list_first(10000, at, 8);
            if (first < 0 || first > 9992 || at < first || at >= first + 8) {
                ck(0, "selected row always visible in long libraries"); break;
            }
        }
        ck(brickby_list_first(10000, 9999, 8) == 9992 &&
           brickby_list_first(10000, 0, 8) == 0, "viewport clamps both ends");
        sys_ui u = { .appearance = true, .native_theme = true,
                     .cards = "Brickby List", .cards_dir = "Horizontal" };
        pm_row ids[PM_ROWS]; int n = sys_menu_tortos_rows(&u, ids), theme = 0, color = 0;
        for (int j = 0; j < n; j++) {
            ck(ids[j] != PM_DIR && ids[j] != PM_SPEED && ids[j] != PM_LISTVIEW,
               "legacy layout options not offered on native theme");
            if (ids[j] == PM_THEME) theme++;
            if (ids[j] == PM_COLOR) color++;
        }
        ck(theme == 1 && color == 1, "theme and list accent remain switchable");
        ck(!brickby_game_split(native, false) && !brickby_game_split(cards_index("classic"), false), "text and legacy shelves untouched");
        int signature = cards_index("brickby-signature");
        ck(CARDS_SIGNATURE(signature) && !CARDS_NATIVE(signature) && !CARDS_DRAWN(signature), "Signature uses existing artwork, not the list renderer");
        int light = cards_index("brickby-light");
        ck(CARDS_LIGHT(light) && light != signature && CARDS_GRAPHICAL(light), "Light is separate");
        int hunter = cards_index("space-hunter");
        ck(CARDS_SPACE_HUNTER(hunter) && CARDS_GRAPHICAL(hunter) && !CARDS_NATIVE(hunter) &&
           !strcmp(CARD_SETS[hunter].name, "Space Hunter"), "Space Hunter is a separate graphical theme");
        ck(SPACE_HUNTER_ORANGE == 0xFF951Fu && SPACE_HUNTER_RED == 0xA62128u &&
           SPACE_HUNTER_GREEN == 0x62E66Bu, "Space Hunter palette exact");
        int themes[] = {signature, light, hunter};
        for (int j = 0; j < 3; j++) {
            int set = themes[j];
            ck(brickby_game_split(set, false) && !brickby_game_split(set, true), "split game shelf only, Muse stays graphical");
            ck(cards_dir_allowed(set, 0) && cards_dir_allowed(set, 1) && !cards_dir_allowed(set, 2), "graphical themes allow both directions, not cube");
            ck(cards_dir_step_for(set, 1, 1) == 0 && cards_dir_step_for(set, 0, -1) == 1, "direction wraps past cube");
        }
        ck(brickby_gold(0) == 0xF3B61Fu && brickby_purple(0) == 0x36013Fu && brickby_gold(1) == 0xD6BC85u && brickby_purple(1) == 0x7F5A83u && BRICKBY_BLACK == 0 && BRICKBY_WHITE == 0xFFFFFFu, "both palettes exact");
        ck(MENU_COLORS[menu_color_index(BRICKBY_LIST_ACCENT_DEFAULT)].rgb == 0xF3B61Fu, "List sunflower default");
        sys_ui graphic = {.appearance = true, .graphical_theme = true, .cards = "Brickby Signature", .cards_dir = "Vertical"};
        int dir = 0;
        n = sys_menu_tortos_rows(&graphic, ids);
        for (int j = 0; j < n; j++) {
            if (ids[j] == PM_DIR) dir++;
            ck(ids[j] != PM_COLOR, "graphical palette fixed");
        }
        ck(dir == 1, "graphical direction visible");
        int slots[2]; float offsets[2];
        ck(brickby_slide_slots(0.0f, 0, slots, offsets) == 0, "empty slide");
        ck(brickby_slide_slots(0.5f, 1, slots, offsets) == 1 && slots[0] == 0 && offsets[0] == 0.0f, "single shelf static");
        ck(brickby_slide_slots(2.0f, 4, slots, offsets) == 1 && slots[0] == 2 && offsets[0] == 0.0f, "settled slide");
        ck(brickby_slide_slots(1.25f, 4, slots, offsets) == 2 && slots[0] == 1 && slots[1] == 2 && offsets[0] == -0.25f && offsets[1] == 0.75f, "two sliding slots");
        ck(brickby_slide_slots(3.75f, 4, slots, offsets) == 2 && slots[0] == 3 && slots[1] == 0, "forward wrap");
        ck(brickby_slide_slots(-0.25f, 4, slots, offsets) == 2 && slots[0] == 3 && slots[1] == 0 && offsets[0] == -0.75f && offsets[1] == 0.25f, "reverse wrap");
        ck(brickby_slide_slots(0.5f, 2, slots, offsets) == 2 && slots[0] != slots[1], "two-shelf ring distinct");
        for (int set = 0; set < CARD_SET_COUNT; set++)
            ck(cards_top_down(set) == CARDS_BRICKBY(set), "only native themes read top down");
        for (int k = 0; k < 15; k++) {
            ck(brickby_rail_index((float)k, 15) == (float)(14-k), "top-down rail slot");
            int x, y;
            brickby_dot_position(true, 1024, 768, 400, 15, k, &x, &y);
            ck(x == 54 && y == 400 + (k - 7) * 28, "Vertical dots run down the left of the stage");
            brickby_dot_position(false, 1024, 768, 400, 15, k, &x, &y);
            ck(x == 512 + (k - 7) * 28 && y == 688, "Horizontal dots run across the bottom");
        }
        int x, y;
        brickby_dot_position(false, 1024, 768, 400, 1, 0, &x, &y);
        ck(x == 512 && y == 688, "single Horizontal dot stays centered");
        ck(brickby_dot_count(0) == 0 && brickby_dot_selected(0, 0) == -1, "empty rail has no selection");
        ck(brickby_dot_count(32) == 15 && brickby_dot_selected(32, 31) == 14 &&
           brickby_dot_selected(32, 0) == 0, "capped indicator keeps both wrap endpoints");
        ck(brickby_dot_selected(4, 2) == 2, "small shelf keeps exact selected slot");
        ck(brickby_rail_index(0.5f, 4) == 2.5f, "continuous reversed rail");
        ck(brickby_rail_index(3.75f, 4) == -0.75f && brickby_rail_index(-0.25f, 4) == 3.25f, "rail wraps in both directions");
        u.shelf_page = true;
        n = sys_menu_tortos_rows(&u, ids);
        for (int j = 0; j < n; j++)
            ck(ids[j] != PM_LISTVIEW && ids[j] != PM_SHELF_NAME,
               "native shelf settings omit legacy layout and shelf name");
    }
    printf("choosing one by id:\n");
	ck(cards_index("fancy") == 1, "a known id selects its set");
	ck(cards_index("classic") == 0, "legacy IDs stay stable");

	/* The setting outlives the directory. A set that is removed, or a card
	 * written by a build that had one more, must not leave the shelf blank. */
	ck(cards_index("no-such-set") == cards_index(CARDS_DEFAULT), "an unknown id falls back to the default");
	ck(cards_index("") == cards_index(CARDS_DEFAULT), "so does an empty one");
	ck(cards_index(NULL) == cards_index(CARDS_DEFAULT), "and so does none at all");

	printf("which way the shelves run:\n");
	ck(CARD_DIR_COUNT == 3, "three directions");
	/* Both is the two-axis surface, and it runs its systems vertically. A
	 * mode that says otherwise would send the system turn along the axis its
	 * games are already using. */
	ck(CARD_DIRS[2].both && CARD_DIRS[2].vertical,
	   "Both is vertical as well, since systems still run that way");
	ck(!CARD_DIRS[0].both && !CARD_DIRS[1].both,
	   "and it is the only one that merges the two shelves");
	ck(!strcmp(CARD_DIRS[0].id, CARDS_DIR_DEFAULT),
	   "the first is the default one");
	ck(!CARD_DIRS[0].vertical, "which is the horizontal row the shelf has always been");
	ck(CARD_DIRS[1].vertical, "and the other one actually differs");
	ck(cards_dir_index("vertical") == 1, "a known id selects its direction");
	/* Same rule as the themes: the setting outlives what it names. */
	ck(cards_dir_index("sideways") == 0, "an unknown id falls back to horizontal");
	ck(cards_dir_index(NULL) == 0, "and so does none at all");
	ck(cards_dir_step(0, 1) == 1 && cards_dir_step(2, 1) == 0, "stepping wraps");
	ck(cards_dir_step(0, -1) == CARD_DIR_COUNT - 1, "in both directions");

	/* The ChaOS themes leave some directions out. */
	{
		int pix = cards_index("pixel"), big = cards_index("pixelbig");
		int cls = cards_index("classic");
		ck(CARD_DIRS[2].both && cards_dir_allowed(cls, 2) && cards_dir_allowed(cls, 1),
		   "the plain themes keep all three");
		ck(!cards_dir_allowed(pix, 2) && cards_dir_allowed(pix, 1),
		   "Pixel Cards has no Cubic but keeps Vertical");
		ck(!cards_dir_allowed(big, 2) && !cards_dir_allowed(big, 1) && cards_dir_allowed(big, 0),
		   "Pixel Names is Horizontal only");
		ck(cards_dir_step_for(pix, 1, 1) == 0 && cards_dir_step_for(pix, 0, 1) == 1,
		   "stepping on Pixel Cards skips Cubic");
		ck(cards_dir_step_for(big, 0, 1) == 0 && cards_dir_step_for(big, 0, -1) == 0,
		   "Pixel Names has nowhere else to step");
		ck(cards_dir_fit(pix, 2) == 0 && cards_dir_fit(big, 1) == 0 && cards_dir_fit(cls, 2) == 2,
		   "a direction the set cannot show falls back to Horizontal, and no other");
	}

	printf("stepping through them:\n");
	ck(cards_step(0, 1) == 1, "forward");
	ck(cards_step(CARD_SET_COUNT - 1, 1) == 0, "and wraps at the end");
	ck(cards_step(0, -1) == CARD_SET_COUNT - 1, "back wraps too");
	for (i = 0, ok = 1; i < CARD_SET_COUNT; i++) {
		int k = cards_step(i, 1);
		if (k < 0 || k >= CARD_SET_COUNT || k == i) ok = 0;
	}
	ck(ok, "a step always lands on a different, real set");
}

/* ---------- ChaOS: the shader's settings ---------------------------------- */

static void look_rows(void)
{
	look_settings st;
	look_param ps[LP_COUNT];
	char v[32], name[64];
	int n, i;
	bool ok;
	FILE *f;

	printf("shader settings, a Game Boy's as recommended:\n");
	look_recommended(LOOK_GB, &st);
	look_format(&st, LP_GAME_SYSTEM, v, sizeof v);
	ck(st.on && !strcmp(v, "Game Boy"), "on, and Game System reads Game Boy");
	look_format(&st, LP_BACKING_COLOR, v, sizeof v);
	ck(!strcmp(v, "DMG / Pocket"), "the Pocket's backing, named for the DMG and Pocket");
	look_recommended(LOOK_GBC, &st);
	look_format(&st, LP_BACKING_COLOR, v, sizeof v);
	ck(!strcmp(v, "GBC / GBA"), "a Game Boy Color's is the grey, named GBC / GBA");
	look_recommended(LOOK_GBA, &st);
	look_format(&st, LP_GAME_SYSTEM, v, sizeof v);
	ck(!strcmp(v, "GBA"), "a GBA's is the original GBA");
	look_format(&st, LP_BACKING_COLOR, v, sizeof v);
	ck(!strcmp(v, "GBC / GBA"), "with the grey backing");
	ck(st.v[LP_GRID_WIDTH] == 0.30f, "and a Grid line wide enough to show at 4x");
	ck(look_console_of("GBC") == LOOK_GBC && look_shader_of(LOOK_GBC) == LS_PT,
	   "the Game Boys have PT");
	ck(look_shader_of(look_console_of("NES")) == LS_CRT && look_shader_of(look_console_of("SFC")) == LS_CRT &&
	   look_shader_of(look_console_of("MD")) == LS_CRT && look_shader_of(look_console_of("SMS")) == LS_CRT &&
	   look_shader_of(look_console_of("PCE")) == LS_CRT, "the five TV consoles have crt-lottes-fast");
	ck(look_shader_of(look_console_of("GG")) == LS_LCD && look_shader_of(look_console_of("NGP")) == LS_LCD &&
	   look_shader_of(look_console_of("NGPC")) == LS_LCD, "Game Gear and the Neo Geo Pockets have lcd3x");
	ck(look_console_of("FAV") == LOOK_NONE && look_shader_of(LOOK_NONE) == LS_NONE,
	   "anything else has none");
	ck(!strcmp(look_console_name(look_console_of("NGPC")), "ngpc"), "Diatom knows a console by its tag in lower case");

	printf("shader settings, values in words:\n");
	look_format(&st, LP_TRANSPARENCY, v, sizeof v);
	ck(!strcmp(v, "10%"), "a fraction reads as a percent");
	look_format(&st, LP_DARKEN, v, sizeof v);
	ck(!strcmp(v, "Off"), "nothing darkened reads Off");
	st.v[LP_PIXEL_EFFECT] = 1;
	ck(look_step(&st, LP_PIXEL_EFFECT, +1, 5) && st.v[LP_PIXEL_EFFECT] == 2,
	   "Grid cycles to LCD Dot, one choice at a time even held");
	look_format(&st, LP_PIXEL_EFFECT, v, sizeof v);
	ck(!strcmp(v, "LCD Dot"), "LCD Dot is named correctly");
	ck(look_step(&st, LP_PIXEL_EFFECT, +1, 5) && st.v[LP_PIXEL_EFFECT] == 0,
	   "LCD Dot wraps to Off");
	ck(look_set_named(&st, "PT_PIXEL_EFFECT", 2) && st.v[LP_PIXEL_EFFECT] == 2,
	   "stored LCD Dot selection is preserved");
	st.v[LP_TRANSPARENCY] = 0.98f;
	look_step(&st, LP_TRANSPARENCY, +1, 5);
	ck(st.v[LP_TRANSPARENCY] == 1.0f, "a number stops at its end");
	ck(!look_step(&st, LP_TRANSPARENCY, +1, 1), "and says nothing changed there");
	st.v[LP_TRANSPARENCY] = 0.10f;
	look_step(&st, LP_TRANSPARENCY, +1, 5);
	look_format(&st, LP_TRANSPARENCY, v, sizeof v);
	ck(!strcmp(v, "15%"), "held, it moves five steps at once");

	printf("shader settings, only the rows that matter:\n");
	st.v[LP_PIXEL_EFFECT] = 1;
	n = look_group_rows(&st, LS_PT, LG_PIXELS, ps);
	ck(n == 4 && ps[0] == LP_PIXEL_EFFECT, "Grid: the effect, gap color and two grid rows");
	for (i = 0, ok = true; i < n; i++) if (ps[i] == LP_DOT_SIZE) ok = false;
	ck(ok, "Grid hides LCD Dot rows");
	st.v[LP_PIXEL_EFFECT] = 2;
	n = look_group_rows(&st, LS_PT, LG_PIXELS, ps);
	ck(n == 6 && ps[0] == LP_PIXEL_EFFECT && ps[1] == LP_GAP_COLOR &&
	   ps[2] == LP_DOT_SIZE && ps[3] == LP_DOT_SOFTNESS &&
	   ps[4] == LP_DOT_GAP_OPACITY && ps[5] == LP_DOT_MIN_BRIGHTNESS,
	   "LCD Dot shows its four controls and gap color, not Grid controls");
	ck(look_preset_current(LOOK_GBA, &st) == LOOK_PRESET_CUSTOM,
	   "LCD Dot is a custom shader setting");
	st.any_size = true;
	ck(look_group_rows(&st, LS_PT, LG_PIXELS, ps) == 0,
	   "Aspect or Stretch: no Pixel Effect rows, as it is drawn only at Integer");
	st.any_size = false;
	st.v[LP_PIXEL_EFFECT] = 0;
	ck(look_group_rows(&st, LS_PT, LG_PIXELS, ps) == 1, "Off: only the effect itself");
	st.v[LP_GLARE_AND_SHEEN] = 0;
	ck(look_group_rows(&st, LS_PT, LG_LIGHT, ps) == 1, "glare off: only its switch");
	st.v[LP_GLARE_AND_SHEEN] = 1;
	ck(look_group_rows(&st, LS_PT, LG_LIGHT, ps) == 10, "glare on: its nine settings, ripple size waiting on ripple");
	ck(!look_param_shown(&st, LP_WHITE_LEVEL), "white detection only for a Manual game system");

	printf("crt-lottes-fast and lcd3x, on their own pages:\n");
	look_recommended(LOOK_MD, &st);
	ck(st.v[LP_CRT_CURVATURE] == 0 && st.v[LP_CRT_MASK] == 1 && st.v[LP_CRT_GAMMA] == 2.4f,
	   "a Genesis starts flat, the rest the shader's own defaults");
	n = look_group_rows(&st, LS_CRT, LG_PAGE, ps);
	for (i = 0, ok = true; i < n; i++)
		if (look_params[ps[i]].shader != LS_CRT || ps[i] == LP_CRT_CORNER || ps[i] == LP_CRT_TRINITRON) ok = false;
	ck(n == 6 && ok, "flat: six rows, no corner or Trinitron, nothing of PT's");
	st.v[LP_CRT_CURVATURE] = 0.02f;
	ck(look_group_rows(&st, LS_CRT, LG_PAGE, ps) == 8, "curved: all eight");
	st.v[LP_CRT_MASK] = 0;
	ck(look_group_rows(&st, LS_CRT, LG_PAGE, ps) == 7, "no mask: no mask strength");
	ck(look_group_rows(&st, LS_PT, LG_PAGE, ps) == 0, "PT has nothing on its own page");
	look_format(&st, LP_CRT_MASK, v, sizeof v);
	ck(!strcmp(v, "Off"), "the mask reads in words");
	st.v[LP_CRT_MASK] = 3;
	look_format(&st, LP_CRT_MASK, v, sizeof v);
	ck(!strcmp(v, "Shadow Mask"), "the shadow mask by name");
	look_format(&st, LP_CRT_CORNER, v, sizeof v);
	ck(!strcmp(v, "3"), "the corner in whole numbers");
	look_recommended(LOOK_NGP, &st);
	ck(look_group_rows(&st, LS_LCD, LG_PAGE, ps) == 2 && ps[0] == LP_LCD_SCANLINES,
	   "lcd3x: its two settings");
	ck(look_set_named(&st, "brighten_lcd", 7.5f) && st.v[LP_LCD_STRIPES] == 7.5f,
	   "lcd3x's names are read back");
	ok = look_write_cfg("/tmp/menu-check-look.cfg", LOOK_NGP, &st);
	n = 0;
	if (ok && (f = fopen("/tmp/menu-check-look.cfg", "r"))) {
		char line[128];
		bool con = false, pt = false;
		while (fgets(line, sizeof line, f)) {
			if (!strcmp(line, "console = ngp\n")) con = true;
			if (!strncmp(line, "PT_", 3) || !strncmp(line, "MASK", 4)) pt = true;
			if (!strncmp(line, "brighten_", 9)) n++;
		}
		fclose(f);
		ok = con && !pt;
	}
	ck(ok && n == 2, "Diatom gets the console and lcd3x's two, nobody else's");
	ck(!look_write_cfg("/tmp/menu-check-look.cfg", LOOK_NONE, &st), "and no file for a console with none");

	printf("shader settings, what Diatom is sent:\n");
	look_recommended(LOOK_GBC, &st);
	st.on = false;
	st.v[LP_PIXEL_EFFECT] = 2;
	ok = look_write_cfg("/tmp/menu-check-look.cfg", LOOK_GBC, &st);
	n = 0;
	if (ok && (f = fopen("/tmp/menu-check-look.cfg", "r"))) {
		char line[128];
		bool con = false, off = false, dot = false;
		while (fgets(line, sizeof line, f)) {
			if (!strcmp(line, "console = gbc\n")) con = true;
			if (!strcmp(line, "enabled = 0\n")) off = true;
			if (!strcmp(line, "PT_PIXEL_EFFECT = 2\n")) dot = true;
			if (!strncmp(line, "PT_", 3)) n++;
		}
		fclose(f);
		ok = con && off && dot;
	}
	ck(ok && n == LP_CRT_MASK, "the console, off, LCD Dot and every PT parameter by name");
	ck(look_set_named(&st, "PT_DOT_SIZE", 5.0f) && st.v[LP_DOT_SIZE] == 0.9f,
	   "a stored value is read back within range");
	ck(!look_set_named(&st, "PT_NO_SUCH", 1.0f), "and an unknown name is refused");

	printf("a Game Boy drawn with lcd3x:\n");
	look_recommended(LOOK_GB, &st);
	look_step(&st, LP_PT_STYLE, +1, 1);
	ck(look_active_shader(LOOK_GB, &st) == LS_LCD && !strcmp(look_style_name(LOOK_GB, &st), "lcd3x"),
	   "Style lcd3x draws with lcd3x and says so");
	ck(look_param_kept(LOOK_GB, LP_LCD_SCANLINES) && look_param_kept(LOOK_GB, LP_PT_STYLE) &&
	   !look_param_kept(LOOK_GB, LP_CRT_MASK) && !look_param_kept(LOOK_NGP, LP_PT_STYLE),
	   "lcd3x's settings are kept for a Game Boy, and nobody's else");
	ok = look_write_cfg("/tmp/menu-check-look.cfg", LOOK_GB, &st);
	n = 0;
	if (ok && (f = fopen("/tmp/menu-check-look.cfg", "r"))) {
		char line[128];
		bool sty = false, pt = false;
		while (fgets(line, sizeof line, f)) {
			if (!strcmp(line, "style = lcd3x\n")) sty = true;
			if (!strncmp(line, "PT_", 3) || !strncmp(line, "pt_", 3)) pt = true;
			if (!strncmp(line, "brighten_", 9)) n++;
		}
		fclose(f);
		ok = sty && !pt;
	}
	ck(ok && n == 2, "Diatom gets style = lcd3x and lcd3x's two, none of PT's");
	look_overlay_label("/mnt/SDCARD/Overlays/Game Boy/Clean Frame.png", name, sizeof name);
	ck(!strcmp(name, "Clean Frame"), "an overlay is called by its file's name");
}

static void shader_presets(void)
{
	look_settings st = {0}, saved;
	printf("Brickby shader presets:\n");
	for (int c = LOOK_NONE; c < LOOK_CONSOLES; ++c) {
		look_console lc = (look_console)c;
		look_shader sh = look_shader_of(lc);
		look_recommended(lc, &st);
		st.any_size = true;
		st.on = false;
		saved = st;
		ck(look_preset_available(lc, LOOK_PRESET_RECOMMENDED) == (sh != LS_NONE),
		   "Recommended is available only for shader-capable consoles");
		ck(look_preset_available(lc, LOOK_PRESET_LIGHTWEIGHT) == (sh == LS_PT || sh == LS_CRT),
		   "Lightweight is offered only where an alternate renderer exists");
		ck(!look_preset_apply(lc, LOOK_PRESET_CUSTOM, &st) && !memcmp(&st, &saved, sizeof st),
		   "Custom is a status, not a destructive preset action");
		if (sh == LS_NONE) {
			ck(!look_preset_apply(lc, LOOK_PRESET_RECOMMENDED, &st) && !memcmp(&st, &saved, sizeof st),
			   "Unsupported console settings are not changed");
			continue;
		}
		ck(look_preset_current(lc, &st) == LOOK_PRESET_RECOMMENDED,
		   "Toggling off does not lose the current preset");
		ck(look_preset_apply(lc, LOOK_PRESET_RECOMMENDED, &st) && st.on && st.any_size,
		   "Recommended enables shader and retains display geometry");
		if (sh == LS_PT || sh == LS_CRT) {
			ck(look_preset_apply(lc, LOOK_PRESET_LIGHTWEIGHT, &st) && st.on && st.any_size &&
			   look_preset_current(lc, &st) == LOOK_PRESET_LIGHTWEIGHT,
			   "Lightweight is recognized after applying it");
			ck(!strcmp(look_style_name(lc, &st), sh == LS_PT ? "lcd3x" : "Scanlines"),
			   "Lightweight selects the existing alternate renderer");
			st.on = false;
			ck(look_preset_current(lc, &st) == LOOK_PRESET_LIGHTWEIGHT,
			   "Disabling shader preserves Lightweight");
			look_step(&st, sh == LS_PT ? LP_LCD_SCANLINES : LP_SCAN_AMP, 1, 1);
			ck(look_preset_current(lc, &st) == LOOK_PRESET_CUSTOM,
			   "Manual tuning is recognized as Custom");
			ck(look_preset_apply(lc, LOOK_PRESET_RECOMMENDED, &st) &&
			   look_preset_current(lc, &st) == LOOK_PRESET_RECOMMENDED,
			   "Recommended restores the original settings");
		} else {
			saved = st;
			ck(!look_preset_apply(lc, LOOK_PRESET_LIGHTWEIGHT, &st) && !memcmp(&st, &saved, sizeof st),
			   "No redundant Lightweight preset for lcd3x-only consoles");
			look_step(&st, LP_LCD_SCANLINES, 1, 1);
			ck(look_preset_current(lc, &st) == LOOK_PRESET_CUSTOM,
			   "Tuning lcd3x-only consoles is recognized as Custom");
		}
	}
	ck(!strcmp(look_preset_name(LOOK_PRESET_CUSTOM), "Custom"), "Custom label is correct");
}

int main(void)
{
	off_state();
	scanning_state();
	scanned_state();
	strength_words();
	respects_max();
	tortos_menu_offline();
	tortos_menu_online();
	wifi_row_wording();
	system_menu();
	auto_off_words();
	cursor_reaches();
	radio_less();
	slots();
	save_slot();
	card_sets();
	step_terminates();
	window_returns();
	what_scrolls();
	info_rows();
	ingame_rows();
	look_rows();
	shader_presets();
	audio_row();
	channels_row();
	if (fails) { printf("\n%d menu check(s) failed\n", fails); return 1; }
	printf("\nok: menus contain what they should\n");
	return 0;
}
