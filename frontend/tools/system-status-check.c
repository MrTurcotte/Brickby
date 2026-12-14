/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include "../src/system_status.h"
int main(void)
{
    char text[80];
    for (int enabled = 0; enabled <= 1; enabled++)
        for (int wifi = 0; wifi <= 1; wifi++)
            for (int bt = 0; bt <= 1; bt++)
                assert(status_links_visible(enabled, wifi, bt) ==
                       (enabled && (wifi || bt)));
    status_links_label(text, sizeof text, STATUS_LINKED, STATUS_OFF);
    assert(!strcmp(text, "Wi-Fi Linked  |  BT Off"));
    status_links_label(text, sizeof text, STATUS_ON, STATUS_ABSENT);
    assert(!strcmp(text, "Wi-Fi On"));
    status_links_label(text, sizeof text, STATUS_ABSENT, STATUS_UNKNOWN);
    assert(!strcmp(text, "BT ?"));
    status_links_label(text, sizeof text, STATUS_ABSENT, STATUS_ABSENT);
    assert(!*text);
    assert(status_wifi(false) == STATUS_ABSENT);
    assert(status_bluetooth(false, true) == STATUS_ABSENT);
    status_battery_label(text, sizeof text, true, 84, false);
    assert(!strcmp(text, "84%"));
    status_battery_label(text, sizeof text, true, 100, true);
    assert(!strcmp(text, "100% (Plugged)"));
    status_battery_label(text, sizeof text, false, 84, false);
    assert(!strcmp(text, "Battery ?"));
    status_battery_label(text, sizeof text, true, 101, false);
    assert(!strcmp(text, "Battery ?"));
    puts("system status: all passed");
    return 0;
}
