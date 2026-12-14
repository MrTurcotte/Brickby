/* Brickby quick-state path and filesystem rotation regression tests. */
#include "quick_state.h"
#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

static void put(const char *path, time_t seconds, long ns)
{
    struct timespec t[2] = { {seconds, ns}, {seconds, ns} };
    FILE *f = fopen(path, "wb");
    assert(f);
    assert(fputc(1, f) != EOF);
    assert(fclose(f) == 0);
    assert(utimensat(AT_FDCWD, path, t, 0) == 0);
}

int main(void)
{
    char dir[] = "/tmp/brickby-quick-test-XXXXXX";
    char ap[1024], manual[1024], p[1024], expected[1024];
    assert(mkdtemp(dir));
    snprintf(ap, sizeof ap, "%s/Game.with dots.gba.auto.state", dir);
    snprintf(manual, sizeof manual, "%s/Game.with dots.gba.1.state", dir);
    assert(!quick_path(ap, SLOT_MANUAL, false, p, sizeof p));
    assert(!quick_path(ap, SLOT_AUTO, false, p, sizeof p));
    assert(!quick_path("bad.state", SLOT_ROT_FIRST, false, p, sizeof p));
    assert(!quick_path(ap, SLOT_ROT_FIRST, false, p, 5));
    assert(quick_path(ap, SLOT_ROT_FIRST, true, p, sizeof p));
    snprintf(expected, sizeof expected, "%s/Game.with dots.gba.2.bmp", dir);
    assert(strcmp(p, expected) == 0);
    put(ap, 10, 0);
    put(manual, 1, 0);
    assert(quick_slot(ap, false) == 0);
    assert(quick_slot(ap, true) == SLOT_ROT_FIRST);

    /* Fill, wrap twice, then overwrite slots out of order. */
    for (int i = 0; i < 15; i++) {
        int slot = SLOT_ROT_FIRST + i % 5;
        assert(quick_slot(ap, true) == slot);
        assert(quick_path(ap, slot, false, p, sizeof p));
        put(p, 100 + i, 0);
        assert(quick_slot(ap, false) == slot);
    }
    assert(quick_path(ap, 2, false, p, sizeof p));
    put(p, 200, 0);
    assert(quick_slot(ap, true) == 3);
    assert(quick_slot(ap, false) == 2);
    assert(quick_path(ap, 5, false, p, sizeof p));
    put(p, 200, 1);
    assert(quick_slot(ap, false) == 5);
    assert(unlink(p) == 0);
    assert(quick_slot(ap, true) == 5);
    for (int slot = SLOT_ROT_FIRST; slot <= SLOT_ROT_LAST; slot++) {
        assert(quick_path(ap, slot, false, p, sizeof p));
        if (slot != 5) assert(unlink(p) == 0);
    }
    assert(quick_slot(ap, false) == 0);
    assert(quick_slot(ap, true) == SLOT_ROT_FIRST);
    assert(unlink(ap) == 0);
    assert(unlink(manual) == 0);
    assert(rmdir(dir) == 0);
    puts("ok: Brickby quick-state path, rotation, and protected slots");
    return 0;
}
