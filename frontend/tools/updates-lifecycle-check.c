/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The focused runner test includes menu_run_body as extracted from src/main.c.
 * Device input and drawing are fixtures, while the menu and hold logic are real. */
#include "brick_native/updates_menu.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { MENU_RUN_ROWS = 16, MENU_ACCENT = 1, SDL_BLENDMODE_BLEND = 1 };
typedef enum { IN_LEFT, IN_RIGHT, IN_UP, IN_DOWN, IN_BACK, IN_MENU, IN_POWER,
               IN_VOLUP, IN_VOLDN, IN_BRIGHTUP, IN_BRIGHTDN, IN_SELECT, IN_ACCEPT, IN_COUNT } in_button;
enum { PEEK_KEY = IN_MENU };
typedef struct { bool pressed[IN_COUNT], down[IN_COUNT], quit_requested; } input_state;
typedef struct {
    bool running;
    input_state in;
    struct { unsigned since_ms; } idle;
    void *r;
    unsigned tint;
} app;
typedef enum { MENU_STAY, MENU_DONE } menu_result;
typedef enum { MENU_LEFT_BACK, MENU_LEFT_SCREEN, MENU_LEFT_GONE } menu_exit;
typedef struct {
    int fixed_w;
    unsigned accent;
    bool follow_tint, root, peek;
    int (*on_step)(void *,int,int);
    void (*backdrop)(app *,void *);
    menu_result (*on_power)(app *,void *);
    bool (*hold)(void *,bool);
} menu_style;
typedef int (*menu_build_fn)(void *,menu_row *,int,const char **);
typedef menu_result (*menu_key_fn)(app *,void *,in_button,int);

static bool want_quit, g_menu_closing, g_menu_root, g_activity_locked;
static unsigned frames, polls, cancels;
static unsigned quit_mode, confirm_input;
static struct updater_view view;

const struct updater_view *updater_status(void) { return &view; }
const struct updater_local *updater_local_status(void)
{
    static const struct updater_local local={.state=UPDATER_LOCAL_STABLE,.generation=6};
    return &local;
}
void updater_poll(void)
{
    if (++polls==3) view.state=UPDATER_CANCELLED;
}
bool updater_cancel(void)
{
    if (!view.cancel_pending) cancels++;
    view.cancel_pending=true;
    return true;
}
enum updater_start_result updater_start(enum updater_operation op, const char *tag, int fd, bool restricted)
{
    (void)op; (void)tag; (void)fd; (void)restricted;
    assert(false);
    return UPDATER_ARGUMENT;
}

static bool hold(void *ctx,bool terminating) { (void)ctx; return updates_hold(terminating); }
static int build(void *ctx,menu_row *rows,int max,const char **heading)
{
    struct updates_page *page=ctx;
    updates_build(page,&(struct updates_session){0},&view,"2.2.0-test",true,false,NULL);
    assert(page->count<=max);
    memcpy(rows,page->rows,(size_t)page->count*sizeof *rows);
    *heading="System Updates";
    return page->count;
}
static void plat_input_poll(input_state *in)
{
    frames++;
    memset(in->pressed,0,sizeof in->pressed);
    if (confirm_input) {
        in->pressed[IN_ACCEPT]=true;
        if (confirm_input==2) in->pressed[IN_UP]=true;
        return;
    }
    in->pressed[IN_BACK]=true;
    if (frames<=3) {
        in->pressed[IN_POWER]=in->pressed[IN_SELECT]=in->pressed[IN_MENU]=true;
        if (quit_mode==1) in->quit_requested=true;
        if (quit_mode==2) want_quit=true;
    }
}
static void power_off(app *a) { (void)a; assert(false); }
static bool idle_due(app *a) { (void)a; assert(frames>3); return false; }
static bool menu_leaving(app *a) { assert(frames>3); return a->in.pressed[IN_BACK]; }
static bool muse_open(app *a,const menu_style *s,void *ctx)
{ (void)a; (void)s; (void)ctx; assert(false); return false; }
static bool in_repeat(input_state *in,in_button b) { return in->pressed[b]; }
static void aout_apply(bool v) { (void)v; }
static unsigned plat_now_ms(void) { return frames; }

#define muse_poll() ((void)0)
#define plat_volume_nudge(n) ((void)(n))
#define plat_brightness_nudge(n) ((void)(n))
#define tick_tint(a) ((void)(a))
#define draw_shelf(a) ((void)(a))
#define SDL_SetRenderDrawBlendMode(a,b) ((void)(a),(void)(b))
#define SDL_SetRenderDrawColor(a,b,c,d,e) ((void)(a),(void)(b),(void)(c),(void)(d),(void)(e))
#define SDL_RenderFillRect(a,b) ((void)(a),(void)(b))
#define menu_draw(a,h,r,n,s,w,c) ((void)(a),(void)(h),(void)(r),(void)(n),(void)(s),(void)(w),(void)(c))
#define plat_draw_osd(r) ((void)(r))
#define plat_present() ((void)0)
#define SDL_Delay(n) ((void)(n))

#include "menu-run-body.inc"
#include "confirm-panel.inc"

int main(void)
{
    for (quit_mode=0;quit_mode<3;quit_mode++) {
        app a={.running=true};
        struct updates_page page;
        menu_style style={.hold=hold};
        view=(struct updater_view){.state=UPDATER_RUNNING};
        want_quit=g_menu_closing=g_menu_root=false;
        frames=polls=cancels=0;
        assert(menu_run_body(&a,&style,build,NULL,&page)==(quit_mode?MENU_LEFT_GONE:MENU_LEFT_BACK));
        assert(polls==3 && frames==(quit_mode==2?3:4) && cancels==(quit_mode?1:0));
        assert(view.state==UPDATER_CANCELLED && a.idle.since_ms==3);
    }
    puts("PASS real menu loop defers back, power, idle, Muse, SDL quit and SIGTERM until reap");
    app a={.running=true};
    const enum updates_action actions[]={UPDATES_INSTALL,UPDATES_RESTORE,UPDATES_ACK};
    for (unsigned i=0;i<sizeof actions/sizeof actions[0];i++) {
        const struct updates_confirmation *prompt=updates_confirmation(actions[i]);
        assert(prompt);
        confirm_input=1;
        assert(!confirm_panel(&a,prompt->label,prompt->question,prompt->label));
        confirm_input=2;
        assert(confirm_panel(&a,prompt->label,prompt->question,prompt->label));
    }
    puts("PASS actual confirmation panel defaults to Cancel for install, restore and acknowledgement");
}
