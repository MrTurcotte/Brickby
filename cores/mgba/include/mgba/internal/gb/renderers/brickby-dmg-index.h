/* Brickby: DMG register slots resolve to twelve configurable shades.
 * Independent of RGB, so equal RGB values never erase sprite identity. */
#ifndef BRICKBY_DMG_INDEX_H
#define BRICKBY_DMG_INDEX_H
#include <stdint.h>
static inline void brickby_dmg_map(uint8_t map[64], unsigned group, uint8_t value) {
    if (group >= 3) return;
    unsigned offset = group ? 32 + (group - 1) * 4 : 0;
    for (unsigned i = 0; i < 4; ++i) map[offset + i] = group * 4 + ((value >> (i * 2)) & 3);
}
static inline uint8_t brickby_dmg_index(const uint8_t map[64], unsigned slot) {
    return slot < 64 ? map[slot] : 0xff;
}
#endif
