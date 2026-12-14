#include <assert.h>
#include <stdio.h>
#include "brickby_scale_map.h"
static uint32_t reference_mix(uint32_t a, uint32_t b, unsigned w) {
    uint32_t v=0;
    for (unsigned shift=0; shift<32; shift+=8) {
        unsigned x=(a>>shift)&255u, y=(b>>shift)&255u;
        v |= ((x*(256-w)+y*w)>>8)<<shift;
    }
    return v;
}
static uint32_t rng=1;
static uint32_t random_pixel(void) {
    rng=rng*1664525u+1013904223u;
    return rng;
}
static void fractional_test(void) {
    for (unsigned w=0; w<=256; ++w) for (int j=0;j<4096;++j) {
        uint32_t a=random_pixel(), b=random_pixel();
        assert(bb_mix_bytes(a,b,w)==reference_mix(a,b,w));
    }
    /* Check the same two-slot cache, horizontal truncation and vertical
     * blend against the original scalar per-pixel formula. Include crops,
     * edge clamps, weights 0/256 and different packed alpha positions. */
    for (int f=0; f<3; ++f) for (int sw=1;sw<=16;++sw)
    for (int sh=1;sh<=12;++sh) {
        int dw=sw*3+1, dh=sh*4+1;
        diatom_tap *xm=build_map(sw,dw,(diatom_filter)f);
        diatom_tap *ym=build_map(sh,dh,(diatom_filter)f);
        assert(xm && ym);
        uint32_t src[16*12], cache[2][49], out[49];
        for (int i=0;i<sw*sh;++i) src[i]=random_pixel();
        for (int left=0;left<=2;++left) {
            int count=dw-left-1, rows[2]={-1,-1};
            for (int y=1;y<dh;++y) {
                diatom_tap ty=ym[y];
                int sa=bb_expanded_row_slot(rows,ty.idx);
                if (rows[sa]!=ty.idx) {
                    bb_expand_blended_row(cache[sa],src+ty.idx*sw,xm+left,count);
                    rows[sa]=ty.idx;
                }
                if (ty.w) {
                    int sb=bb_expanded_row_slot(rows,ty.idx+1);
                    assert(sa!=sb);
                    if (rows[sb]!=ty.idx+1) {
                        bb_expand_blended_row(cache[sb],src+(ty.idx+1)*sw,xm+left,count);
                        rows[sb]=ty.idx+1;
                    }
                    bb_blend_expanded_rows(out,cache[sa],cache[sb],ty.w,count);
                } else for (int x=0;x<count;++x) out[x]=cache[sa][x];
                for (int x=0;x<count;++x) {
                    diatom_tap tx=xm[x+left];
                    const uint32_t *a=src+ty.idx*sw;
                    uint32_t p=a[tx.idx];
                    if (tx.w) p=reference_mix(p,a[tx.idx+1],tx.w);
                    if (ty.w) {
                        const uint32_t *b=a+sw;
                        uint32_t q=b[tx.idx];
                        if (tx.w) q=reference_mix(q,b[tx.idx+1],tx.w);
                        p=reference_mix(p,q,ty.w);
                    }
                    assert(out[x]==p);
                }
            }
        }
        free(xm); free(ym);
    }
}
int main(void) {
    fractional_test();
    diatom_tap *n = build_map(2, 4, DIATOM_FILTER_NEAREST);
    diatom_tap *s = build_map(2, 4, DIATOM_FILTER_SHARP);
    diatom_tap *b = build_map(2, 4, DIATOM_FILTER_BILINEAR);
    assert(n && s && b);
    for (int i=0; i<4; ++i) { assert(n[i].idx == i/2 && n[i].w == 0); assert(s[i].idx == n[i].idx && s[i].w == 0); }
    assert(b[0].idx == 0 && b[0].w == 0);
    assert(b[1].idx == 0 && b[1].w == 64);
    assert(b[2].idx == 0 && b[2].w == 192);
    assert(b[3].idx == 1 && b[3].w == 0);
    free(n); free(s); free(b);
    for (int src=1; src<=24; ++src) for (int dst=1; dst<=48; ++dst) for (int f=0; f<3; ++f) {
        diatom_tap *m=build_map(src,dst,(diatom_filter)f); assert(m);
        for (int i=0;i<dst;++i) {
            assert(m[i].idx>=0 && m[i].idx<src && m[i].w>=0 && m[i].w<=256);
            assert(m[i].w==0 || m[i].idx+1<src);
            if (f==DIATOM_FILTER_NEAREST) assert(m[i].w==0);
        }
        free(m);
    }
    assert(!build_map(0,2,DIATOM_FILTER_BILINEAR));
    /* The RGB preview agrees with the live Brick's two-pass truncated mix,
     * including decreasing channels and vertical interpolation. */
    const uint32_t src[] = { 0x00ff0000, 0x000000ff, 0x0000ff00, 0x00ffffff };
    uint32_t out[16], nearest[16];
    assert(bb_preview_scale(src, 2, 2, nearest, 4, 4, DIATOM_FILTER_NEAREST));
    assert(bb_preview_scale(src, 2, 2, out, 4, 4, DIATOM_FILTER_SHARP));
    for (int y=0;y<4;++y) for (int x=0;x<4;++x) {
        assert(nearest[y*4+x] == src[(y/2)*2+x/2]);
        assert(out[y*4+x] == nearest[y*4+x]);
    }
    assert(bb_preview_scale(src, 2, 2, out, 4, 4, DIATOM_FILTER_BILINEAR));
    assert(out[0] == src[0] && out[15] == src[3]);
    assert(out[1] == 0x00bf003f && out[4] == 0x00bf3f00);
    assert(out[5] == 0x009f3f3f);
    assert(bb_preview_scale(src, 2, 2, out, 3, 3, DIATOM_FILTER_SHARP));
    assert(out[4] == 0x007f7f7f);
    assert(!bb_preview_scale(src, 0, 2, out, 4, 4, DIATOM_FILTER_BILINEAR));
    assert(!bb_preview_scale(NULL, 2, 2, out, 4, 4, DIATOM_FILTER_BILINEAR));
    /* Test expanded rows against the old indexed per-pixel path, using
     * both unblended filters, clipped spans, and non-RGB channel packing. */
    for (int sw=1; sw<=32; ++sw) for (int dw=1; dw<=128; ++dw) {
        uint32_t row[32], expanded[128];
        for (int x=0; x<sw; ++x) row[x] = 0xff000000u | (uint32_t)x * 0x070503u;
        for (int f=0; f<3; ++f) {
            diatom_tap *map = build_map(sw,dw,(diatom_filter)f);
            assert(map);
            bool plain = true;
            for (int x=0; x<dw; ++x) if (map[x].w) plain = false;
            assert(bb_map_unblended(map,dw) == plain);
            if (plain) {
                for (int left=0; left<dw; left+=3) {
                    int count = dw-left;
                    bb_expand_unblended_row(expanded,row,map+left,count);
                    for (int x=0; x<count; ++x)
                        assert(expanded[x] == row[map[left+x].idx]);
                }
            }
            free(map);
        }
    }
    puts("Brickby scale map and preview tests passed");
    return 0;
}
