/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "system_status.h"
#ifdef __linux__
#include <dirent.h>
#include <unistd.h>

static int read_value(const char *path, char *out, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fgets(out, n, f) != NULL;
    fclose(f);
    if (ok) out[strcspn(out, "\r\n")] = '\0';
    return ok;
}

/* Find by type, not rfkill index (which is assigned by the kernel). */
static status_radio radio_state(const char *type)
{
    DIR *d = opendir("/sys/class/rfkill");
    struct dirent *e;
    status_radio result = STATUS_UNKNOWN;
    if (!d) return result;
    while ((e = readdir(d))) {
        char path[512], value[32];
        if (strncmp(e->d_name, "rfkill", 6)) continue;
        snprintf(path, sizeof path, "/sys/class/rfkill/%s/type", e->d_name);
        if (!read_value(path, value, sizeof value) || strcmp(value, type)) continue;
        snprintf(path, sizeof path, "/sys/class/rfkill/%s/state", e->d_name);
        if (read_value(path, value, sizeof value)) {
            if (!strcmp(value, "1")) { result = STATUS_ON; break; }
            if (!strcmp(value, "0") || !strcmp(value, "2")) result = STATUS_OFF;
        }
    }
    closedir(d);
    return result;
}
#endif

status_radio status_wifi(bool supported)
{
    if (!supported) return STATUS_ABSENT;
#ifdef __linux__
    status_radio radio = radio_state("wlan");
    char value[32];
    if (radio == STATUS_OFF) return radio;
    /* Carrier means a link, not internet access or a DHCP lease. */
    if (read_value("/sys/class/net/wlan0/carrier", value, sizeof value) && !strcmp(value, "1"))
        return STATUS_LINKED;
    return radio;
#else
    return STATUS_UNKNOWN;
#endif
}

status_radio status_bluetooth(bool supported, bool audio_link)
{
    if (!supported) return STATUS_ABSENT;
#ifdef __linux__
    status_radio radio = radio_state("bluetooth");
    if (radio == STATUS_OFF) return radio;
    if (access("/sys/class/bluetooth/hci0", F_OK) != 0) return radio == STATUS_ON ? STATUS_UNKNOWN : radio;
    if (audio_link) return STATUS_LINKED;
    return radio;
#else
    (void)audio_link;
    return STATUS_UNKNOWN;
#endif
}
