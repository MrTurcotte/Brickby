/* Exercise real shading configuration and option dispatch without a core or display. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "diatom.h"
#include "diatom_port.h"
#include "shading.h"
#include "pt_shader.h"

static char cc[16], blend[32];
static int calls;
static diatom_shader last_shader;
static float last_effect;
bool diatom_options_set(const char *key, const char *value) {
    if (!strcmp(key, "mgba_color_correction")) {
        snprintf(cc, sizeof cc, "%s", value);
        calls++;
    } else if (!strcmp(key, "mgba_interframe_blending")) {
        snprintf(blend, sizeof blend, "%s", value);
    }
    return true;
}
void diatom_port_shader(diatom_shader kind, const float *params, int nparams) {
    last_shader = kind;
    if (kind == DIATOM_SHADER_PT) {
        assert(params && nparams == PT_NPARAMS);
        last_effect = params[PT_PIXEL_EFFECT];
    }
}
static void config(const char *path, int enabled, int system, const char *override) {
    FILE *f = fopen(path, "w");
    assert(f);
    fprintf(f, "console = gb\nenabled = %d\nstyle = pt\nPT_GAME_SYSTEM = %d\n", enabled, system);
    if (override) fprintf(f, "brickby_color_correction = %s\n", override);
    assert(!fclose(f));
}
/* Verify the actual launcher-file path, not just direct shader parameters. */
static void pixel_config(const char *path, int effect) {
    FILE *f = fopen(path, "w");
    assert(f);
    fprintf(f, "console = gba\nenabled = 1\nstyle = pt\nPT_GAME_SYSTEM = 4\nPT_PIXEL_EFFECT = %d\n", effect);
    assert(!fclose(f));
}
static void assert_effect(int effect) {
    float params[PT_NPARAMS];
    assert(last_shader == DIATOM_SHADER_PT);
    assert(last_effect == (float)effect);
    assert(diatom_shading_current(params) == DIATOM_SHADER_PT);
    assert(params[PT_PIXEL_EFFECT] == (float)effect);
}
int main(void) {
    char path[] = "/tmp/brickby-cc-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0); close(fd);
    config(path, 1, 2, "OFF");
    diatom_shading_set_file(path);
    diatom_shading_prepare("mgba_libretro.so", "game.gb");
    assert(!strcmp(cc, "OFF") && !strcmp(blend, "OFF"));
    diatom_shading_start("mgba_libretro.so", "game.gb", 160);
    config(path, 1, 3, "GBC");
    diatom_shading_set_file(path);
    assert(!strcmp(cc, "GBC") && !strcmp(blend, "mix_smart"));
    config(path, 1, 3, "Auto");
    diatom_shading_set_file(path);
    assert(!strcmp(cc, "Auto") && !strcmp(blend, "mix_smart"));
    config(path, 1, 3, NULL);
    diatom_shading_set_file(path);
    assert(!strcmp(cc, "GBA") && !strcmp(blend, "mix_smart"));
    config(path, 1, 1, "GBA");
    diatom_shading_set_file(path);
    assert(!strcmp(cc, "GBA") && !strcmp(blend, "OFF"));
    /* With shader off, the launcher sends the option itself; do not override it. */
    diatom_options_set("mgba_color_correction", "GBC");
    int before = calls;
    config(path, 0, 1, "GBC");
    diatom_shading_set_file(path);
    assert(calls == before && !strcmp(cc, "GBC"));
    diatom_shading_end();
    config(path, 1, 2, "bad-value");
    diatom_shading_set_file(path);
    diatom_shading_prepare("mgba_libretro.so", "game.gb");
    assert(!strcmp(cc, "GBC"));
    diatom_shading_end();
    /* Each effect survives both initial launch and mid-game SETSHADER. */
    for (int effect = 0; effect <= 2; ++effect) {
        pixel_config(path, effect);
        diatom_shading_set_file(path);
        diatom_shading_prepare("mgba_libretro.so", "game.gba");
        diatom_shading_start("mgba_libretro.so", "game.gba", 240);
        assert_effect(effect);
        for (int next = 0; next <= 2; ++next) {
            pixel_config(path, next);
            diatom_shading_set_file(path);
            assert_effect(next);
        }
        diatom_shading_end();
    }
    puts("ok: PT Off, Grid and LCD Dot survive launch and live changes");
    unlink(path);
    puts("ok: shader correction overrides and blending independence");
}
