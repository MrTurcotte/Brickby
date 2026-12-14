/* Brickby: edge-triggered physical palette chords, before input remapping. */
#ifndef BRICKBY_PALETTE_HOTKEY_H
#define BRICKBY_PALETTE_HOTKEY_H
#include "diatom_port.h"

static inline int brickby_palette_hotkey(uint32_t buttons, uint32_t previous,
    bool armed, bool enabled, uint32_t *hold, bool *consumed)
{
    const uint32_t menu = DIATOM_BIT(DIATOM_BTN_MENU);
    const uint32_t left = DIATOM_BIT(DIATOM_BTN_LEFT), right = DIATOM_BIT(DIATOM_BTN_RIGHT);
    const uint32_t directions = left | right;
    const uint32_t conflict = DIATOM_BIT(DIATOM_BTN_X) | DIATOM_BIT(DIATOM_BTN_SELECT) |
        DIATOM_BIT(DIATOM_BTN_L1) | DIATOM_BIT(DIATOM_BTN_R1) |
        DIATOM_BIT(DIATOM_BTN_F1) | DIATOM_BIT(DIATOM_BTN_F2);
    uint32_t pressed = buttons & ~previous;
    *consumed = false;
    *hold &= buttons;
    if (!enabled || !(buttons & menu) || !(armed || (pressed & menu)) ||
        !(pressed & directions)) return 0;
    *hold |= buttons & directions;
    *consumed = true;
    if (buttons & conflict) return 0;
    if ((buttons & directions) == left) return -1;
    if ((buttons & directions) == right) return 1;
    return 0; /* simultaneous opposites do not cycle */
}
#endif
