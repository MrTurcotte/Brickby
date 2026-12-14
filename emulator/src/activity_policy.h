/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_DIATOM_ACTIVITY_POLICY_H
#define BRICKBY_DIATOM_ACTIVITY_POLICY_H
#include <stdbool.h>
typedef enum { AL_HOTKEY_QUIT, AL_HOTKEY_PALETTE, AL_HOTKEY_SCREENSHOT,
               AL_HOTKEY_STATUS, AL_HOTKEY_SAVE, AL_HOTKEY_LOAD } al_hotkey;
/* A blocked chord is still consumed by the existing input suppression. */
static inline bool al_hotkey_allowed(bool locked, al_hotkey action)
{
    return !locked || action == AL_HOTKEY_STATUS || action == AL_HOTKEY_SAVE || action == AL_HOTKEY_LOAD;
}
#endif
