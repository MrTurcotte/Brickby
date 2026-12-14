/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Compile the real Activity Lock callbacks with fake device I/O. */
#include "activity_lock.h"
#include "developer_tools.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { CFG_STR = 256 };
typedef struct { struct { const char *file; } items[1]; } game_list;
typedef struct { int cursor; game_list list; } sysview;
typedef struct {
    int sys_cursor;
    sysview view[1];
    struct { struct { const char *tag; } systems[1]; } sys;
    bool running;
    int in;
} app;
typedef struct { int unused; } gm_ctx;
typedef struct { int index; } mu_now;
static al_record g_activity;
static const char *g_activity_problem, *lock_file, *message;
static bool g_activity_locked, g_activity_muse_ready, want_quit;
static bool g_activity_background_ready, g_activity_background_requested;
static bool g_activity_background_finalized, g_activity_background_write_failed;
static unsigned g_activity_background_saved_at;
static unsigned boot_reads, full_syncs, updated_suppression, playback, standby;
static bool ssh_available, ssh_running, ssh_boot, boot_readable;
static bool resident_locked, resident_accepts, code_correct, write_allowed, clear_allowed, media_present;
static int g_muse;

devtools_state devtools_boot_status(const char *marker)
{
    assert(!strcmp(marker, DEVTOOLS_BOOT_MARKER));
    boot_reads++;
    if (!boot_readable) return DEVTOOLS_UNKNOWN;
    return ssh_boot ? DEVTOOLS_ON : DEVTOOLS_OFF;
}
static void sync_fixture(void) { full_syncs++; }
static void activity_path(char *path, size_t n)
{
    int written = snprintf(path, n, "%s", lock_file);
    assert(written > 0 && (size_t)written < n);
}
static bool activity_find_game(app *a) { (void)a; return media_present && g_activity.kind == AL_GAME; }
static int ml_exact_track(int *muse, const char *target, void *row)
{
    (void)muse; (void)row;
    return media_present && !strcmp(target, "track") ? 0 : -1;
}
static bool fixture_write(const char *path, const al_record *r)
{
    return write_allowed && al_write(path, r);
}
static bool fixture_clear(const char *path)
{
    return clear_allowed && al_clear(path);
}
static bool activity_capture(app *a, gm_ctx *c, const char *title, al_input *out)
{
    (void)a; (void)c; (void)title;
    *out = (al_input){.keys = {AL_A, AL_B, AL_X, code_correct ? AL_Y : AL_LEFT}, .len = 4};
    return true;
}
static void activity_message(app *a, gm_ctx *c, const char *text) { (void)a; (void)c; message = text; }
static bool plat_resident_activity_supported(void) { return true; }
static bool plat_resident_activity_set(bool on)
{
    if (!resident_accepts) return false;
    resident_locked = on;
    return true;
}
static int shelf_owner(app *a, int system, int cursor) { (void)a; (void)cursor; return system; }
static bool activity_background_snapshot(al_record *r) { return al_game_background(r, "track", 4000); }
static bool activity_muse_snapshot(al_record *r) { return al_muse_position(r, "track", 9000, false); }
static bool activity_muse_allowed(void) { return true; }
static const mu_now *musec_now(void) { static const mu_now now; return &now; }
static const char *musec_track(int index) { assert(!index); return "track"; }
static unsigned plat_now_ms(void) { return 1; }
static void updates_suppress_startup(void) { updated_suppression++; }
static void playing_clear(void) {}
static void art_shrink_hold(bool hold) { (void)hold; }
static void plat_input_flush(void) {}
static bool activity_muse_start(void)
{
    playback++;
    g_activity_muse_ready = media_present;
    return media_present;
}
static void activity_muse_menu(app *a) { standby++; a->running = false; }
static bool muse_now_screen(app *a) { a->running = false; return true; }

#define sync sync_fixture
#define al_write fixture_write
#define al_clear fixture_clear
#include "activity-clear.inc"
#include "activity-restore.inc"
#include "activity-game.inc"
#include "activity-muse.inc"
#undef al_clear
#undef al_write
#undef sync

static app test_app(void)
{
    app a = {.running = true};
    a.sys.systems[0].tag = "GB";
    a.view[0].list.items[0].file = "game.gb";
    return a;
}
static void test_normal(al_kind kind, bool running, bool boot, bool available)
{
    app a = test_app();
    gm_ctx ctx;
    gm_ctx *game = kind == AL_GAME ? &ctx : NULL;
    al_record stored;
    ssh_running = running;
    ssh_boot = boot;
    ssh_available = available;
    unsigned suppress = updated_suppression;
    if (game) assert(activity_begin_game(&a, game) && resident_locked);
    else activity_begin_muse(&a);
    assert(g_activity_locked && updated_suppression == suppress + 1);
    assert(al_read(lock_file, &stored) == AL_VALID && stored.kind == kind);
    assert(!stored.ssh_runtime && !stored.ssh_boot);
    assert(ssh_running == running && ssh_boot == boot && !boot_reads);
    clear_allowed = false;
    assert(!activity_unlock(&a, game) && g_activity_locked && resident_locked == (game != NULL));
    clear_allowed = true;
    assert(activity_unlock(&a, game) && !g_activity_locked && !resident_locked);
    assert(ssh_running == running && ssh_boot == boot && !boot_reads);

    /* The normal boot chooses SSH from the independent marker. Restore must
     * leave that result alone even when it differs from the prior runtime. */
    assert(al_write(lock_file, &stored));
    ssh_running = ssh_available && ssh_boot;
    bool expected = ssh_running, malformed_cleared = false;
    assert(activity_restore_game(&a, false, &malformed_cleared) == (kind == AL_GAME));
    assert(g_activity_locked && !malformed_cleared);
    if (!game) {
        unsigned starts = playback;
        a.running = true;
        activity_muse_run(&a, true);
        assert(playback == starts + 1);
        g_activity.muse_wait = true;
        unsigned waits = standby;
        a.running = true;
        activity_muse_run(&a, true);
        assert(playback == starts + 1 && standby == waits + 1);
    }
    assert(ssh_running == expected && ssh_boot == boot && !boot_reads);
    code_correct = false;
    assert(!activity_unlock(&a, game) && g_activity_locked);
    code_correct = true;
    assert(activity_unlock(&a, game) && !g_activity_locked);
    assert(ssh_running == expected && ssh_boot == boot && !boot_reads);
}
static void write_legacy(int version, bool runtime, bool boot)
{
    const al_input code = {.keys = {AL_A, AL_B, AL_X, AL_Y}, .len = 4};
    al_record r;
    assert(al_create(&r, AL_GAME, "GB", "game.gb", runtime, boot, &code, &code));
    if (version == 3) assert(al_game_background(&r, "track", 4000));
    assert(al_write(lock_file, &r));
    if (version == 1) {
        char lines[7][AL_TARGET_MAX + 1];
        FILE *f = fopen(lock_file, "r");
        assert(f);
        for (int row = 0; row < 7; row++) assert(fgets(lines[row], sizeof lines[row], f));
        assert(!fclose(f));
        f = fopen(lock_file, "w");
        assert(f && fputs("BRICKBY-ACTIVITY-1\n", f) >= 0);
        for (int row = 1; row < 7; row++) assert(fputs(lines[row], f) >= 0);
        assert(!fclose(f));
    }
}
static void test_legacy(int version, bool saved_boot, devtools_state current_boot,
                        bool running, bool missing)
{
    app a = test_app();
    unsigned reads = boot_reads;
    bool malformed_cleared = false;
    bool boot = current_boot == DEVTOOLS_ON;
    boot_readable = current_boot != DEVTOOLS_UNKNOWN;
    ssh_boot = boot;
    ssh_running = running;
    media_present = !missing;
    g_activity_problem = NULL;
    write_legacy(version, true, saved_boot);
    assert(activity_restore_game(&a, false, &malformed_cleared) == !missing);
    assert(!malformed_cleared && ssh_boot == boot && ssh_running == running);
    assert(boot_reads == reads);
    if (missing) {
        assert(!g_activity_locked && al_read(lock_file, &g_activity) == AL_ABSENT);
        return;
    }
    assert(g_activity_locked && activity_unlock(&a, NULL));
    assert(ssh_boot == boot && ssh_running == running);
    assert(boot_reads == reads + saved_boot);
    assert(!strcmp(message, saved_boot && current_boot == DEVTOOLS_OFF ?
                   "Unlocked; check SSH settings" : "Activity unlocked"));
}

static void test_missing_muse(void)
{
    const al_input code = {.keys = {AL_A, AL_B, AL_X, AL_Y}, .len = 4};
    al_record old;
    assert(al_create(&old, AL_MUSE, "", "track", true, true, &code, &code));
    assert(al_write(lock_file, &old));
    app a = test_app();
    bool malformed_cleared = false;
    unsigned reads = boot_reads;
    media_present = false;
    ssh_boot = false;
    ssh_running = true;
    g_activity_problem = NULL;
    assert(!activity_restore_game(&a, false, &malformed_cleared));
    assert(!g_activity_locked && !malformed_cleared && !ssh_boot && ssh_running);
    assert(boot_reads == reads && al_read(lock_file, &old) == AL_ABSENT);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    lock_file = argv[1];
    boot_readable = resident_accepts = code_correct = write_allowed = clear_allowed = media_present = true;
    for (int mask = 0; mask < 4; mask++) {
        test_normal(AL_GAME, mask & 1, mask & 2, true);
        test_normal(AL_MUSE, mask & 1, mask & 2, true);
    }
    test_normal(AL_GAME, false, true, false);
    test_normal(AL_MUSE, false, false, false);
    puts("PASS game and Muse entry, startup and unlock preserve mixed SSH runtime/boot and unavailable service");

    app a = test_app();
    gm_ctx ctx;
    resident_accepts = false;
    assert(!activity_begin_game(&a, &ctx) && !g_activity_locked && !resident_locked);
    resident_accepts = true;
    write_allowed = false;
    assert(!activity_begin_game(&a, &ctx) && !g_activity_locked && !resident_locked);
    activity_begin_muse(&a);
    assert(!g_activity_locked && al_read(lock_file, &g_activity) == AL_ABSENT);
    assert(!boot_reads);
    write_allowed = true;
    puts("PASS failed lock persistence and resident refusal leave services alone");

    for (int v = 1; v <= 3; v++) test_legacy(v, true, DEVTOOLS_OFF, false, false);
    test_legacy(2, true, DEVTOOLS_OFF, true, false);
    test_legacy(2, true, DEVTOOLS_ON, true, false);
    test_legacy(2, true, DEVTOOLS_UNKNOWN, false, false);
    test_legacy(2, false, DEVTOOLS_ON, true, false);
    test_legacy(2, true, DEVTOOLS_OFF, false, true);
    test_missing_muse();
    assert(!g_activity_locked && al_read(lock_file, &g_activity) == AL_ABSENT);
    assert(full_syncs);
    puts("PASS legacy v1/v2/v3 and missing game or Muse cleanup preserve preferences and listener");
    puts("PASS explicit legacy opt-in conflict advises only on known off; unknown and matching preferences still unlock");
}
