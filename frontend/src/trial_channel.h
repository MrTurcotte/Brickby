/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_TRIAL_CHANNEL_H
#define BRICKBY_TRIAL_CHANNEL_H

#include <stdio.h>

static inline void trial_log_failure(const char *reason, int error)
{
    fprintf(stderr, "trial: %s errno=%d\n", reason, error);
    fflush(stderr);
}

#include <stddef.h>
#include "trial_readiness.h"

struct trial_channel {
    int fd;
    uint64_t deadline;
    char response[256];
    size_t response_size;
    char nonce[65];
};

bool trial_channel_open(struct trial_channel *channel);
bool trial_channel_report(const struct trial_channel *channel,
                          const struct trial_diatom_peer *peer,uint64_t peer_start);
uint64_t trial_process_start(pid_t pid);
uint64_t trial_short_deadline(uint64_t deadline);

#endif
