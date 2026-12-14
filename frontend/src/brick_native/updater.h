/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_NATIVE_UPDATER_H
#define BRICKBY_NATIVE_UPDATER_H

#include <stdbool.h>
#include <stdint.h>

enum updater_operation {
    UPDATER_DISCOVER, UPDATER_INSTALL, UPDATER_RECONCILE,
    UPDATER_RESTORE_STATUS, UPDATER_RESTORE, UPDATER_ACK
};
enum updater_start_result {
    UPDATER_STARTED, UPDATER_BUSY, UPDATER_RESTRICTED, UPDATER_ARGUMENT, UPDATER_SPAWN_FAILED
};
enum updater_state {
    UPDATER_IDLE, UPDATER_RUNNING, UPDATER_AVAILABLE, UPDATER_NO_UPDATE,
    UPDATER_INSTALLED, UPDATER_FAILED, UPDATER_CANCELLED, UPDATER_UNCERTAIN,
    UPDATER_LOCAL_STATUS, UPDATER_RESTORE_ELIGIBLE, UPDATER_ACKNOWLEDGED
};
enum updater_phase {
    UPDATER_STARTING, UPDATER_CHECKING, UPDATER_RESOLVING, UPDATER_DOWNLOADING,
    UPDATER_DOWNLOADED, UPDATER_HANDOFF, UPDATER_AUTHENTICATING, UPDATER_VERIFIED,
    UPDATER_INVALIDATING, UPDATER_WRITING, UPDATER_FLUSHING, UPDATER_READBACK,
    UPDATER_STAGING, UPDATER_READY, UPDATER_RESTORE_AUTHENTICATING, UPDATER_ACKNOWLEDGING
};

enum updater_local_state {
    UPDATER_LOCAL_UNKNOWN, UPDATER_LOCAL_STABLE, UPDATER_LOCAL_STAGED, UPDATER_LOCAL_TRIAL,
    UPDATER_LOCAL_SUCCESS_PENDING, UPDATER_LOCAL_INCOMPLETE_PENDING, UPDATER_LOCAL_UNCERTAIN
};

struct updater_local {
    enum updater_local_state state;
    unsigned generation;
    char previous_version[129]; /* Set by an authenticated restore-status probe. */
};

struct updater_release {
    char tag[65], sha256[65];
    uint64_t release_id, asset_id, size;
};

struct updater_view {
    enum updater_state state;
    enum updater_phase phase;
    uint64_t bytes, total;
    struct updater_release release; /* Advisory, set only for AVAILABLE. */
    const char *detail; /* Static reason code, or NULL. */
    bool cancel_pending;
};

/* Single UI-thread owner. Pass NULL tag for discovery, the selected canonical
 * tag for install, and -1 for public operation. A development caller supplies
 * a read-only CLOEXEC pipe fd >= 3 and retains ownership of that fd. Pass the
 * current Activity Lock restriction (including a lock-state error). */
enum updater_start_result updater_start(enum updater_operation operation, const char *tag,
                                        int credential_fd, bool restricted);
bool updater_cancel(void);
/* Call only while active, including after requesting cancellation or leaving
 * the screen. Terminal state is published only after the child is reaped. */
void updater_poll(void);
/* At UI teardown only. Reap a read-only reconciliation the shelf still owns. */
void updater_stop_reconcile(void);
const struct updater_view *updater_status(void);
/* Local requests require NULL tag and fd -1. A fresh reconciliation is
 * needed after install, restore or acknowledgement. */
const struct updater_local *updater_local_status(void);
#endif
