/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef POCKET_LOCK_H
#define POCKET_LOCK_H
#include <stdbool.h>
#include <stdint.h>
enum { POCKET_F1=1, POCKET_F2=2, POCKET_UP=4, POCKET_DOWN=8,
       POCKET_FRONT=3, POCKET_VOLUME=12 };
typedef struct {
    unsigned active;
    uint32_t started[2];
    bool blocked;
} pocket_lock_chord;
/* Both buttons of either pair must be continuously held for a second.
 * A successful chord disarms both pairs until every chord key is released.
 * Independent timers prevent a partial front pair masking the volume fallback. */
static inline unsigned pocket_lock_update(pocket_lock_chord *s, unsigned mask, uint32_t now)
{
    const unsigned pairs[] = { POCKET_FRONT, POCKET_VOLUME };
    if (!mask) { s->blocked=false; s->active=0; return 0; }
    if (s->blocked) return 0;
    for (unsigned i=0;i<2;i++) {
        unsigned pair=pairs[i], bit=1u<<i;
        if ((mask & pair)!=pair) { s->active &= ~bit; continue; }
        if (!(s->active & bit)) { s->active |= bit; s->started[i]=now; }
        if ((uint32_t)(now-s->started[i])>=1000u) {
            s->blocked=true; s->active=0; return pair;
        }
    }
    return 0;
}
#endif
