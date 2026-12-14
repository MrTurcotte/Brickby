#include "gb_pal_import.h"
#include <assert.h>
int main(int argc, char **argv) {
    uint32_t c[12];
    assert(argc == 3);
    assert(gbp_read(argv[1], c));
    assert(c[0] == 0xF5E6C8 && c[3] == 0x243B53 && c[5] == 0xD56745);
    assert(!gbp_read(argv[2], c));
    /* Use a disposable directory: the input fixture is never removed. */
    char dir[] = "/tmp/brickby-gbp-XXXXXX", path[512], link[512];
    assert(mkdtemp(dir));
    snprintf(path, sizeof path, "%s/Test.PAL", dir);
    snprintf(link, sizeof link, "%s/Link.pal", dir);
    FILE *f = fopen(path, "w");
    assert(f && fclose(f) == 0);
    assert(symlink(path, link) == 0);
    assert(!gbp_remove(dir, "../Test.PAL"));
    assert(!gbp_remove(dir, "Link.pal"));
    assert(!gbp_remove(dir, "missing.pal"));
    assert(!gbp_remove(dir, "Test"));
    assert(access(path, F_OK) == 0);
    assert(gbp_remove(dir, "Test.PAL"));
    assert(access(path, F_OK) != 0);
    assert(unlink(link) == 0 && rmdir(dir) == 0);
    puts("GB palette parser and removal OK");
    return 0;
}
