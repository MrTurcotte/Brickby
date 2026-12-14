#ifndef BRICKBY_SCALE_MAP_H
#define BRICKBY_SCALE_MAP_H
#include <math.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include "diatom_port.h"

typedef struct { int idx; int w; } diatom_tap;

/* One axis of the resampling map.
 *
 * Sharp-bilinear: take the bilinear weight, then steepen the ramp by the scale
 * factor so the blend spans one DESTINATION pixel rather than one source
 * pixel. Interior pixels come out exact and only the pixel straddling a source
 * boundary is mixed, which is why it looks like integer scaling with the
 * unevenness taken out rather than like a blur.
 *
 * At an integer factor the steepened weight lands on 0 or 1 for every pixel,
 * so the output is identical to nearest by construction - the `integer-sharp`
 * preset exists to demonstrate exactly that.
 *
 * Doubles here are free: this runs once per geometry or filter change, and the
 * per-pixel work uses only the integers it produces. */
/* Bilinear uses the unmodified fractional source coordinate instead. */
static inline diatom_tap *build_map(int src, int dst, diatom_filter filter)
{
	diatom_tap *m;
	double scale;
	int i;

	if (src <= 0 || dst <= 0) return NULL;
	m = malloc((size_t)dst * sizeof *m);
	if (!m) return NULL;
	scale = (double)dst / (double)src;

	for (i = 0; i < dst; i++) {
		double c  = ((double)i + 0.5) / scale - 0.5;   /* source coordinate */
		int    p  = (int)floor(c);
		double fr = c - (double)p;

		if (filter != DIATOM_FILTER_BILINEAR)
			fr = (fr - 0.5) * scale + 0.5;
		if (fr < 0.0) fr = 0.0;
		if (fr > 1.0) fr = 1.0;

		/* Clamp at the edges: no pixel outside the source to blend towards. */
		if (p < 0)        { p = 0;       fr = 0.0; }
		if (p >= src - 1) { p = src - 1; fr = 0.0; }

		if (filter == DIATOM_FILTER_NEAREST) {
			if (fr >= 0.5 && p + 1 < src) p++;
			fr = 0.0;
		}

		m[i].idx = p;
		m[i].w   = (int)(fr * 256.0 + 0.5);
		if (m[i].w > 256) m[i].w = 256;
	}

	/* Collapse a map whose every weight is 0 or 256 onto the fast path. At a
	 * whole factor sharp-bilinear is a no-op by construction, and this makes it
	 * a no-op in cost too: measured, sharp on an integer rect was paying 2.4 ms
	 * a frame to compute the same pixels. */
	for (i = 0; i < dst; i++)
		if (m[i].w != 0 && m[i].w != 256) return m;
	for (i = 0; i < dst; i++)
		if (m[i].w == 256) { m[i].idx++; m[i].w = 0; }
	return m;
}
/* The ordinary nearest blitter can expand a source row just once, then
 * copy it to every destination row that samples that source row. Maps with
 * no fractional weights (including integer sharp) produce identical pixels. */
static inline bool bb_map_unblended(const diatom_tap *map, int count)
{
    for (int i = 0; i < count; ++i)
        if (map[i].w != 0) return false;
    return true;
}

static inline void bb_expand_unblended_row(uint32_t *out, const uint32_t *src,
                                          const diatom_tap *map, int count)
{
    for (int i = 0; i < count; ++i) out[i] = src[map[i].idx];
}

/* Blend four independent packed byte lanes, retaining the same truncation
 * as a + (((b-a)*w)>>8). The fourth lane is constant (alpha or padding).
 * The two lane products never carry into one another: their weighted sum
 * is at most 255*256. Only use this for byte-aligned framebuffer channels. */
static inline uint32_t bb_mix_bytes(uint32_t a, uint32_t b, unsigned w)
{
    const uint32_t mask = UINT32_C(0x00ff00ff);
    unsigned iw = 256u - w;
    uint32_t lo = ((a & mask) * iw + (b & mask) * w) >> 8;
    uint32_t hi = (((a >> 8) & mask) * iw + ((b >> 8) & mask) * w) >> 8;
    return (lo & mask) | ((hi & mask) << 8);
}

static inline void bb_expand_blended_row(uint32_t *out, const uint32_t *src,
                                         const diatom_tap *map, int count)
{
    for (int x = 0; x < count; ++x) {
        diatom_tap t = map[x];
        out[x] = t.w ? bb_mix_bytes(src[t.idx], src[t.idx + 1], (unsigned)t.w)
                     : src[t.idx];
    }
}

static inline void bb_blend_expanded_rows(uint32_t *out, const uint32_t *a,
                                          const uint32_t *b, unsigned w, int count)
{
    for (int x = 0; x < count; ++x) out[x] = bb_mix_bytes(a[x], b[x], w);
}

/* Maps advance monotonically. Keep the larger row index when replacing
 * a slot, so acquiring the adjacent row cannot evict the current one. */
static inline int bb_expanded_row_slot(const int rows[2], int sy)
{
    if (rows[0] == sy) return 0;
    if (rows[1] == sy) return 1;
    return rows[0] <= rows[1] ? 0 : 1;
}

/* Paused previews use the same taps and horizontal-then-vertical, truncated
 * channel arithmetic as the Brick's live blit. The source is packed RGB888. */
static inline uint32_t bb_preview_mix(uint32_t a, uint32_t b, int w)
{
    uint32_t out = 0;
    for (unsigned shift = 0; shift <= 16; shift += 8) {
        unsigned av = (a >> shift) & 255u, bv = (b >> shift) & 255u;
        out |= ((av * (256 - w) + bv * w) >> 8) << shift;
    }
    return out;
}

static inline bool bb_preview_scale(const uint32_t *in, int w, int h,
                                    uint32_t *out, int ow, int oh,
                                    diatom_filter filter)
{
    if (!in || !out || w <= 0 || h <= 0 || ow <= 0 || oh <= 0) return false;
    diatom_tap *xm = build_map(w, ow, filter), *ym = build_map(h, oh, filter);
    if (!xm || !ym) { free(xm); free(ym); return false; }
    for (int y = 0; y < oh; ++y) {
        diatom_tap ty = ym[y];
        const uint32_t *a = in + (size_t)ty.idx * w;
        const uint32_t *b = ty.w ? a + w : a;
        for (int x = 0; x < ow; ++x) {
            diatom_tap tx = xm[x];
            uint32_t p = a[tx.idx];
            if (tx.w) p = bb_preview_mix(p, a[tx.idx + 1], tx.w);
            if (ty.w) {
                uint32_t q = b[tx.idx];
                if (tx.w) q = bb_preview_mix(q, b[tx.idx + 1], tx.w);
                p = bb_preview_mix(p, q, ty.w);
            }
            out[(size_t)y * ow + x] = p;
        }
    }
    free(xm); free(ym);
    return true;
}
#endif
