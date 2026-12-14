/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICK_UPDATE_INSTALL_H
#define BRICK_UPDATE_INSTALL_H
#include "package.h"
#include <sys/types.h>

struct install_ops {
    void *context;
    int (*authorize)(void *, int, char, char);
    int (*open_target)(void *, char);
    int (*open_previous)(void *, char);
    int (*open_confirmed)(void *, char);
    int (*check_target)(void *, int, char);
    ssize_t (*write_target)(void *, int, const void *, size_t);
    ssize_t (*read_target)(void *, int, void *, size_t);
    int (*flush_target)(void *, int);
    int (*cancelled)(void *);
    void (*progress)(void *, const char *, uint64_t);
    void (*previous_version)(void *, const char *);
};

/* gate and state_dir must be separately opened directory descriptions.
 * Order: gate, authoritative state directory, exclusive target. */
const char *brick_install(int source, const struct bbup_policy *policy,
                          int gate, int state_dir, const struct install_ops *ops,
                          uint64_t running_order);
const char *brick_install_bound(int source,const struct bbup_policy *policy,
                               int gate,int dir,const struct install_ops *ops,uint64_t order,
                               const char *id,const char *digest);
const char *brick_release_floor(int dir,
                                const struct bbup_policy *policy,
                                const struct install_ops *ops,
                                uint64_t running_order,
                                uint64_t *floor);
const char *brick_install_status(const struct bbup_policy *policy,int dir,const struct install_ops *ops);
const char *brick_restore(const struct bbup_policy *policy, int gate, int state_dir,
                          const struct install_ops *ops, int inspect_only);
const char *brick_acknowledge(const struct bbup_policy *policy, int gate, int state_dir,
                              const struct install_ops *ops);
const char *brick_transaction_status(const struct bbup_policy *policy, int gate, int dir,
                                     const struct install_ops *ops, char active);
const char *brick_restore_generation(const struct bbup_policy *policy, int gate, int dir,
                                      const struct install_ops *ops, int inspect_only, unsigned generation);
const char *brick_acknowledge_generation(const struct bbup_policy *policy, int gate, int dir,
                                         const struct install_ops *ops, unsigned generation);
const char *brick_inventory(int state_dir, const struct install_ops *ops);
/* If disarming fails after lock acquisition,
 * keep the descriptor open to prevent new critical operations. */
int brick_latch_shutdown(int gate);
#endif
