/* Brickby: compare the accelerated lcd3x path with the original scalar
 * formula. No renderer, window system, ROM or framebuffer required. */
#include "lcd3x.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rng = 0x71ad902bu;
static uint32_t next(void)
{
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return rng;
}
static uint32_t chan(uint32_t v, float f)
{
    float o = (float)v * f + 0.5f;
    return o >= 255.0f ? 255u : o <= 0.0f ? 0u : (uint32_t)o;
}
static uint32_t reference(const uint32_t *src, int w, int h, int ow, int oh,
                          int sp, int x, int y, const float *p, const pt_format *f)
{
    const double pi = 3.141592654;
    const double off[3] = { pi * (1.0 / 2.0), pi * (1.0 / 2.0 - 2.0 / 3.0),
                            pi * (1.0 / 2.0 - 4.0 / 3.0) };
    double ax = ((x + 0.5) / ow) * (pi * 2.0 * w);
    double ay = ((y + 0.5) / oh) * (pi * 2.0 * h);
    int sx = (int)(((x + 0.5) * w) / ow);
    int sy = (int)(((y + 0.5) * h) / oh);
    double bs = p[LCD3X_BRIGHTEN_SCANLINES], bl = p[LCD3X_BRIGHTEN_LCD];
    float yf = (float)((bs + sin(ay)) / (bs + 1.0));
    float rf = (float)((bl + sin(ax + off[0])) / (bl + 1.0));
    float gf = (float)((bl + sin(ax + off[1])) / (bl + 1.0));
    float bf = (float)((bl + sin(ax + off[2])) / (bl + 1.0));
    uint32_t v = src[(size_t)sy * sp + sx];
    return (chan((v >> 16) & 255, yf * rf) << f->r_shift) |
           (chan((v >> 8) & 255, yf * gf) << f->g_shift) |
           (chan(v & 255, yf * bf) << f->b_shift) | f->opaque;
}

int main(void)
{
    const int sizes[][4] = {
        {240,160,1024,683}, {160,144,853,768}, {17,9,51,27},
        {8,7,3,2}, {8,7,4,5}, {8,7,5,9}, {2,2,1,1},
        {240,160,1023,681}, {240,160,960,640}
    };
    const float params[][2] = {{16,4}, {1,1}, {32,12}, {7.5f,2.3f}};
    const pt_format formats[] = {{16,8,0,0xff000000u}, {0,8,16,0xff000000u}, {24,16,8,255u}};
    const uint32_t sentinel = 0xdeadbeefu;
    lcd3x_ctx *ctx = lcd3x_create();
    size_t checked = 0;
    if (!ctx) return 1;
    for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; ++s) {
        int w=sizes[s][0], h=sizes[s][1], ow=sizes[s][2], oh=sizes[s][3];
        int sp=w+3, dp=ow+7;
        uint32_t *src=malloc((size_t)sp*h*sizeof *src), *dst=malloc((size_t)dp*oh*sizeof *dst);
        if (!src || !dst) return 2;
        for (size_t p=0; p<sizeof params/sizeof params[0]; ++p) {
            lcd3x_set_params(ctx, params[p]);
            for (size_t f=0; f<sizeof formats/sizeof formats[0]; ++f) {
                for (int i=0; i<sp*h; ++i) src[i]=next() & 0xffffffu;
                src[0]=0; src[1]=0xffffffu;
                for (int i=0; i<dp*oh; ++i) dst[i]=sentinel;
                if (lcd3x_begin_frame_size(ctx,src,w,h,sp,ow,oh)) return 3;
                /* Out-of-order bands test the stateless threaded draw contract. */
                int a=oh/3,b=2*oh/3;
                if (lcd3x_render_rows(ctx,b,oh,dst+(size_t)b*dp,dp,&formats[f]) ||
                    lcd3x_render_rows(ctx,0,a,dst,dp,&formats[f]) ||
                    lcd3x_render_rows(ctx,a,b,dst+(size_t)a*dp,dp,&formats[f])) return 4;
                for (int y=0; y<oh; ++y) {
                    for (int x=0; x<ow; ++x) {
                        uint32_t want=reference(src,w,h,ow,oh,sp,x,y,params[p],&formats[f]);
                        if (dst[(size_t)y*dp+x]!=want) {
                            fprintf(stderr,"Mismatch %dx%d p=%zu f=%zu x=%d y=%d: %08x != %08x\n",ow,oh,p,f,x,y,dst[(size_t)y*dp+x],want);
                            return 5;
                        }
                        ++checked;
                    }
                    for (int x=ow; x<dp; ++x) if (dst[(size_t)y*dp+x]!=sentinel) return 6;
                }
            }
        }
        free(src); free(dst);
    }
    lcd3x_destroy(ctx);
#if defined(__ARM_NEON)
    printf("PASS: lcd3x NEON, %zu exact pixel comparisons\n",checked);
#else
    printf("PASS: lcd3x scalar, %zu exact pixel comparisons\n",checked);
#endif
    return 0;
}
