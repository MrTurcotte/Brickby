/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICK_TRANSACTION_H
#define BRICK_TRANSACTION_H
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define RECORD "trial-state"
#define LEGACY_LIMIT 256
#define LIMIT 512
#define MAXGEN 999999999U
struct trial_identity {
    char version[129];
    char payload[65];
    char image[65];
};

struct state {
    unsigned gen;
    char good, trial;
    char phase[16], result[16], id[65];
    struct trial_identity expected;
};

static int slot(char c) { return c == 'A' || c == 'B'; }
static int eq(const char *a, const char *b) { return strcmp(a,b)==0; }
static int valid_id(const char *s) {
    size_t n = strlen(s);
    if (!n || n > 64 || eq(s,"-")) return 0;
    for (; *s; s++) if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
        (*s >= '0' && *s <= '9') || *s == '.' || *s == '_' || *s == '-')) return 0;
    return 1;
}
static int valid_hex(const char *text, size_t length)
{
    return strlen(text) == length &&
        strspn(text, "0123456789abcdef") == length;
}

static int valid_identity(const struct trial_identity *identity)
{
    static const char alnum[] =
        "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    const char *version = identity->version;
    size_t length = strnlen(version, sizeof identity->version);
    if (!length || length >= sizeof identity->version || !strchr(alnum, version[0]) ||
        length != strspn(version, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.+_-"))
        return 0;
    return strnlen(identity->payload, sizeof identity->payload) == 64 &&
        strnlen(identity->image, sizeof identity->image) == 64 &&
        valid_hex(identity->payload, 64) && valid_hex(identity->image, 64);
}

static int has_identity(const struct state *s)
{
    return s->expected.version[0] || s->expected.payload[0] || s->expected.image[0];
}

static int valid(const struct state *s) {
    if (!s->gen || s->gen > MAXGEN || !slot(s->good)) return 0;
    if (has_identity(s) && !valid_identity(&s->expected)) return 0;
    if (eq(s->phase,"stable")) {
        if (s->trial != '-' || has_identity(s)) return 0;
        if (eq(s->result,"none")) return eq(s->id,"-");
        return (eq(s->result,"success") || eq(s->result,"incomplete")) && valid_id(s->id);
    }
    return (eq(s->phase,"ready") || eq(s->phase,"attempted")) &&
        slot(s->trial) && s->trial != s->good && eq(s->result,"pending") && valid_id(s->id);
}
static int encode(const struct state *s, char *buf, size_t cap) {
    if (!valid(s)) return -1;
    int n = snprintf(buf,cap,"BBAB%c\n%09u\n%c\n%c\n%s\n%s\n%s\n",
        has_identity(s)?'2':'1',s->gen,s->good,s->trial,s->phase,s->result,s->id);
    if (n <= 0 || (size_t)n >= cap) return -1;
    if (has_identity(s)) {
        int extra = snprintf(buf+n,cap-(size_t)n,"%s\n%s\n%s\n",
            s->expected.version,s->expected.payload,s->expected.image);
        if (extra <= 0 || (size_t)extra >= cap-(size_t)n) return -1;
        n += extra;
    }
    return n;
}

/* Parse a bounded copy and require byte-for-byte canonical serialization. */
static int decode(const char *buf, size_t len, struct state *s)
{
    char input[LIMIT], canonical[LIMIT], format;
    int used = 0;
    if (!len || len >= LIMIT || memchr(buf,0,len)) return 0;
    memcpy(input,buf,len);
    input[len] = 0;
    memset(s,0,sizeof *s);
    if (sscanf(input,"BBAB%c\n%9u\n%c\n%c\n%15s\n%15s\n%64s\n%n",
        &format,&s->gen,&s->good,&s->trial,s->phase,s->result,s->id,&used) != 7 || !used)
        return 0;
    if (format == '2') {
        int extra = 0;
        if (sscanf(input+used,"%128s\n%64s\n%64s\n%n",
            s->expected.version,s->expected.payload,s->expected.image,&extra) != 3 || !extra)
            return 0;
        used += extra;
    } else if (format != '1') return 0;
    if (used != (int)len) return 0;
    int n = encode(s,canonical,sizeof canonical);
    return n == (int)len && memcmp(buf,canonical,len)==0;
}

/* Integrated prototype record. Missing is distinct from unreadable/invalid.
 * No fatal exit from PID 1. The directory itself is the flock lock. */
#define INTEGRATED "ab08-integrated"
static int load_record(int dir, const char *name, struct state *s)
{
    char buf[LIMIT]; struct stat st; size_t off=0;
    int fd=openat(dir,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0) return errno==ENOENT?0:-1;
    if(fstat(fd,&st)<0 || !S_ISREG(st.st_mode) || st.st_size<=0 || st.st_size>=LIMIT) goto bad;
    while(off<sizeof buf) {
        ssize_t n=read(fd,buf+off,sizeof buf-off);
        if(n<0 && errno==EINTR) continue;
        if(n<0) goto bad;
        if(!n) break;
        off+=(size_t)n;
    }
    if(close(fd)<0) return -1;
    if(off>=sizeof buf || off!=(size_t)st.st_size) return -1;
    buf[off]=0; /* off == st_size < LIMIT */
    return decode(buf,off,s)?1:-1;
bad:
    close(fd); return -1;
}
enum store_result { STORE_NOT_PUBLISHED = -1, STORE_DURABILITY_UNKNOWN = -2, STORE_DURABLE = 0 };

static enum store_result publish_record(int dir,const char *name,const char *buf,size_t n)
{
    char tmp[96]; size_t off=0;
    int fd,ok=1;
    /* A stale temp from an interrupted previous boot must not block writes.
     * Never touch the authoritative record until the new file is synced. */
    if(eq(name,RECORD)) snprintf(tmp,sizeof tmp,".%s.new.%ld",name,(long)getpid());
    else snprintf(tmp,sizeof tmp,".%s.new",name);
    if(unlinkat(dir,tmp,0)<0 && errno!=ENOENT) return STORE_NOT_PUBLISHED;
    fd=openat(dir,tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(fd<0) return STORE_NOT_PUBLISHED;
    while(off<(size_t)n) {
        ssize_t k=write(fd,buf+off,(size_t)n-off);
        if(k<0 && errno==EINTR) continue;
        if(k<=0) {ok=0; break;}
        off+=(size_t)k;
    }
    if(ok && fsync(fd)<0) ok=0;
    if(close(fd)<0) ok=0;
    if(!ok || renameat(dir,tmp,dir,name)<0) {unlinkat(dir,tmp,0); return STORE_NOT_PUBLISHED;}
    return fsync(dir)<0 ? STORE_DURABILITY_UNKNOWN : STORE_DURABLE;
}

static int transition(struct state *s,const char *cmd,char target,const char *id)
{
    if(s->gen>=MAXGEN) return -1;
    if(eq(cmd,"stage") && eq(s->phase,"stable") && eq(s->result,"none") && slot(target) && target!=s->good && valid_id(id)) {
        s->trial=target; strcpy(s->phase,"ready"); strcpy(s->result,"pending"); strcpy(s->id,id);
    } else if(eq(cmd,"attempt") && eq(s->phase,"ready")) {
        strcpy(s->phase,"attempted");
    } else if(eq(cmd,"recover") && (eq(s->phase,"attempted") || (eq(s->phase,"ready") && !has_identity(s)))) {
        s->trial='-'; strcpy(s->phase,"stable"); strcpy(s->result,"incomplete");
    } else if(eq(cmd,"confirm") && eq(s->phase,"attempted")) {
        s->good=s->trial; s->trial='-'; strcpy(s->phase,"stable"); strcpy(s->result,"success");
    } else if(eq(cmd,"ack") && eq(s->phase,"stable") && (eq(s->result,"success")||eq(s->result,"incomplete"))) {
        strcpy(s->result,"none"); strcpy(s->id,"-");
    } else return -1;
    if (eq(s->phase,"stable")) memset(&s->expected,0,sizeof s->expected);
    s->gen++; return valid(s)?0:-1;
}
static inline int load(int dir, struct state *s)
{
    return load_record(dir,RECORD,s);
}

static inline enum store_result store(int dir,const struct state *s)
{
    char buf[LIMIT];
    int n=encode(s,buf,sizeof buf);
    return n<0 ? STORE_NOT_PUBLISHED : publish_record(dir,RECORD,buf,(size_t)n);
}

static inline int verified_stage(struct state *s,char target,const char *id,
                          const struct trial_identity *identity)
{
    if(!valid_identity(identity) || transition(s,"stage",target,id)<0) return -1;
    s->expected=*identity;
    return 0;
}
#endif
