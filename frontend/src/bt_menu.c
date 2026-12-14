/* SPDX-License-Identifier: GPL-3.0-or-later */
/* See bt_menu.h. No SDL, deliberately. */
#include "bt_menu.h"

#include <stdio.h>
#include <string.h>

bt_toggle bt_menu_toggle(const bt_ui *u, bool accept, bool alt_off)
{
	if (u->cursor >= 0) return BT_TOGGLE_NONE;
	if (u->state == BT_UNAVAILABLE && alt_off) return BT_TOGGLE_OFF;
	if (!accept) return BT_TOGGLE_NONE;
	return u->state == BT_READY || u->state == BT_STARTING ? BT_TOGGLE_OFF : BT_TOGGLE_ON;
}

const char *bt_menu_footer(const bt_ui *u)
{
	if (!u) return "";
	if (u->note[0]) return u->note;
	if (u->state == BT_UNAVAILABLE)
		return "A: try again   X: turn off";
	if (u->state == BT_STARTING)    return "A: turn off";
	if (u->state == BT_POWERED_OFF) return "A: turn on";
	if (u->scanning)                return "Searching...";
	if (u->cursor < 0)             return "A: turn off   Y: search";
	if (u->cursor >= u->n) return "Y: search";
	if (u->dev[u->cursor].connected)
		return "A: disconnect   Y: search   X: forget";
	if (u->dev[u->cursor].bonded)
		return "A: connect   Y: search   X: forget";
	return "A: pair   Y: search";
}

int bt_menu_build(const bt_ui *u, menu_row *out, int max, int visible)
{
	int nrows = 0, i;

	if (!u || !out || max < 3) return 0;

	out[nrows++] = (menu_row){ "Bluetooth", bt_state_label(u->state),
	                           true, .toggle = u->state == BT_READY ||
	                                            u->state == BT_POWERED_OFF };

	for (i = u->top; i < u->n && nrows < max - 2 && i < u->top + visible; i++)
		out[nrows++] = (menu_row){ u->dev[i].name, u->vals[i], true };

	/* A footer says something about the list rather than offering anything,
	 * so it sits under a rule - the same reason and the same shape as the key
	 * legend and the Wi-Fi screen's. */
	out[nrows++] = MENU_RULE;
	out[nrows++] = MENU_NOTE(bt_menu_footer(u));
	return nrows;
}
