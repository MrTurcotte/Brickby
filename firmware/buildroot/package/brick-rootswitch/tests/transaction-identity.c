/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main rootswitch_main
#include "../src/rootswitch.c"
#undef main
#include <assert.h>

#define PAYLOAD "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define IMAGE "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"
#define NONCE "123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0"
#define BOOT "01234567-89ab-cdef-0123-456789abcdef"
static const char stable[] = "BBAB1\n000000001\nA\n-\nstable\nnone\n-\n";
static const char legacy_attempt[] = "BBAB1\n000000003\nA\nB\nattempted\npending\nupdate\n";
static const char attempted[] =
    "BBAB2\n000000003\nA\nB\nattempted\npending\nupdate\n2.2.0-test\n" PAYLOAD "\n" IMAGE "\n";
static const char ready[] =
    "BBAB2\n000000002\nA\nB\nready\npending\nupdate\n2.2.0-test\n" PAYLOAD "\n" IMAGE "\n";

enum fault { NO_FAULT, TEMP_SYNC, RENAME, DIRECTORY_SYNC };
static enum fault fault;
int __real_fsync(int fd);
int __real_renameat(int old_dir,const char *old,int new_dir,const char *new);
int __wrap_fsync(int fd)
{
    struct stat st;
    assert(fstat(fd,&st)==0);
    if ((fault==TEMP_SYNC && S_ISREG(st.st_mode)) ||
        (fault==DIRECTORY_SYNC && S_ISDIR(st.st_mode))) {
        errno=EIO;
        return -1;
    }
    return __real_fsync(fd);
}
int __wrap_renameat(int old_dir,const char *old,int new_dir,const char *new)
{
    if (fault==RENAME) { errno=EIO; return -1; }
    return __real_renameat(old_dir,old,new_dir,new);
}

static void records(void)
{
    struct state s;
    char out[LIMIT], bad[LIMIT];
    assert(decode(stable,sizeof stable-1,&s));
    assert(s.gen==1 && !has_identity(&s));
    assert(decode(legacy_attempt,sizeof legacy_attempt-1,&s));
    assert(transition(&s,"recover",0,"")==0);
    assert(s.gen==4 && s.good=='A' && eq(s.result,"incomplete"));
    assert(decode(ready,sizeof ready-1,&s));
    assert(transition(&s,"attempt",0,"")==0);
    assert(encode(&s,out,sizeof out)==sizeof attempted-1 && eq(out,attempted));
    assert(decode(attempted,sizeof attempted-1,&s));
    assert(s.gen==3 && has_identity(&s));
    assert(transition(&s,"recover",0,"")==0);
    assert(s.gen==4 && s.good=='A' && !has_identity(&s));
    assert(encode(&s,out,sizeof out)>0 && !strncmp(out,"BBAB1\n",6));

    for (size_t len=0; len<sizeof attempted-1; len++)
        assert(!decode(attempted,len,&s));
    assert(!decode(attempted,sizeof attempted,&s));
    memset(bad,'x',sizeof bad);
    assert(!decode(bad,sizeof bad,&s));
    strcpy(bad,attempted);
    bad[4]='3';
    assert(!decode(bad,strlen(bad),&s));
    strcpy(bad,attempted);
    bad[6]=' ';
    assert(!decode(bad,strlen(bad),&s));
    strcpy(bad,attempted);
    strstr(bad,PAYLOAD)[0]='G';
    assert(!decode(bad,strlen(bad),&s));
    strcpy(bad,attempted);
    strstr(bad,"2.2.0")[0]='-';
    assert(!decode(bad,strlen(bad),&s));
    assert(decode(attempted,sizeof attempted-1,&s));
    s.expected.image[0]=0;
    assert(encode(&s,out,sizeof out)<0);
}

static void health(void)
{
    struct health_challenge challenge={0}, old={0};
    struct state s, changed;
    char response[HEALTH_FRAME_LIMIT], bad[HEALTH_FRAME_LIMIT];
    const uint64_t armed=100, issued=200, instance=17;
    assert(decode(legacy_attempt,sizeof legacy_attempt-1,&s));
    assert(!health_begin(&old,&s,BOOT,NONCE,armed,issued,instance));
    assert(decode(attempted,sizeof attempted-1,&s));
    assert(!health_begin(&old,&s,"bad-boot",NONCE,armed,issued,instance));
    assert(!health_begin(&old,&s,BOOT,NONCE,armed,armed+HEALTH_WINDOW_NS,instance));
    assert(health_begin(&challenge,&s,BOOT,NONCE,armed,issued,instance));
    assert(!health_begin(&challenge,&s,BOOT,NONCE,armed,issued,instance));
    int length=health_frame(&challenge,1,response,sizeof response);
    assert(length>0 && !strncmp(response,"BBH1R\t",6));
    assert(health_frame(&challenge,0,bad,sizeof bad)==length && bad[4]=='C');
    assert(!health_accept(&challenge,&s,BOOT,issued,instance,bad,length));
    assert(!health_accept(&challenge,&s,BOOT,issued,instance,response,length-1));
    assert(!health_accept(&challenge,&s,BOOT,issued,instance,response,sizeof response));
    memcpy(bad,response,(size_t)length);
    bad[8]=0;
    assert(!health_accept(&challenge,&s,BOOT,issued,instance,bad,length));
    memcpy(bad,response,(size_t)length);
    bad[length-2]='f';
    assert(!health_accept(&challenge,&s,BOOT,issued,instance,bad,length));
    assert(!health_accept(&challenge,&s,BOOT,issued,instance+1,response,length));
    assert(!health_accept(&challenge,&s,"another-boot",issued,instance,response,length));
    assert(!health_accept(&challenge,&s,BOOT,issued-1,instance,response,length));
    assert(!health_accept(&challenge,&s,BOOT,armed+HEALTH_WINDOW_NS,instance,response,length));
    for (int mismatch=0; mismatch<6; mismatch++) {
        changed=s;
        switch (mismatch) {
        case 0: changed.gen++; break;
        case 1: changed.good='B'; changed.trial='A'; break;
        case 2: strcpy(changed.id,"another-update"); break;
        case 3: changed.expected.payload[0]='f'; break;
        case 4: changed.expected.image[0]='f'; break;
        case 5: strcpy(changed.expected.version,"2.2.0-other"); break;
        }
        assert(!health_accept(&challenge,&changed,BOOT,issued,instance,response,length));
    }
    assert(health_accept(&challenge,&s,BOOT,issued,instance,response,length));
    assert(!health_accept(&challenge,&s,BOOT,issued,instance,response,length));
    assert(health_frame(&challenge,1,bad,sizeof bad)<0);
}

static void maximum_identity(void)
{
    static const char id[] =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    static const char version[] =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    static const char confirmed_prefix[] = "BBAB1\n000000004\nB\n-\nstable\nsuccess\n";
    struct state s, decoded;
    struct health_challenge challenge={0};
    char canonical[LIMIT], record[LIMIT], roundtrip[LIMIT];
    char request[HEALTH_FRAME_LIMIT], response[HEALTH_FRAME_LIMIT];

    assert(sizeof id-1==64 && sizeof version-1==128);
    assert(decode(attempted,sizeof attempted-1,&s));
    memcpy(s.id,id,sizeof id);
    memcpy(s.expected.version,version,sizeof version);
    assert(snprintf(canonical,sizeof canonical,
        "BBAB2\n000000003\nA\nB\nattempted\npending\n%s\n%s\n" PAYLOAD "\n" IMAGE "\n",
        id,version)==362);
    assert(encode(&s,record,sizeof record)==362 && eq(record,canonical));
    assert(decode(record,362,&decoded));
    assert(eq(decoded.id,id) && eq(decoded.expected.version,version));
    assert(encode(&decoded,roundtrip,sizeof roundtrip)==362 && eq(record,roundtrip));

    assert(health_begin(&challenge,&decoded,BOOT,NONCE,100,200,17));
    assert(health_frame(&challenge,0,request,sizeof request)==252 && strlen(request)==252);
    assert(health_frame(&challenge,1,response,sizeof response)==252 && strlen(response)==252);
    assert(request[4]=='C' && response[4]=='R' && eq(request+5,response+5));
    assert(health_accept(&challenge,&decoded,BOOT,200,17,response,252));

    assert(transition(&decoded,"confirm",0,"")==0);
    assert(decoded.gen==s.gen+1 && decoded.good==s.trial && decoded.trial=='-');
    assert(eq(decoded.phase,"stable") && eq(decoded.result,"success") && eq(decoded.id,id));
    const struct trial_identity empty={0};
    assert(!memcmp(&decoded.expected,&empty,sizeof empty));
    int length=snprintf(canonical,sizeof canonical,"%s%s\n",confirmed_prefix,id);
    assert(length>0 && encode(&decoded,record,sizeof record)==length && eq(record,canonical));
    assert(decode(record,(size_t)length,&s) && !has_identity(&s));
}

static void health_deadline(void)
{
    struct health_challenge timely={0}, expired={0};
    struct state s;
    char response[HEALTH_FRAME_LIMIT];
    const uint64_t armed=100, issued=200, deadline=armed+HEALTH_WINDOW_NS;
    assert(decode(attempted,sizeof attempted-1,&s));
    assert(health_begin(&timely,&s,BOOT,NONCE,armed,issued,17));
    int length=health_frame(&timely,1,response,sizeof response);
    assert(length>0);
    assert(!health_accept(&timely,&s,BOOT,deadline-1,17,response,(size_t)length-1));
    assert(!timely.used);
    assert(health_accept(&timely,&s,BOOT,deadline-1,17,response,(size_t)length));
    assert(!health_accept(&timely,&s,BOOT,deadline-1,17,response,(size_t)length));

    assert(health_begin(&expired,&s,BOOT,PAYLOAD,armed,issued,18));
    length=health_frame(&expired,1,response,sizeof response);
    assert(length>0);
    assert(!health_accept(&expired,&s,BOOT,deadline,18,response,(size_t)length));
    assert(!expired.used);
}

static void publication(void)
{
    char tmp[]="/tmp/brick-trial-state.XXXXXX";
    assert(mkdtemp(tmp));
    int dir=open(tmp,O_DIRECTORY|O_RDONLY|O_CLOEXEC);
    assert(dir>=0);
    struct state initial, pending, observed, future;
    assert(decode(stable,sizeof stable-1,&initial));
    assert(decode(legacy_attempt,sizeof legacy_attempt-1,&pending));
    assert(store(dir,&initial)==STORE_DURABLE);
    assert(decode(attempted,sizeof attempted-1,&future));

    for (fault=TEMP_SYNC; fault<=RENAME; fault++) {
        assert(store(dir,&pending)==STORE_NOT_PUBLISHED);
        assert(load(dir,&observed)==1 && observed.gen==1);
    }
    fault=DIRECTORY_SYNC;
    assert(store(dir,&pending)==STORE_DURABILITY_UNKNOWN);
    assert(load(dir,&observed)==1 && observed.gen==3);
    fault=NO_FAULT;

    assert(store(dir,&future)==STORE_DURABLE);
    assert(load(dir,&observed)==1 && has_identity(&observed));
    assert(unlinkat(dir,RECORD,0)==0 && close(dir)==0 && rmdir(tmp)==0);
}

int main(void)
{
    records();
    health();
    maximum_identity();
    health_deadline();
    publication();
    puts("PASS: trial identity, health framing/replay, and publication boundaries");
}
