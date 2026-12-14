/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "activity_lock.h"
#include "atomic.h"
#include "../tools/tortos-update/sha256.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

void al_input_reset(al_input *in) { memset(in, 0, sizeof *in); }
bool al_input_feed(al_input *in, uint32_t down)
{
    if (!down) { in->ready = true; return false; }
    if (!in->ready) return false;
    in->ready = false;
    if ((down & (down - 1)) || down >= (1u << AL_BUTTONS)) return false;
    if (in->len >= AL_MAX) { in->overflow = true; return false; }
    unsigned b = 0;
    while ((down >> b) != 1u) b++;
    in->keys[in->len++] = (uint8_t)b;
    return true;
}
bool al_sequence_valid(const al_input *in)
{
    if (!in || in->overflow || in->len < AL_MIN || in->len > AL_MAX) return false;
    for (size_t i = 0; i < in->len; i++) if (in->keys[i] >= AL_BUTTONS) return false;
    return true;
}
bool al_sequence_equal(const al_input *a, const al_input *b)
{
    return al_sequence_valid(a) && al_sequence_valid(b) && a->len == b->len &&
           !memcmp(a->keys, b->keys, a->len);
}
static bool field(const char *s, size_t max, bool nonempty)
{
    if (!s) return false;
    size_t n = strnlen(s, max);
    if (n == max || (nonempty && !n)) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 32 || s[i] == 127) return false;
    return true;
}
static bool record_valid(const al_record *r)
{
    return r && r->muse_ms <= UINT64_C(31536000000) &&
           field(r->target, sizeof r->target, true) &&
           r->background_ms <= UINT64_C(31536000000) &&
           field(r->background_track, sizeof r->background_track, false) &&
           (r->background_track[0] || !r->background_ms) &&
           ((r->kind == AL_GAME && !r->muse_ms && !r->muse_wait &&
             field(r->tag, sizeof r->tag, true)) ||
            (r->kind == AL_MUSE && !r->tag[0] && !r->background_track[0]));
}
bool al_muse_position(al_record *r, const char *track, uint64_t ms, bool wait)
{
    if (!r || r->kind != AL_MUSE || !field(track, sizeof r->target, true) ||
        ms > UINT64_C(31536000000)) return false;
    memmove(r->target, track, strlen(track)+1);
    r->muse_ms=ms; r->muse_wait=wait;
    return true;
}
bool al_game_background(al_record *r, const char *track, uint64_t ms)
{
    if (!r || r->kind != AL_GAME || !field(track, sizeof r->background_track, false) ||
        ms > UINT64_C(31536000000) || (!*track && ms)) return false;
    memmove(r->background_track, track, strlen(track)+1);
    r->background_ms=ms;
    return true;
}
static void hash(const al_record *r, const al_input *in, uint8_t out[32])
{
    sha256 h;
    uint8_t len = (uint8_t)in->len;
    static const char domain[] = "Brickby Activity Lock v1";
    sha256_start(&h);
    sha256_add(&h, domain, sizeof domain);
    sha256_add(&h, r->salt, sizeof r->salt);
    sha256_add(&h, &len, 1);
    sha256_add(&h, in->keys, in->len);
    sha256_finish(&h, out, NULL);
}
bool al_create(al_record *out, al_kind kind, const char *tag, const char *target,
               bool ssh_runtime, bool ssh_boot, const al_input *first, const al_input *second)
{
    al_record r = { .kind = kind, .ssh_runtime = ssh_runtime, .ssh_boot = ssh_boot };
    if (!out || !al_sequence_equal(first, second) || !field(tag, sizeof r.tag, kind == AL_GAME) ||
        !field(target, sizeof r.target, true)) return false;
    strcpy(r.tag, tag); strcpy(r.target, target);
    if (!record_valid(&r)) return false;
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    size_t n = 0;
    while (n < sizeof r.salt) {
        ssize_t got = read(fd, r.salt + n, sizeof r.salt - n);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) { close(fd); return false; }
        n += (size_t)got;
    }
    close(fd);
    hash(&r, first, r.digest);
    *out = r;
    return true;
}
bool al_matches(const al_record *r, const al_input *in)
{
    if (!record_valid(r) || !al_sequence_valid(in)) return false;
    uint8_t got[32]; unsigned diff = 0;
    hash(r, in, got);
    for (size_t i = 0; i < sizeof got; i++) diff |= got[i] ^ r->digest[i];
    return diff == 0;
}
static bool line(FILE *f, char *out, size_t cap)
{
    size_t n = 0; int c;
    while ((c = fgetc(f)) != EOF && c != '\n') {
        if (c < 32 || c == 127 || n + 1 >= cap) return false;
        out[n++] = (char)c;
    }
    out[n] = 0;
    return c == '\n';
}
static int nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
static bool unhex(const char *s, uint8_t *out, size_t n)
{
    if (strlen(s) != n * 2) return false;
    for (size_t i = 0; i < n; i++) {
        int a = nibble(s[i*2]), b = nibble(s[i*2+1]);
        if (a < 0 || b < 0) return false;
        out[i] = (uint8_t)(a*16 + b);
    }
    return true;
}
al_result al_read(const char *path, al_record *out)
{
    if (!path || !out) return AL_IO;
    memset(out, 0, sizeof *out);
    FILE *f = fopen(path, "r");
    if (!f) return errno == ENOENT ? AL_ABSENT : AL_IO;
    al_record r = {0};
    char version[32], kind[8], flags[4], salt[33], digest[65];
    bool ok = line(f, version, sizeof version) &&
              (!strcmp(version,"BRICKBY-ACTIVITY-1") || !strcmp(version,"BRICKBY-ACTIVITY-2") ||
               !strcmp(version,"BRICKBY-ACTIVITY-3")) &&
              line(f, kind, sizeof kind) && (!strcmp(kind,"game") || !strcmp(kind,"muse")) &&
              line(f, flags, sizeof flags) && strlen(flags) == 2 &&
              (flags[0]=='0'||flags[0]=='1') && (flags[1]=='0'||flags[1]=='1') &&
              line(f, r.tag, sizeof r.tag) && line(f, r.target, sizeof r.target) &&
              line(f, salt, sizeof salt) && unhex(salt,r.salt,sizeof r.salt) &&
              line(f, digest, sizeof digest) && unhex(digest,r.digest,sizeof r.digest);
    if (ok && strcmp(version,"BRICKBY-ACTIVITY-1")) {
        char ms[24], wait[4];
        ok=line(f,ms,sizeof ms) && *ms && line(f,wait,sizeof wait) &&
           (!strcmp(wait,"0") || !strcmp(wait,"1"));
        for (size_t i=0;ok && ms[i];i++) {
            if (ms[i]<'0' || ms[i]>'9' || r.muse_ms>UINT64_C(3153600000)) ok=false;
            else r.muse_ms=r.muse_ms*10+(unsigned)(ms[i]-'0');
        }
        if (ok) r.muse_wait=wait[0]=='1';
    }
    if (ok && !strcmp(version,"BRICKBY-ACTIVITY-3")) {
        char ms[24];
        ok=line(f,r.background_track,sizeof r.background_track) && *r.background_track &&
           line(f,ms,sizeof ms) && *ms;
        for (size_t i=0;ok && ms[i];i++) {
            if (ms[i]<'0' || ms[i]>'9' || r.background_ms>UINT64_C(3153600000)) ok=false;
            else r.background_ms=r.background_ms*10+(unsigned)(ms[i]-'0');
        }
    }
    if (ok) ok=fgetc(f)==EOF;
    bool io = ferror(f);
    fclose(f);
    if (io) return AL_IO;
    if (!ok) return AL_INVALID;
    r.kind = !strcmp(kind,"game") ? AL_GAME : AL_MUSE;
    r.ssh_runtime = flags[0]=='1'; r.ssh_boot = flags[1]=='1';
    if (!record_valid(&r)) return AL_INVALID;
    *out = r;
    return AL_VALID;
}
static bool hexline(FILE *f, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) if (fprintf(f,"%02x",(unsigned)p[i]) != 2) return false;
    return fputc('\n',f) != EOF;
}
bool al_write(const char *path, const al_record *r)
{
    /* atomic.c uses a 1024-byte temporary path including .new */
    if (!path || !*path || strlen(path) > 1019 || !record_valid(r)) return false;
    FILE *f = atomic_open(path,0600);
    if (!f) return false;
    if (fprintf(f,"BRICKBY-ACTIVITY-%d\n%s\n%d%d\n%s\n%s\n",
                r->background_track[0]?3:2,r->kind==AL_GAME?"game":"muse",
                r->ssh_runtime,r->ssh_boot,r->tag,r->target)<0 ||
        !hexline(f,r->salt,sizeof r->salt) || !hexline(f,r->digest,sizeof r->digest) ||
        fprintf(f,"%" PRIu64 "\n%d\n",r->muse_ms,r->muse_wait)<0 ||
        (r->background_track[0] && fprintf(f,"%s\n%" PRIu64 "\n",
                   r->background_track,r->background_ms)<0)) {
        atomic_abort(f,path); return false;
    }
    return atomic_commit(f,path);
}
bool al_clear(const char *path)
{
    return path && *path && (unlink(path)==0 || errno==ENOENT);
}
