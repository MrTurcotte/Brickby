/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_TRIAL_READINESS_H
#define BRICKBY_TRIAL_READINESS_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

struct trial_diatom_peer {
    pid_t pid;
    uid_t uid;
    gid_t gid;
    unsigned generation;
};

/* Only called by an authenticated trial path. Uses an already connected
 * resident and an absolute CLOCK_MONOTONIC deadline in nanoseconds. */
bool trial_resident_connect(uint64_t deadline_ns);
bool trial_resident_observe_idle(void);
bool trial_resident_ping(const char *nonce, uint64_t deadline_ns,
                         struct trial_diatom_peer *peer);
bool trial_resident_peer_snapshot(struct trial_diatom_peer *peer);
bool trial_resident_peer_current(const struct trial_diatom_peer *peer);
bool brick_trial_input_ready(void);

enum trial_readiness_phase {
    TRIAL_BYPASS, TRIAL_UNREADY, TRIAL_FRAME, TRIAL_LOOP, TRIAL_READY
};
enum trial_view { TRIAL_SHELF, TRIAL_RESTRICTED };

struct trial_readiness {
    enum trial_readiness_phase phase;
    enum trial_view view;
};

static inline struct trial_readiness trial_readiness_begin(bool trial,
    bool restricted, bool video, bool renderer, bool fonts, bool input)
{
    struct trial_readiness gate = {
        .phase = !trial ? TRIAL_BYPASS :
                 video && renderer && fonts && input ? TRIAL_FRAME : TRIAL_UNREADY,
        .view = restricted ? TRIAL_RESTRICTED : TRIAL_SHELF,
    };
    return gate;
}

/* Call only after the legitimate present returns, from the frontend thread. */
static inline void trial_readiness_presented(struct trial_readiness *gate,
                                             enum trial_view view)
{
    if (gate->phase == TRIAL_FRAME)
        gate->phase = view == gate->view ? TRIAL_LOOP : TRIAL_UNREADY;
}

/* Call after a later completed application event/input iteration, never
 * from the present callback or from the Diatom response path. */
static inline void trial_readiness_iteration(struct trial_readiness *gate,
                                            bool running, bool restricted)
{
    if (gate->phase == TRIAL_LOOP)
        gate->phase = running && restricted == (gate->view == TRIAL_RESTRICTED)
                      ? TRIAL_READY : TRIAL_UNREADY;
}

#endif
