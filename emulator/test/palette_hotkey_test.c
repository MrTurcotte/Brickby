#include <assert.h>
#include <stdio.h>
#include "palette_hotkey.h"
#define M DIATOM_BIT(DIATOM_BTN_MENU)
#define L DIATOM_BIT(DIATOM_BTN_LEFT)
#define R DIATOM_BIT(DIATOM_BTN_RIGHT)
#define Q DIATOM_BIT(DIATOM_BTN_R1)
#define STEP(b,p,a,e,expected,latched,used) do { \
    assert(brickby_palette_hotkey((b),(p),(a),(e),&hold,&consumed) == (expected)); \
    assert(hold == (latched)); assert(consumed == (used)); \
} while (0)
int main(void) {
    uint32_t hold = 0; bool consumed;
    STEP(L,0,false,true,0,0,false); /* ordinary input */
    STEP(M,0,false,true,0,0,false); /* MENU alone */
    STEP(M|L,M,true,true,-1,L,true);
    STEP(M|L,M|L,true,true,0,L,false); /* no repeats */
    STEP(L,M|L,true,true,0,L,false); /* MENU released first */
    STEP(0,L,true,true,0,0,false);
    STEP(L,0,true,true,0,0,false); /* direction returns to game */
    STEP(M|R,0,false,true,1,R,true); /* simultaneous */
    STEP(M,M|R,true,true,0,0,false);
    STEP(M|R,M,true,true,1,R,true); /* re-press */
    STEP(0,M|R,true,true,0,0,false);
    STEP(M|L|R,M,true,true,0,L|R,true);
    STEP(0,M|L|R,true,true,0,0,false);
    STEP(M|L|Q,M,true,true,0,L,true); /* existing shortcut wins */
    STEP(0,M|L|Q,true,true,0,0,false);
    STEP(M|R,M,true,false,0,0,false); /* other consoles / locked */
    STEP(M|R,M,false,true,0,0,false); /* MENU held across resume */
    STEP(M|L,L,false,true,0,0,false); /* direction held before MENU */
    STEP(M|L,M,true,true,-1,L,true);
    STEP(L,M|L,true,false,0,L,false); /* disabling while held */
    STEP(0,L,false,false,0,0,false);
    puts("palette hotkey: all passed");
    return 0;
}
