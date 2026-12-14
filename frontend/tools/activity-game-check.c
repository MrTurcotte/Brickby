/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/game_menu.h"
int main(void) {
    menu_row rows[GM_ACTIVITY_CAP]; int ids[GM_ACTIVITY_CAP]; bool hide[GM_ROWS]={0}; gm_bufs b; gm_ui u={0};
    int n=gm_rows(&u,rows,&b); assert(n==GM_SHOWN);
    n=gm_activity_rows(rows,ids,n,hide,true,true);
    assert(n==4 && ids[0]==GM_CONTINUE && ids[1]==GM_SAVE && ids[2]==GM_LOAD && ids[3]==GM_ACTIVITY_UNLOCK);
    assert(!strcmp(rows[3].label,"Unlock Activity"));
    for(int mask=0;mask<32;mask++) {
        memset(hide,0,sizeof hide); for(int i=0;i<4;i++) hide[GM_DISC+i]=(mask>>i)&1;
        hide[GM_QUIT]=(mask>>4)&1;
        n=gm_rows(&u,rows,&b); menu_row rule=rows[GM_ROWS], note=rows[GM_ROWS+1];
        n=gm_activity_rows(rows,ids,n,hide,false,true);
        int k=0;
        for(int i=0;i<GM_QUIT;i++) if(!hide[i]) assert(ids[k++]==i);
        assert(ids[k]==GM_ACTIVITY_LOCK && !strcmp(rows[k].label,"Lock Activity")); k++;
        if(!hide[GM_QUIT]) { assert(ids[k]==GM_QUIT && !strcmp(rows[k].label,"Quit")); k++; }
        assert(n==k+2 && ids[k]==-1 && ids[k+1]==-1);
        assert(rows[k].label==rule.label && !strcmp(rows[k+1].label,note.label));
        n=gm_rows(&u,rows,&b); n=gm_activity_rows(rows,ids,n,hide,false,false);
        k=0; for(int i=0;i<GM_ROWS;i++) if(!hide[i]) assert(ids[k++]==i);
        assert(n==k+2 && ids[k]==-1 && ids[k+1]==-1);
    }
    puts("activity game menu: all passed");
}
