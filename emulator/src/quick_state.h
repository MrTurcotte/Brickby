/* Brickby: derive numbered paths only from the launcher's explicit Auto path. */
#ifndef BRICKBY_QUICK_STATE_H
#define BRICKBY_QUICK_STATE_H
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "save_rotation.h"

static inline bool quick_path(const char *auto_path, int slot, bool preview,
                              char *out, size_t cap)
{
    const char suffix[] = ".auto.state";
    size_t n, stem;
    int written;
    if (!auto_path || slot < SLOT_ROT_FIRST || slot > SLOT_ROT_LAST) return false;
    n = strlen(auto_path);
    if (n <= sizeof suffix - 1) return false;
    stem = n - (sizeof suffix - 1);
    if (strcmp(auto_path + stem, suffix) != 0) return false;
    written = snprintf(out, cap, "%.*s.%d.%s", (int)stem, auto_path, slot,
                       preview ? "bmp" : "state");
    return written >= 0 && (size_t)written < cap;
}

/* -1: scan failed, 0: no rotating state to load, otherwise physical slot. */
static inline int quick_slot(const char *auto_path, bool saving)
{
    bool have[GM_SLOTS + 1] = { false };
    struct timespec modified[GM_SLOTS + 1] = { 0 };
    char path[1024];
    for (int i = SLOT_ROT_FIRST; i <= SLOT_ROT_LAST; i++) {
        struct stat st;
        if (!quick_path(auto_path, i, false, path, sizeof path)) return -1;
        if (stat(path, &st) != 0) {
            if (errno != ENOENT) return -1;
            continue;
        }
        if (!S_ISREG(st.st_mode)) return -1;
        have[i] = st.st_size > 0;
#ifdef __APPLE__
        modified[i] = st.st_mtimespec;
#else
        modified[i] = st.st_mtim;
#endif
    }
    return saving ? gm_save_slot(have, modified) : gm_latest_slot(have, modified);
}
#endif
