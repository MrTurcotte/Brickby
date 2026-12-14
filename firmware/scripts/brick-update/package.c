/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "package.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#define CHUNK 65536U
#define SEALS (F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL)

struct bbup_verified {
    int fd;
    struct bbup_envelope envelope;
    struct bbup_info info;
    char compressed_sha256[65];
};

struct reader {
    z_stream z;
    int fd, ended;
    off_t offset;
    unsigned char input[CHUNK];
};

/* pread makes replays independent of descriptor position. */
static ssize_t read_at(int fd, void *buffer, size_t size, off_t offset)
{
    ssize_t n;
    do { n = pread(fd, buffer, size, offset); } while (n < 0 && errno == EINTR);
    return n;
}

static const char *snapshot(int source, uint64_t cap, int *sealed, char *hex)
{
    struct stat st;
    if (fstat(source, &st) || !S_ISREG(st.st_mode)) return "source-type";
    if (st.st_size < 10 || (uint64_t)st.st_size > cap) return "source-size";
    int fd = memfd_create("brickby-update", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) return "staging-unavailable";
    const char *error = "source-read";
    EVP_MD_CTX *hash = hex ? EVP_MD_CTX_new() : NULL;
    if (hex && (!hash || EVP_DigestInit_ex(hash, EVP_sha256(), NULL) != 1)) {
        error = "compressed-digest";
        goto failed;
    }
    unsigned char block[CHUNK];
    off_t offset = 0;
    while (offset < st.st_size) {
        off_t remaining = st.st_size - offset;
        size_t want = remaining > CHUNK ? CHUNK : (size_t)remaining;
        ssize_t n = read_at(source, block, want, offset);
        if (n <= 0) goto failed;
        if (hash && EVP_DigestUpdate(hash, block, (size_t)n) != 1) {
            error = "compressed-digest";
            goto failed;
        }
        ssize_t sent = 0;
        while (sent < n) {
            ssize_t count = write(fd, block + sent, (size_t)(n - sent));
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) { error = "staging-write"; goto failed; }
            sent += count;
        }
        offset += n;
    }
    if (read_at(source, block, 1, offset) != 0) goto failed;
    error = "staging-seals";
    if (fcntl(fd, F_ADD_SEALS, SEALS) < 0 || fcntl(fd, F_GET_SEALS) != SEALS) goto failed;
    if (hash) {
        unsigned char digest[32];
        unsigned length;
        error = "compressed-digest";
        if (EVP_DigestFinal_ex(hash, digest, &length) != 1 || length != sizeof digest)
            goto failed;
        for (unsigned i = 0; i < sizeof digest; i++) snprintf(hex + 2*i, 3, "%02x", digest[i]);
    }
    EVP_MD_CTX_free(hash);
    *sealed = fd;
    return NULL;
failed:
    EVP_MD_CTX_free(hash);
    close(fd);
    return error;
}

/* Return exactly size decompressed bytes, or fail. All callers impose output
 * limits before reading. gzip checks its trailer and CRC in inflate(). */
static int take(struct reader *r, void *out, size_t size)
{
    r->z.next_out = out;
    r->z.avail_out = (uInt)size;
    while (r->z.avail_out) {
        if (r->ended) return 0;
        if (!r->z.avail_in) {
            ssize_t n = read_at(r->fd, r->input, sizeof r->input, r->offset);
            if (n <= 0) return 0;
            r->offset += n;
            r->z.next_in = r->input;
            r->z.avail_in = (uInt)n;
        }
        int result = inflate(&r->z, Z_NO_FLUSH);
        if (result == Z_STREAM_END) r->ended = 1;
        else if (result != Z_OK) return 0;
    }
    return 1;
}

static int zero(const unsigned char *v, size_t n)
{
    while (n--) if (*v++) return 0;
    return 1;
}

static int padding(struct reader *r, uint64_t n)
{
    unsigned char bytes[512];
    size_t size = (size_t)((512 - n % 512) % 512);
    return take(r, bytes, size) && zero(bytes, size);
}

static int archive_end(struct reader *r)
{
    unsigned char end[1024], extra;
    if (!take(r, end, sizeof end) || !zero(end, sizeof end)) return 0;
    if (!r->ended && take(r, &extra, 1)) return 0;
    return r->ended && !r->z.avail_in && read_at(r->fd, &extra, 1, r->offset) == 0;
}

static int header(struct reader *r, const char *name, uint64_t maximum, uint64_t *size)
{
    unsigned char raw[512], expected[512] = {0};
    if (!take(r, raw, sizeof raw)) return 0;
    uint64_t n = 0;
    for (size_t i = 124; i < 135; ++i) {
        if (raw[i] < '0' || raw[i] > '7') return 0;
        n = n * 8 + (raw[i] - '0');
    }
    if (!n || n > maximum) return 0;
    memcpy(expected, name, strlen(name));
    memcpy(expected + 100, "0000644\0" "0000000\0" "0000000\0", 24);
    memcpy(expected + 124, raw + 124, 11); /* Every size digit was checked above. */
    memcpy(expected + 136, "00000000000", 11);
    memset(expected + 148, ' ', 8);
    expected[156] = '0';
    memcpy(expected + 257, "ustar\0" "00", 8);
    unsigned checksum = 0;
    for (size_t i = 0; i < sizeof expected; ++i) checksum += expected[i];
    snprintf((char *)expected + 148, 7, "%06o", checksum);
    if (memcmp(raw, expected, sizeof raw)) return 0;
    *size = n;
    return 1;
}

static int hex64(const char *text)
{
    return strlen(text) == 64 && strspn(text, "0123456789abcdef") == 64;
}

static int token(const char *s, size_t max)
{
    const char *alnum = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    return *s && strchr(alnum, *s) && strlen(s) <= max &&
           s[strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+-")] == 0;
}

static char *field(char **cursor, const char *key)
{
    char *line = *cursor;
    size_t n = strlen(key);
    if (strncmp(line, key, n) || line[n] != '=') return NULL;
    char *end = strchr(line + n + 1, '\n');
    if (!end) return NULL;
    *end = 0;
    *cursor = end + 1;
    return line + n + 1;
}

static int length_value(const char *s, uint64_t *out)
{
    if (!s || *s < '1' || *s > '9') return 0;
    uint64_t value = 0;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9' || value > (BBUP_SLOT_BYTES - (*s - '0')) / 10) return 0;
        value = value * 10 + (*s - '0');
    }
    *out = value;
    return 1;
}

static const char *parse_manifest(char *m, const struct bbup_policy *p,
                                  struct bbup_info *info, char root_digest[65])
{
    if (strncmp(m, "BBUP1\n", 6)) return "manifest-format";
    m += 6;
    char *key = field(&m, "key");
    char *hardware = field(&m, "hardware");
    char *boot = field(&m, "boot");
    char *state = field(&m, "state");
    char *release = field(&m, "release");
    char *version = field(&m, "version");
    char *payload = field(&m, "payload_id");
    char *bytes = field(&m, "root_bytes");
    char *root = field(&m, "root_sha256");
    char *image = field(&m, "image_sha256");
    if (!key || !hardware || !boot || !state || !release || !version || !payload || !bytes ||
        !root || !image || *m || !token(key, 32) || !token(hardware, 32) ||
        !hex64(boot) || !token(state, 32) || !token(release, 64) || strchr(release, '+') ||
        !token(version, 128) || !hex64(payload) || !hex64(root) || !hex64(image) ||
        !length_value(bytes, &info->root_bytes) || info->root_bytes < 96)
        return "manifest-fields";
    if (strcmp(key, p->key_id)) return "unknown-key";
    if (strcmp(hardware, p->hardware)) return "incompatible-hardware";
    if (strcmp(boot, p->boot_profile)) return "incompatible-boot";
    if (strcmp(state, p->state_compat)) return "incompatible-state";
    strcpy(info->release, release);
    strcpy(info->version, version);
    strcpy(info->payload_id, payload);
    strcpy(info->image_sha256, image);
    strcpy(root_digest, root);
    return NULL;
}

static int authentic(EVP_PKEY *key, const unsigned char *raw, size_t size,
                     const unsigned char signature[64])
{
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    int ok = ctx && EVP_PKEY_is_a(key, "ED25519") &&
        EVP_DigestVerifyInit(ctx, NULL, NULL, NULL, key) == 1 &&
        EVP_DigestVerify(ctx, signature, 64, raw, size) == 1;
    EVP_MD_CTX_free(ctx);
    return ok;
}

static int digest_equal(EVP_MD_CTX *ctx, const char *want)
{
    unsigned char digest[32];
    unsigned n;
    char hex[65];
    if (EVP_DigestFinal_ex(ctx, digest, &n) != 1 || n != sizeof digest) return 0;
    for (unsigned i = 0; i < n; ++i) snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    return strcmp(hex, want) == 0;
}

static uint64_t little(const unsigned char *p, unsigned width)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i) value |= (uint64_t)p[i] << (i * 8);
    return value;
}

static int squashfs(const unsigned char *p, uint64_t bytes)
{
    uint64_t used = little(p + 40, 8);
    return !memcmp(p, "hsqs", 4) && little(p + 20, 2) == 5 &&
           little(p + 28, 2) == 4 && !little(p + 30, 2) &&
           little(p + 12, 4) == 131072 && used >= 96 && used <= bytes;
}

static const char *stream_root(struct reader *r, uint64_t size, EVP_MD_CTX *hash,
                              const char *root_digest, const char *image_digest,
                              int (*sink)(void *, const void *, size_t), void *context)
{
    unsigned char bytes[CHUNK];
    uint64_t left = size;
    while (left) {
        size_t n = left > sizeof bytes ? sizeof bytes : (size_t)left;
        if (!take(r, bytes, n)) return "root-truncated";
        if (left == size && !squashfs(bytes, size)) return "root-format";
        if (hash && EVP_DigestUpdate(hash, bytes, n) != 1) return "digest-error";
        if (sink && sink(context, bytes, n)) return "sink-error";
        left -= n;
    }
    if (!padding(r, size) || !archive_end(r)) return "archive-end";
    EVP_MD_CTX *copy = hash ? EVP_MD_CTX_new() : NULL;
    if (hash) {
        int ok = copy && EVP_MD_CTX_copy_ex(copy, hash) == 1 && digest_equal(copy, root_digest);
        EVP_MD_CTX_free(copy);
        if (!ok) return "root-digest";
    }
    memset(bytes, 0, sizeof bytes);
    left = BBUP_SLOT_BYTES - size;
    while (left) {
        size_t n = left > sizeof bytes ? sizeof bytes : (size_t)left;
        if (hash && EVP_DigestUpdate(hash, bytes, n) != 1) return "digest-error";
        if (sink && sink(context, bytes, n)) return "sink-error";
        left -= n;
    }
    return hash && !digest_equal(hash, image_digest) ? "image-digest" : NULL;
}

static const char *authenticate(const struct bbup_envelope *envelope,
                                const struct bbup_policy *p,
                                struct bbup_info *info,char root_digest[65])
{
    char copy[BBUP_MANIFEST_MAX+1];
    size_t size=envelope->length;
    if(!p || !p->key || !p->key_id || !p->hardware || !p->boot_profile ||
       !p->state_compat) return "policy-invalid";
    if(!size || size>BBUP_MANIFEST_MAX) return "manifest-fields";
    if(!authentic(p->key,envelope->manifest,size,envelope->signature))
        return "signature-invalid";
    if(memchr(envelope->manifest,0,size)) return "manifest-fields";
    memcpy(copy,envelope->manifest,size);
    copy[size]=0;
    return parse_manifest(copy,p,info,root_digest);
}

const char *bbup_authenticate(const struct bbup_envelope *envelope,
                              const struct bbup_policy *p,struct bbup_info *info)
{
    char root_digest[65];
    return authenticate(envelope,p,info,root_digest);
}

static const char *process(struct reader *r, struct bbup_verified *v,
                           const struct bbup_policy *p,
                           int (*sink)(void *, const void *, size_t), void *context)
{
    struct bbup_envelope envelope={0};
    uint64_t length, signature_bytes, root_bytes;
    if (!header(r, "manifest", BBUP_MANIFEST_MAX, &length) ||
        !take(r, envelope.manifest, (size_t)length) || !padding(r, length) ||
        !header(r, "manifest.sig", sizeof envelope.signature, &signature_bytes) ||
        signature_bytes != sizeof envelope.signature ||
        !take(r, envelope.signature, sizeof envelope.signature) ||
        !padding(r, signature_bytes)) return "manifest-archive";
    envelope.length=(size_t)length;
    char root_digest[65] = {0};
    if (p) {
        const char *error=authenticate(&envelope,p,&v->info,root_digest);
        if(error) return error;
        v->envelope=envelope;
    } else if (length != v->envelope.length) return "sealed-mismatch";
    if (!header(r, "root.squashfs", BBUP_SLOT_BYTES, &root_bytes) ||
        root_bytes != v->info.root_bytes) return "root-size";
    EVP_MD_CTX *hash = p ? EVP_MD_CTX_new() : NULL;
    const char *error = p && (!hash || EVP_DigestInit_ex(hash, EVP_sha256(), NULL) != 1)
        ? "digest-error" : stream_root(r, root_bytes, hash, root_digest, v->info.image_sha256, sink, context);
    EVP_MD_CTX_free(hash);
    return error;
}

static const char *run(struct bbup_verified *v, const struct bbup_policy *p,
                       int (*sink)(void *, const void *, size_t), void *context)
{
    unsigned char magic[10];
    if (read_at(v->fd, magic, sizeof magic, 0) != sizeof magic ||
        memcmp(magic, "\x1f\x8b\x08\0\0\0\0\0", 8)) return "gzip-header";
    struct reader reader = {.fd = v->fd};
    if (inflateInit2(&reader.z, 15 + 16) != Z_OK) return "gzip-init";
    const char *error = process(&reader, v, p, sink, context);
    inflateEnd(&reader.z);
    return error;
}

const char *bbup_prepare_bound(int source, const struct bbup_policy *p,
                              struct bbup_verified **out, const char *id, const char *digest)
{
    *out = NULL;
    if (!p || !p->key || !p->key_id || !p->hardware || !p->boot_profile ||
        !p->state_compat || !p->compressed_cap || p->compressed_cap > BBUP_COMPRESSED_CAP)
        return "policy-invalid";
    struct bbup_verified *v = calloc(1, sizeof *v);
    if (!v) return "staging-allocation";
    v->fd = -1;
    const char *error = snapshot(source, p->compressed_cap, &v->fd, id ? v->compressed_sha256 : NULL);
    if (!error) error = run(v, p, NULL, NULL);
    if (!error && id && strcmp(id, v->info.release)) error = "expected-release";
    if (!error && id && (!digest || strcmp(digest, v->compressed_sha256))) error = "expected-package-digest";
    if (error) bbup_close(v);
    else *out = v;
    return error;
}

const char *bbup_prepare(int source, const struct bbup_policy *p, struct bbup_verified **out)
{
    return bbup_prepare_bound(source,p,out,NULL,NULL);
}

const struct bbup_info *bbup_info(const struct bbup_verified *v) { return v ? &v->info : NULL; }

const struct bbup_envelope *bbup_envelope(const struct bbup_verified *v)
{
    return &v->envelope;
}

void bbup_close(struct bbup_verified *v)
{
    if (v) {
        if (v->fd >= 0) close(v->fd);
        free(v);
    }
}

const char *bbup_replay(const struct bbup_verified *v,
                        int (*sink)(void *, const void *, size_t), void *context)
{
    if (!v || !sink || fcntl(v->fd, F_GET_SEALS) != SEALS) return "verified-snapshot-required";
    struct bbup_verified copy = *v;
    return run(&copy, NULL, sink, context);
}
