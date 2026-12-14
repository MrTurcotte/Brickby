/* Brickby: shared save-slot policy. Keep identical in both repositories. */
#ifndef BRICKBY_SAVE_ROTATION_H
#define BRICKBY_SAVE_ROTATION_H

#include <stdbool.h>
#include <time.h>

/* Save slots. Six the player picks from, plus the resume slot the exit funnel
 * owns - which is NAMED "auto" and is not one of the numbered ones.
 *
 * Here rather than in main.c so a check can see it. The carousel used to map
 * its Auto entry to a hardcoded 9, MinUI's number for the same idea, and when
 * the resume slot was renamed on 2026-08-27 every use of the CONSTANT was
 * updated and that literal was not. Loading Auto from the in-game menu asked
 * for a `.9.state` for ten days, and the state_rejected that came back was
 * misread as a dead emulator - which started a second one over the top of the
 * first and wedged the display. A number nothing could test. */
#define GM_SLOTS  6
#define SLOT_AUTO (GM_SLOTS + 1)
#define SLOT_MANUAL    1
#define SLOT_ROT_FIRST 2
#define SLOT_ROT_LAST  GM_SLOTS


/* The carousel shows Auto first, then the numbered slots. This is the only
 * place that mapping is written down. */
static inline int gm_slot_at(int carousel_index)
{
	return carousel_index == 0 ? SLOT_AUTO : carousel_index;
}

/* Use an empty rotating slot first.
 * When full, overwrite the oldest rotating save.
 * Auto and persistent Manual are never selected.
 */
static inline int gm_save_slot(
    const bool *have,
    const struct timespec *modified)
{
    int i;
    int oldest = SLOT_ROT_FIRST;

    for (i = SLOT_ROT_FIRST; i <= SLOT_ROT_LAST; i++) {
        if (!have[i])
            return i;
    }

    for (i = SLOT_ROT_FIRST + 1; i <= SLOT_ROT_LAST; i++) {
        if (modified[i].tv_sec < modified[oldest].tv_sec ||
            (modified[i].tv_sec == modified[oldest].tv_sec &&
             modified[i].tv_nsec < modified[oldest].tv_nsec)) {
            oldest = i;
        }
    }

    return oldest;
}

static inline int gm_latest_slot(
    const bool *have,
    const struct timespec *modified)
{
    int i;
    int newest = 0;

    for (i = SLOT_ROT_FIRST; i <= SLOT_ROT_LAST; i++) {
        if (!have[i])
            continue;

        if (!newest ||
            modified[i].tv_sec > modified[newest].tv_sec ||
            (modified[i].tv_sec == modified[newest].tv_sec &&
             modified[i].tv_nsec > modified[newest].tv_nsec)) {
            newest = i;
        }
    }

    return newest;
}

#endif
