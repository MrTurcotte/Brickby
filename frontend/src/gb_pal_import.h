/* Brickby: Gambatte INI palette reader. Twelve RGB colors, no frame filter. */
#ifndef BRICKBY_GB_PAL_IMPORT_H
#define BRICKBY_GB_PAL_IMPORT_H
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>
#include <strings.h>

/* Remove only a regular imported palette, preserving its exact filename. */
static inline int gbp_remove(const char *dir, const char *name)
{
    char path[1500];
    struct stat st;
    size_t n = strlen(name);
    int len;
    if (n <= 4 || n >= 256 || name[0] == '.' || strchr(name, '/') ||
        strcasecmp(name + n - 4, ".pal")) return 0;
    len = snprintf(path, sizeof path, "%s/%s", dir, name);
    if (len < 0 || (size_t)len >= sizeof path || lstat(path, &st) ||
        !S_ISREG(st.st_mode)) return 0;
    return unlink(path) == 0;
}

static inline char *gbp_trim(char *s)
{
    char *e;
    while (isspace((unsigned char)*s)) ++s;
    e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

static inline int gbp_read(const char *path, uint32_t colors[12])
{
    static const char *const keys[] = {
        "Background0", "Background1", "Background2", "Background3",
        "Sprite%2010", "Sprite%2011", "Sprite%2012", "Sprite%2013",
        "Sprite%2020", "Sprite%2021", "Sprite%2022", "Sprite%2023"
    };
    FILE *f = fopen(path, "r");
    char buf[512];
    unsigned seen = 0;
    uint32_t parsed[12];
    if (!f) return 0;
    while (fgets(buf, sizeof buf, f)) {
        char *s = buf, *eq, *v, *end;
        unsigned long rgb;
        int i;
        if (!strchr(buf, '\n') && !feof(f)) goto bad;
        if (!seen && !strncmp(s, "\xef\xbb\xbf", 3)) s += 3;
        s = gbp_trim(s);
        if (!*s || *s == ';' || *s == '#' || *s == '[') continue;
        eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        s = gbp_trim(s);
        for (i = 0; i < 12 && strcmp(s, keys[i]); ++i) {}
        if (i == 12) continue;
        v = gbp_trim(eq + 1);
        if (!isdigit((unsigned char)*v)) goto bad;
        errno = 0;
        rgb = strtoul(v, &end, !strncmp(v, "0x", 2) || !strncmp(v, "0X", 2) ? 16 : 10);
        if (errno || *gbp_trim(end) || rgb > 0xffffffUL || (seen & (1u << i))) goto bad;
        parsed[i] = (uint32_t)rgb;
        seen |= 1u << i;
    }
    if (ferror(f) || seen != 0xfff) goto bad;
    fclose(f);
    memcpy(colors, parsed, sizeof parsed);
    return 1;
bad:
    fclose(f);
    return 0;
}
#endif
