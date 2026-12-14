/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICK_UPDATE_PACKAGE_H
#define BRICK_UPDATE_PACKAGE_H
#include <stddef.h>
#include <stdint.h>
#include <openssl/evp.h>

#define BBUP_SLOT_BYTES UINT64_C(268435456)
#define BBUP_COMPRESSED_CAP (96U * 1024U * 1024U)

struct bbup_policy {
    const char *key_id;
    EVP_PKEY *key; /* Borrowed during prepare only. */
    const char *hardware;
    const char *boot_profile;
    const char *state_compat;
    uint64_t compressed_cap; /* 1 through BBUP_COMPRESSED_CAP. */
};

struct bbup_info {
    char release[65];
    char version[129];
    char payload_id[65];
    char image_sha256[65];
    uint64_t root_bytes;
};

#define BBUP_MANIFEST_MAX 4096U
#define BBUP_SIGNATURE_BYTES 64U
struct bbup_envelope {
    size_t length;
    unsigned char manifest[BBUP_MANIFEST_MAX];
    unsigned char signature[BBUP_SIGNATURE_BYTES];
};

struct bbup_verified;
const struct bbup_envelope *bbup_envelope(const struct bbup_verified *verified);
const char *bbup_authenticate(const struct bbup_envelope *envelope,
                              const struct bbup_policy *policy, struct bbup_info *info);

/* Caller retains source ownership. On failure *out is NULL. */
const char *bbup_prepare(int source, const struct bbup_policy *policy,
                         struct bbup_verified **out);
const char *bbup_prepare_bound(int source, const struct bbup_policy *policy,
                              struct bbup_verified **out, const char *id, const char *digest);
const struct bbup_info *bbup_info(const struct bbup_verified *verified);
void bbup_close(struct bbup_verified *verified);
/* Stream exactly BBUP_SLOT_BYTES to a caller-provided sink, only from a
 * successfully prepared handle. Zero sink return means success. The caller
 * owns target authorization, serialization, flush, readback and publication. */
const char *bbup_replay(const struct bbup_verified *verified,
                        int (*sink)(void *, const void *, size_t), void *context);
#endif
