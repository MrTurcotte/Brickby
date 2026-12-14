/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ssh_keys.h"
#include "../tools/tortos-update/sha256.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static bool decode(const char *s, size_t n, unsigned char *out, size_t *len)
{
    unsigned acc = 0, bits = 0;
    size_t k = 0, pad = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '=') { pad++; continue; }
        const char *v = strchr(b64, s[i]);
        if (pad || !v || !s[i]) return false;
        acc = (acc << 6) | (unsigned)(v - b64);
        bits += 6;
        if (bits >= 8) { bits -= 8; out[k++] = (unsigned char)(acc >> bits); }
    }
    if (!k || bits == 6 || (acc & ((1u << bits) - 1)) || pad > 2 ||
        (pad && (n % 4 || pad != bits / 2))) return false;
    *len = k;
    return true;
}
static void fingerprint(const unsigned char *blob, size_t n, char out[SSH_FP_SIZE])
{
    sha256 h; unsigned char d[32]; unsigned acc = 0, bits = 0; size_t k = 7;
    sha256_start(&h); sha256_add(&h, blob, n); sha256_finish(&h, d, NULL);
    memcpy(out, "SHA256:", k);
    for (size_t i = 0; i < sizeof d; i++) {
        acc = (acc << 8) | d[i]; bits += 8;
        while (bits >= 6) { bits -= 6; out[k++] = b64[(acc >> bits) & 63]; }
    }
    if (bits) out[k++] = b64[(acc << (6 - bits)) & 63];
    out[k] = 0;
}
static bool field(const unsigned char **p, size_t *left, const unsigned char **value, size_t *n)
{
    if (*left < 4) return false;
    *n = ((uint32_t)(*p)[0] << 24) | ((uint32_t)(*p)[1] << 16) |
         ((uint32_t)(*p)[2] << 8) | (*p)[3];
    *p += 4; *left -= 4;
    if (*n > *left) return false;
    *value = *p; *p += *n; *left -= *n; return true;
}
static bool equal(const unsigned char *v, size_t n, const char *s)
{ return n == strlen(s) && !memcmp(v, s, n); }
static bool positive(const unsigned char *v, size_t n)
{ return n && !(v[0] & 128) && (v[0] || (n > 1 && (v[1] & 128))); }

/* Only plain OpenSSH public-key lines. The embedded wire-format type must
 * match the text type, and the complete blob must have the expected shape.
 * Dropbear remains responsible for cryptographic verification at login. */
bool ssh_key_parse(const char *line, ssh_key *out)
{
    size_t len = strlen(line), n, left;
    unsigned char blob[SSH_KEY_LINE];
    char type[40];
    const unsigned char *p, *v;
    if (!len || len >= SSH_KEY_LINE) return false;
    for (size_t i = 0; i < len; i++)
        if ((unsigned char)line[i] < 32 && line[i] != '\t') return false;
    const char *s = line + strspn(line, " \t");
    n = strcspn(s, " \t");
    if (!n || n >= sizeof type) return false;
    memcpy(type, s, n); type[n] = 0;
    s += n; s += strspn(s, " \t"); n = strcspn(s, " \t");
    if (!decode(s, n, blob, &left)) return false;
    size_t bloblen = left;
    s += n; s += strspn(s, " \t"); p = blob;
    if (!field(&p, &left, &v, &n) || !equal(v, n, type)) return false;
    if (!strcmp(type, "ssh-ed25519")) {
        if (!field(&p, &left, &v, &n) || n != 32) return false;
    } else if (!strcmp(type, "ssh-rsa")) {
        if (!field(&p, &left, &v, &n) || !positive(v, n) || n > 8 || !(v[n-1] & 1) || (n == 1 && v[0] < 3)) return false;
        if (!field(&p, &left, &v, &n) || !positive(v, n) || n < 129 || n > 1025 || !(v[n-1] & 1)) return false;
    } else if (!strncmp(type, "ecdsa-sha2-", 11)) {
        const char *curve = type + 11;
        size_t point = !strcmp(curve, "nistp256") ? 65 : !strcmp(curve, "nistp384") ? 97 : !strcmp(curve, "nistp521") ? 133 : 0;
        if (!point || !field(&p, &left, &v, &n) || !equal(v, n, curve) ||
            !field(&p, &left, &v, &n) || n != point || v[0] != 4) return false;
    } else return false;
    if (left) return false;
    memset(out, 0, sizeof *out);
    memcpy(out->line, line, len + 1);
    fingerprint(blob, bloblen, out->fingerprint);
    /* No control bytes or arbitrary terminal/renderer escape sequences. */
    size_t k = 0;
    for (; *s && k < sizeof out->label - 1; s++) {
        unsigned char c = (unsigned char)*s;
        out->label[k++] = c >= 32 && c < 127 ? (char)c : '?';
    }
    if (!k) snprintf(out->label, sizeof out->label, "%s", type);
    return true;
}
/* Bounded line reader: rejects embedded NUL and oversized lines, including
 * on untrusted import files. 0 EOF, 1 line, -1 error. */
static int line_read(FILE *f, char line[SSH_KEY_LINE])
{
    size_t n = 0; int c;
    while ((c = fgetc(f)) != EOF && c != '\n') {
        if (!c || n == SSH_KEY_LINE - 1) return -1;
        line[n++] = (char)c;
    }
    if (ferror(f)) return -1;
    if (c == EOF && !n) return 0;
    if (n && line[n-1] == '\r') n--;
    line[n] = 0; return 1;
}
static bool ignored(const char *line)
{ line += strspn(line, " \t"); return !*line || *line == '#'; }
static FILE *open_regular(int dir, const char *name)
{
    int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    if (fd < 0) return NULL;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size > 256 * 1024) { close(fd); return NULL; }
    FILE *f = fdopen(fd, "r"); if (!f) close(fd); return f;
}
static ssh_keys_result load(int fd, ssh_keys *out)
{
    char line[SSH_KEY_LINE]; int rc; out->count = 0;
    FILE *f = open_regular(fd, "authorized_keys");
    if (!f) return SSH_KEYS_IO;
    ssh_keys_result result = SSH_KEYS_OK;
    while ((rc = line_read(f, line)) > 0) {
        if (ignored(line)) continue;
        if (out->count == SSH_KEY_MAX) { result = SSH_KEYS_FULL; break; }
        if (!ssh_key_parse(line, &out->keys[out->count])) { result = SSH_KEYS_INVALID; break; }
        out->count++;
    }
    if (rc < 0) result = SSH_KEYS_INVALID;
    fclose(f); return result;
}
static int dir_open(const char *dir) { return open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); }
ssh_keys_result ssh_keys_load(const char *dir, ssh_keys *out)
{
    int fd = dir_open(dir); out->count = 0;
    if (fd < 0) return SSH_KEYS_IO;
    ssh_keys_result r = load(fd, out); close(fd); return r;
}
static bool contains(const ssh_keys *keys, const char *fp)
{
    for (size_t i = 0; i < keys->count; i++) if (!strcmp(keys->keys[i].fingerprint, fp)) return true;
    return false;
}
ssh_keys_result ssh_keys_scan(const char *dir, ssh_keys *out, unsigned *skipped)
{
    out->count = 0; *skipped = 0;
    int fd = dir_open(dir);
    if (fd < 0) return SSH_KEYS_IO;
    DIR *d = fdopendir(fd); if (!d) { close(fd); return SSH_KEYS_IO; }
    struct dirent *e; unsigned visited = 0;
    while ((e = readdir(d))) {
        if (++visited > 512) { (*skipped)++; break; }
        size_t n = strlen(e->d_name);
        if (n < 5 || strcmp(e->d_name + n - 4, ".pub")) continue;
        if (out->count == SSH_KEY_MAX) { (*skipped)++; continue; }
        FILE *f = open_regular(fd, e->d_name);
        char line[SSH_KEY_LINE]; ssh_key k; bool got = false, valid = f != NULL; int rc = 0;
        if (f) {
            while ((rc = line_read(f, line)) > 0) {
                if (ignored(line)) continue;
                if (got || !ssh_key_parse(line, &k)) { valid = false; break; }
                got = true;
            }
            fclose(f);
        }
        if (!valid || !got || rc < 0 || contains(out, k.fingerprint)) { (*skipped)++; continue; }
        out->keys[out->count++] = k;
    }
    closedir(d); return SSH_KEYS_OK;
}
/* Serialize our writers, re-read the file at action time, and preserve every
 * unrelated line verbatim (including comments, except line-ending normalization).
 * Unsupported existing entries fail closed instead of silently disappearing. */
static ssh_keys_result change(const char *dir, const ssh_key *add, const char *remove, bool protect)
{
    int fd = dir_open(dir), tmp = -1; FILE *src = NULL, *dst = NULL;
    ssh_keys_result result = SSH_KEYS_IO; ssh_keys *keys = calloc(1, sizeof *keys);
    char path[64] = "", line[SSH_KEY_LINE]; int rc;
    if (fd < 0 || !keys || flock(fd, LOCK_EX | LOCK_NB)) goto end;
    result = load(fd, keys); if (result != SSH_KEYS_OK) goto end;
    if (add && contains(keys, add->fingerprint)) { result = SSH_KEYS_DUPLICATE; goto end; }
    if (add && keys->count == SSH_KEY_MAX) { result = SSH_KEYS_FULL; goto end; }
    if (remove) {
        size_t other = 0;
        for (size_t i = 0; i < keys->count; i++) if (strcmp(keys->keys[i].fingerprint, remove)) other++;
        if (other == keys->count) { result = SSH_KEYS_MISSING; goto end; }
        if (protect && !other) { result = SSH_KEYS_LAST; goto end; }
    }
    result = SSH_KEYS_IO;
    src = open_regular(fd, "authorized_keys"); if (!src) goto end;
    for (unsigned i = 0; i < 32; i++) {
        snprintf(path, sizeof path, ".authorized_keys.%ld.%u", (long)getpid(), i);
        tmp = openat(fd, path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (tmp >= 0 || errno != EEXIST) break;
    }
    if (tmp < 0) { path[0] = 0; goto end; }
    if (fchmod(tmp, 0600)) goto end;
    dst = fdopen(tmp, "w"); if (!dst) goto end; tmp = -1;
    while ((rc = line_read(src, line)) > 0) {
        ssh_key k;
        if (!ignored(line)) {
            if (!ssh_key_parse(line, &k)) goto end;
            if (remove && !strcmp(k.fingerprint, remove)) continue;
        }
        if (fprintf(dst, "%s\n", line) < 0) goto end;
    }
    if (rc < 0 || (add && fprintf(dst, "%s\n", add->line) < 0) || fflush(dst) || fsync(fileno(dst))) goto end;
    rc = fclose(dst); dst = NULL; if (rc) goto end;
    if (renameat(fd, path, fd, "authorized_keys")) goto end;
    path[0] = 0;
    /* If directory fsync fails, rename has already happened: callers reload. */
    result = fsync(fd) == 0 ? SSH_KEYS_OK : SSH_KEYS_IO;
end:
    if (src) fclose(src);
    if (dst) fclose(dst);
    if (tmp >= 0) close(tmp);
    if (fd >= 0) { if (*path) unlinkat(fd, path, 0); close(fd); }
    free(keys); return result;
}
ssh_keys_result ssh_keys_add(const char *dir, const ssh_key *key)
{
    ssh_key parsed;
    if (!ssh_key_parse(key->line, &parsed)) return SSH_KEYS_INVALID;
    return change(dir, &parsed, NULL, false);
}
ssh_keys_result ssh_keys_remove(const char *dir, const char *fp, bool protect)
{ return change(dir, NULL, fp, protect); }
bool ssh_keys_host(const char *tool, const char *path, char out[SSH_FP_SIZE])
{
    int p[2], status; out[0] = 0;
    if (pipe(p)) return false;
    pid_t pid = fork();
    if (pid == 0) {
        close(p[0]); dup2(p[1], STDOUT_FILENO); close(p[1]);
        int null = open("/dev/null", O_RDWR); if (null >= 0) { dup2(null, STDERR_FILENO); close(null); }
        setenv("PATH", "/usr/sbin:/usr/bin:/sbin:/bin", 1);
        execlp(tool, tool, "-y", "-f", path, (char *)NULL); _exit(127);
    }
    close(p[1]);
    if (pid < 0) { close(p[0]); return false; }
    FILE *f = fdopen(p[0], "r"); char line[SSH_KEY_LINE]; ssh_key k;
    if (f) {
        while (line_read(f, line) > 0) if (ssh_key_parse(line, &k)) memcpy(out, k.fingerprint, SSH_FP_SIZE);
        fclose(f);
    } else close(p[0]);
    pid_t w; do { w = waitpid(pid, &status, 0); } while (w < 0 && errno == EINTR);
    if (w != pid || !WIFEXITED(status) || WEXITSTATUS(status)) out[0] = 0;
    return *out != 0;
}
const char *ssh_keys_message(ssh_keys_result r)
{
    switch (r) {
    case SSH_KEYS_OK: return "Saved";
    case SSH_KEYS_INVALID: return "Unsupported or malformed key file";
    case SSH_KEYS_FULL: return "Key limit reached (24)";
    case SSH_KEYS_DUPLICATE: return "Key is already authorized";
    case SSH_KEYS_LAST: return "Disable SSH and SSH at Boot first";
    case SSH_KEYS_MISSING: return "Key no longer present";
    default: return "Key storage unavailable; check state";
    }
}
