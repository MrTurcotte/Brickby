/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "install.h"
#include "transaction.h"
#include <assert.h>
#include <openssl/pem.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/wait.h>

static const char *mode;
static const char *pending;
static unsigned receipt_renames;
static unsigned writes;
static unsigned target_opens;
static int stop_now;
static int target_dir;
static int gate_dir;
static unsigned authorizations;
static unsigned reads;
static int status_reports;
static char live_active='A';
static pid_t shutdown_child;
static char last_status[48];

static int interrupted_notification=-1;

static void interrupt_waiter(int signal_number) { (void)signal_number; }

int __real_flock(int fd,int operation);
int __wrap_flock(int fd,int operation)
{
    int result=__real_flock(fd,operation);
    if(interrupted_notification>=0 && operation==LOCK_EX &&
       result<0 && errno==EINTR) {
        assert(write(interrupted_notification,"I",1)==1);
        errno=EINTR;
    }
    return result;
}

static int is(const char *test) { return eq(mode,test); }

int __real_renameat(int,const char *,int,const char *);
int __wrap_renameat(int old,const char *from,int new,const char *to)
{
    if(eq(to,"inventory-B")) {
        receipt_renames++;
        pending=receipt_renames==1 ? "invalidate" : receipt_renames==2 ? "candidate" : "promotion";
    } else if(eq(to,"signed-B")) pending="metadata";
    else if(eq(to,RECORD)) pending=live_active=='B'?"ack":"trial";
    else pending=NULL;
    char name[40];
    if(pending) {
        snprintf(name,sizeof name,"unpublished-%s",pending);
        if(is(name)) {pending=NULL; errno=EIO; return -1;}
    }
    int result=__real_renameat(old,from,new,to);
    if(pending && result==0) {
        snprintf(name,sizeof name,"cut-renamed-%s",pending);
        if(is(name)) _exit(70);
    }
    return result;
}

int __real_fsync(int);
int __wrap_fsync(int fd)
{
    struct stat st;
    assert(fstat(fd,&st)==0);
    if(S_ISDIR(st.st_mode) && pending) {
        char name[40];
        snprintf(name,sizeof name,"uncertain-%s",pending);
        if(is(name)) {pending=NULL; errno=EIO; return -1;}
        snprintf(name,sizeof name,"cut-durable-%s",pending);
        pending=NULL;
        int result=__real_fsync(fd);
        if(is(name) && result==0) _exit(70);
        return result;
    }
    if(S_ISREG(st.st_mode) && is("invalidation-fsync") && !receipt_renames) {
        errno=EIO;
        return -1;
    }
    return __real_fsync(fd);
}

static int authorize(void *context,int state,char good,char target)
{
    (void)context;
    (void)state;
    authorizations++;
    if(is("identity-change") && authorizations>=2) return 0;
    return good==live_active && target!=live_active && !is("wrong-active") && !is("mounted") &&
        !is("held") && !is("swap");
}

static int open_target(void *context,char id)
{
    (void)context;
    assert(id=='B');
    target_opens++;
    return openat(target_dir,"target",O_RDWR|O_NOFOLLOW|O_CLOEXEC);
}

static int open_confirmed(void *context,char id)
{
    (void)context;
    assert(id==live_active);
    return openat(target_dir,"target",O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
}

static int target_identity(void *context,int fd,char id)
{
    (void)context;
    struct stat st, path;
    assert(id=='B');
    if(is("replaced")) {
        assert(renameat(target_dir,"target",target_dir,"replaced")==0);
        int new=openat(target_dir,"target",O_CREAT|O_EXCL|O_RDWR|O_CLOEXEC,0600);
        assert(new>=0 && ftruncate(new,BBUP_SLOT_BYTES)==0 && close(new)==0);
    }
    return fstat(fd,&st)==0 && fstatat(target_dir,"target",&path,0)==0 &&
        S_ISREG(st.st_mode) && st.st_ino==path.st_ino && st.st_dev==path.st_dev &&
        st.st_size==BBUP_SLOT_BYTES;
}

static ssize_t write_target(void *context,int fd,const void *data,size_t size)
{
    (void)context;
    writes++;
    if(is("first-interrupted") && writes==1) {errno=EINTR; return -1;}
    if(is("short-write") && writes==1) size=1;
    if(is("partial") && writes==2) {errno=EIO; return -1;}
    if(is("cut-writing") && writes==2) _exit(70);
    if(is("cancel-writing")) stop_now=1;
    return write(fd,data,size);
}

static ssize_t read_target(void *context,int fd,void *data,size_t size)
{
    (void)context;
    ssize_t n=read(fd,data,size);
    if(is("corrupted") && reads++==0 && n>0) ((char *)data)[0]^=1;
    return n;
}

static int flush_target(void *context,int fd)
{
    (void)context;
    if(is("flush-failure")) {errno=EIO; return -1;}
    if(is("cut-flush")) _exit(70);
    return fsync(fd);
}

static int cancelled(void *context) { (void)context; return stop_now; }

static void progress(void *context,const char *phase,uint64_t bytes)
{
    (void)context;
    (void)bytes;
    if(!strncmp(phase,"slot-",5)) {
        status_reports++;
        snprintf(last_status,sizeof last_status,"%s",phase);
    }
    if(is("cancel-before") && eq(phase,"verified")) stop_now=1;
    if(is("cancel-before-stage") && eq(phase,"staging")) stop_now=1;
    if(is("shutdown-waits") && eq(phase,"invalidating")) {
        int contender=openat(gate_dir,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
        assert(contender>=0 && flock(contender,LOCK_EX|LOCK_NB)<0 && errno==EWOULDBLOCK);
        close(contender);
        int notification[2];
        assert(pipe(notification)==0);
        shutdown_child=fork();
        assert(shutdown_child>=0);
        if(!shutdown_child) {
            int independent=openat(gate_dir,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
            assert(independent>=0);
            close(gate_dir);
            close(notification[0]);
            interrupted_notification=notification[1];
            struct sigaction handler={.sa_handler=interrupt_waiter};
            sigemptyset(&handler.sa_mask);
            assert(sigaction(SIGALRM,&handler,NULL)==0);
            alarm(1);
            _exit(brick_latch_shutdown(independent)==0 ? 0 : 72);
        }
        close(notification[1]);
        struct pollfd event={notification[0],POLLIN,0};
        assert(poll(&event,1,5000)==1 && (event.revents&POLLIN));
        char byte;
        assert(read(notification[0],&byte,1)==1 && byte=='I');
        /* The alarm really interrupted the kernel flock. The installer
         * still holds the gate and the armed marker must still exist. */
        assert(fstatat(gate_dir,"armed",&(struct stat){0},0)==0);
        close(notification[0]);
    }
}


static void previous_version(void *context,const char *version)
{
    (void)context;
    assert(version && *version);
}

static void preserve(int directory,const char *name)
{
    int fd=openat(directory,name,O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    assert(fd>=0 && write(fd,"untouched",9)==9 && close(fd)==0);
}

static void verify_preserved(int directory,const char *name)
{
    char buf[10]={0};
    int fd=openat(directory,name,O_RDONLY|O_CLOEXEC);
    assert(fd>=0 && read(fd,buf,sizeof buf)==9 && eq(buf,"untouched") && close(fd)==0);
}

int main(int argc,char **argv)
{
    assert(argc==7 || argc==8);
    int src=open(argv[2],O_RDONLY|O_CLOEXEC);
    int dir=open(argv[5],O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    gate_dir=open(argv[6],O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    target_dir=openat(dir,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(src>=0 && dir>=0 && gate_dir>=0 && target_dir>=0);
    FILE *pub=fopen(argv[3],"r");
    assert(pub);
    EVP_PKEY *key=PEM_read_PUBKEY(pub,NULL,NULL,NULL);
    fclose(pub);
    assert(key);
    int armed=openat(gate_dir,"armed",O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,0600);
    assert(armed>=0 && close(armed)==0);
    if(eq(argv[1],"disarm-failure")) {
        assert(unlinkat(gate_dir,"armed",0)==0 &&
               mkdirat(gate_dir,"armed",0700)==0);
        assert(brick_latch_shutdown(gate_dir)<0 && errno==EISDIR);
        int other=openat(gate_dir,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
        assert(other>=0 && flock(other,LOCK_EX|LOCK_NB)<0 && errno==EWOULDBLOCK);
        close(other);
        close(gate_dir);
        close(target_dir);
        close(dir);
        close(src);
        EVP_PKEY_free(key);
        puts("disarm failure retains exclusive shutdown gate");
        return 0;
    }
    preserve(dir,"active");
    preserve(dir,"shared-user-data");
    int target=openat(dir,"target",O_CREAT|O_EXCL|O_RDWR|O_CLOEXEC,0600);
    assert(target>=0 && ftruncate(target,BBUP_SLOT_BYTES)==0 &&
           pwrite(target,"sentinel",8,0)==8 && close(target)==0);
    mode="setup";
    struct state initial={.gen=17,.good=eq(argv[1],"wrong-known-good")?'B':'A',
                          .trial='-',.phase="stable",.result="none",.id="-"};
    assert(store(dir,&initial)==STORE_DURABLE);
    struct state previous={.gen=10,.good='A',.trial='B',.phase="attempted",
                           .result="pending",.id="older"};
    strcpy(previous.expected.version,"1");
    memset(previous.expected.payload,'1',64);
    memset(previous.expected.image,'2',64);
    char encoded[LIMIT];
    int size=encode(&previous,encoded,sizeof encoded);
    assert(size>0 && publish_record(dir,"inventory-B",encoded,(size_t)size)==STORE_DURABLE);
    receipt_renames=0;
    mode=argv[1];
    struct bbup_policy policy={"dev",key,"brick",argv[4],"shared-v1",BBUP_COMPRESSED_CAP};
    const struct install_ops ops={NULL,authorize,open_target,NULL,open_confirmed,target_identity,write_target,
                                   read_target,flush_target,cancelled,progress,previous_version};

    if(is("previous-replay") || is("active-replay") ||
       is("floor-bad-signature") ||
       is("above-confirmed-floor")) {

        struct bbup_verified *verified=NULL;
        assert(!bbup_prepare(src,&policy,&verified));

        const struct bbup_info *info=bbup_info(verified);
        const struct bbup_envelope *env=bbup_envelope(verified);

        char id=is("active-replay") ? 'A' : 'B';
        previous.good=id=='A' ? 'B' : 'A';
        previous.trial=id;

        strcpy(previous.id,info->release);
        strcpy(previous.expected.version,info->version);
        strcpy(previous.expected.payload,info->payload_id);
        strcpy(previous.expected.image,info->image_sha256);

        size=encode(&previous,encoded,sizeof encoded);
        assert(size>0);
        assert(publish_record(dir,id=='A'?"inventory-A":"inventory-B",
                              encoded,(size_t)size)==STORE_DURABLE);

        unsigned char meta[10+BBUP_SIGNATURE_BYTES+BBUP_MANIFEST_MAX] = {
            'B','B','M','E','T','A','1',10,'A',10
        };

        meta[8]=id;
        memcpy(meta+10,env->signature,BBUP_SIGNATURE_BYTES);
        memcpy(meta+10+BBUP_SIGNATURE_BYTES,env->manifest,env->length);

        if(is("floor-bad-signature")) meta[10]^=1;

        assert(publish_record(dir,id=='A'?"signed-A":"signed-B",
                    (const char *)meta,
                    10+BBUP_SIGNATURE_BYTES+env->length)==STORE_DURABLE);

        bbup_close(verified);
        receipt_renames=0;

        uint64_t floor=0;
        const char *failure=brick_release_floor(dir,&policy,&ops,1,&floor);

        if(is("floor-bad-signature")) {
            assert(failure && eq(failure,"signature-invalid"));
        } else {
            assert(!failure && floor==2);
            assert(!brick_release_floor(dir,&policy,&ops,3,&floor));
            assert(floor==3);

            if(is("previous-replay"))
                assert(!brick_restore(&policy,gate_dir,dir,&ops,1));
        }

        assert(!writes && !target_opens && !receipt_renames);
    }

    if(is("shutdown-latched")) assert(brick_latch_shutdown(gate_dir)==0);
    int locked=-1;
    if(is("tx-busy") || is("installer-busy")) {
        locked=openat(is("tx-busy")?dir:gate_dir,".",O_DIRECTORY|O_CLOEXEC);
        assert(locked>=0 && flock(locked,LOCK_EX|LOCK_NB)==0);
    }
    const char *error=NULL;
    if(!strncmp(mode,"cut-",4)) {
        pid_t pid=fork();
        assert(pid>=0);
        if(!pid) {
            brick_install(src,&policy,gate_dir,dir,&ops,is("downgrade")?3:1);
            _exit(71);
        }
        int status;
        assert(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==70);
        error="power-cut";
        /* The fork inherited our file descriptions. Drop kernel locks as a
         * real installer process exit would do when its last ref closes. */
        assert(flock(dir,LOCK_UN)==0 && flock(gate_dir,LOCK_UN)==0);
    } else if(is("above-confirmed-floor")) {
        assert(argc==8);
        int newer=open(argv[7],O_RDONLY|O_CLOEXEC);
        assert(newer>=0);
        error=brick_install(newer,&policy,gate_dir,dir,&ops,1);
        assert(close(newer)==0);
        assert(!error && writes && target_opens);
    } else if(argc==8)
        error=brick_install_bound(src,&policy,gate_dir,dir,&ops,1,"r0000000002-regression",argv[7]);
    else error=brick_install(src,&policy,gate_dir,dir,&ops,is("downgrade")?3:1);
    if(is("previous-replay") || is("active-replay") ||
       is("floor-bad-signature")) {
        assert(error);
        assert(!writes && !target_opens && !receipt_renames);
    }
    if(locked>=0) close(locked);
    if(shutdown_child) {
        int status;
        assert(waitpid(shutdown_child,&status,0)==shutdown_child &&
               WIFEXITED(status) && WEXITSTATUS(status)==0);
        assert(eq(brick_install(src,&policy,gate_dir,dir,&ops,is("downgrade")?3:1),"shutdown-or-busy") &&
               fstatat(gate_dir,"armed",&(struct stat){0},0)<0 && errno==ENOENT);
    }
    assert(flock(dir,LOCK_EX|LOCK_NB)==0 && flock(gate_dir,LOCK_EX|LOCK_NB)==0);
    flock(dir,LOCK_UN);
    flock(gate_dir,LOCK_UN);
    struct state actual, inventory;
    assert(load(dir,&actual)==1);
    int has_receipt=load_record(dir,"inventory-B",&inventory)==1;
    verify_preserved(dir,"active");
    verify_preserved(dir,"shared-user-data");
    int fd=openat(dir,is("replaced")?"replaced":"target",O_RDONLY|O_CLOEXEC);
    char bytes[8];
    assert(fd>=0 && read(fd,bytes,sizeof bytes)==8 && close(fd)==0);
    printf("%s state=%s inventory=%s target=%s writes=%u\n",error?error:"ok",actual.phase,
           has_receipt?inventory.phase:"invalid",memcmp(bytes,"sentinel",8)?"changed":"same",writes);
    if(is("promote") || is("recover") || is("ack-faults")) {
        assert(!error && transition(&actual,"attempt",0,"")==0);
        assert(transition(&actual,is("recover")?"recover":"confirm",0,"")==0);
        assert(store(dir,&actual)==STORE_DURABLE);
        if(is("recover")) {
            assert(!brick_inventory(dir,&ops) && status_reports==2 &&
                   eq(last_status,"slot-B-failed-trial"));
        }
        /* Simulate the newly booted root for acknowledgement. */
        struct install_ops ack_ops=ops;
        if(!is("recover")) {
            /* Fixture's role check is intentionally asymmetric, so first
             * show an incorrect live identity cannot acknowledge B. */
            assert(brick_acknowledge(&policy,gate_dir,dir,&ack_ops));
            live_active='B';
            if(is("ack-faults")) {
                mode="corrupted";
                assert(eq(brick_acknowledge(&policy,gate_dir,dir,&ack_ops),"readback-digest"));
                assert(load(dir,&actual)==1 && eq(actual.result,"success"));
                mode="unpublished-promotion";
                assert(eq(brick_acknowledge(&policy,gate_dir,dir,&ack_ops),"promotion-unpublished"));
                assert(load(dir,&actual)==1 && eq(actual.result,"success"));
                receipt_renames=2;
                mode="uncertain-promotion";
                assert(eq(brick_acknowledge(&policy,gate_dir,dir,&ack_ops),"promotion-uncertain"));
                assert(load(dir,&actual)==1 && eq(actual.result,"success"));
                mode="unpublished-ack";
                assert(eq(brick_acknowledge(&policy,gate_dir,dir,&ack_ops),"ack-unpublished"));
                assert(load(dir,&actual)==1 && eq(actual.result,"success"));
                mode="uncertain-ack";
                assert(eq(brick_acknowledge(&policy,gate_dir,dir,&ack_ops),"ack-uncertain"));
            } else assert(!brick_acknowledge(&policy,gate_dir,dir,&ack_ops));
            assert(load_record(dir,"inventory-B",&inventory)==1 &&
                   eq(inventory.phase,"attempted") && load(dir,&actual)==1 &&
                   eq(actual.result,"none") && actual.gen==21);
            /* Model a later confirmed A. B now qualifies as previous. */
            mode="post-ack";
            actual.good='A';
            actual.gen+=4;
            assert(store(dir,&actual)==STORE_DURABLE);
            live_active='A';
            assert(!brick_inventory(dir,&ops) && eq(last_status,"slot-B-previous-confirmed"));
        } else {
            assert(!brick_acknowledge(&policy,gate_dir,dir,&ack_ops));
            assert(!brick_inventory(dir,&ops) && eq(last_status,"slot-B-invalid-or-unknown"));
        }
    }
    EVP_PKEY_free(key);
    close(src);
    close(dir);
    close(gate_dir);
    close(target_dir);
    return 0;
}
