/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Static Brick splash. The framebuffer handoff follows Plastron's original
 * splash-fb: keep the last page out of EGL's way, restore its first pre-ready
 * pan, and stop as soon as the launcher presents. The panel keeps the last
 * pixels even if the process exits before the launcher is ready.
 */
#include <fcntl.h>
#include <linux/fb.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#define ART_FILE "/usr/share/splash/atomic-brick.zlib"
#define WIDTH 1024u
#define HEIGHT 768u
#define ART_W 864u
#define ART_H 288u
#define ART_X ((WIDTH - ART_W) / 2)
#define ART_Y ((HEIGHT - ART_H) / 2)
#define ART_BYTES (ART_W * ART_H * sizeof(uint32_t))
#define PACKED_CAP (128 * 1024)
#define BLACK UINT32_C(0xff000000)

static volatile sig_atomic_t launcher_presenting;

static void on_present(int sig)
{
    (void)sig;
    launcher_presenting = 1;
}

static double since_boot(void)
{
    struct timespec now;
    clock_gettime(CLOCK_BOOTTIME, &now);
    return now.tv_sec + now.tv_nsec / 1e9;
}

static void log_to_kernel(const char *text)
{
    int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        ssize_t written = write(fd, text, strlen(text));
        (void)written;
        close(fd);
    }
}

static uint32_t *load_art(const char *path)
{
    struct stat st;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > PACKED_CAP) {
        close(fd);
        return NULL;
    }
    size_t packed_size = (size_t)st.st_size;
    const void *packed = mmap(NULL, packed_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (packed == MAP_FAILED) return NULL;
    uint32_t *art = malloc(ART_BYTES);
    uLongf size = ART_BYTES;
    if (art && (uncompress((Bytef *)art, &size, packed, packed_size) != Z_OK || size != ART_BYTES)) {
        free(art);
        art = NULL;
    }
    munmap((void *)packed, packed_size);
    return art;
}

static void paint(uint32_t *page, size_t stride, const uint32_t *art)
{
    for (unsigned y = 0; y < HEIGHT; y++) {
        uint32_t *row = page + y * stride;
        for (unsigned x = 0; x < WIDTH; x++) row[x] = BLACK;
        if (art && y >= ART_Y && y < ART_Y + ART_H)
            memcpy(row + ART_X, art + (y - ART_Y) * ART_W, ART_W * sizeof(*art));
    }
}

static int page_intact(const uint32_t *page, size_t stride, const uint32_t *art)
{
    /* Sample the black ground and artwork. EGL may clear the last page
     * during setup. Repaint only while that page still belongs to us. */
    for (unsigned i = 0; i < 64; i++) {
        unsigned x = (2269 * i + 53) % WIDTH, y = (317 * i + 61) % HEIGHT;
        uint32_t expected = BLACK;
        if (art && x >= ART_X && x < ART_X + ART_W && y >= ART_Y && y < ART_Y + ART_H)
            expected = art[(y - ART_Y) * ART_W + x - ART_X];
        if (page[y * stride + x] != expected) return 0;
    }
    return 1;
}

static int still_ours(int fd, uint32_t yoffset, int *took_back)
{
    struct fb_var_screeninfo var;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &var)) return 0;
    if (var.yoffset == yoffset) return 1;
    if (*took_back || launcher_presenting) return 0;
    *took_back = 1;
    var.xoffset = 0;
    var.yoffset = yoffset;
    return ioctl(fd, FBIOPAN_DISPLAY, &var) == 0;
}

int main(void)
{
    struct sigaction on = { .sa_handler = on_present };
    sigemptyset(&on.sa_mask);
    if (sigaction(SIGUSR1, &on, NULL)) return 1;

    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0) return 1;
    int rc = 1;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &var) || ioctl(fd, FBIOGET_FSCREENINFO, &fix) ||
        var.xres != WIDTH || var.yres != HEIGHT || var.bits_per_pixel != 32 ||
        fix.line_length < WIDTH * sizeof(uint32_t) || fix.line_length % sizeof(uint32_t))
        goto out;
    uint32_t pages = var.yres_virtual / HEIGHT;
    if (pages < 2 || pages > fix.smem_len / fix.line_length / HEIGHT) goto out;

    size_t stride = fix.line_length / sizeof(uint32_t);
    uint32_t *mem = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) goto out;
    uint32_t *art = load_art(ART_FILE);
    uint32_t yoffset = (pages - 1) * HEIGHT;
    uint32_t *page = mem + (size_t)yoffset * stride;
    paint(page, stride, art);
    var.xoffset = 0;
    var.yoffset = yoffset;
    if (!ioctl(fd, FBIOPAN_DISPLAY, &var)) {
        double first = since_boot();
        char line[112];
        snprintf(line, sizeof(line), "splash: first frame at %.3f s\n", first);
        log_to_kernel(line);
        int took_back = 0;
        /* This limit only releases display ownership if the launcher never
         * arrives. A usable launcher does not wait for it. */
        while (since_boot() - first < 15 && still_ours(fd, yoffset, &took_back)) {
            if (!page_intact(page, stride, art)) paint(page, stride, art);
            struct timespec wait = { 0, 8000000 };
            nanosleep(&wait, NULL);
        }
        rc = 0;
    }
    free(art);
    munmap(mem, fix.smem_len);
out:
    close(fd);
    return rc;
}
