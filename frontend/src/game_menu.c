/* The game info screen's rows. See src/game_menu.h. */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "game_menu.h"
#include "controls.h"

int gi_rows(menu_row *out, const game_info *gi, bool net)
{
	int n = 0;

	/* THE GAME FIRST, THEN WHAT YOU CAN DO ABOUT IT. Eric's order, 2026-09-17,
	 * and it reverses the one this screen shipped with a day earlier.
	 *
	 * That first order led with what the cursor could act on, which is the
	 * right rule for a menu of actions and the wrong one here: this screen is
	 * opened to find out what a game IS. So the three that describe it come
	 * first - what it is about, when it came out, what kind of thing it is -
	 * and the two that do something follow.
	 *
	 * Synopsis leads and is still selectable, because the prose does not fit
	 * on a row and the row is how you get to it.
	 *
	 * Cheevos stays, below them, for the reason it is worth opening BEFORE a
	 * game rather than during one: seeing what there is to shoot for is part
	 * of deciding whether to start. Its count is also the one thing here that
	 * changes while you play.
	 *
	 * All three scraped rows are absent until a scrape has spoken for this
	 * game. Before that they would say "unknown" on every game on the card,
	 * which is a row asking to be ignored rather than a fact. A scrape that
	 * came back without a year or a genre simply says nothing; one that came
	 * back without prose says "none", the way the in-game Cheevos row does,
	 * because the difference between "not looked up" and "looked up, nothing
	 * there" is worth a word. */
	if (gi->scraped)
		out[n++] = (menu_row){ "Synopsis", gi->has_synopsis ? NULL : "none",
		                       gi->has_synopsis, .hint = "Read about this game" };
	if (gi->scraped && gi->year[0])
		out[n++] = (menu_row){ "Year",  gi->year,  false };
	if (gi->scraped && gi->genre[0])
		out[n++] = (menu_row){ "Genre", gi->genre, false };
	/* The count opens the same list the in-game menu opens - which is where it
	 * comes from. Reading "4/54" and having nowhere to go with it is the
	 * question half-answered: which four, and what are the other fifty. A game
	 * with no set has nothing to open and says so. */
	out[n++] = (menu_row){ "RetroAchievements", gi->cheevos, gi->has_cheevos,
	                       .hint = "This game's achievements and how many you have" };
	/* WHAT THIS SCREEN NO LONGER SAYS, and why, because each was removed on a
	 * reason rather than to make the list shorter:
	 *
	 * File. The panel is headed by the game's name and the shelf behind it is
	 * showing the same game, so the row spent its width repeating what was
	 * already on screen twice over, plus a region tag and an extension. What
	 * goes with it is the one place the exact bytes of a filename could be
	 * read, which is a real loss on the day a scrape misses - and still not
	 * worth a permanent row that every player reads past every time.
	 *
	 * Size. The size of a cartridge ROM has no consequence on a card with room
	 * for a thousand of them, and it is not a number anybody acts on.
	 *
	 * Box Art, as a count of bytes. The cover is on the shelf behind this
	 * panel, so whether there is one is already answered by looking; the only
	 * part worth saying is whether the action below gets one or replaces one,
	 * which that row says in its own label.
	 *
	 * Favorite. Y does it from the shelf, on both screens that have a cursor,
	 * and a second way to do the same thing is a second thing to keep working.
	 * The row also had to rebuild the Favorites shelf under its own cursor and
	 * decide whether the game it was describing had moved out from under it.
	 *
	 * Saves. The save carousel shows them when you load, which is the moment
	 * anyone cares, and it shows the actual frames rather than a count. This
	 * row was the only one here about your copy rather than the game, and it
	 * cost a stat of the whole slot set every time the screen opened.
	 *
	 * Players, and the rest of the scrape. The card carries publisher,
	 * developer, players, genres, ESRB and their score out of 20, and only
	 * genre is here. Measured over the 1,705 rows on 2026-09-17: ESRB is empty
	 * on 53% of them, which makes it a row that is blank half the time;
	 * players is 1-player on 1,008 of them and moot on a handheld nobody else
	 * is holding; publisher and developer run to 214 and 417 distinct values
	 * of pure trivia. They stay stored - re-scraping to add a column is an
	 * hour - and stay off this screen. */
	/* ChaOS: open with or without Wi-Fi, as a screenshot needs none; the
	 * choices inside say which do */
	out[n++] = (menu_row){ gi->has_art ? "Replace Box Art" : "Get Box Art", NULL, true,
	                       .hint = "A cover from libretro, itch.io or your screenshots" };
	(void)net;
	/* ChaOS: how to favorite it, said where people look. Still Y on the
	 * shelf and not a row here (above); but nothing said so but the Controls
	 * page, and the only answer to Y was a dot on the card. */
	out[n++] = MENU_RULE;
	out[n++] = MENU_NOTE(gi->is_fav ? "Y on the shelf: remove from Favorites"
	                                : "Y on the shelf: add to Favorites");
	return n;
}

/* The in-game rows, carrying the shader's state and the overlay's name. */
int gm_rows(const gm_ui *u, menu_row *out, gm_bufs *b)
{
	static const char *label[GM_ROWS] = {
		"Continue", "Save", "Load", "Disc", "Take Screenshot", "Screenshots",
		"Display Mode", "Interpolation", "Color Correction", "Shader", "GB Palette", "Overlay", "Crop Overscan", "Controls", "Cheats", "RetroAchievements", "Reset", "Quit"
	};
	int i;

	for (i = 0; i < GM_ROWS; i++) out[i] = (menu_row){ label[i], NULL, true };
	/* ChaOS: what each row does, under the menu (menu_draw) */
	{
		static const char *hint[GM_ROWS] = {
			"Back to the game",
			"Save your place in a slot",
			"Go back to a saved place",
			"Swap discs, or restart with another",
			"A picture of the game, kept on the card",
			"This game's screenshots",
			"How the picture fills the screen",
			"Scaling with shader off; visible on resume",
			"Color correction; takes effect on resume",
			"A screen effect, like a CRT's or a Game Boy's LCD",
			"Choose or manage Game Boy palettes",
			"A frame drawn around the picture",
			"Trim the edges an old TV hid",
			"What each button does in this console's games",
			"Codes for this game, turned on and off here",
			"This game's achievements and how many you have",
			"Start the game over, as if switched off and on",
			"Back to the shelf. Your place is kept"
		};

		for (i = 0; i < GM_ROWS; i++) out[i].hint = hint[i];
	}
	out[GM_FILTER].value = u->interpolation ? u->interpolation : "Nearest";
	out[GM_FILTER].cycles = true;
	out[GM_CC].value = u->color_correction;
	out[GM_CC].live = out[GM_CC].cycles = u->color_correction != NULL;
	out[GM_DISPLAY].value = u->dmode ? u->dmode : "Integer";
	/* ChaOS: left and right change these: Display Mode and Overlay go
	 * round their choices, Shader is a switch */
	out[GM_DISPLAY].cycles = out[GM_OVERLAY].cycles = true;
	out[GM_OVERSCAN].value = u->overscan ? u->overscan : "Off";
	out[GM_OVERSCAN].cycles = true;
	out[GM_DISC].value = u->disc ? u->disc : "";
	out[GM_DISC].opens = true;      /* ChaOS: the Disc page (main.c, disc_screen) */
	out[GM_PALETTE].value = u->palette;
	out[GM_PALETTE].live = out[GM_PALETTE].opens = u->palette != NULL;
	out[GM_SHADER].toggle = false;   /* ChaOS: switched on its page (A) */
	out[GM_SHADER].value = u->shader ? u->shader : "none";
	out[GM_SHADER].live = u->shader != NULL;
	out[GM_OVERLAY].value = u->overlay ? u->overlay : "None";
	if (u->no_overlays) out[GM_OVERLAY].live = out[GM_OVERLAY].cycles = false;
	/* ChaOS: the rows A opens a screen from: the save slots, the shader's
	 * settings, the achievements */
	out[GM_SAVE].opens = out[GM_LOAD].opens = true;
	out[GM_SHADER].opens = u->shader != NULL;
	out[GM_CHEEVOS].opens = true;
	out[GM_BUTTONS].opens = true;   /* ChaOS: Button Mapping, for this game */
	/* ChaOS: Cheats, how many are on */
	out[GM_CHEATS].opens = true;
	if (u->cheats_on > 0) snprintf(b->cheats, sizeof b->cheats, "%d On", u->cheats_on);
	else                  snprintf(b->cheats, sizeof b->cheats, "Off");
	out[GM_CHEATS].value = b->cheats;

	/* ChaOS: screenshots of this game, the paused frame. Take Screenshot says
	 * "Saved" for a moment after; Screenshots counts them and opens the
	 * viewer, and with none says so and is passed over, as Cheevos is. */
	out[GM_SHOT].value = u->shot_said;
	if (u->shots > 0) snprintf(b->shots, sizeof b->shots, "%d", u->shots);
	else              snprintf(b->shots, sizeof b->shots, "none");
	out[GM_SHOTS].value = b->shots;
	out[GM_SHOTS].live = u->shots > 0;
	out[GM_SHOTS].opens = u->shots > 0;

	/* Most of a library has no set, and a row that says so plainly is better
	 * than one that is missing: "none" answers the question the player opened
	 * the menu to ask. Drawn quiet, and does nothing when chosen - so the
	 * cursor steps over it rather than resting on a row that ignores A. */
	if (u->total > 0 && u->cheated)
		/* ChaOS: still openable, to see them; none can be earned */
		snprintf(b->cheevos, sizeof b->cheevos, "Paused");
	else if (u->total > 0)
		snprintf(b->cheevos, sizeof b->cheevos, "%d / %d", u->earned, u->total);
	else {
		snprintf(b->cheevos, sizeof b->cheevos, "none");
		out[GM_CHEEVOS].live = false;
	}
	out[GM_CHEEVOS].value = b->cheevos;
	/* ChaOS: the shader and the overlay change the game behind this menu,
	 * and a button held hides the menu to show it whole. Said here, where
	 * it works, and named from the one place that names it. */
	out[GM_ROWS] = MENU_RULE;
	out[GM_ROWS + 1] = MENU_NOTE("Hold " CTL_PEEK_NAME " to see the game");
	return GM_SHOWN;
}

/* Keep file management out of the main pause menu. */
int gp_rows(menu_row *out, const char *palette, const char *count, bool removable)
{
    out[GP_SELECT] = (menu_row){ .label = "Palette", .value = palette,
        .live = true, .cycles = true,
        .hint = "Choose colors; visible when play resumes" };
    out[GP_IMPORT] = (menu_row){ .label = "Imported Palettes", .value = count,
        .live = true, .hint = "Scan Brickby/palettes for Gambatte .pal files" };
    out[GP_REMOVE] = (menu_row){ .label = "Remove Palette",
        .value = removable ? NULL : "Built-in", .live = removable,
        .opens = removable, .hint = "Delete the selected imported palette file" };
    return GP_ROWS;
}

/* One shared mapping is used for rendering AND dispatch, so filtering a row
 * cannot accidentally turn a Continue press into a different action. */
int gm_activity_rows(menu_row *rows, int *ids, int n, const bool *hide, bool locked, bool available)
{
    int k=0;
    if (locked) {
        const int keep[]={GM_CONTINUE,GM_SAVE,GM_LOAD};
        for (unsigned j=0;j<sizeof keep/sizeof *keep;j++) {
            int i=keep[j]; rows[k]=rows[i]; ids[k++]=i;
        }
        rows[k]=(menu_row){"Unlock Activity",NULL,true,.opens=true}; ids[k++]=GM_ACTIVITY_UNLOCK;
        return k;
    }
    int insert = -1;
    for(int i=0;i<n;i++) {
        if (i<GM_ROWS && hide[i]) continue;
        if (i==GM_QUIT || (i==GM_ROWS && insert<0)) insert=k;
        rows[k]=rows[i]; ids[k++]=i<GM_ROWS?i:-1;
    }
    /* Compact first, then insert so an in-place write cannot clobber Quit
     * or either of the footer rows. */
    if (available && insert>=0) {
        memmove(rows+insert+1,rows+insert,(size_t)(k-insert)*sizeof *rows);
        memmove(ids+insert+1,ids+insert,(size_t)(k-insert)*sizeof *ids);
        rows[insert]=(menu_row){"Lock Activity",NULL,true,.opens=true};
        ids[insert]=GM_ACTIVITY_LOCK;
        k++;
    }
    return k;
}
