/* Compare the optimized renderer against an independently compiled pre-patch
 * pt_shader.c, whose public symbols are prefixed with ref_. */
#include "pt_shader.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

pt_ctx *ref_pt_create(void);
void ref_pt_destroy(pt_ctx *);
void ref_pt_set_params(pt_ctx *, const pt_params *);
pt_band *ref_pt_band_create(void);
void ref_pt_band_destroy(pt_band *);
int ref_pt_begin_frame_size(pt_ctx *, const uint32_t *, int, int, size_t, int, int, unsigned);
int ref_pt_render_band(const pt_ctx *, pt_band *, int, int, uint32_t *, size_t, const pt_format *);
unsigned ref_pt_light_frame(const pt_ctx *);

static uint32_t seed = 0x42ab9183u;
static uint32_t rnd(void) { seed = seed * 1664525u + 1013904223u; return seed; }
static uint64_t compared;
static int exercise(pt_ctx *c, pt_ctx *ref, pt_band *b, pt_band *rb,
                    int w, int h, int ow, int oh, int mode, int gap,
                    int glare, int bezel, int variant, int frames)
{
    size_t sp = (size_t)w + 3, dp = (size_t)ow + 5;
    uint32_t *src = malloc(sp * h * 4), *out = malloc(dp * oh * 4),
             *expected = malloc(dp * oh * 4);
    if (!src || !out || !expected) abort();
    pt_params p;
    pt_params_default(&p);
    p.v[PT_GAME_SYSTEM] = variant % 5;
    p.v[PT_PIXEL_EFFECT] = mode;
    p.v[PT_GAP_COLOR] = gap;
    p.v[PT_GLARE_AND_SHEEN] = glare;
    p.v[PT_BEZEL_EDGE_SHADOW] = bezel ? (variant % 2 ? 1.0f : 0.4f) : 0;
    p.v[PT_LIGHT_DRIFT_SPEED] = glare && variant % 2 ? 2.0f : 0.0f;
    p.v[PT_SHADOW_DISTANCE] = variant % 2 ? -2.5f : 1.0f;
    p.v[PT_SHADOW_DIRECTION] = variant % 4;
    p.v[PT_DROP_SHADOW_OPACITY] = variant % 3 ? 0.3f : 0.0f;
    p.v[PT_TRANSPARENT_PIXELS] = variant % 3;
    p.v[PT_TRANSPARENCY_AMOUNT] = variant % 2 ? 0.8f : 0.1f;
    p.v[PT_BACKING_COLOR] = variant % 4;
    p.v[PT_BACKING_COLOR_STRENGTH] = variant % 2 ? 2.0f : 0.65f;
    p.v[PT_DARKEN_PICTURE] = variant % 2 ? 45.0f : 0.0f;
    pt_set_params(c, &p); ref_pt_set_params(ref, &p);
    pt_format fmt = variant % 2 ? (pt_format){0,8,16,0xff000000u} : (pt_format){16,8,0,0};
    for (int f = 0; f < frames; f++) {
        for (size_t i = 0; i < sp * h; i++) src[i] = (rnd() >> 8) & 0xffffffu;
        for (int y = 0; y < h; y++) { src[y * sp] = 0; src[y * sp + 1] = 0xffffffu; }
        memset(out, 0xa5, dp * oh * 4); memset(expected, 0xa5, dp * oh * 4);
        if (pt_begin_frame_size(c,src,w,h,sp,ow,oh,f) ||
            ref_pt_begin_frame_size(ref,src,w,h,sp,ow,oh,f)) abort();
        /* Different band boundaries test row-cache initialization and pitch. */
        if (pt_render_band(c,b,0,oh/3,out,dp,&fmt) ||
            pt_render_band(c,b,oh/3,oh,out,dp,&fmt) ||
            ref_pt_render_band(ref,rb,0,oh,expected,dp,&fmt)) abort();
        if (memcmp(out,expected,dp*oh*4) || pt_light_frame(c) != ref_pt_light_frame(ref)) {
            fprintf(stderr,"Mismatch %dx%d -> %dx%d fx=%d gap=%d glare=%d bezel=%d variant=%d frame=%d\n",w,h,ow,oh,mode,gap,glare,bezel,variant,f);
            free(src); free(out); free(expected); return 1;
        }
        compared += (uint64_t)ow * oh;
    }
    free(src); free(out); free(expected); return 0;
}
int main(void)
{
    pt_ctx *c=pt_create(), *ref=ref_pt_create();
    pt_band *b=pt_band_create(), *rb=ref_pt_band_create();
    if (!c || !ref || !b || !rb) abort();
    int fail=0;
    for(int fx=0;fx<3;fx++) for(int gap=0;gap<3;gap++)
    for(int gl=0;gl<2;gl++) for(int bz=0;bz<2;bz++) for(int v=0;v<4;v++) {
        fail |= exercise(c,ref,b,rb,17,11,51,33,fx,gap,gl,bz,v,gl?9:3);
        fail |= exercise(c,ref,b,rb,17,11,61,39,fx,gap,gl,bz,v,gl?9:3);
    }
    for(int v=0;v<4;v++) {
        fail |= exercise(c,ref,b,rb,240,160,1024,683,1,0,v%2,1,v,9);
        fail |= exercise(c,ref,b,rb,160,144,800,720,2,1,v%2,1,v,9);
    }
    pt_band_destroy(b); ref_pt_band_destroy(rb); pt_destroy(c); ref_pt_destroy(ref);
    if(fail) return 1;
    printf("PASS: %llu exact output pixel comparisons (plus row padding and light state)\n",(unsigned long long)compared);
    return 0;
}
