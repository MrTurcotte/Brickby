/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_UPDATES_MENU_H
#define BRICKBY_UPDATES_MENU_H
#include "../menu.h"
#include "updater.h"

enum updates_action { UPDATES_NONE, UPDATES_CHECK, UPDATES_INSTALL, UPDATES_CANCEL, UPDATES_BACK,
                      UPDATES_RECONCILE, UPDATES_RESTORE_STATUS, UPDATES_RESTORE, UPDATES_ACK };
enum { UPDATES_ROWS = 21 };
struct updates_page {
    menu_row rows[UPDATES_ROWS];
    enum updates_action actions[UPDATES_ROWS];
    int count;
    float progress;
    char installed[25], size[32], tag[3][25], previous[6][25];
};

struct updates_session {
    enum updates_action active;
    bool needs_refresh;
    const char *outcome;
};

struct updates_confirmation {
    const char *label, *question;
};

const struct updates_confirmation *updates_confirmation(enum updates_action action);
bool updates_allowed(const struct updates_session *session, const struct updater_view *view,
                     bool restricted, enum updates_action action);
enum updater_start_result updates_begin(struct updates_session *session, const struct updater_view *view, bool public_mode,
                                        bool restricted, enum updates_action action, bool confirmed, int credential_fd);
bool updates_hold(bool terminating);
void updates_followup(struct updates_session *session, bool restricted, bool terminating);
void updates_build(struct updates_page *page, const struct updates_session *session,
                   const struct updater_view *view, const char *installed,
                   bool public_mode, bool restricted, const char *launch_error);
/* Session snapshot of the native outcome that is visible to the user. */
struct updates_outcome {
    enum updater_local_state state;
    unsigned generation;
    bool acknowledging, launch_failed;
};
enum { UPDATES_OUTCOME_ROWS = 7 };
extern const char updates_outcome_icons[2][1]; /* Icon-only note labels. */
bool updates_outcome_capture(struct updates_outcome *outcome);
enum updater_start_result updates_outcome_ack(struct updates_outcome *outcome, bool restricted);
int updates_outcome_rows(const struct updates_outcome *outcome, menu_row *rows, const char **heading);
#endif
