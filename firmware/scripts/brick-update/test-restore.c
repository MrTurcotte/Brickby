/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "install.h"
#include "transaction.h"
#include <assert.h>
#include <openssl/pem.h>
#include <sys/file.h>
#include <sys/wait.h>

static int directory;
static char active='B';
static int restoring;
static int reading;
static unsigned reports;
static unsigned reads;
static char version[129];
static const char *fault;

static const char *slotfile(char id) {return id=='A'?"slot-A":"slot-B";}

int __real_renameat(int,const char *,int,const char *);
int __wrap_renameat(int dir,const char *old,int other,const char *name)
{
    if(fault && eq(name,RECORD) && eq(fault,"restore-unpublished")) {errno=EIO; return -1;}
    int result=__real_renameat(dir,old,other,name);
    if(result==0 && fault && eq(name,"signed-A") && eq(fault,"metadata-cut"))
        _exit(75);
    return result;
}

static int authorized(void *context,int dir,char good,char target)
{
    (void)context;
    return dir==directory && active==good && active!=target;
}

static int open_write(void *context,char id)
{
    (void)context;
    assert(!restoring && id!=active);
    return openat(directory,slotfile(id),O_RDWR|O_CLOEXEC);
}

static int open_previous(void *context,char id)
{
    (void)context;
    assert(restoring && id!=active);
    return openat(directory,slotfile(id),O_RDONLY|O_CLOEXEC);
}

static int open_active(void *context,char id)
{
    (void)context;
    assert(id==active);
    return openat(directory,slotfile(id),O_RDONLY|O_CLOEXEC);
}

static int identity(void *context,int fd,char id)
{
    (void)context;
    struct stat st, expected;
    if(restoring) assert((fcntl(fd,F_GETFL)&O_ACCMODE)==O_RDONLY);
    return fstat(fd,&st)==0 && fstatat(directory,slotfile(id),&expected,0)==0 &&
        st.st_ino==expected.st_ino && st.st_dev==expected.st_dev &&
        st.st_size==BBUP_SLOT_BYTES;
}

static ssize_t raw_write(void *context,int fd,const void *data,size_t bytes)
{
    (void)context;
    assert(!restoring);
    return write(fd,data,bytes);
}

static ssize_t raw_read(void *context,int fd,void *data,size_t bytes)
{
    (void)context;
    reads++;
    return read(fd,data,bytes);
}

static int flush(void *context,int fd)
{
    (void)context;
    assert(!restoring);
    return fsync(fd);
}

static int cancelled(void *context) { (void)context; return 0; }
static void progress(void *context,const char *phase,uint64_t bytes)
{
    (void)context;
    (void)bytes;
    if(eq(phase,"restore-eligible")) reports++;
    if(eq(phase,"readback")) reading++;
}
static void report_version(void *context,const char *value)
{
    (void)context;
    strcpy(version,value);
}

static EVP_PKEY *key(const char *path)
{
    FILE *file=fopen(path,"r");
    assert(file);
    EVP_PKEY *result=PEM_read_PUBKEY(file,NULL,NULL,NULL);
    assert(fclose(file)==0 && result);
    return result;
}

static void trial(const struct bbup_policy *policy,int gate,const struct install_ops *ops,int success)
{
    struct state state;
    assert(flock(directory,LOCK_EX)==0);
    assert(load(directory,&state)==1 && eq(state.phase,"ready") && state.good==active);
    char target=state.trial;
    assert(transition(&state,"attempt",0,"")==0);
    assert(transition(&state,success?"confirm":"recover",0,"")==0);
    if(success) active=target;
    assert(store(directory,&state)==STORE_DURABLE);
    assert(flock(directory,LOCK_UN)==0);
    assert(!brick_acknowledge(policy,gate,directory,ops));
}

static void edit(const char *file,off_t offset)
{
    int fd=openat(directory,file,O_RDWR|O_CLOEXEC|O_NOFOLLOW);
    unsigned char byte;
    assert(fd>=0 && pread(fd,&byte,1,offset)==1);
    byte^=1;
    assert(pwrite(fd,&byte,1,offset)==1 && close(fd)==0);
}

static int seed_sink(void *context,const void *data,size_t bytes)
{
    int fd=*(int *)context;
    return write(fd,data,bytes)!=(ssize_t)bytes;
}

static void factory_seed(const char *path,int dir)
{
    int source=open(path,O_DIRECTORY|O_CLOEXEC);
    assert(source>=0);
    for(size_t i=0;i<2;i++) {
        const char *name=i?"signed-A":"inventory-A";
        char data[4171];
        int fd=openat(source,name,O_RDONLY|O_CLOEXEC);
        assert(fd>=0);
        ssize_t size=read(fd,data,sizeof data);
        assert(size>0 && size<(ssize_t)sizeof data && close(fd)==0);
        assert(publish_record(dir,name,data,(size_t)size)==STORE_DURABLE);
    }
    close(source);
    struct state receipt;
    assert(load_record(dir,"inventory-A",&receipt)==1 && receipt.gen==1 &&
           receipt.good=='B' && receipt.trial=='A' && eq(receipt.phase,"attempted") &&
           eq(receipt.result,"pending") && has_identity(&receipt));
}

int main(int argc,char **argv)
{
    assert(argc==9 || argc==10);
    const char *test=argv[1];
    directory=open(argv[2],O_DIRECTORY|O_CLOEXEC);
    int gate=open(argv[3],O_DIRECTORY|O_CLOEXEC);
    int older=open(argv[4],O_RDONLY|O_CLOEXEC);
    int newer=open(argv[5],O_RDONLY|O_CLOEXEC);
    EVP_PKEY *trusted=key(argv[6]), *untrusted=key(argv[7]);
    struct bbup_policy policy={"dev",trusted,"brick",argv[8],"shared-v1",BBUP_COMPRESSED_CAP};
    const struct install_ops ops={NULL,authorized,open_write,open_previous,open_active,identity,
                                  raw_write,raw_read,flush,cancelled,progress,report_version};
    assert(directory>=0 && gate>=0 && older>=0 && newer>=0);
    int marker=openat(gate,"armed",O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    assert(marker>=0 && close(marker)==0);
    for(char id='A';id<='B';id++) {
        int fd=openat(directory,slotfile(id),O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC,0600);
        assert(fd>=0 && ftruncate(fd,BBUP_SLOT_BYTES)==0 && close(fd)==0);
    }
    struct state original={.gen=1,.good='B',.trial='-',.phase="stable",.result="none",.id="-"};
    assert(store(directory,&original)==STORE_DURABLE);
    if(eq(test,"factory")) {
        assert(argc==10);
        policy.hardware="brick-ab-v1";
        struct bbup_verified *verified=NULL;
        assert(!bbup_prepare(older,&policy,&verified));
        int fd=openat(directory,"slot-A",O_RDWR|O_CLOEXEC);
        assert(fd>=0 && !bbup_replay(verified,seed_sink,&fd) && close(fd)==0);
        bbup_close(verified);
        original.good=active='A';
        assert(store(directory,&original)==STORE_DURABLE);
        factory_seed(argv[9],directory);
        assert(!brick_install(newer,&policy,gate,directory,&ops,1));
        trial(&policy,gate,&ops,1);
        assert(active=='B' && load(directory,&original)==1 && original.gen==5 &&
               eq(original.result,"none"));
        restoring=1;
        assert(!brick_restore(&policy,gate,directory,&ops,0) && eq(version,"2.1.0"));
        trial(&policy,gate,&ops,1);
        assert(active=='A' && load(directory,&original)==1 && original.gen==9 &&
               eq(original.result,"none"));
        goto done;
    }
    if(eq(test,"metadata-cut")) {
        pid_t pid=fork();
        assert(pid>=0);
        if(!pid) {
            fault=test;
            brick_install(older,&policy,gate,directory,&ops,0);
            _exit(76);
        }
        int status;
        assert(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==75);
        assert(flock(directory,LOCK_UN)==0 && flock(gate,LOCK_UN)==0);
        restoring=1;
        assert(eq(brick_restore(&policy,gate,directory,&ops,0),"restore-not-confirmed"));
        goto done;
    }

    assert(!brick_install(older,&policy,gate,directory,&ops,0));
    trial(&policy,gate,&ops,1);
    struct bbup_verified *verified=NULL;
    assert(!bbup_prepare(older,&policy,&verified));
    const struct bbup_envelope *envelope=bbup_envelope(verified);
    unsigned char stored[10+BBUP_SIGNATURE_BYTES+BBUP_MANIFEST_MAX];
    int metadata=openat(directory,"signed-A",O_RDONLY|O_CLOEXEC);
    assert(metadata>=0 && read(metadata,stored,sizeof stored)==
           (ssize_t)(10+BBUP_SIGNATURE_BYTES+envelope->length));
    assert(close(metadata)==0 && !memcmp(stored,"BBMETA1\nA\n",10) &&
           !memcmp(stored+10,envelope->signature,BBUP_SIGNATURE_BYTES) &&
           !memcmp(stored+10+BBUP_SIGNATURE_BYTES,envelope->manifest,envelope->length));
    bbup_close(verified);
    assert(!brick_install(newer,&policy,gate,directory,&ops,1));
    trial(&policy,gate,&ops,1);
    assert(active=='B');
    if(eq(test,"repeat")) {
        static const char *files[]={"signed-A","signed-B","inventory-A","inventory-B"};
        size_t bytes=0;
        for(size_t i=0;i<sizeof files/sizeof files[0];i++) {
            struct stat st;
            assert(fstatat(directory,files[i],&st,0)==0);
            bytes+=(size_t)st.st_size;
        }
        printf("fixture signed inventory: %zu logical bytes\n",bytes);
    }
    assert(load(directory,&original)==1);
    /* Same signed old release is rejected as a normal update. */
    assert(eq(brick_install(older,&policy,gate,directory,&ops,2),"release-order"));
    assert(eq(brick_install(older,&policy,gate,directory,&ops,0),"release-order"));
    restoring=1;
    assert(close(older)==0 && close(newer)==0);
    older=newer=-1;
    int lock=-1;
    if(eq(test,"busy")) {
        lock=openat(directory,".",O_DIRECTORY|O_CLOEXEC);
        assert(lock>=0 && flock(lock,LOCK_EX|LOCK_NB)==0);
    }
    if(eq(test,"missing")) assert(unlinkat(directory,"signed-A",0)==0);
    if(eq(test,"modified-manifest")) edit("signed-A",74);
    if(eq(test,"bad-signature")) edit("signed-A",10);
    if(eq(test,"wrong-slot-metadata")) edit("signed-A",8);
    if(eq(test,"identity-mismatch")) {
        int fd=openat(directory,"signed-B",O_RDONLY|O_CLOEXEC);
        assert(fd>=0);
        ssize_t n=read(fd,stored,sizeof stored);
        assert(n>74 && close(fd)==0);
        stored[8]='A';
        assert(publish_record(directory,"signed-A",(const char *)stored,(size_t)n)==STORE_DURABLE);
    }
    if(eq(test,"untrusted")) policy.key=untrusted;
    if(eq(test,"wrong-key-id")) policy.key_id="other";
    if(eq(test,"incompatible-state")) policy.state_compat="other";
    if(eq(test,"incompatible-hardware")) policy.hardware="other";
    if(eq(test,"incompatible-boot")) policy.boot_profile=
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    if(eq(test,"corrupted")) edit("slot-A",BBUP_SLOT_BYTES-1);
    if(eq(test,"unconfirmed") || eq(test,"invalid")) {
        struct state receipt;
        assert(load_record(directory,"inventory-A",&receipt)==1);
        strcpy(receipt.phase,"ready");
        char raw[LIMIT];
        int n=encode(&receipt,raw,sizeof raw);
        assert(n>0 && publish_record(directory,"inventory-A",raw,(size_t)n)==STORE_DURABLE);
        if(eq(test,"invalid")) assert(publish_record(directory,"inventory-A","invalid",7)==STORE_DURABLE);
    }

    const char *expected=NULL;
    if(eq(test,"busy")) expected="transaction-busy";
    if(eq(test,"missing")) expected="signed-metadata-missing";
    if(eq(test,"wrong-slot-metadata")) expected="signed-metadata-format";
    if(eq(test,"identity-mismatch")) expected="signed-metadata-identity";
    if(eq(test,"wrong-key-id")) expected="transaction-uncertain";
    if(eq(test,"modified-manifest") || eq(test,"bad-signature")) expected="signature-invalid";
    if(eq(test,"untrusted")) expected="transaction-uncertain";
    if(!strncmp(test,"incompatible-",13)) expected="transaction-uncertain";
    if(eq(test,"corrupted")) expected="readback-digest";
    if(eq(test,"unconfirmed")) expected="restore-not-confirmed";
    if(eq(test,"invalid")) expected="transaction-uncertain";
    if(eq(test,"restore-unpublished")) {
        fault=test;
        expected="trial-unpublished";
    }

    if(eq(test,"repeat") || eq(test,"recover")) {
        reads=0;
        assert(!brick_restore(&policy,gate,directory,&ops,1));
        assert(eq(version,"2.1.0") && reports==1 && reads==0);
    }
    const char *result=brick_restore(&policy,gate,directory,&ops,0);
    if(lock>=0) close(lock);
    if(expected) {
        if(!result || !eq(result,expected))
            fprintf(stderr,"expected %s, received %s\n",expected,result?result:"success");
        assert(result && eq(result,expected));
        struct state after;
        assert(load(directory,&after)==1 && after.gen==original.gen && eq(after.phase,"stable"));
        if(eq(test,"restore-unpublished"))
            assert(eq(brick_restore(&policy,gate,directory,&ops,0),"transaction-uncertain"));
    } else if(eq(test,"recover")) {
        assert(!result);
        fault=NULL;
        trial(&policy,gate,&ops,0);
        assert(active=='B' && eq(brick_restore(&policy,gate,directory,&ops,0),"restore-not-confirmed"));
    } else {
        assert(!result && reading>0);
        trial(&policy,gate,&ops,1);
        assert(active=='A');
        assert(!brick_restore(&policy,gate,directory,&ops,0) && eq(version,"2.2.0"));
        trial(&policy,gate,&ops,1);
        assert(active=='B');
    }

done:
    if(older>=0) close(older);
    if(newer>=0) close(newer);
    close(gate);
    close(directory);
    EVP_PKEY_free(trusted);
    EVP_PKEY_free(untrusted);
    puts(test);
    return 0;
}
