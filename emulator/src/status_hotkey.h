/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_STATUS_HOTKEY_H
#define BRICKBY_STATUS_HOTKEY_H
#include "diatom_port.h"

static inline bool brickby_status_hotkey(uint32_t buttons, uint32_t previous,
    bool armed, bool enabled, uint32_t *hold, bool *consumed)
{
    const uint32_t menu = DIATOM_BIT(DIATOM_BTN_MENU), up = DIATOM_BIT(DIATOM_BTN_UP);
    const uint32_t conflict = DIATOM_BIT(DIATOM_BTN_X) | DIATOM_BIT(DIATOM_BTN_SELECT) |
        DIATOM_BIT(DIATOM_BTN_L1) | DIATOM_BIT(DIATOM_BTN_R1) |
        DIATOM_BIT(DIATOM_BTN_F1) | DIATOM_BIT(DIATOM_BTN_F2) |
        DIATOM_BIT(DIATOM_BTN_LEFT) | DIATOM_BIT(DIATOM_BTN_RIGHT) | DIATOM_BIT(DIATOM_BTN_DOWN);
    uint32_t pressed = buttons & ~previous;
    *consumed = false;
    *hold &= buttons;
    if (!enabled || !(buttons & menu) || !(armed || (pressed & menu)) || !(pressed & up))
        return false;
    *hold |= up;
    *consumed = true;
    return !(buttons & conflict);
}
#endif
