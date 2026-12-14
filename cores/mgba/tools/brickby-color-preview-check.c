/* Host-only test of the optional libretro preview API. Link with --gc-sections
 * so the unrelated emulator implementation is not needed. */
#include <assert.h>
#include "../src/platform/libretro/libretro.c"

const int GBA_LUX_LEVELS[10] = { 5, 11, 18, 27, 42, 62, 84, 109, 139, 183 };
static enum mPlatform platform = mPLATFORM_GBA;
static const char *choice = "OFF", *model_name;
static unsigned variable_reads;
static enum mPlatform fake_platform(const struct mCore *c) { (void)c; return platform; }
static bool fake_env(unsigned cmd, void *data) {
    assert(cmd == RETRO_ENVIRONMENT_GET_VARIABLE);
    struct retro_variable *v = data;
    ++variable_reads;
    if (!strcmp(v->key, "mgba_color_correction")) v->value = choice;
    else if (!strcmp(v->key, "mgba_gb_colors")) v->value = "Test";
    else return false;
    return true;
}
const char *mCoreConfigGetValue(const struct mCoreConfig *cfg, const char *key) {
    (void)cfg; assert(!strcmp(key, "gb.model")); return model_name;
}
enum GBModel GBNameToModel(const char *name) {
    assert(!strcmp(name, "CGB")); return GB_MODEL_CGB;
}
void GBDetectModel(struct GB *gb) { (void)gb; assert(!"preview must not detect or change the model"); }
size_t GBColorPresetList(const struct GBColorPreset **presets) {
    static const struct GBColorPreset p = { "Test", { 0xffffff, 0x804020, 0x008000, 0x010101, 0xabcdee, 0x556677, 0, 0, 0, 0, 0, 0 } };
    *presets = &p; return 1;
}

int main(void) {
    static struct mCore test_core;
    static struct GB gb;
    static mColor raw[VIDEO_WIDTH_MAX * VIDEO_HEIGHT_MAX], corrected[VIDEO_WIDTH_MAX * VIDEO_HEIGHT_MAX];
    static uint16_t snapshot[VIDEO_WIDTH_MAX * VIDEO_HEIGHT_MAX], preview[VIDEO_WIDTH_MAX * VIDEO_HEIGHT_MAX];
    static mColor live_lut[65536];
    static uint16_t cgb[65536], gba[65536];
    test_core.platform = fake_platform; test_core.board = &gb;
    core = &test_core; environCallback = fake_env; outputBuffer = raw; ppOutputBuffer = corrected;
    brickby_cc_fill(cgb, false); brickby_cc_fill(gba, true);
    assert(cgb[0] == 0 && gba[0] == 0 && cgb[0x8000] != gba[0x8000]);
    memcpy(live_lut, cgb, sizeof live_lut); ccLUT = live_lut;
    ccType = 2; colorCorrectionEnabled = true; videoPostProcess = videoPostProcessCc;
    for (size_t i = 0; i < sizeof raw / sizeof raw[0]; ++i) raw[i] = i * 31u;
    videoPostProcessCc(240, 160);
    assert(retro_brickby_raw_frame(corrected, 240, 160, VIDEO_WIDTH_MAX * 2, snapshot, 240 * 160));
    assert(!retro_brickby_raw_frame(raw, 240, 160, VIDEO_WIDTH_MAX * 2, snapshot, 240 * 160));
    assert(!retro_brickby_raw_frame(corrected, 240, 160, VIDEO_WIDTH_MAX * 2, snapshot, 239 * 160));
    for (unsigned y = 0; y < 160; ++y) for (unsigned x = 0; x < 240; ++x) assert(snapshot[y * 240 + x] == raw[y * VIDEO_WIDTH_MAX + x]);
    memset(raw, 0, sizeof raw);  /* callback's source may be overwritten later */
    const char *modes[] = { "GBC", "GBA", "OFF", "Auto", "GBC", "OFF" };
    const uint16_t *tables[] = { cgb, gba, NULL, gba, cgb, NULL };
    for (unsigned j = 0; j < sizeof modes / sizeof modes[0]; ++j) {
        choice = modes[j];
        assert(retro_brickby_correct_preview(snapshot, preview, 240 * 160));
        for (size_t i = 0; i < 240 * 160; ++i) assert(preview[i] == (tables[j] ? tables[j][snapshot[i]] : snapshot[i]));
        assert(ccType == 2 && colorCorrectionEnabled && ccLUT == live_lut && videoPostProcess == videoPostProcessCc);
        assert(!memcmp(live_lut, cgb, sizeof live_lut));
    }
    assert(!retro_brickby_correct_preview(snapshot, preview, VIDEO_WIDTH_MAX * VIDEO_HEIGHT_MAX + 1));
    videoPostProcess = videoPostProcessMix;
    assert(!retro_brickby_raw_frame(corrected, 240, 160, VIDEO_WIDTH_MAX * 2, snapshot, 240 * 160));
    videoPostProcess = NULL;
    assert(retro_brickby_raw_frame(raw, 240, 160, VIDEO_WIDTH_MAX * 2, snapshot, 240 * 160));
    platform = mPLATFORM_GB; gb.model = GB_MODEL_DMG; choice = "Auto";
    uint16_t pal[12], orig[12];
    assert(retro_brickby_palette_colors(orig, 12));
    choice = "GBC"; assert(retro_brickby_palette_colors(pal, 12));
    for (unsigned i = 0; i < 12; ++i) assert(pal[i] == cgb[orig[i]]);
    choice = "GBA"; assert(retro_brickby_palette_colors(pal, 12));
    for (unsigned i = 0; i < 12; ++i) assert(pal[i] == gba[orig[i]]);
    choice = "OFF"; assert(retro_brickby_palette_colors(pal, 12)); assert(!memcmp(orig, pal, sizeof pal));
    choice = "Auto"; model_name = "CGB";
    assert(retro_brickby_palette_colors(pal, 12));
    for (unsigned i = 0; i < 12; ++i) assert(pal[i] == cgb[orig[i]]);
    assert(gb.model == GB_MODEL_DMG); /* config inspection is read-only */
    assert(variable_reads > 0);
    puts("ok: raw snapshot, stride, bounds, temporal rejection, repeated correction, palette correction and read-only option access");
    return 0;
}
