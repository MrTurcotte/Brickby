/* Brickby: recolour only a complete, validated DMG index plane. */
#ifndef BRICKBY_PALETTE_PREVIEW_H
#define BRICKBY_PALETTE_PREVIEW_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define BB_PAL_W 160
#define BB_PAL_H 144
#define BB_PAL_PIXELS (BB_PAL_W * BB_PAL_H)
static inline bool bb_palette_recolor(const uint8_t *indices, const uint16_t *colors, uint16_t *out, size_t n)
{
    for (size_t i = 0; i < n; ++i) if (indices[i] >= 12) return false;
    for (size_t i = 0; i < n; ++i) out[i] = colors[indices[i]];
    return true;
}
#endif
