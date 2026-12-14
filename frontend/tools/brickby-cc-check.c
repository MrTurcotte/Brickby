#include <assert.h>
#include "../src/gamecore.h"
int main(void) {
    char kv[GC_MAX][GC_LEN] = { "mgba_gb_model=Game Boy", "mgba_color_correction=GBA", "mgba_interframe_blending=mix_smart" };
    assert(gc_cc_override("GB", GC_CC_OFF, kv, 3) == 3);
    assert(!strcmp(kv[1], "mgba_color_correction=OFF"));
    assert(!strcmp(kv[2], "mgba_interframe_blending=mix_smart"));
    assert(gc_cc_override("GB", GC_CC_GBC, kv, 3) == 3);
    assert(!strcmp(kv[1], "mgba_color_correction=GBC"));
    assert(gc_cc_override("GB", GC_CC_SHADER, kv, 3) == 3);
    assert(!strcmp(kv[1], "mgba_color_correction=GBC"));
    assert(gc_cc_override("NES", GC_CC_GBA, kv, 3) == 3);
    assert(!strcmp(kv[1], "mgba_color_correction=GBC"));
    assert(gc_cc_override("GBA", GC_CC_AUTO, kv, 0) == 1);
    assert(!strcmp(kv[0], "mgba_color_correction=Auto"));
    assert(gc_cc_override("GBA", GC_CC_GBA, kv, 1) == 1);
    assert(!strcmp(kv[0], "mgba_color_correction=GBA"));
    assert(gc_cc_valid(-1) == GC_CC_SHADER && gc_cc_valid(99) == GC_CC_SHADER);
    assert(gc_cc_override("GBC", GC_CC_OFF, kv, GC_MAX) == GC_MAX);
    puts("ok: independent correction overrides");
}
