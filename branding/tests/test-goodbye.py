#!/usr/bin/env python3
"""Validate the generated wordmark and the production shutdown draw path."""

from io import BytesIO
import os
from pathlib import Path
import re
import runpy
import shlex
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET

from PIL import Image

BRANDING = Path(__file__).resolve().parents[1]
FRONTEND = BRANDING.parent / "frontend"
ART = runpy.run_path(str(BRANDING / "generate.py"))

HARNESS = r"""
#include <SDL.h>
#include <SDL_image.h>
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "platform.h"
#include "brickby_goodbye_art.h"

typedef struct { SDL_Renderer *r; bool running; } app;
enum { AL_GAME };
static const struct { int kind; } g_activity;
static const bool g_activity_locked = true, g_activity_background_ready = true;
static bool g_activity_background_finalized;
static SDL_Renderer *renderer;
static SDL_Surface *surface;
static char events[32];
static unsigned at, closed, destroyed;
static bool fail_rw, fail_decode;
static int (SDLCALL *real_close)(SDL_RWops *);

static void event(char c)
{
    assert(at < sizeof(events) - 1);
    events[at++] = c;
    events[at] = '\0';
}

static int SDLCALL counted_close(SDL_RWops *rw)
{
    closed++;
    return real_close(rw);
}

static SDL_RWops *counted_rw(const void *bytes, int size)
{
    if (fail_rw) return NULL;
    SDL_RWops *rw = SDL_RWFromConstMem(bytes, size);
    assert(rw);
    real_close = rw->close;
    rw->close = counted_close;
    return rw;
}

static SDL_Texture *test_load(SDL_Renderer *r, SDL_RWops *rw, int freesrc)
{
    assert(freesrc);
    if (fail_decode) {
        assert(SDL_RWclose(rw) == 0);
        return NULL;
    }
    return IMG_LoadTexture_RW(r, rw, freesrc);
}

static void counted_destroy(SDL_Texture *tex)
{
    destroyed++;
    SDL_DestroyTexture(tex);
}

static void log_kernel_at_off(void) { event('k'); }
static void remember_place(app *a) { assert(a->running); event('r'); }
static void musec_poll(void) { event('m'); }
static void book_keep(bool force) { assert(force); event('b'); }
static void activity_muse_checkpoint(void) { event('c'); }
static void activity_background_checkpoint(bool full) { assert(full); event('a'); }
void plat_request_poweroff(void) { assert(g_activity_background_finalized); event('q'); }
void plat_backlight(bool on) { assert(!on); event('d'); }
void plat_draw_to_screen(void) { assert(SDL_SetRenderTarget(renderer, NULL) == 0); }
void plat_present(void)
{
    event('p');
    SDL_RenderPresent(renderer);
}

#define SDL_RWFromConstMem counted_rw
#define IMG_LoadTexture_RW test_load
#define SDL_DestroyTexture counted_destroy
/* PRODUCTION_FUNCTIONS */
#undef SDL_RWFromConstMem
#undef IMG_LoadTexture_RW
#undef SDL_DestroyTexture

int main(int argc, char **argv)
{
    assert(argc == 3);
    assert(SDL_Init(0) == 0);
    assert(IMG_Init(IMG_INIT_PNG) & IMG_INIT_PNG);
    surface = SDL_CreateRGBSurfaceWithFormat(0, TORTOS_SCREEN_W, TORTOS_SCREEN_H,
                                             32, SDL_PIXELFORMAT_ARGB8888);
    assert(surface);
    renderer = SDL_CreateSoftwareRenderer(surface);
    assert(renderer);
    assert(SDL_SetRenderDrawColor(renderer, 55, 12, 144, 255) == 0);
    assert(SDL_RenderClear(renderer) == 0);
    SDL_Rect old_clip = {0, 0, 5, 5};
    assert(SDL_RenderSetClipRect(renderer, &old_clip) == 0);

    fail_rw = !strcmp(argv[1], "no-rw");
    fail_decode = !strcmp(argv[1], "no-texture");
    app a = {renderer, true};
    power_off(&a);
    assert(!strcmp(events, "pkrmbcaqd")); /* One frame, then existing shutdown order. */
    assert(!a.running);
    assert(closed == (fail_rw ? 0u : 1u));
    assert(destroyed == (fail_rw || fail_decode ? 0u : 1u));
    assert(IMG_SavePNG(surface, argv[2]) == 0);
    SDL_DestroyRenderer(renderer);
    SDL_FreeSurface(surface);
    IMG_Quit();
    SDL_Quit();
    return 0;
}
"""


def body(source, name):
    match = re.search(rf"^static void {name}\(app \*a\)\n\{{.*?^\}}", source, re.M | re.S)
    if not match:
        raise ValueError(f"production shutdown function missing: {name}")
    return match[0]


class Goodbye(unittest.TestCase):
    def test_authoritative_master_and_embedded_preview(self):
        root = ET.parse(ART["GOODBYE_MASTER"]).getroot()
        self.assertEqual([el.tag.split("}")[-1] for el in root], ["title", "rect", "path"])
        self.assertEqual(root[0].text, "Goodbye")
        self.assertEqual(root[1].get("fill"), "#000000")
        self.assertEqual(root[2].get("fill"), "#F3B61F")
        header, preview = ART["goodbye"]()
        self.assertEqual(ART["GOODBYE_HEADER"].read_bytes(), header)
        png = bytes(int(value, 16) for value in re.findall(rb"0x([0-9a-f]{2})", header))
        with Image.open(BytesIO(png)) as art:
            assembled = Image.new("RGB", (1024, 768), "black")
            assembled.paste(art.convert("RGB"), ((1024 - art.width) // 2, (768 - art.height) // 2))
        self.assertEqual(assembled.tobytes(), preview.tobytes())
        left, top, right, bottom = preview.getbbox()
        self.assertEqual((left + right, top + bottom), (1024, 768))
        self.assertEqual(preview.getpixel((0, 0)), (0, 0, 0))
        self.assertIn((243, 182, 31), {color for _, color in preview.getcolors(256)})

    def test_native_frame_failure_cleanup_and_shutdown_order(self):
        source = (FRONTEND / "src/main.c").read_text()
        c = HARNESS.replace("/* PRODUCTION_FUNCTIONS */",
                            "\n\n".join(body(source, name) for name in ("draw_goodbye", "power_off")))
        sdl = subprocess.check_output(["pkg-config", "--cflags", "--libs", "sdl2", "SDL2_image"], text=True)
        compiler = shlex.split(os.environ.get("CC", "cc"))
        with tempfile.TemporaryDirectory(prefix="brickby-goodbye-") as temporary:
            directory = Path(temporary)
            harness, executable = directory / "check.c", directory / "check"
            harness.write_text(c)
            subprocess.run([*compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-I", FRONTEND / "src", harness, "-o", executable, *shlex.split(sdl)], check=True)
            _, preview = ART["goodbye"]()
            black = Image.new("RGB", preview.size, "black")
            for scenario, expected in (("draw", preview), ("no-rw", black), ("no-texture", black)):
                with self.subTest(scenario=scenario):
                    png = directory / f"{scenario}.png"
                    subprocess.run([executable, scenario, png], check=True)
                    with Image.open(png) as image:
                        self.assertEqual(image.convert("RGB").tobytes(), expected.tobytes())


if __name__ == "__main__":
    unittest.main(verbosity=2)
