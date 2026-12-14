/* The menus' accent color (ChaOS): the panels' border and glow, the heading's
 * rule, the systems row, ChaOS Transfer's and every other launcher menu. A
 * console's own menu keeps that console's color from systems.cfg.
 *
 * Chosen in MENU > Menu Color and kept in the device database as "menu_color",
 * by id, so a renamed or reordered list keeps everyone's choice. ChaOS, the
 * logo's orange, is the default; ChaOS Cyan and Cream are the logo's other
 * two colors; TortOS Cyan is the accent ChaOS started from.
 *
 * Pure, so tools/menu-check.c can link it. */
#ifndef CHAOS_THEME_H
#define CHAOS_THEME_H

#include <stdbool.h>

#define BRICKBY_BLACK  0x000000u
#define BRICKBY_WHITE  0xFFFFFFu
#define BRICKBY_GOLD   0xF3B61Fu
#define BRICKBY_PURPLE 0x36013Fu
#define BRICKBY_LIGHT_GOLD 0xD6BC85u
#define BRICKBY_LIGHT_PURPLE 0x7F5A83u
#define SPACE_HUNTER_ORANGE 0xFF951Fu
#define SPACE_HUNTER_RED 0xA62128u
#define SPACE_HUNTER_GREEN 0x62E66Bu
#define BRICKBY_LIST_ACCENT_DEFAULT "sunflower"

static inline unsigned brickby_gold(int light) { return light ? BRICKBY_LIGHT_GOLD : BRICKBY_GOLD; }
static inline unsigned brickby_purple(int light) { return light ? BRICKBY_LIGHT_PURPLE : BRICKBY_PURPLE; }

/* Two neighbouring slots of the animated graphical shelf. Position is
 * continuous and may wrap in either direction. Offsets are in stage units;
 * the renderer uses x for horizontal and positive y for vertical. */
static inline int brickby_slide_slots(float pos, int count, int index[2], float offset[2])
{
    if (count <= 0) return 0;
    int base = (int)pos;
    if ((float)base > pos) base--;
    float fraction = pos - (float)base;
    index[0] = ((base % count) + count) % count;
    offset[0] = count == 1 ? 0.0f : -fraction;
    if (count == 1 || fraction == 0.0f) return 1;
    index[1] = (index[0] + 1) % count;
    offset[1] = 1.0f - fraction;
    return 2;
}

/* Position for the legacy bottom-up rail renderer when the native shelf
 * is top-down. Reverse the continuous position, not the game indices. */
static inline float brickby_rail_index(float pos, int count)
{
    return (float)(count - 1) - pos;
}

static inline int brickby_dot_count(int count)
{
    return count < 0 ? 0 : count < 15 ? count : 15;
}

static inline int brickby_dot_selected(int count, int cursor)
{
    if (cursor < 0 || cursor >= count) return -1;
    return count <= 15 ? cursor : (int)((long long)cursor * 14 / (count - 1));
}

static inline void brickby_dot_position(bool vertical, int width, int height,
                                        int stage_center_y, int count, int slot,
                                        int *x, int *y)
{
    int offset = slot * 28 - (count - 1) * 14;
    *x = vertical ? 54 : width / 2 + offset;
    *y = vertical ? stage_center_y + offset : height - 80;
}

typedef struct {
	const char *id;      /* what is stored */
	const char *name;    /* what the row says */
	unsigned    rgb;     /* 0xRRGGBB */
} menu_color;

static const menu_color MENU_COLORS[] = {
	{ "chaos",  "ChaOS Orange", 0xFF7A2Fu },
	{ "cyan",   "ChaOS Cyan",   0x39C5D6u },
	{ "cream",  "Cream",        0xF4EAD5u },
	{ "tortos", "TortOS Cyan",  0x3DD6FFu },
	{ "lime",   "Lime",         0x9BE15Du },
	{ "gold",   "Gold",         0xFFC23Du },
	{ "red",    "Red",          0xFF4F5Au },
	{ "pink",   "Pink",         0xFF6FB5u },
	{ "purple", "Purple",       0xA98BFFu },
	{ "blue",   "Blue",         0x5B8CFFu },
	{ "sunflower", "Sunflower", BRICKBY_GOLD },
};
#define MENU_COLOR_COUNT ((int)(sizeof MENU_COLORS / sizeof MENU_COLORS[0]))

/* The color stored as `id`, or ChaOS Orange for none or one not known. */
static inline int menu_color_index(const char *id)
{
	int i;
	for (i = 0; id && i < MENU_COLOR_COUNT; i++) {
		const char *a = MENU_COLORS[i].id, *b = id;
		while (*a && *a == *b) { a++; b++; }
		if (!*a && !*b) return i;
	}
	return 0;
}

/* The next or previous color, going round. */
static inline int menu_color_step(int i, int d)
{
	return ((i + d) % MENU_COLOR_COUNT + MENU_COLOR_COUNT) % MENU_COLOR_COUNT;
}

#endif
