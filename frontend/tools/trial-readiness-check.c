/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test the isolated gate and real resident framing with fake system calls.
 * Uses the SDL software renderer for font and presentation checks. */
#include <assert.h>
#include <stdio.h>
#include "../src/ui.h"

#define clock_gettime test_clock_gettime
#define poll test_poll
#define send test_send
#define recv test_recv
#define getsockopt test_getsockopt
#include "../src/resident.c"
#undef clock_gettime
#undef poll
#undef send
#undef recv
#undef getsockopt

#define NONCE "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define PONG "HEALTH_PONG\tnonce=" NONCE "\n"
#define SECOND UINT64_C(1000000000)

static const char *chunks[4];
static unsigned chunk, sends;
static uint64_t now, tick;
static bool replace_connection, reject_credentials, hung_up;

int test_clock_gettime(clockid_t clock, struct timespec *time)
{
    assert(clock == CLOCK_MONOTONIC);
    time->tv_sec = now / SECOND;
    time->tv_nsec = now % SECOND;
    return 0;
}

int test_poll(struct pollfd *fds, nfds_t count, int timeout)
{
    assert(count == 1);
    if (hung_up) { fds->revents = POLLHUP; return 1; }
    if (timeout == 0) { fds->revents = 0; return 0; }
    if (!chunks[chunk]) { now += (uint64_t)timeout * 1000000; return 0; }
    assert(timeout > 0 && timeout <= 1000);
    now += tick;
    fds->revents = POLLIN;
    return 1;
}

ssize_t test_send(int fd, const void *data, size_t size, int flags)
{
    assert(fd == dsock && flags == (MSG_DONTWAIT | MSG_NOSIGNAL));
    assert(size == sizeof "HEALTH_PING\tnonce=" NONCE "\n" - 1);
    assert(!memcmp(data, "HEALTH_PING\tnonce=" NONCE "\n", size));
    sends++;
    return (ssize_t)size;
}

ssize_t test_recv(int fd, void *data, size_t size, int flags)
{
    assert(fd == dsock && flags == MSG_DONTWAIT);
    const char *text = chunks[chunk++];
    assert(text && strlen(text) <= size);
    memcpy(data, text, strlen(text));
    if (replace_connection) d_generation++;
    return (ssize_t)strlen(text);
}

int test_getsockopt(int fd, int level, int name, void *result, socklen_t *size)
{
    assert(fd == dsock && level == SOL_SOCKET && name == SO_PEERCRED);
    if (reject_credentials) return -1;
    const struct ucred creds = { .pid = 42, .uid = 1000, .gid = 1000 };
    assert(*size == sizeof creds);
    memcpy(result, &creds, sizeof creds);
    return 0;
}

static void reset(void)
{
    dsock = 123;
    d_generation = 7;
    d_health_supported = true;
    dused = chunk = sends = 0;
    now = tick = 0;
    replace_connection = reject_credentials = hung_up = false;
    memset(chunks, 0, sizeof chunks);
}

static void transport(void)
{
    struct trial_diatom_peer peer;
    assert(ready_has_field("READY\tstate=idle\thealth_ping=1", "health_ping=1"));
    assert(ready_has_field("READY\thealth_ping=1\tstate=idle", "health_ping=1"));
    assert(!ready_has_field("READY\tproto=10\tstate=idle", "health_ping=1"));
    assert(!ready_has_field("READY\txhealth_ping=1\thealth_ping=10", "health_ping=1"));

    reset();
    d_health_supported = false;
    assert(!trial_resident_ping(NONCE, SECOND, &peer) && sends == 0);
    reset();
    assert(!trial_resident_ping(NONCE, SECOND, &peer) && sends == 1);

    reset();
    chunks[0] = "AUDIO\tdevice=default\nHEALTH_";
    chunks[1] = "PONG\tnonce=" NONCE "\nCHEEVO\tid=1\tstate=unlocked\n";
    assert(trial_resident_ping(NONCE, SECOND, &peer) && sends == 1);
    assert(peer.pid == 42 && peer.uid == 1000 && peer.gid == 1000 && peer.generation == 7);
    assert(trial_resident_peer_current(&peer));
    assert(!strcmp(dline(0), "AUDIO\tdevice=default"));
    assert(!strcmp(dline(0), "CHEEVO\tid=1\tstate=unlocked"));
    assert(dused == 0);
    hung_up = true;
    assert(!trial_resident_peer_current(&peer));

    reset();
    chunks[0] = "HEALTH_PONG\tnonce=wrong\n" PONG;
    assert(trial_resident_ping(NONCE, SECOND, &peer));
    assert(!strcmp(dline(0), "HEALTH_PONG\tnonce=wrong"));

    reset();
    chunks[0] = "HEALTH_PONG\tnonce=" NONCE "\tunexpected=1\n";
    assert(!trial_resident_ping(NONCE, SECOND, &peer));
    assert(strstr(dline(0), "unexpected=1"));

    reset();
    memcpy(dbuf, PONG, sizeof PONG - 1);
    dused = sizeof PONG - 1;
    assert(!trial_resident_ping(NONCE, SECOND, &peer));

    reset();
    chunks[0] = "LEVEL\tindex=1\n";
    chunks[1] = PONG;
    tick = SECOND / 2;
    assert(!trial_resident_ping(NONCE, SECOND, &peer) && now == SECOND);

    reset();
    chunks[0] = PONG;
    replace_connection = true;
    assert(!trial_resident_ping(NONCE, SECOND, &peer));
    reset();
    reject_credentials = true;
    assert(!trial_resident_ping(NONCE, SECOND, &peer) && sends == 0);
}

static void startup(void)
{
    struct trial_readiness gate = trial_readiness_begin(false, false, false, false, false, false);
    assert(gate.phase == TRIAL_BYPASS);
    for (int failed = 0; failed < 4; failed++) {
        gate = trial_readiness_begin(true, false, failed!=0, failed!=1, failed!=2, failed!=3);
        assert(gate.phase == TRIAL_UNREADY);
    }

    /* Same pre-handoff proof for a normal shelf, game resume and locked Muse.
     * No ROM, music, BIOS, network or SSH input enters the gate. */
    for (int mode = 0; mode < 3; mode++) {
        bool locked_muse = mode == 2;
        gate = trial_readiness_begin(true, locked_muse, true, true, true, true);
        assert(gate.view == (locked_muse ? TRIAL_RESTRICTED : TRIAL_SHELF));
        trial_readiness_iteration(&gate, true, locked_muse);
        assert(gate.phase == TRIAL_FRAME);
        trial_readiness_presented(&gate, gate.view);
        assert(gate.phase == TRIAL_LOOP);
        trial_readiness_iteration(&gate, true, locked_muse);
        assert(gate.phase == TRIAL_READY);
    }
    gate = trial_readiness_begin(true, true, true, true, true, true);
    trial_readiness_presented(&gate, TRIAL_SHELF);
    assert(gate.phase == TRIAL_UNREADY);
    gate = trial_readiness_begin(true, true, true, true, true, true);
    trial_readiness_presented(&gate, TRIAL_RESTRICTED);
    trial_readiness_iteration(&gate, true, false);
    assert(gate.phase == TRIAL_UNREADY);
    gate = trial_readiness_begin(true, false, true, true, true, true);
    trial_readiness_presented(&gate, TRIAL_SHELF);
    trial_readiness_iteration(&gate, false, false);
    assert(gate.phase == TRIAL_UNREADY);
}

static void software_display(void)
{
    assert(SDL_Init(0) == 0);
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, 64, 64, 32, SDL_PIXELFORMAT_RGBA32);
    assert(surface);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    assert(renderer);
    assert(!ui_init(renderer, "res/fonts/absent-trial-font.ttf"));
    assert(!ui_trial_fonts_ready());
    ui_quit();
    assert(ui_init(renderer, "res/fonts/menu.ttf"));
    struct trial_readiness gate =
        trial_readiness_begin(true, false, true, renderer != NULL, ui_trial_fonts_ready(), true);
    assert(gate.phase == TRIAL_FRAME);
    assert(SDL_RenderClear(renderer) == 0);
    SDL_RenderPresent(renderer);
    trial_readiness_presented(&gate, TRIAL_SHELF);
    assert(gate.phase == TRIAL_LOOP);
    ui_quit();
    SDL_DestroyRenderer(renderer);
    SDL_FreeSurface(surface);
    SDL_Quit();
}

int main(void)
{
    transport();
    startup();
    software_display();
    puts("PASS: isolated resident health transport and readiness state");
}
