/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "keyboard.h"
#include "ui.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { ACCEPT, MENU, POWER, QUIT, LOCK };
static int mode,frame,mask_seen,plain_seen;
static bool masked=true;

void plat_input_poll(in_state *in)
{
    memset(in,0,sizeof *in);
    switch (++frame) {
    case 1: in->pressed[IN_ACCEPT]=true; break;
    case 2: in->pressed[IN_RIGHT]=in->pressed[IN_ACCEPT]=true; break;
    case 3: in->pressed[IN_L1]=true; break;
    case 4: in->pressed[IN_BACK]=true; break;
    case 5:
        in->pressed[IN_START]=true;
        in->pressed[IN_MENU]=mode==MENU;
        in->pressed[IN_POWER]=mode==POWER;
        in->quit_requested=mode==QUIT;
        break;
    default: assert(false);
    }
}

bool in_repeat(in_state *in,in_button b) { return in->pressed[b]; }
void plat_volume_nudge(int delta) { (void)delta; }
void plat_brightness_nudge(int delta) { (void)delta; }
void plat_draw_osd(SDL_Renderer *r) { (void)r; }
void plat_present(void) {}
TTF_Font *ui_font(ui_font_role role) { (void)role; return NULL; }
int ui_font_line(ui_font_role role) { (void)role; return 24; }
void ui_glow(SDL_Renderer *r,const SDL_Rect *rect,unsigned rgb,int alpha,float strength)
{ (void)r; (void)rect; (void)rgb; (void)alpha; (void)strength; }
void ui_round_rect(SDL_Renderer *r,const SDL_Rect *rect,int radius,SDL_Color color)
{ (void)r; (void)rect; (void)radius; (void)color; }
void ui_panel(SDL_Renderer *r,const SDL_Rect *rect,int radius,unsigned border)
{ (void)r; (void)rect; (void)radius; (void)border; }

int ui_text_width(TTF_Font *font,const char *text)
{
    (void)font;
    if (masked) assert(strcmp(text,"ab"));
    return (int)strlen(text)*8;
}

int ui_text(SDL_Renderer *r,TTF_Font *font,const char *text,int x,int y,int align,SDL_Color color)
{
    (void)r; (void)font; (void)x; (void)y; (void)align; (void)color;
    if (masked) assert(strcmp(text,"ab"));
    if (!strcmp(text,"**")) mask_seen++;
    if (!strcmp(text,"ab")) plain_seen++;
    return 0;
}

static bool locked(void *context)
{
    (void)context;
    return mode==LOCK && frame==5;
}

int main(void)
{
    for (mode=ACCEPT;mode<=LOCK;mode++) {
        char text[258]={0};
        in_state input;
        frame=mask_seen=0;
        kb_result result=kb_prompt_masked(NULL,&input,"Fixture",text,sizeof text,0,
                                          NULL,NULL,locked,NULL);
        assert(result==(mode==ACCEPT?KB_ACCEPT:mode==POWER?KB_POWER:KB_CANCEL));
        assert(mask_seen==2 && text[0]=='b' && !text[1] && !text[2]);
    }
    char ordinary[16]={0};
    in_state input;
    masked=false;
    mode=ACCEPT;
    frame=0;
    assert(kb_prompt(NULL,&input,"Fixture",ordinary,sizeof ordinary,0,NULL,NULL,NULL)==KB_ACCEPT);
    assert(!strcmp(ordinary,"b") && plain_seen==2);
    puts("PASS masked keyboard drawing, cursor editing, and cancel, power, quit and Activity Lock before submission");
    puts("PASS ordinary keyboard still edits and renders clear text");
}
