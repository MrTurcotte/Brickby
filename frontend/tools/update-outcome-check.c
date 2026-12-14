/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise the real startup and prompt callbacks with a simulated menu and
 * updater. The local-process suite separately exercises real child IPC. */
#define _GNU_SOURCE
#include "activity_lock.h"
#include "brick_native/updates_menu.h"
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef enum { IN_ACCEPT, IN_BACK } in_button;
typedef enum { MENU_STAY, MENU_DONE } menu_result;
typedef struct { bool running, resume_menu; struct { bool quit_requested; } in; } app;
typedef struct {
    unsigned accent;
    void (*backdrop)(app *, void *);
    bool (*hold)(void *, bool);
} menu_style;
enum { MENU_ACCENT = 1 };
static bool g_activity_locked, want_quit, g_menu_closing;
static const char *g_activity_problem;
static struct updater_view view;
static struct updater_local local;
static enum updater_start_result spawn_result;
static enum updater_state child_result;
static enum updater_local_state child_state;
static unsigned checks, acknowledgements, shown;
static enum { DISMISS, ACCEPT, FAIL, UNCERTAIN, LOCKED, STALE, START_FAILED } response;

const struct updater_view *updater_status(void) { return &view; }
const struct updater_local *updater_local_status(void) { return &local; }
void updater_poll(void)
{
    view.state = child_result;
    if (child_result == UPDATER_LOCAL_STATUS) {
        local.state = child_state;
        local.generation = 9;
    }
}
bool updater_cancel(void) { return true; }

enum updater_start_result updater_start(enum updater_operation op, const char *tag, int fd, bool restricted)
{
    assert(!tag && fd == -1 && !restricted);
    assert(view.state != UPDATER_RUNNING);
    if (op == UPDATER_RECONCILE) checks++;
    else {
        assert(op == UPDATER_ACK && local.generation == 9);
        acknowledgements++;
    }
    if (spawn_result == UPDATER_STARTED) view.state = UPDATER_RUNNING;
    return spawn_result;
}

static void wifi_backdrop(app *a) { (void)a; }

static void menu_run(app *a, const menu_style *style,
                     int (*build)(void *, menu_row *, int, const char **),
                     menu_result (*key)(app *, void *, in_button, int), void *ctx)
{
    menu_row rows[UPDATES_OUTCOME_ROWS];
    const char *heading;
    bool success = child_state == UPDATER_LOCAL_SUCCESS_PENDING;
    unsigned before = acknowledgements;
    shown++;
    assert(build(ctx, rows, UPDATES_OUTCOME_ROWS, &heading) == 5);
    assert(!strcmp(heading, success ? "Update complete" : "Update unsuccessful"));
    assert(rows[0].label == updates_outcome_icons[success ? 0 : 1]);
    char message[80];
    snprintf(message, sizeof message, "%s %s", rows[1].label, rows[2].label);
    assert(!strcmp(message, success ? "Brickby has been successfully updated." :
                   "Your previous system has been restored."));
    assert(rows[4].live && !strcmp(rows[4].label, "Continue"));

    /* A queued key before the first display cannot acknowledge anything. */
    assert(key(a, ctx, IN_ACCEPT, 4) == MENU_STAY && acknowledgements == before);
    style->backdrop(a, ctx);
    if (response == DISMISS) {
        assert(key(a, ctx, IN_BACK, 4) == MENU_STAY && acknowledgements == before);
        return;
    }
    if (response == LOCKED) g_activity_problem = "fixture lock error";
    if (response == STALE) local.generation++;
    if (response == START_FAILED) spawn_result = UPDATER_SPAWN_FAILED;

    assert(key(a, ctx, IN_ACCEPT, 4) == MENU_STAY);
    if (response == LOCKED || response == STALE || response == START_FAILED) {
        assert(acknowledgements == before + (response == START_FAILED));
        assert(build(ctx, rows, UPDATES_OUTCOME_ROWS, &heading) == 7);
        assert(!strcmp(rows[6].label, "Close"));
        return;
    }

    assert(acknowledgements == before + 1 && view.state == UPDATER_RUNNING);
    assert(build(ctx, rows, UPDATES_OUTCOME_ROWS, &heading) == 5 && !rows[4].live);
    assert(key(a, ctx, IN_ACCEPT, 4) == MENU_STAY && acknowledgements == before + 1);
    child_result = response == FAIL ? UPDATER_FAILED :
                   response == UNCERTAIN ? UPDATER_UNCERTAIN : UPDATER_ACKNOWLEDGED;
    assert(style->hold(ctx, false));
    assert(!style->hold(ctx, false));
    if (response == ACCEPT) {
        assert(build(ctx, rows, UPDATES_OUTCOME_ROWS, &heading) == 0);
    } else {
        assert(build(ctx, rows, UPDATES_OUTCOME_ROWS, &heading) == 7);
        assert(!strcmp(rows[4].label, response == UNCERTAIN ?
                       "Acknowledgement unconfirmed." : "Could not acknowledge outcome."));
        assert(!strcmp(rows[5].label, "Review in System Updates."));
        assert(key(a, ctx, IN_ACCEPT, 6) == MENU_DONE && acknowledgements == before + 1);
    }
}

#include "startup-outcome.inc"

static void reset(enum updater_local_state state)
{
    updates_close_trial();
    startup_update = STARTUP_UPDATE_WAITING;
    g_activity_locked = want_quit = g_menu_closing = false;
    g_activity_problem = NULL;
    view = (struct updater_view){0};
    local = (struct updater_local){0};
    child_state = state;
    child_result = UPDATER_LOCAL_STATUS;
    checks = acknowledgements = shown = 0;
    spawn_result = UPDATER_STARTED;
    response = DISMISS;
}

static void run_prompt(app *a, enum updater_local_state state, int action)
{
    reset(state);
    response = action;
    assert(!updates_startup_notice(a, true));
    assert(checks == 1 && !acknowledgements && !shown);
    assert(!updates_startup_notice(a, true));
    assert(updates_startup_notice(a, true));
    assert(!updates_startup_notice(a, true));
    assert(shown == 1 && checks == 1);
}

enum { CFG_STR = 256 };
static al_record g_activity;
static const char *lock_file;
static bool cleanup_allowed, game_present;
static int g_muse;
static unsigned warning_shown;

static void activity_path(char *path, size_t n)
{
    int result = snprintf(path, n, "%s", lock_file);
    assert(result >= 0 && (size_t)result < n);
}

static bool cleanup_fixture(const char *path)
{
    return cleanup_allowed && al_clear(path);
}

static int ml_exact_track(int *muse, const char *target, void *out)
{
    (void)muse; (void)target; (void)out; return -1;
}
static bool activity_find_game(app *a) { (void)a; return game_present; }
static bool activity_clear_record(bool owner_unlock)
{
    (void)owner_unlock;
    if (!al_clear(lock_file)) return false;
    g_activity_locked = false;
    return true;
}

#define al_clear cleanup_fixture
#include "activity-restore.inc"
#undef al_clear

static void activity_message(app *a, void *context, const char *message)
{
    assert(!context && message == g_activity_problem);
    warning_shown++;
    assert(!updates_startup_notice(a, false));
    assert(!updates_startup_notice(a, true));
    assert(!checks && !shown);
}

static void restore_and_show_warning(bool native_trial)
{
    app a = {.running = true, .resume_menu = true};
    const char *shot_path = NULL;
#include "startup-lock-apply.inc"
#include "startup-lock-warning.inc"
}

static void write_malformed(void)
{
    FILE *f = fopen(lock_file, "w");
    assert(f && fputs("fixture invalid activity lock\n", f) >= 0 && fclose(f) == 0);
}

static void lock_lifecycle(app *a)
{
    static const al_record valid = {.kind = AL_GAME, .tag = "test", .target = "test.gb"};
    cleanup_allowed = game_present = true;

    reset(UPDATER_LOCAL_INCOMPLETE_PENDING);
    write_malformed();
    warning_shown = 0;
    restore_and_show_warning(false);
    assert(warning_shown == 1 && !g_activity_problem && !g_activity_locked);
    assert(startup_update == STARTUP_UPDATE_WAITING);
    assert(access(lock_file, F_OK) == -1 && errno == ENOENT);
    assert(!updates_startup_notice(a, true) && checks == 1 && !shown);
    assert(!updates_startup_notice(a, true));
    assert(updates_startup_notice(a, true) && shown == 1 && !acknowledgements);
    assert(!updates_startup_notice(a, true) && shown == 1 && checks == 1);

    reset(UPDATER_LOCAL_INCOMPLETE_PENDING);
    write_malformed();
    cleanup_allowed = false;
    restore_and_show_warning(false);
    assert(access(lock_file, F_OK) == 0 && al_clear(lock_file));
    assert(!updates_startup_notice(a, true) && !checks && !shown);
    cleanup_allowed = true;

    reset(UPDATER_LOCAL_INCOMPLETE_PENDING);
    assert(mkdir(lock_file, 0700) == 0);
    restore_and_show_warning(false);
    assert(!updates_startup_notice(a, true) && !checks && !shown);
    assert(rmdir(lock_file) == 0);

    reset(UPDATER_LOCAL_INCOMPLETE_PENDING);
    write_malformed();
    restore_and_show_warning(true);
    assert(access(lock_file, F_OK) == 0 && al_clear(lock_file));
    assert(!updates_startup_notice(a, true) && !checks && !shown);

    reset(UPDATER_LOCAL_INCOMPLETE_PENDING);
    assert(al_write(lock_file, &valid));
    restore_and_show_warning(false);
    assert(g_activity_locked && activity_clear_record(true));
    assert(!updates_startup_notice(a, true) && !checks && !shown);

    reset(UPDATER_LOCAL_INCOMPLETE_PENDING);
    assert(al_write(lock_file, &valid));
    game_present = false;
    restore_and_show_warning(false);
    assert(!g_activity_locked && access(lock_file, F_OK) == -1 && errno == ENOENT);
    assert(!updates_startup_notice(a, true) && !checks && !shown);
    game_present = true;

    reset(UPDATER_LOCAL_INCOMPLETE_PENDING);
    assert(!updates_startup_notice(a, true) && checks == 1);
    updates_suppress_startup(); /* The same hook fires at successful game/Muse lock. */
    assert(startup_update == STARTUP_UPDATE_DRAINING && updates_startup_inflight());
    assert(!updates_startup_notice(a, true));
    assert(!updates_startup_notice(a, true));
    assert(!updates_startup_inflight() && !updates_startup_notice(a, true));
    assert(checks == 1 && !shown && !acknowledgements);
    puts("PASS real malformed lock warning and cleanup yield one recovery prompt; unreadable or uncleared locks stay suppressed");
    puts("PASS valid lock, unlock, missing activity and in-flight suppression preserve session policy and reaping");
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    lock_file = argv[1];
    app a = {.running = true};
    lock_lifecycle(&a);

    reset(UPDATER_LOCAL_SUCCESS_PENDING);
    assert(!updates_startup_notice(&a, false) && !checks);
    assert(!updates_startup_notice(&a, true) && !checks);

    reset(UPDATER_LOCAL_SUCCESS_PENDING);
    g_activity_locked = true;
    assert(!updates_startup_notice(&a, true) && !checks);
    reset(UPDATER_LOCAL_SUCCESS_PENDING);
    g_activity_problem = "warning";
    assert(!updates_startup_notice(&a, true) && !checks);
    puts("PASS no startup read before readiness or during Activity Lock or lock-state error");

    reset(UPDATER_LOCAL_SUCCESS_PENDING);
    int link[2];
    assert(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, link) == 0);
    startup_trial_fd = link[0];
    struct timespec now;
    assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    startup_trial_deadline = ((uint64_t)now.tv_sec + 10) * 1000000000;
    assert(!updates_startup_notice(&a, true) && !checks);
    assert(close(link[1]) == 0);
    assert(!updates_startup_notice(&a, true) && checks == 1);
    assert(!updates_startup_notice(&a, true));
    assert(updates_startup_notice(&a, true) && shown == 1 && !acknowledgements);
    puts("PASS trial waits for supervisor channel closure before its one native query");

    const enum updater_local_state other[] = {UPDATER_LOCAL_UNKNOWN, UPDATER_LOCAL_STABLE,
        UPDATER_LOCAL_STAGED, UPDATER_LOCAL_TRIAL, UPDATER_LOCAL_UNCERTAIN};
    for (size_t i = 0; i < sizeof other / sizeof *other; i++) {
        reset(other[i]);
        if (!i) child_result = UPDATER_FAILED;
        assert(!updates_startup_notice(&a, true));
        assert(!updates_startup_notice(&a, true));
        assert(!updates_startup_notice(&a, true));
        assert(!shown && checks == 1 && !acknowledgements);
    }
    puts("PASS only authoritative pending outcomes display");

    run_prompt(&a, UPDATER_LOCAL_SUCCESS_PENDING, ACCEPT);
    run_prompt(&a, UPDATER_LOCAL_INCOMPLETE_PENDING, DISMISS);
    run_prompt(&a, UPDATER_LOCAL_INCOMPLETE_PENDING, ACCEPT);
    run_prompt(&a, UPDATER_LOCAL_SUCCESS_PENDING, FAIL);
    run_prompt(&a, UPDATER_LOCAL_SUCCESS_PENDING, UNCERTAIN);
    run_prompt(&a, UPDATER_LOCAL_SUCCESS_PENDING, LOCKED);
    run_prompt(&a, UPDATER_LOCAL_SUCCESS_PENDING, STALE);
    run_prompt(&a, UPDATER_LOCAL_SUCCESS_PENDING, START_FAILED);
    puts("PASS exact copy, themed symbols, one dialog, explicit Continue, generation and lock guards");
    puts("PASS failed or unconfirmed acknowledgement directs the user to the fallback");
}
