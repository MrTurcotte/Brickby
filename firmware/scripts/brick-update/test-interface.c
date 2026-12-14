/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host fixture only. The sink hashes memory and never opens a partition. */
#define _GNU_SOURCE
#include "package.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <openssl/pem.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <unistd.h>

static const char *mode;
static int staged = -1;
static unsigned writes;
int __real_memfd_create(const char *, unsigned);
ssize_t __real_write(int, const void *, size_t);
int __wrap_memfd_create(const char *name, unsigned flags)
{
    if (!strcmp(mode, "no-seals")) flags &= ~MFD_ALLOW_SEALING;
    if (!strcmp(mode, "no-memfd")) { errno = ENOSYS; return -1; }
    staged = __real_memfd_create(name, flags);
    return staged;
}
ssize_t __wrap_write(int fd, const void *bytes, size_t size)
{
    if (fd == staged && !strcmp(mode, "stage-interrupted")) {
        if (writes++) { errno = EIO; return -1; }
        if (size > 1) size /= 2;
    }
    return __real_write(fd, bytes, size);
}

struct partition {
    uint64_t bytes;
    EVP_MD_CTX *hash;
};

static int simulated_write(void *context, const void *bytes, size_t size)
{
    struct partition *part = context;
    if (!part->bytes) puts("SIMULATED-WRITE");
    if (!strcmp(mode, "sink-failure")) return -1;
    part->bytes += size;
    return EVP_DigestUpdate(part->hash, bytes, size) != 1;
}

int main(int argc, char **argv)
{
    assert(argc == 6);
    mode = argv[1];
    FILE *file = fopen(argv[2], "r");
    assert(file);
    EVP_PKEY *key = PEM_read_PUBKEY(file, NULL, NULL, NULL);
    assert(key);
    fclose(file);
    int fd = open(argv[3], !strcmp(mode, "substitute") ? O_RDWR : O_RDONLY);
    assert(fd >= 0);
    struct bbup_policy policy = {"dev", key, "brick", argv[4], "shared-v1", BBUP_COMPRESSED_CAP};
    struct bbup_verified *v = NULL;
    const char *error = bbup_prepare(fd, &policy, &v);
    EVP_PKEY_free(key);
    if (error) {
        assert(!v);
        fprintf(stderr, "%s\n", error);
        close(fd);
        return 1;
    }

    if (!strcmp(mode, "substitute")) {
        /* An existing writable source FD remains able to change its inode. */
        assert(pwrite(fd, "changed", 7, 0) == 7 && ftruncate(fd, 7) == 0);
        assert(pwrite(staged, "x", 1, 0) == -1 && errno == EPERM);
        assert(ftruncate(staged, 0) == -1 && errno == EPERM);
    }
    close(fd);

    int lock = open(argv[5], O_RDONLY | O_DIRECTORY);
    assert(lock >= 0);
    if (flock(lock, LOCK_EX | LOCK_NB) < 0) {
        assert(errno == EWOULDBLOCK);
        fprintf(stderr, "lock-busy\n");
        close(lock);
        bbup_close(v);
        return 1;
    }
    struct partition part = {.hash = EVP_MD_CTX_new()};
    assert(part.hash && EVP_DigestInit_ex(part.hash, EVP_sha256(), NULL) == 1);
    const struct bbup_info *info = bbup_info(v);
    error = bbup_replay(v, simulated_write, &part);
    if (!error) {
        unsigned char digest[32];
        unsigned length;
        char hex[65];
        assert(part.bytes == BBUP_SLOT_BYTES &&
               EVP_DigestFinal_ex(part.hash, digest, &length) == 1 && length == 32);
        for (unsigned i = 0; i < length; i++) snprintf(hex + i * 2, 3, "%02x", digest[i]);
        assert(!strcmp(hex, info->image_sha256));
    }
    EVP_MD_CTX_free(part.hash);
    close(lock);
    bbup_close(v);
    if (error) fprintf(stderr, "%s\n", error);
    return error != NULL;
}
