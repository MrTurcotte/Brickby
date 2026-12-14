#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <mgba/internal/gb/renderers/brickby-dmg-index.h>

int main(void) {
    uint8_t map[64];
    memset(map, 0xff, sizeof map);
    for (unsigned group = 0; group < 3; ++group) brickby_dmg_map(map, group, 0xe4);
    assert(brickby_dmg_index(map, 1) == 1);
    assert(brickby_dmg_index(map, 33) == 5);
    assert(brickby_dmg_index(map, 37) == 9);
    uint8_t early = brickby_dmg_index(map, 1);
    brickby_dmg_map(map, 0, 0x1b); /* raster palette change */
    assert(early == 1 && brickby_dmg_index(map, 1) == 2);
    for (unsigned value = 0; value < 256; ++value) {
        for (unsigned group = 0; group < 3; ++group) {
            brickby_dmg_map(map, group, value);
            unsigned base = group ? 32 + 4 * (group - 1) : 0;
            for (unsigned i = 0; i < 4; ++i)
                assert(brickby_dmg_index(map, base + i) == 4 * group + ((value >> (2 * i)) & 3));
        }
    }
    assert(brickby_dmg_index(map, 4) == 0xff);
    assert(brickby_dmg_index(map, 64) == 0xff);
    assert(brickby_dmg_index(map, 129) == 0xff);
    puts("ok: all 256 register values, all 3 DMG palettes, raster changes");
    return 0;
}
