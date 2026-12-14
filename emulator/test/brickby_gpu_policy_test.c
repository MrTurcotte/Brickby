#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "brick_gpu_policy.h"

static void expect(const char *want, bool force, bool fast, bool shader,
                   bool lcd, bool pt, bool pt_ok, int w, int h,
                   diatom_rect rect, diatom_filter filter, bool flip)
{
    const char *got = bb_gpu_cpu_reason(force, fast, shader, lcd, pt, pt_ok,
                                       w, h, rect, filter, 1024, 768, flip, 59.7275);
    assert((!want && !got) || (want && got && !strcmp(want, got)));
}
static void test_core_rate(void)
{
    diatom_rect aspect = {85,0,853,768};
    const double rates[] = {59.7275, 60.0998, 60.0985, 60.0, 50.0, 0.0, 61.15, 61.18};
    for (size_t i = 0; i < sizeof rates / sizeof rates[0]; ++i)
        assert(!bb_gpu_cpu_reason(false, false, false, false, false, false,
            160, 144, aspect, DIATOM_FILTER_BILINEAR, 1024, 768, true, rates[i]));
    const double sgb[] = {61.1579, 61.1679, 4295454.0/70224.0, 61.1779};
    for (size_t i = 0; i < sizeof sgb / sizeof sgb[0]; ++i) {
        const char *want = "SGB-rate timing preferred on CPU";
        assert(!strcmp(want, bb_gpu_cpu_reason(false, false, false, false, false, false,
            160, 144, aspect, DIATOM_FILTER_BILINEAR, 1024, 768, true, sgb[i])));
        assert(!strcmp(want, bb_gpu_cpu_reason(false, false, true, false, true, true,
            160, 144, aspect, DIATOM_FILTER_SHARP, 1024, 768, true, sgb[i])));
        assert(!strcmp(want, bb_gpu_cpu_reason(false, false, true, true, false, false,
            160, 144, aspect, DIATOM_FILTER_SHARP, 1024, 768, true, sgb[i])));
    }
    assert(!strcmp("software override", bb_gpu_cpu_reason(true, false, false, false, false, false,
        160, 144, aspect, DIATOM_FILTER_BILINEAR, 1024, 768, true, 61.1679)));
    assert(!strcmp("fast-forward active", bb_gpu_cpu_reason(false, true, false, false, false, false,
        160, 144, aspect, DIATOM_FILTER_BILINEAR, 1024, 768, true, 61.1679)));
    puts("PASS: 22 core-rate policy cases");
}
static void test_recovery(void)
{
    bb_gpu_recovery r = {0};
    assert(!bb_gpu_recovery_ready(&r, false, 0));
    bb_gpu_recovery_arm(&r);
    assert(!bb_gpu_recovery_ready(&r, true, 1000000));
    assert(!bb_gpu_recovery_ready(&r, true, 9000000));
    assert(!bb_gpu_recovery_ready(&r, false, 10000000));
    assert(!bb_gpu_recovery_ready(&r, false, 10499999));
    assert(bb_gpu_recovery_ready(&r, false, 10500000));
    assert(!r.pending);
    assert(!bb_gpu_recovery_ready(&r, false, 20000000)); /* no retry loop */
    bb_gpu_recovery_arm(&r);
    assert(!bb_gpu_recovery_ready(&r, false, 0));
    assert(!bb_gpu_recovery_ready(&r, false, 400000));
    bb_gpu_recovery_fast(&r); /* renewed fast, even without fresh video */
    assert(!bb_gpu_recovery_ready(&r, false, 450000));
    assert(!bb_gpu_recovery_ready(&r, false, 500000));
    assert(bb_gpu_recovery_ready(&r, false, 950000));
    bb_gpu_recovery_arm(&r);
    assert(!bb_gpu_recovery_ready(&r, false, 1000000));
    assert(!bb_gpu_recovery_ready(&r, true, 1400000));
    assert(!bb_gpu_recovery_ready(&r, false, 2000000));
    assert(!bb_gpu_recovery_ready(&r, false, 2499999));
    bb_gpu_recovery_cancel(&r); /* pause/quit */
    assert(!bb_gpu_recovery_ready(&r, false, 2500000));
    bb_gpu_recovery_arm(&r);
    assert(!bb_gpu_recovery_ready(&r, false, 1000000));
    assert(!bb_gpu_recovery_ready(&r, false, 900000)); /* clock rollback */
    assert(bb_gpu_recovery_ready(&r, false, 1400000));
    puts("PASS: fast-forward recovery timing, cancel, rearm and one-shot retry");
}
int main(void)
{
    diatom_rect integer = {32,64,960,640}, aspect = {0,42,1024,683};
    #define CASE(want,force,fast,shader,lcd,pt,ok,rect,f) \
        expect(want,force,fast,shader,lcd,pt,ok,240,160,rect,f,true)
    CASE("nearest preferred on CPU",0,0,0,0,0,0,integer,DIATOM_FILTER_NEAREST);
    CASE("nearest preferred on CPU",0,0,0,0,0,0,aspect,DIATOM_FILTER_NEAREST);
    CASE("integer sharp preferred on CPU",0,0,0,0,0,0,integer,DIATOM_FILTER_SHARP);
    CASE(NULL,0,0,0,0,0,0,aspect,DIATOM_FILTER_SHARP);
    CASE(NULL,0,0,0,0,0,0,aspect,DIATOM_FILTER_BILINEAR);
    CASE(NULL,0,0,0,0,0,0,integer,DIATOM_FILTER_BILINEAR);
    CASE(NULL,0,0,1,1,0,0,integer,DIATOM_FILTER_NEAREST);
    CASE(NULL,0,0,1,1,0,0,aspect,DIATOM_FILTER_SHARP);
    CASE(NULL,0,0,1,0,1,1,integer,DIATOM_FILTER_NEAREST);
    CASE(NULL,0,0,1,0,1,1,aspect,DIATOM_FILTER_SHARP);
    CASE("software shader active",0,0,1,0,0,0,aspect,DIATOM_FILTER_BILINEAR);
    CASE("PT parameters unsupported (glare/sheen or invalid)",0,0,1,0,1,0,integer,DIATOM_FILTER_SHARP);
    CASE("software override",1,0,1,0,1,1,aspect,DIATOM_FILTER_SHARP);
    CASE("software override",1,0,0,0,0,0,aspect,DIATOM_FILTER_BILINEAR);
    CASE("fast-forward active",0,1,1,0,1,1,aspect,DIATOM_FILTER_SHARP);
    CASE("fast-forward active",0,1,0,0,0,0,aspect,DIATOM_FILTER_BILINEAR);
    CASE("unsupported interpolation",0,0,0,0,0,0,aspect,(diatom_filter)99);
    expect("PT source exceeds 256x256",0,0,1,0,1,1,320,240,aspect,DIATOM_FILTER_SHARP,true);
    expect("PT source exceeds 256x256",0,0,1,0,1,1,240,257,aspect,DIATOM_FILTER_SHARP,true);
    expect("invalid source dimensions",0,0,0,0,0,0,0,160,aspect,DIATOM_FILTER_SHARP,true);
    expect("framebuffer flip unavailable",0,0,0,0,0,0,240,160,aspect,DIATOM_FILTER_BILINEAR,false);
    diatom_rect bad = {-1,0,960,640};
    CASE("destination outside panel",0,0,0,0,0,0,bad,DIATOM_FILTER_BILINEAR);
    bad = (diatom_rect){0,0,1025,768};
    CASE("destination outside panel",0,0,0,0,0,0,bad,DIATOM_FILTER_BILINEAR);
    bad = (diatom_rect){0,0,0,768};
    CASE("destination outside panel",0,0,0,0,0,0,bad,DIATOM_FILTER_BILINEAR);
    puts("PASS: 24 automatic GPU policy cases");
    test_recovery();
    test_core_rate();
    return 0;
}
