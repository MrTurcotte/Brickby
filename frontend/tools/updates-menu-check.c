/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "brick_native/updates_menu.h"
#include "sys_menu.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct updater_view view;
static struct updater_local local={.state=UPDATER_LOCAL_STABLE,.generation=6};
static struct updates_session session;
static bool simulate, spawn_failure;
static int expected_credential=-1;
static unsigned starts, polls, cancels;
static enum updater_operation operation;
static bool complete;

const struct updater_view *updater_status(void) { return &view; }
const struct updater_local *updater_local_status(void)
{
    return &local;
}
void updater_poll(void)
{
    polls++;
    if (complete) view.state = UPDATER_CANCELLED;
}
bool updater_cancel(void)
{
    cancels++;
    view.cancel_pending = true;
    return true;
}
enum updater_start_result updater_start(enum updater_operation op, const char *tag,
                                        int credential, bool restricted)
{
    assert(credential == expected_credential && !restricted);
    assert(op == UPDATER_INSTALL ? tag && !strcmp(tag, view.release.tag) : tag == NULL);
    if (spawn_failure) return UPDATER_SPAWN_FAILED;
    if (simulate) {
        view=(struct updater_view){.state=UPDATER_RUNNING};
        if (op!=UPDATER_DISCOVER) local=(struct updater_local){0};
    }
    starts++;
    operation = op;
    return UPDATER_STARTED;
}

static bool has(pm_row *ids, int n, pm_row target)
{
    for (int i=0;i<n;i++) if (ids[i]==target) return true;
    return false;
}

static int action_row(struct updates_page *p, enum updates_action action)
{
    for (int i=0;i<p->count;i++) if (p->actions[i]==action && p->rows[i].live) return i;
    return -1;
}

static void build(struct updates_page *p, bool public_mode, bool restricted)
{
    updates_build(p,&session,&view,"2.2.0-test",public_mode,restricted,NULL);
    assert(p->count<=UPDATES_ROWS);
    assert(!strcmp(p->rows[0].value,"2.2.0-test"));
}

int main(void)
{
    sys_ui ui={0};
    pm_row ids[PM_ROWS];
    ui.updates_available=true;
    int n=sys_menu_tortos_rows(&ui,ids);
    assert(has(ids,n,PM_SYSPAGE) && !has(ids,n,PM_UPDATES));
    ui.sys_page=true;
    assert(has(ids,sys_menu_tortos_rows(&ui,ids),PM_UPDATES));
    ui.updates_available=false;
    assert(!has(ids,sys_menu_tortos_rows(&ui,ids),PM_UPDATES));

    struct updates_page page;
    build(&page,true,false);
    int check=action_row(&page,UPDATES_CHECK), back=action_row(&page,UPDATES_BACK);
    assert(check>=0 && back>=0 && menu_step_sel(page.rows,page.count,0,1)==check);
    assert(menu_step_sel(page.rows,page.count,check,1)==action_row(&page,UPDATES_RESTORE_STATUS));
    assert(updates_begin(&session,&view,true,false,UPDATES_CHECK,false,-1)==UPDATER_STARTED &&
           starts==1 && operation==UPDATER_DISCOVER);
    build(&page,false,false);
    assert(action_row(&page,UPDATES_RESTORE_STATUS)>=0 &&
           action_row(&page,UPDATES_CHECK)>=0 && action_row(&page,UPDATES_BACK)>=0);
    assert(updates_begin(&session,&view,false,false,UPDATES_CHECK,false,-1)==UPDATER_ARGUMENT && starts==1);
    assert(updates_begin(&session,&view,true,true,UPDATES_CHECK,false,-1)==UPDATER_RESTRICTED && starts==1);
    assert(updates_begin(&session,&view,true,false,UPDATES_CHECK,false,9)==UPDATER_ARGUMENT);
    assert(updates_begin(&session,&view,false,false,UPDATES_RECONCILE,false,9)==UPDATER_ARGUMENT);
    assert(updates_begin(&session,&view,false,true,UPDATES_CHECK,false,9)==UPDATER_RESTRICTED);
    expected_credential=9;
    assert(updates_begin(&session,&view,false,false,UPDATES_CHECK,false,9)==UPDATER_STARTED &&
           operation==UPDATER_DISCOVER);
    expected_credential=-1;
    puts("PASS System Settings entry, cursor navigation, public discovery and per-operation private descriptor gate");

    view.state=UPDATER_AVAILABLE;
    strcpy(view.release.tag,"r0000000007-abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ");
    view.release.size=8388608;
    build(&page,true,false);
    int install=action_row(&page,UPDATES_INSTALL);
    assert(install>=0 && !strcmp(page.rows[install].value,"8.0 MiB") && page.rows[install].opens);
    assert(updates_begin(&session,&view,true,false,UPDATES_INSTALL,false,-1)==UPDATER_ARGUMENT && starts==2);
    assert(updates_begin(&session,&view,true,true,UPDATES_INSTALL,true,-1)==UPDATER_RESTRICTED && starts==2);
    assert(updates_begin(&session,&view,true,false,UPDATES_INSTALL,true,-1)==UPDATER_STARTED &&
           starts==3 && operation==UPDATER_INSTALL);
    build(&page,true,true);
    assert(action_row(&page,UPDATES_INSTALL)<0 && action_row(&page,UPDATES_CHECK)<0);
    puts("PASS advisory metadata, download size and explicit confirmation with live lock check");

    view.state=UPDATER_RUNNING;
    view.phase=UPDATER_DOWNLOADING;
    view.bytes=4194304;
    view.total=8388608;
    build(&page,true,false);
    assert(page.progress==0.5f && action_row(&page,UPDATES_CANCEL)>=0 &&
           action_row(&page,UPDATES_BACK)<0 && action_row(&page,UPDATES_CHECK)<0);
    assert(ROW_IS_BAR(page.rows[2]) && !strcmp(page.rows[3].label,"4.0 / 8.0 MiB"));
    view.bytes=0;
    build(&page,true,false);
    assert(page.progress==0.0f && !strcmp(page.rows[3].label,"0.0 / 8.0 MiB"));
    view.bytes=54665983; view.total=54665983; view.phase=UPDATER_DOWNLOADED;
    build(&page,true,false);
    assert(page.progress==1.0f && !strcmp(page.rows[3].label,"52.1 / 52.1 MiB"));
    view.phase=UPDATER_DOWNLOADING; view.bytes=view.total-1;
    build(&page,true,false);
    assert(page.progress<1.0f && !strcmp(page.rows[3].label,"54665982 / 54665983 B"));
    view.phase=UPDATER_DOWNLOADING; view.bytes=12; view.total=100;
    build(&page,true,false);
    assert(!strcmp(page.rows[3].label,"12 / 100 B"));
    view.bytes=101;
    build(&page,true,false);
    assert(page.progress==0.0f && !ROW_IS_BAR(page.rows[2]));
    view.bytes=0; view.total=0;
    build(&page,true,false);
    assert(page.progress==0.0f && !ROW_IS_BAR(page.rows[2]));
    view.phase=UPDATER_WRITING; view.total=268435456; view.bytes=134217728;
    build(&page,true,false);
    assert(!strcmp(page.rows[1].label,"Installing update"));
    assert(page.progress==0.5f && ROW_IS_BAR(page.rows[2]) && !strcmp(page.rows[3].label,"50%"));
    view.bytes=view.total-1;
    build(&page,true,false);
    assert(page.progress<1.0f && !strcmp(page.rows[3].label,"99%"));
    view.bytes=view.total;
    build(&page,true,false);
    assert(page.progress==1.0f && !strcmp(page.rows[3].label,"100%"));
    view.phase=UPDATER_FLUSHING;
    build(&page,true,false);
    assert(!strcmp(page.rows[1].label,"Saving update") && !ROW_IS_BAR(page.rows[2]));
    view.phase=UPDATER_READBACK; view.bytes=0;
    build(&page,true,false);
    assert(page.progress==0.0f && !strcmp(page.rows[3].label,"0%"));
    view.bytes=134217728;
    build(&page,true,false);
    assert(!strcmp(page.rows[1].label,"Verifying installed data") && !strcmp(page.rows[3].label,"50%"));
    static const enum updater_phase unmeasured[]={
        UPDATER_STARTING, UPDATER_CHECKING, UPDATER_RESOLVING,
        UPDATER_HANDOFF, UPDATER_AUTHENTICATING, UPDATER_VERIFIED,
        UPDATER_INVALIDATING, UPDATER_FLUSHING, UPDATER_STAGING,
        UPDATER_READY, UPDATER_RESTORE_AUTHENTICATING, UPDATER_ACKNOWLEDGING
    };
    view.bytes=view.total;
    for (size_t i=0;i<sizeof unmeasured/sizeof unmeasured[0];i++) {
        view.phase=unmeasured[i];
        build(&page,true,false);
        assert(page.count==3 && page.progress==0.0f && !ROW_IS_BAR(page.rows[2]));
        assert(action_row(&page,UPDATES_CANCEL)==2);
    }
    view.phase=UPDATER_WRITING; view.cancel_pending=true;
    build(&page,true,false);
    assert(page.count==3 && page.progress==0.0f && !ROW_IS_BAR(page.rows[2]));
    assert(!strcmp(page.rows[1].label,"Cancellation requested") && action_row(&page,UPDATES_CANCEL)<0);
    view.cancel_pending=false;
    view.phase=UPDATER_WRITING; view.bytes=134217728;
    build(&page,true,false);
    puts("PASS phase-local measured progress, exact denominators, boundary and finalization display");
    assert(updates_hold(false) && polls==1 && !cancels);
    assert(updates_hold(true) && polls==2 && cancels==1);
    build(&page,true,false);
    assert(action_row(&page,UPDATES_CANCEL)<0);
    complete=true;
    assert(updates_hold(true) && polls==3 && view.state==UPDATER_CANCELLED);
    assert(!updates_hold(false) && polls==3);
    puts("PASS download and write progress and lifecycle hold through cancellation and reap");

    session.active=UPDATES_INSTALL;
    view.state=UPDATER_FAILED;
    view.detail="insufficient-memory";
    build(&page,true,false);
    char message[130];
    snprintf(message,sizeof message,"%s %s %s %s",page.rows[1].label,page.rows[2].label,
             page.rows[3].label,page.rows[4].label);
    for (int i=1;i<=4;i++) assert(ROW_IS_BODY(page.rows[i]));
    assert(!strcmp(message,"There is not enough available memory to install this update safely. "
                           "Please restart Brickby and try again."));
    updates_followup(&session,false,true);
    build(&page,true,false);
    assert(ROW_IS_BODY(page.rows[1]) && !strcmp(page.rows[1].label,"There is not enough available"));
    session=(struct updates_session){.active=UPDATES_INSTALL};
    puts("PASS exact low-memory guidance persists through reconciliation");

    static const struct { enum updater_state state; const char *detail,*label; } outcomes[]={
        {UPDATER_NO_UPDATE,NULL,"No eligible update"},
        {UPDATER_AVAILABLE,NULL,"Update available"},
        {UPDATER_FAILED,"network","Network unavailable"},
        {UPDATER_FAILED,"connector-failed","Update connection failed"},
        {UPDATER_FAILED,"authorization-or-inaccessible","Authorization required"},
        {UPDATER_FAILED,"metadata-or-transport-integrity","Release metadata invalid"},
        {UPDATER_FAILED,"selected-asset-missing","Selected download unavailable"},
        {UPDATER_FAILED,"installer-not-ready","Installer not ready"},
        {UPDATER_CANCELLED,"cancelled","Installation cancelled"},
        {UPDATER_FAILED,"installer-refused","Installation refused"},
        {UPDATER_INSTALLED,NULL,"Update staged for restart"},
        {UPDATER_UNCERTAIN,"protocol","Installation outcome uncertain"},
    };
    for (size_t i=0;i<sizeof outcomes/sizeof outcomes[0];i++) {
        view.state=outcomes[i].state;
        view.detail=outcomes[i].detail;
        build(&page,true,false);
        assert(!strcmp(page.rows[1].label,outcomes[i].label));
    }
    assert(action_row(&page,UPDATES_CHECK)<0 && action_row(&page,UPDATES_INSTALL)<0 &&
           action_row(&page,UPDATES_BACK)>=0);
    assert(updates_begin(&session,&view,true,false,UPDATES_CHECK,false,-1)==UPDATER_ARGUMENT && starts==3);
    view.state=UPDATER_INSTALLED;
    assert(!updates_allowed(&session,&view,false,UPDATES_CHECK));
    puts("PASS terminal outcomes and staged or uncertain retry refusal");

    static const char *const states[]={
        "Update state unavailable","Confirmed firmware","Update staged. Restart required.",
        "Trial boot awaiting confirmation","Trial confirmed. Review pending.",
        "Trial incomplete. Review pending.","Update state uncertain. Changes blocked."
    };
    simulate=true;
    for (unsigned mode=0;mode<2;mode++) {
        for (unsigned state=0;state<sizeof states/sizeof states[0];state++) {
            session=(struct updates_session){.active=UPDATES_RECONCILE};
            local=(struct updater_local){.state=state,.generation=12};
            view=(struct updater_view){.state=UPDATER_LOCAL_STATUS};
            build(&page,mode,false);
            assert(!strcmp(page.rows[1].label,states[state]));
            assert((action_row(&page,UPDATES_RESTORE_STATUS)>=0)==(state==UPDATER_LOCAL_STABLE));
            assert((action_row(&page,UPDATES_CHECK)>=0)==(state==UPDATER_LOCAL_STABLE));
            assert((action_row(&page,UPDATES_ACK)>=0)==
                   (state==UPDATER_LOCAL_SUCCESS_PENDING || state==UPDATER_LOCAL_INCOMPLETE_PENDING));
            assert((action_row(&page,UPDATES_RECONCILE)>=0)==
                   (state==UPDATER_LOCAL_UNKNOWN || state==UPDATER_LOCAL_UNCERTAIN));
            assert(action_row(&page,UPDATES_RESTORE)<0);
            build(&page,mode,true);
            assert(action_row(&page,UPDATES_RESTORE_STATUS)<0 &&
                   action_row(&page,UPDATES_ACK)<0 && action_row(&page,UPDATES_RECONCILE)<0);
        }

        assert(updates_begin(&session,&view,mode,false,UPDATES_RECONCILE,false,-1)==UPDATER_STARTED);
        assert(operation==UPDATER_RECONCILE);
        view.state=UPDATER_LOCAL_STATUS;
        local.state=UPDATER_LOCAL_STAGED;
        build(&page,mode,false);
        assert(action_row(&page,UPDATES_RESTORE_STATUS)<0 && action_row(&page,UPDATES_ACK)<0);

        local.state=UPDATER_LOCAL_STABLE;
        assert(updates_begin(&session,&view,mode,false,UPDATES_RESTORE_STATUS,false,-1)==UPDATER_STARTED);
        assert(operation==UPDATER_RESTORE_STATUS);
        view.state=UPDATER_FAILED;
        build(&page,mode,false);
        assert(action_row(&page,UPDATES_RESTORE)<0 && action_row(&page,UPDATES_RECONCILE)>=0);
        local.state=UPDATER_LOCAL_STABLE;
        memset(local.previous_version,'x',sizeof local.previous_version-1);
        view.state=UPDATER_RESTORE_ELIGIBLE;
        build(&page,mode,false);
        assert(action_row(&page,UPDATES_RESTORE)>=0 && page.rows[action_row(&page,UPDATES_RESTORE)].opens);
        assert(strlen(page.previous[0])==24 && strlen(page.previous[5])==8);
        assert(updates_begin(&session,&view,mode,false,UPDATES_RESTORE,false,-1)==UPDATER_ARGUMENT);
        assert(updates_begin(&session,&view,mode,true,UPDATES_RESTORE,true,-1)==UPDATER_RESTRICTED);
        assert(updates_begin(&session,&view,mode,false,UPDATES_RESTORE,true,-1)==UPDATER_STARTED);
        assert(operation==UPDATER_RESTORE);
        updates_followup(&session,false,false);
        assert(operation==UPDATER_RESTORE && view.state==UPDATER_RUNNING);
        view.state=UPDATER_CANCELLED;
        updates_followup(&session,false,false);
        assert(operation==UPDATER_RECONCILE && view.state==UPDATER_RUNNING &&
               !strcmp(session.outcome,"Restoration cancelled"));
        view.state=UPDATER_LOCAL_STATUS;
        local.state=UPDATER_LOCAL_INCOMPLETE_PENDING;
        assert(updates_begin(&session,&view,mode,false,UPDATES_ACK,false,-1)==UPDATER_ARGUMENT);
        assert(updates_begin(&session,&view,mode,false,UPDATES_ACK,true,-1)==UPDATER_STARTED);
        assert(operation==UPDATER_ACK);
        view.state=UPDATER_UNCERTAIN;
        updates_followup(&session,false,false);
        assert(operation==UPDATER_RECONCILE && !strcmp(session.outcome,"Acknowledgement outcome uncertain"));
        view.state=UPDATER_LOCAL_STATUS;
        local.state=UPDATER_LOCAL_UNCERTAIN;
        build(&page,mode,false);
        assert(action_row(&page,UPDATES_RECONCILE)>=0 && action_row(&page,UPDATES_ACK)<0 &&
               action_row(&page,UPDATES_RESTORE_STATUS)<0);
    }
    puts("PASS seven authoritative states, bounded version rows and credential-free recovery in both modes");

    session.active=UPDATES_INSTALL;
    view.state=UPDATER_FAILED;
    view.detail="installer-refused";
    local.state=UPDATER_LOCAL_UNKNOWN;
    spawn_failure=true;
    updates_followup(&session,false,false);
    assert(session.needs_refresh && !strcmp(session.outcome,"Installation refused"));
    build(&page,true,false);
    assert(action_row(&page,UPDATES_RECONCILE)>=0 && action_row(&page,UPDATES_CHECK)<0);
    spawn_failure=false;
    unsigned prior_starts=starts;
    updates_followup(&session,false,false);
    assert(starts==prior_starts);
    session.active=UPDATES_ACK;
    view.state=UPDATER_ACKNOWLEDGED;
    updates_followup(&session,false,true);
    assert(starts==prior_starts && session.needs_refresh && !strcmp(session.outcome,"Outcome acknowledged"));
    session.active=UPDATES_RESTORE;
    view.state=UPDATER_INSTALLED;
    updates_followup(&session,true,false);
    assert(starts==prior_starts && session.needs_refresh && !strcmp(session.outcome,"Update staged for restart"));
    assert(updates_begin(&session,&view,true,false,UPDATES_RECONCILE,false,-1)==UPDATER_STARTED);
    view.state=UPDATER_LOCAL_STATUS;
    local.state=UPDATER_LOCAL_STAGED;
    build(&page,true,false);
    assert(!strcmp(page.rows[1].label,"Update staged for restart") &&
           action_row(&page,UPDATES_CHECK)<0 && action_row(&page,UPDATES_RESTORE)<0);
    updates_build(&page,&session,&view,"123456789012345678901234567890",true,false,NULL);
    assert(!strcmp(page.rows[0].value,"123456789012345678901..."));
    puts("PASS post-mutation result retention, reconciliation launch failure, Activity Lock and termination");
}
