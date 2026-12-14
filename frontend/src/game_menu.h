/* What the game info screen contains, as rows rather than as pixels.
 *
 * Split out of main.c so a check can ask what this screen says about a game
 * without a card, a renderer or a device. Nothing here may include SDL -
 * tools/menu-check.c links it without one.
 *
 * gi_gather stays in main.c, because reading a card is exactly the half that
 * does not belong here. */
#ifndef GAME_MENU_H
#define GAME_MENU_H

#include <stdbool.h>
#include <time.h>
#include "menu.h"
#include "library.h"

#include "save_rotation.h"

#define GI_MAX 7          /* four facts at most, one action, ChaOS's favorite note */

/* The genre line, from the scrape. Sized from the card rather than guessed:
 * measured 2026-09-17 over 1,704 rows, the whole comma-separated value has a
 * median of 15 characters, a 90th percentile of 36 and a longest of 63 - one
 * game in three carries a second genre and one in forty a third. 80 holds all
 * of them with room, which is what stops this being the row that truncates. */
#define GI_GENRE_MAX 80

/* Everything worth saying about one game, gathered once.
 *
 * Gathered rather than watched: this screen is a still. It reads the card, the
 * save directory and the achievement set when it opens, and again after an
 * action changes one of them. Polling would mean a stat storm every frame for
 * numbers that only move when the player does something. */
typedef struct {
	char  cheevos[64];
	char  year[8];         /* from the scrape, empty when it said nothing */
	char  genre[GI_GENRE_MAX];   /* the same, comma separated */
	bool  has_cheevos;     /* there is a set to open, not just a count to read */
	bool  has_art;         /* chooses the action's label; no longer a row */
	bool  is_fav;          /* ChaOS: which way the footer says Y goes */
	/* Whether this game has a row in the card's games table at all, and
	 * whether that row carries a synopsis. Two flags rather than one, because
	 * they answer different questions: a game nobody has scraped shows neither
	 * row, and a game that was scraped and came back without prose says so
	 * rather than looking unscraped. */
	bool  scraped;
	bool  has_synopsis;
} game_info;

/* `net` is whether there is a network, asked by the caller and passed in: the
 * two rows that need one say so instead of quietly doing nothing. */
int gi_rows(menu_row *out, const game_info *gi, bool net);

/* ---------- the in-game menu ---------------------------------------------- */

typedef enum {
	GM_CONTINUE, GM_SAVE, GM_LOAD, GM_DISC, GM_SHOT, GM_SHOTS, GM_DISPLAY, GM_FILTER, GM_CC, GM_SHADER, GM_PALETTE, GM_OVERLAY, GM_OVERSCAN,
	GM_BUTTONS, GM_CHEATS,
	GM_CHEEVOS, GM_RESET,
	GM_QUIT,
	GM_ROWS
} gm_row;

/* What gm_rows gives: the rows, then a rule and a note naming the button
 * that shows the game behind the menu (controls.h, CTL_PEEK_NAME). */
#define GM_SHOWN (GM_ROWS + 2)
/* The two Activity Lock actions are not indices into the ordinary gm_rows. */
#define GM_ACTIVITY_LOCK GM_ROWS
#define GM_ACTIVITY_UNLOCK (GM_ROWS + 1)
#define GM_ACTIVITY_CAP (GM_SHOWN + 1)
int gm_activity_rows(menu_row *rows, int *ids, int n, const bool *hide, bool locked, bool available);

/* What the in-game menu needs to know, gathered by the caller. */
typedef struct {
	/* ChaOS. The shader's state, "On" or "Off", or NULL when the game's
	 * console has none: the row then says so and is passed over. The
	 * overlay's name, or NULL for none. */
	const char *shader;
	const char *interpolation;
	const char *color_correction;
	const char *palette;   /* NULL unless this cartridge runs in DMG mode */
	const char *overlay;
	const char *dmode;    /* ChaOS: Display Mode's label, "Integer" */
	bool no_overlays;     /* ChaOS: none fits the Display Mode: Overlay dims */
	int         earned;
	int         total;    /* 0: this game has no achievement set */
	/* ChaOS: this game's screenshots (shots.h), and what Take Screenshot
	 * says just after it is chosen ("Saved"), or NULL */
	int         shots;
	const char *shot_said;
	/* ChaOS: how many of this game's cheats are on; and whether one has been
	 * on this game, which puts its achievements away until it starts again */
	int         cheats_on;
	bool        cheated;
	/* ChaOS: Crop Overscan's choice (overscan.h); the caller leaves the row
	 * out for a console with none */
	const char *overscan;
	/* ChaOS: the disc that is in, "Disc 1 loaded", for a game on more than one; the
	 * caller leaves the row out for the rest */
	const char *disc;
} gm_ui;

/* Where the Cheevos row's text lives; the caller owns it, because a row holds
 * a pointer rather than a copy. */
typedef struct { char cheevos[24]; char shots[16]; char cheats[16]; } gm_bufs;

int gm_rows(const gm_ui *u, menu_row *out, gm_bufs *b);

/* The dedicated monochrome Game Boy palette page. */
typedef enum { GP_SELECT, GP_IMPORT, GP_REMOVE, GP_ROWS } gp_row;
int gp_rows(menu_row *out, const char *palette, const char *count, bool removable);

#endif
