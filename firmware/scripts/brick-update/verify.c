/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "package.h"
#include <fcntl.h>
#include <inttypes.h>
#include <openssl/pem.h>
#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc != 7) {
        fprintf(stderr, "usage: %s PUBKEY KEY_ID HARDWARE BOOT_PROFILE STATE_COMPAT PACKAGE\n", argv[0]);
        return 2;
    }
    FILE *pem = fopen(argv[1], "r");
    EVP_PKEY *key = pem ? PEM_read_PUBKEY(pem, NULL, NULL, NULL) : NULL;
    if (pem) fclose(pem);
    int fd = open(argv[6], O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    struct bbup_policy policy = {argv[2], key, argv[3], argv[4], argv[5], BBUP_COMPRESSED_CAP};
    struct bbup_verified *verified = NULL;
    const char *error = !key ? "key-open" : fd < 0 ? "source-open" : bbup_prepare(fd, &policy, &verified);
    if (fd >= 0) close(fd);
    EVP_PKEY_free(key);
    if (error) {
        fprintf(stderr, "%s\n", error);
        return 1;
    }
    const struct bbup_info *info = bbup_info(verified);
    printf("release=%s\nversion=%s\npayload_id=%s\nimage_sha256=%s\nroot_bytes=%" PRIu64 "\n",
           info->release, info->version, info->payload_id, info->image_sha256, info->root_bytes);
    bbup_close(verified);
    return 0;
}
