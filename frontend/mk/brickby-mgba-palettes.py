#!/usr/bin/env python3
"""Extend the exact pinned libretro mGBA frontend; fail if source differs."""
from pathlib import Path
import sys
p = Path(sys.argv[1]) / 'src/platform/libretro/libretro.c'
s = p.read_text()
anchor = '\t\tconst struct GBColorPreset* presets;\n\t\tsize_t listSize = GBColorPresetList(&presets);'
assert s.count(anchor) == 1, 'Unexpected mGBA palette function'
s = s.replace(anchor, '''        if (!strcmp(var.value, "Brickby Custom A") || !strcmp(var.value, "Brickby Custom B")) {
            const char* path = !strcmp(var.value, "Brickby Custom A") ?
                "/tmp/brickby-gb-palette-0" : "/tmp/brickby-gb-palette-1";
            unsigned colors[12];
            unsigned i;
            FILE* f = fopen(path, "r");
            if (f) {
                for (i = 0; i < 12; ++i) {
                    if (fscanf(f, "%x", &colors[i]) != 1 || colors[i] > 0xFFFFFF) break;
                }
                fclose(f);
                if (i == 12) {
                    for (i = 0; i < 12; ++i) {
                        char key[24];
                        snprintf(key, sizeof(key), "gb.pal[%u]", i);
                        mCoreConfigSetUIntValue(&core->config, key, colors[i]);
                    }
                    core->reloadConfigOption(core, "gb.pal", NULL);
                    return;
                }
            }
            var.value = "Grayscale";
        }
''' + anchor)
anchor = '\t\toption_defs_us[colorOpt].values[i].value = presets[i].name;\n\t}'
assert s.count(anchor) == 1, 'Unexpected mGBA option declaration'
s = s.replace(anchor, anchor + '''
    if (i + 2 < RETRO_NUM_CORE_OPTION_VALUES_MAX) {
        option_defs_us[colorOpt].values[i++].value = "Brickby Custom A";
        option_defs_us[colorOpt].values[i++].value = "Brickby Custom B";
        option_defs_us[colorOpt].values[i].value = NULL;
    }
''')
p.write_text(s)
