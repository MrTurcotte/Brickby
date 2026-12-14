/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "updates_menu.h"
#include <stdio.h>
#include <string.h>

const struct updates_confirmation *updates_confirmation(enum updates_action action)
{
    static const struct updates_confirmation install={
        "Install Update", "Download and stage this release?\nKeep the Brick powered on."};
    static const struct updates_confirmation restore={
        "Restore Previous Firmware", "Stage the verified previous firmware?\nIt takes effect on the next restart."};
    static const struct updates_confirmation ack={
        "Acknowledge Outcome", "Mark this trial outcome as reviewed?"};
    switch (action) {
    case UPDATES_INSTALL: return &install;
    case UPDATES_RESTORE: return &restore;
    case UPDATES_ACK: return &ack;
    default: return NULL;
    }
}

bool updates_allowed(const struct updates_session *session, const struct updater_view *view,
                     bool restricted, enum updates_action action)
{
    if (view->state == UPDATER_RUNNING) return action == UPDATES_CANCEL && !view->cancel_pending;
    if (action == UPDATES_BACK) return true;
    if (restricted) return false;
    if (action == UPDATES_RECONCILE) return true;
    if (session->needs_refresh || view->state == UPDATER_INSTALLED || view->state == UPDATER_UNCERTAIN)
        return false;
    const struct updater_local *local=updater_local_status();
    if (action == UPDATES_ACK)
        return local->state == UPDATER_LOCAL_SUCCESS_PENDING || local->state == UPDATER_LOCAL_INCOMPLETE_PENDING;
    if (local->state != UPDATER_LOCAL_STABLE) return false;
    if (action == UPDATES_RESTORE_STATUS) return true;
    if (action == UPDATES_RESTORE) return local->previous_version[0] != 0;
    return action == UPDATES_CHECK || (action == UPDATES_INSTALL && view->state == UPDATER_AVAILABLE);
}

enum updater_start_result updates_begin(struct updates_session *session, const struct updater_view *view,
                                        bool public_mode, bool restricted, enum updates_action action,
                                        bool confirmed,int credential_fd)
{
    bool needs_credential=!public_mode && (action == UPDATES_CHECK || action == UPDATES_INSTALL);
    if (needs_credential ? credential_fd<3 : credential_fd!=-1) return UPDATER_ARGUMENT;
    if (action == UPDATES_RECONCILE) session->needs_refresh=true;
    if (restricted) return UPDATER_RESTRICTED;
    if (action == UPDATES_BACK || action == UPDATES_CANCEL ||
        !updates_allowed(session,view,restricted,action) ||
        (updates_confirmation(action) && !confirmed)) return UPDATER_ARGUMENT;
    static const enum updater_operation operations[]={
        [UPDATES_CHECK]=UPDATER_DISCOVER, [UPDATES_INSTALL]=UPDATER_INSTALL,
        [UPDATES_RECONCILE]=UPDATER_RECONCILE, [UPDATES_RESTORE_STATUS]=UPDATER_RESTORE_STATUS,
        [UPDATES_RESTORE]=UPDATER_RESTORE, [UPDATES_ACK]=UPDATER_ACK};
    enum updater_start_result result=updater_start(operations[action],
        action == UPDATES_INSTALL ? view->release.tag : NULL, credential_fd, restricted);
    if (result == UPDATER_STARTED) {
        session->active=action;
        session->needs_refresh=false;
        if (action != UPDATES_RECONCILE) session->outcome=NULL;
    }
    return result;
}

bool updates_hold(bool terminating)
{
    if (updater_status()->state != UPDATER_RUNNING) return false;
    if (terminating) updater_cancel();
    updater_poll();
    /* Keep the lifecycle guard for this frame even if polling reaped the child. */
    return true;
}

static const char *progress_label(enum updater_phase phase)
{
    switch (phase) {
    case UPDATER_STARTING: return "Starting update service";
    case UPDATER_CHECKING: case UPDATER_RESOLVING: return "Checking for updates";
    case UPDATER_DOWNLOADING: return "Downloading update";
    case UPDATER_DOWNLOADED: return "Download verified";
    case UPDATER_HANDOFF: case UPDATER_AUTHENTICATING: return "Authenticating package";
    case UPDATER_VERIFIED: case UPDATER_INVALIDATING: return "Preparing installation";
    case UPDATER_WRITING: return "Installing update";
    case UPDATER_FLUSHING: return "Saving update";
    case UPDATER_READBACK: return "Verifying installed data";
    case UPDATER_STAGING: return "Staging update";
    case UPDATER_READY: return "Finishing installation";
    case UPDATER_RESTORE_AUTHENTICATING: return "Verifying previous firmware";
    case UPDATER_ACKNOWLEDGING: return "Recording acknowledgement";
    }
    return "Working";
}

static const char memory_message[] =
    "There is not enough available memory to install this update safely. Please restart Brickby and try again.";

static const char *status_label(const struct updater_view *v, enum updates_action action)
{
    switch (v->state) {
    case UPDATER_IDLE: return "Ready to check";
    case UPDATER_RUNNING: return v->cancel_pending ? "Cancellation requested" : progress_label(v->phase);
    case UPDATER_AVAILABLE: return "Update available";
    case UPDATER_NO_UPDATE: return "No eligible update";
    case UPDATER_INSTALLED: return "Update staged for restart";
    case UPDATER_CANCELLED:
        if (action == UPDATES_RESTORE) return "Restoration cancelled";
        if (action == UPDATES_ACK) return "Acknowledgement cancelled";
        if (action == UPDATES_RESTORE_STATUS) return "Restore check cancelled";
        return action == UPDATES_INSTALL ? "Installation cancelled" : "Update check cancelled";
    case UPDATER_UNCERTAIN:
        if (action == UPDATES_RESTORE) return "Restoration outcome uncertain";
        if (action == UPDATES_ACK) return "Acknowledgement outcome uncertain";
        return "Installation outcome uncertain";
    case UPDATER_RESTORE_ELIGIBLE: return "Previous firmware is eligible";
    case UPDATER_ACKNOWLEDGED: return "Outcome acknowledged";
    case UPDATER_LOCAL_STATUS: return NULL;
    case UPDATER_FAILED: break;
    }
    const char *reason = v->detail ? v->detail : "";
    if (!strcmp(reason,"insufficient-memory")) return memory_message;
    if (!strcmp(reason,"network")) return "Network unavailable";
    if (!strcmp(reason,"connector-failed")) return "Update connection failed";
    if (!strcmp(reason,"authorization-or-inaccessible") || !strcmp(reason,"protected-stdin-required"))
        return "Authorization required";
    if (!strcmp(reason,"metadata-or-transport-integrity")) return "Release metadata invalid";
    if (!strcmp(reason,"selected-asset-missing") || !strcmp(reason,"no-selected-asset"))
        return "Selected download unavailable";
    if (!strcmp(reason,"installer-not-ready")) return "Installer not ready";
    if (!strcmp(reason,"installer-refused")) return "Installation refused";
    if (!strcmp(reason,"release-floor-unavailable")) return "Installed release could not be verified";
    if (!strcmp(reason,"delivery-busy")) return "Another update operation is active";
    if (!strcmp(reason,"rate-limited")) return "Update service is rate limited";
    if (!strcmp(reason,"tls-or-clock")) return "Secure connection failed";
    if (!strcmp(reason,"restore-not-confirmed")) return "No confirmed previous firmware";
    if (action == UPDATES_RESTORE) return "Restoration refused";
    if (action == UPDATES_ACK) return "Acknowledgement refused";
    if (action == UPDATES_RESTORE_STATUS) return "Could not verify previous firmware";
    if (action == UPDATES_RECONCILE) return "Could not read update state";
    return "Update operation failed";
}

void updates_followup(struct updates_session *session, bool restricted, bool terminating)
{
    const struct updater_view *v=updater_status();
    if (v->state == UPDATER_RUNNING) return;
    switch (session->active) {
    case UPDATES_INSTALL: case UPDATES_RESTORE: case UPDATES_ACK:
        session->outcome=status_label(v,session->active);
        session->active=UPDATES_RECONCILE;
        session->needs_refresh=true;
        if (!terminating)
            updates_begin(session,v,false,restricted,UPDATES_RECONCILE,false,-1);
        break;
    default: break;
    }
}

static void add(struct updates_page *p, menu_row row, enum updates_action action)
{
    if (p->count >= UPDATES_ROWS) return;
    p->actions[p->count] = action;
    p->rows[p->count++] = row;
}

static void note(struct updates_page *p, const char *text)
{
    add(p, (menu_row){.label=text,.value=MENU_NOTE_MARK}, UPDATES_NONE);
}

static void outcome_note(struct updates_page *p, const char *text)
{
    if (text != memory_message) {
        note(p,text);
        return;
    }
    add(p,MENU_BODY("There is not enough available"),UPDATES_NONE);
    add(p,MENU_BODY("memory to install this update"),UPDATES_NONE);
    add(p,MENU_BODY("safely. Please restart Brickby"),UPDATES_NONE);
    add(p,MENU_BODY("and try again."),UPDATES_NONE);
}

static void chunks(struct updates_page *p, char rows[][25], size_t capacity,
                   const char *text, size_t limit)
{
    size_t length=0;
    while (length<limit && text[length]) length++;
    for (size_t i=0; i<capacity && i*24<length; i++) {
        size_t remaining=length-i*24;
        snprintf(rows[i],sizeof rows[i],"%.*s",(int)(remaining<24?remaining:24),text+i*24);
        note(p,rows[i]);
    }
}

static void action_row(struct updates_page *p, enum updates_action action, const char *label,
                       const char *value)
{
    add(p,(menu_row){.label=label,.value=value,.live=true,.opens=updates_confirmation(action)!=NULL},action);
}

void updates_build(struct updates_page *p, const struct updates_session *session,
                   const struct updater_view *v, const char *installed,
                   bool public_mode, bool restricted, const char *launch_error)
{
    static const char *const states[]={
        [UPDATER_LOCAL_UNKNOWN]="Update state unavailable",
        [UPDATER_LOCAL_STABLE]="Confirmed firmware",
        [UPDATER_LOCAL_STAGED]="Update staged. Restart required.",
        [UPDATER_LOCAL_TRIAL]="Trial boot awaiting confirmation",
        [UPDATER_LOCAL_SUCCESS_PENDING]="Trial confirmed. Review pending.",
        [UPDATER_LOCAL_INCOMPLETE_PENDING]="Trial incomplete. Review pending.",
        [UPDATER_LOCAL_UNCERTAIN]="Update state uncertain. Changes blocked."
    };
    p->count = 0;
    p->progress = 0;
    if (strlen(installed) > 24) snprintf(p->installed,sizeof p->installed,"%.21s...",installed);
    else snprintf(p->installed,sizeof p->installed,"%.24s",installed);
    add(p, (menu_row){.label="Installed version", .value=p->installed}, UPDATES_NONE);
    const char *status=status_label(v,session->active);
    if (v->state == UPDATER_RUNNING && v->phase == UPDATER_STARTING && !v->cancel_pending &&
        session->active == UPDATES_RECONCILE) status="Reading update state";
    if (status && v->state != UPDATER_IDLE && !session->needs_refresh) outcome_note(p,status);
    if (session->outcome) outcome_note(p,session->outcome);
    if (launch_error) note(p,launch_error);
    if (v->state == UPDATER_RUNNING) {
        /* A bar measures the current phase, not the entire update. The
         * package download and the padded slot write/readback have different
         * denominators. Do not show a full bar during unmeasured finalization. */
        bool download = v->phase == UPDATER_DOWNLOADING || v->phase == UPDATER_DOWNLOADED;
        bool slot = v->phase == UPDATER_WRITING || v->phase == UPDATER_READBACK;
        if (!v->cancel_pending && (download || slot) && v->total && v->bytes <= v->total) {
            p->progress = (float)v->bytes / (float)v->total;
            if (v->bytes < v->total && p->progress >= 1.0f)
                p->progress = 0x1.fffffep-1f;
            add(p, MENU_BAR, UPDATES_NONE);
            if (download) {
                /* Use exact bytes near completion rather than rounded equal
                 * MiB values while the download is still incomplete. */
                if (v->total < 104858 ||
                    (v->bytes < v->total && v->total - v->bytes < 104858))
                    snprintf(p->size,sizeof p->size,"%llu / %llu B",
                             (unsigned long long)v->bytes,(unsigned long long)v->total);
                else
                    snprintf(p->size,sizeof p->size,"%.1f / %.1f MiB",
                             (double)v->bytes / (1024*1024),(double)v->total / (1024*1024));
            } else {
                /* Truncate, so the label never claims completion early. */
                unsigned percent = v->bytes == v->total ? 100u :
                    (unsigned)(100.0 * (double)v->bytes / (double)v->total);
                if (v->bytes < v->total && percent >= 100u) percent = 99u;
                snprintf(p->size,sizeof p->size,"%u%%",percent);
            }
            note(p,p->size);
        }
        bool cancel=updates_allowed(session,v,restricted,UPDATES_CANCEL);
        add(p, (menu_row){.label=cancel?"Cancel operation":"Waiting for coordinator",.live=cancel}, UPDATES_CANCEL);
        return;
    }

    const struct updater_local *local=updater_local_status();
    enum updater_local_state state=session->needs_refresh?UPDATER_LOCAL_UNKNOWN:local->state;
    note(p,states[state]);
    if (restricted) note(p,"Activity Lock prevents updates");
#if defined(BRICK_NATIVE_UPDATER) && !BRICK_NATIVE_OTA_PUBLIC
    else if (!public_mode && state == UPDATER_LOCAL_STABLE && v->state != UPDATER_AVAILABLE)
        note(p,"Online actions require a temporary PAT");
#endif
    if (state == UPDATER_LOCAL_STABLE && local->previous_version[0]) {
        note(p,"Verified previous version");
        chunks(p,p->previous,6,local->previous_version,sizeof local->previous_version-1);
    }
    if (v->state == UPDATER_AVAILABLE && state == UPDATER_LOCAL_STABLE) {
        note(p,"Release information (advisory)");
        chunks(p,p->tag,3,v->release.tag,sizeof v->release.tag-1);
        if (v->release.size < 104858) strcpy(p->size,"<0.1 MiB");
        else snprintf(p->size,sizeof p->size,"%.1f MiB",(double)v->release.size / (1024*1024));
        bool install=updates_allowed(session,v,restricted,UPDATES_INSTALL);
        add(p,(menu_row){.label="Install Update",.value=p->size,.live=install,.opens=install},UPDATES_INSTALL);
    }
    if (updates_allowed(session,v,restricted,UPDATES_CHECK))
        add(p,(menu_row){.label="Check for Updates",.live=true,.opens=!public_mode},UPDATES_CHECK);
    if (updates_allowed(session,v,restricted,UPDATES_RESTORE_STATUS))
        action_row(p,UPDATES_RESTORE_STATUS,"Check Previous Firmware",NULL);
    if (updates_allowed(session,v,restricted,UPDATES_RESTORE))
        action_row(p,UPDATES_RESTORE,updates_confirmation(UPDATES_RESTORE)->label,NULL);
    if (updates_allowed(session,v,restricted,UPDATES_ACK))
        action_row(p,UPDATES_ACK,updates_confirmation(UPDATES_ACK)->label,NULL);
    if ((state == UPDATER_LOCAL_UNKNOWN || state == UPDATER_LOCAL_UNCERTAIN) &&
        updates_allowed(session,v,restricted,UPDATES_RECONCILE))
        action_row(p,UPDATES_RECONCILE,"Recheck Update State",NULL);
    action_row(p,UPDATES_BACK,"Back",NULL);
}

const char updates_outcome_icons[2][1] = {{0}, {0}};

static bool outcome_pending(enum updater_local_state state)
{
    return state == UPDATER_LOCAL_SUCCESS_PENDING || state == UPDATER_LOCAL_INCOMPLETE_PENDING;
}

bool updates_outcome_capture(struct updates_outcome *outcome)
{
    const struct updater_local *local = updater_local_status();
    if (updater_status()->state != UPDATER_LOCAL_STATUS || !outcome_pending(local->state) || !local->generation)
        return false;
    *outcome = (struct updates_outcome){.state = local->state, .generation = local->generation};
    return true;
}

enum updater_start_result updates_outcome_ack(struct updates_outcome *outcome, bool restricted)
{
    const struct updater_local *local = updater_local_status();
    if (restricted) return UPDATER_RESTRICTED;
    if (outcome->acknowledging || outcome->launch_failed || !outcome_pending(outcome->state) ||
        !outcome->generation || local->state != outcome->state || local->generation != outcome->generation)
        return UPDATER_ARGUMENT;
    enum updater_start_result result = updater_start(UPDATER_ACK, NULL, -1, restricted);
    if (result == UPDATER_STARTED) outcome->acknowledging = true;
    return result;
}

int updates_outcome_rows(const struct updates_outcome *outcome, menu_row *rows, const char **heading)
{
    if (!outcome_pending(outcome->state) || !outcome->generation) return 0;
    enum updater_state state = updater_status()->state;
    if (outcome->acknowledging && state == UPDATER_ACKNOWLEDGED) return 0;
    bool success = outcome->state == UPDATER_LOCAL_SUCCESS_PENDING;
    *heading = success ? "Update complete" : "Update unsuccessful";
    rows[0] = (menu_row){.label = updates_outcome_icons[success ? 0 : 1], .value = MENU_NOTE_MARK};
    rows[1] = (menu_row){.label = success ? "Brickby has been" : "Your previous system", .value = MENU_NOTE_MARK};
    rows[2] = (menu_row){.label = success ? "successfully updated." : "has been restored.", .value = MENU_NOTE_MARK};
    rows[3] = (menu_row){0};
    if (outcome->launch_failed || (outcome->acknowledging && state != UPDATER_RUNNING)) {
        rows[4] = (menu_row){.label = state == UPDATER_UNCERTAIN ? "Acknowledgement unconfirmed." : "Could not acknowledge outcome.", .value = MENU_NOTE_MARK};
        rows[5] = (menu_row){.label = "Review in System Updates.", .value = MENU_NOTE_MARK};
        rows[6] = (menu_row){.label = "Close", .live = true};
        return 7;
    }
    rows[4] = outcome->acknowledging ? (menu_row){.label = "Recording acknowledgement...", .value = MENU_NOTE_MARK} :
              (menu_row){.label = "Continue", .live = true};
    return 5;
}
