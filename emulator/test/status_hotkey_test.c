/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include "status_hotkey.h"
#define M DIATOM_BIT(DIATOM_BTN_MENU)
#define U DIATOM_BIT(DIATOM_BTN_UP)
#define L DIATOM_BIT(DIATOM_BTN_LEFT)
#define Q DIATOM_BIT(DIATOM_BTN_R1)
#define STEP(b,p,a,e,action,latched,used) do { \
    assert(brickby_status_hotkey((b),(p),(a),(e),&hold,&consumed) == (action)); \
    assert(hold == (latched)); assert(consumed == (used)); \
} while (0)
int main(void)
{
    uint32_t hold = 0; bool consumed;
    STEP(U,0,false,true,false,0,false); /* ordinary up */
    STEP(M,0,false,true,false,0,false); /* menu alone */
    STEP(M|U,M,true,true,true,U,true);
    STEP(M|U,M|U,true,true,false,U,false); /* no repeat */
    STEP(U,M|U,true,true,false,U,false); /* menu released first */
    STEP(0,U,true,true,false,0,false);
    STEP(U,0,true,true,false,0,false); /* up works again */
    STEP(M|U,0,false,true,true,U,true); /* simultaneous */
    STEP(M,M|U,true,true,false,0,false);
    STEP(M|U,M,true,true,true,U,true); /* re-press */
    STEP(0,M|U,true,true,false,0,false);
    STEP(M|U|Q,M,true,true,false,U,true); /* save wins */
    STEP(0,M|U|Q,true,true,false,0,false);
    STEP(M|U|L,M,true,true,false,U,true); /* palette wins */
    STEP(0,M|U|L,true,true,false,0,false);
    STEP(M|U,M,true,false,false,0,false); /* old launcher */
    STEP(M|U,M,false,true,false,0,false); /* held menu across resume */
    STEP(M|U,U,false,true,false,0,false); /* up was already down */
    STEP(M|U,M,true,true,true,U,true);
    STEP(U,M|U,true,false,false,U,false); /* disable while held */
    STEP(0,U,false,false,false,0,false);
    puts("status hotkey: all passed");
    return 0;
}
