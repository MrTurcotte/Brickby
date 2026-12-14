/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main framebuffer_main
#include "../../firmware/buildroot/package/splash/src/splash-fb.c"
#undef main
#include <assert.h>

int main(int argc, char **argv)
{
    assert(argc == 3 && !load_art(argv[2]));
    uint32_t *art = load_art(argv[1]);
    assert(art);
    size_t stride = WIDTH + 4;
    uint32_t *page = calloc(HEIGHT * stride, sizeof(*page));
    assert(page);
    paint(page, stride, art);
    assert(page_intact(page, stride, art));
    assert(page[0] == BLACK && page[WIDTH] == 0);
    unsigned gold = 0;
    for (unsigned y = ART_Y; y < ART_Y + ART_H; y++) {
        for (unsigned x = ART_X; x < ART_X + ART_W; x++) {
            uint32_t expected = art[(y - ART_Y) * ART_W + x - ART_X];
            assert(page[y * stride + x] == expected);
            if (expected == UINT32_C(0xfff3b61f)) gold++;
        }
    }
    assert(gold > 1000);
    memset(page, 0, HEIGHT * stride * sizeof(*page));
    assert(!page_intact(page, stride, art));
    paint(page, stride, art);
    assert(page_intact(page, stride, art));
    paint(page, stride, NULL);
    assert(page_intact(page, stride, NULL) && page[ART_Y * stride + ART_X] == BLACK);
    free(page);
    free(art);
    puts("PASS splash decode, framebuffer bytes, repair and black fallback");
}
