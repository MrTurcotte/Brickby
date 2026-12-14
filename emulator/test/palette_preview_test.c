#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "palette_preview.h"

int main(void) {
    static uint8_t ids[BB_PAL_PIXELS], frozen[BB_PAL_PIXELS];
    static uint16_t out[BB_PAL_PIXELS], first[BB_PAL_PIXELS];
    uint16_t gray[12], custom[12];
    for (unsigned i = 0; i < 12; ++i) {
        gray[i] = (i % 4) * 0x1111;
        custom[i] = 0x1000 + i * 0x111;
    }
    for (size_t i = 0; i < sizeof ids; ++i) ids[i] = i % 12;
    memcpy(frozen, ids, sizeof ids);
    assert(bb_palette_recolor(ids, gray, first, BB_PAL_PIXELS));
    assert(first[1] == first[5] && first[5] == first[9]);
    assert(bb_palette_recolor(ids, custom, out, BB_PAL_PIXELS));
    assert(out[1] != out[5] && out[5] != out[9]);
    for (size_t i = 0; i < BB_PAL_PIXELS; ++i) assert(out[i] == custom[ids[i]]);
    assert(!memcmp(ids, frozen, sizeof ids));
    assert(bb_palette_recolor(ids, gray, out, BB_PAL_PIXELS));
    assert(!memcmp(first, out, sizeof first));
    ids[BB_PAL_PIXELS - 1] = 0xff;
    assert(!bb_palette_recolor(ids, custom, out, BB_PAL_PIXELS));
    assert(!memcmp(first, out, sizeof first)); /* no partial recolour */
    puts("ok: separate BG/OBJ shades, repeated previews, invalid frame rejection");
    return 0;
}
