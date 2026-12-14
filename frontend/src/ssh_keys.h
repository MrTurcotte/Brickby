/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_SSH_KEYS_H
#define BRICKBY_SSH_KEYS_H
#include <stdbool.h>
#include <stddef.h>
#include "brickby-paths.h"
#define SSH_KEY_DIR "/var/lib/state/brickby-ssh"
#define SSH_IMPORT_DIR BRICKBY_APP_DIR "/ssh/keys"
#define SSH_KEY_MAX 24
#define SSH_KEY_LINE 2048
#define SSH_FP_SIZE 51

typedef struct {
    char line[SSH_KEY_LINE];
    char fingerprint[SSH_FP_SIZE];
    char label[80];
} ssh_key;
typedef struct { ssh_key keys[SSH_KEY_MAX]; size_t count; } ssh_keys;
typedef enum { SSH_KEYS_OK, SSH_KEYS_IO, SSH_KEYS_INVALID, SSH_KEYS_FULL,
               SSH_KEYS_DUPLICATE, SSH_KEYS_LAST, SSH_KEYS_MISSING } ssh_keys_result;
bool ssh_key_parse(const char *line, ssh_key *out);
ssh_keys_result ssh_keys_load(const char *dir, ssh_keys *out);
ssh_keys_result ssh_keys_scan(const char *dir, ssh_keys *out, unsigned *skipped);
ssh_keys_result ssh_keys_add(const char *dir, const ssh_key *key);
ssh_keys_result ssh_keys_remove(const char *dir, const char *fingerprint, bool protect_last);
bool ssh_keys_host(const char *tool, const char *path, char out[SSH_FP_SIZE]);
const char *ssh_keys_message(ssh_keys_result result);
#endif
