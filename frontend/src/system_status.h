/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_SYSTEM_STATUS_H
#define BRICKBY_SYSTEM_STATUS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

typedef enum { STATUS_ABSENT, STATUS_UNKNOWN, STATUS_OFF, STATUS_ON, STATUS_LINKED } status_radio;

static inline bool status_links_visible(bool enabled, bool wifi, bool bluetooth)
{
    return enabled && (wifi || bluetooth);
}

static inline const char *status_radio_label(status_radio state)
{
    switch (state) {
    case STATUS_OFF: return "Off";
    case STATUS_ON: return "On";
    case STATUS_LINKED: return "Linked";
    default: return "?";
    }
}

/* The two labels are deliberately independent; no radio means no label. */
static inline void status_links_label(char *out, size_t n, status_radio wifi, status_radio bt)
{
    if (!n) return;
    out[0] = '\0';
    if (wifi != STATUS_ABSENT && bt != STATUS_ABSENT)
        snprintf(out, n, "Wi-Fi %s  |  BT %s", status_radio_label(wifi), status_radio_label(bt));
    else if (wifi != STATUS_ABSENT)
        snprintf(out, n, "Wi-Fi %s", status_radio_label(wifi));
    else if (bt != STATUS_ABSENT)
        snprintf(out, n, "BT %s", status_radio_label(bt));
}

static inline void status_battery_label(char *out, size_t n, bool valid, int pct, bool charging)
{
    if (!valid || pct < 0 || pct > 100) snprintf(out, n, "Battery ?");
    else snprintf(out, n, "%d%%%s", pct, charging ? " (Plugged)" : "");
}
status_radio status_wifi(bool supported);
status_radio status_bluetooth(bool supported, bool audio_link);
#endif
