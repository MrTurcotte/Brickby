/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include "../src/pocket_lock.h"
int main(void) {
    pocket_lock_chord s={0};
    assert(!pocket_lock_update(&s,POCKET_F1,0));
    assert(!pocket_lock_update(&s,POCKET_FRONT,100));
    assert(!pocket_lock_update(&s,POCKET_FRONT,1099));
    assert(pocket_lock_update(&s,POCKET_FRONT,1100)==POCKET_FRONT);
    assert(!pocket_lock_update(&s,POCKET_FRONT,5000));
    assert(!pocket_lock_update(&s,POCKET_F2,5100));
    assert(!pocket_lock_update(&s,POCKET_FRONT,5200));
    assert(!pocket_lock_update(&s,POCKET_FRONT,7000));
    assert(!pocket_lock_update(&s,0,7100));
    assert(!pocket_lock_update(&s,POCKET_FRONT,7200));
    assert(pocket_lock_update(&s,POCKET_FRONT,8200)==POCKET_FRONT);
    assert(!pocket_lock_update(&s,0,8300));
    assert(!pocket_lock_update(&s,POCKET_FRONT,8400));
    assert(!pocket_lock_update(&s,POCKET_F1,9300));
    assert(!pocket_lock_update(&s,POCKET_FRONT,9400));
    assert(!pocket_lock_update(&s,POCKET_FRONT,10399));
    assert(pocket_lock_update(&s,POCKET_FRONT,10400)==POCKET_FRONT);
    assert(!pocket_lock_update(&s,0,10500));
    assert(!pocket_lock_update(&s,POCKET_F1|POCKET_VOLUME,10600));
    assert(pocket_lock_update(&s,POCKET_F1|POCKET_VOLUME,11600)==POCKET_VOLUME);
    assert(!pocket_lock_update(&s,POCKET_VOLUME,12600));
    assert(!pocket_lock_update(&s,0,12700));
    assert(!pocket_lock_update(&s,POCKET_VOLUME,UINT32_MAX-499));
    assert(!pocket_lock_update(&s,POCKET_VOLUME,499));
    assert(pocket_lock_update(&s,POCKET_VOLUME,500)==POCKET_VOLUME);
    puts("pocket lock chord: all passed");
}
