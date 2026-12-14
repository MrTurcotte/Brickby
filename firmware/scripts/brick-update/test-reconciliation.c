/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "install.h"
#include "transaction.h"
#include <assert.h>
#include <stdbool.h>
#include <openssl/evp.h>
#include <stdlib.h>
#include <sys/file.h>

static char active='A', last[48], manifest_version[129];
static unsigned reported_gen, physical_writes, cancelled_at_readback;
static int fail_sync, fail_ack_sync, fail_trial_sync;
static unsigned prepared, target_opens;
static struct bbup_verified *const dummy_package=(void *)&prepared;

/* Exercise the ordinary install entry point with preparation already verified.
 * Refusal must happen before any package handle access or target open. */
const char *__wrap_bbup_prepare_bound(int source,const struct bbup_policy *policy,
                                     struct bbup_verified **out,const char *id,const char *digest)
{
    (void)policy;
    assert(source==-1 && !id && !digest);
    prepared++;
    *out=dummy_package;
    return NULL;
}

void __wrap_bbup_close(struct bbup_verified *verified)
{
    assert(verified==dummy_package);
}

int __real_fsync(int fd);
int __wrap_fsync(int fd)
{
    struct stat st;
    if(fstat(fd,&st)==0 && S_ISDIR(st.st_mode)) {
        if(fail_sync || (fail_ack_sync && eq(last,"readback") && !--fail_ack_sync) ||
           (fail_trial_sync && eq(last,"staging") && !--fail_trial_sync)) {
            errno=EIO;
            return -1;
        }
    }
    return __real_fsync(fd);
}

/* Model the existing signed-envelope authentication boundary. These fixtures
 * use only regular files and never generate keys or signatures. */
const char *__wrap_bbup_authenticate(const struct bbup_envelope *envelope,
                                    const struct bbup_policy *policy,struct bbup_info *out)
{
    (void)policy;
    if(envelope->length!=1 || envelope->manifest[0]!='q' || envelope->signature[0]!=1)
        return "signature-invalid";
    struct bbup_info info={.version="2.0-fixture",.release="r0000000002-fixture"};
    memset(info.payload_id,'a',64);
    unsigned char zero[65536]={0}, digest[32];
    unsigned length;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    assert(ctx && EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1);
    for(unsigned i=0;i<BBUP_SLOT_BYTES/sizeof zero;i++)
        assert(EVP_DigestUpdate(ctx,zero,sizeof zero)==1);
    assert(EVP_DigestFinal_ex(ctx,digest,&length)==1 && length==sizeof digest);
    EVP_MD_CTX_free(ctx);
    for(unsigned i=0;i<sizeof digest;i++) snprintf(info.image_sha256+2*i,3,"%02x",digest[i]);
    *out=info;
    return NULL;
}

static int authorize(void *ctx,int dir,char mounted,char other)
{ (void)ctx; (void)dir; return mounted==active && other!=mounted; }
static int open_previous(void *ctx,char id)
{ (void)ctx; assert(slot(id)); target_opens++; return open("/dev/null",O_RDONLY|O_CLOEXEC); }
static int check(void *ctx,int fd,char id)
{ (void)ctx; return fd>=0 && slot(id); }
static ssize_t read_zeros(void *ctx,int fd,void *data,size_t size)
{ (void)ctx; (void)fd; memset(data,0,size); return (ssize_t)size; }
static ssize_t write_forbidden(void *ctx,int fd,const void *data,size_t size)
{ (void)ctx; (void)fd; (void)data; (void)size; physical_writes++; return -1; }
static int cancel(void *ctx) { (void)ctx; return cancelled_at_readback && eq(last,"readback"); }
static void report(void *ctx,const char *phase,uint64_t value)
{ (void)ctx; snprintf(last,sizeof last,"%s",phase); reported_gen=(unsigned)value; }
static void previous(void *ctx,const char *version)
{ (void)ctx; snprintf(manifest_version,sizeof manifest_version,"%s",version); }

static const struct install_ops ops={.authorize=authorize,.open_target=open_previous,.open_previous=open_previous,
    .open_confirmed=open_previous,.check_target=check,.read_target=read_zeros,
    .write_target=write_forbidden,.cancelled=cancel,.progress=report,.previous_version=previous};
static const struct bbup_policy policy={0};

static void expect(int gate,int dir,const char *state,unsigned generation)
{
    last[0]=0;
    assert(!brick_transaction_status(&policy,gate,dir,&ops,active));
    assert(eq(last,state) && reported_gen==generation);
}

static void save_receipt(int dir,const struct state *s)
{
    char buf[LIMIT];
    int length=encode(s,buf,sizeof buf);
    assert(length>0 && publish_record(dir,s->trial=='A'?"inventory-A":"inventory-B",buf,(size_t)length)==STORE_DURABLE);
}

static void write_envelope(int dir,bool good)
{
    char data[10+BBUP_SIGNATURE_BYTES+1]="BBMETA1\nB\n";
    data[10]=good?1:0;
    data[sizeof data-1]='q';
    assert(publish_record(dir,"signed-B",data,sizeof data)==STORE_DURABLE);
}

int main(void)
{
    char path[]="/tmp/ab11-local-state.XXXXXX";
    assert(mkdtemp(path));
    int dir=open(path,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(dir>=0 && mkdirat(dir,"gate",0700)==0);
    int gate=openat(dir,"gate",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    int armed=openat(gate,"armed",O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    assert(gate>=0 && armed>=0 && close(armed)==0);
    assert(eq(brick_transaction_status(&policy,gate,dir,&ops,active),"transaction-state"));
    assert(publish_record(dir,RECORD,"garbage",7)==STORE_DURABLE);
    assert(eq(brick_transaction_status(&policy,gate,dir,&ops,active),"transaction-state"));
    struct state base={.good='A',.trial='-',.gen=10,.phase="stable",.result="none",.id="-"};
    assert(store(dir,&base)==STORE_DURABLE);
    expect(gate,dir,"state-stable",10);
    assert(!brick_install_status(&policy,dir,&ops));
    assert(eq(brick_restore_generation(&policy,gate,dir,&ops,1,10),"restore-not-confirmed"));
    fail_sync=1;
    assert(eq(brick_transaction_status(&policy,gate,dir,&ops,active),"transaction-sync"));
    fail_sync=0;
    struct bbup_info info;
    struct bbup_envelope fixture={.signature={1},.manifest="q",.length=1};
    assert(!__wrap_bbup_authenticate(&fixture,&policy,&info));
    struct trial_identity expected={0};
    strcpy(expected.version,info.version);
    strcpy(expected.payload,info.payload_id);
    strcpy(expected.image,info.image_sha256);
    struct state staged=base;
    assert(verified_stage(&staged,'B',info.release,&expected)==0);
    save_receipt(dir,&staged);
    write_envelope(dir,true);
    expect(gate,dir,"state-uncertain",10);
    assert(eq(brick_install_status(&policy,dir,&ops),"transaction-uncertain"));
    assert(eq(brick_install(-1,&policy,gate,dir,&ops,1),"transaction-uncertain"));
    assert(prepared==1 && !target_opens && !physical_writes);
    assert(eq(brick_restore_generation(&policy,gate,dir,&ops,1,10),"transaction-uncertain"));
    assert(eq(brick_restore_generation(&policy,gate,dir,&ops,0,10),"transaction-uncertain"));
    struct state observed;
    assert(load(dir,&observed)==1 && observed.gen==10 && eq(observed.phase,"stable"));
    assert(load_record(dir,"inventory-B",&observed)==1 && observed.gen==11 && !target_opens);
    puts("PASS receipt advanced at unchanged boot generation; install and guarded restore refused");
    assert(store(dir,&staged)==STORE_DURABLE);
    expect(gate,dir,"state-staged",11);
    int reopened=open(path,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(reopened>=0);
    expect(gate,reopened,"state-staged",11);
    assert(close(reopened)==0);

    struct state attempt=staged;
    assert(transition(&attempt,"attempt",0,"")==0 && store(dir,&attempt)==STORE_DURABLE);
    assert(eq(brick_transaction_status(&policy,gate,dir,&ops,active),"transaction-state"));
    active='B';
    expect(gate,dir,"state-trial",12);
    assert(brick_acknowledge_generation(&policy,gate,dir,&ops,12));
    assert(load(dir,&observed)==1 && observed.gen==12 && eq(observed.phase,"attempted"));

    struct state finished=attempt;
    assert(transition(&finished,"confirm",0,"")==0 && store(dir,&finished)==STORE_DURABLE);
    expect(gate,dir,"state-success-pending",13);
    assert(eq(brick_acknowledge_generation(&policy,gate,dir,&ops,12),"transaction-changed"));
    write_envelope(dir,false);
    expect(gate,dir,"state-uncertain",13);
    assert(eq(brick_acknowledge_generation(&policy,gate,dir,&ops,13),"transaction-uncertain"));
    write_envelope(dir,true);
    struct state advanced={.good='B',.trial='-',.gen=13,.phase="stable",.result="none",.id="-"};
    assert(verified_stage(&advanced,'A',info.release,&expected)==0);
    save_receipt(dir,&advanced);
    expect(gate,dir,"state-uncertain",13);
    assert(eq(brick_acknowledge_generation(&policy,gate,dir,&ops,13),"transaction-uncertain"));
    assert(eq(brick_acknowledge(&policy,gate,dir,&ops),"transaction-uncertain"));
    assert(load(dir,&observed)==1 && observed.gen==13 && eq(observed.result,"success"));
    assert(load_record(dir,"inventory-B",&observed)==1 && eq(observed.phase,"ready") && !target_opens);
    assert(unlinkat(dir,"inventory-A",0)==0);
    puts("PASS inconsistent success receipt or advanced other receipt blocks acknowledgement");
    fail_ack_sync=1;
    assert(eq(brick_acknowledge_generation(&policy,gate,dir,&ops,13),"promotion-uncertain"));
    expect(gate,dir,"state-success-pending",13);
    fail_ack_sync=2;
    assert(eq(brick_acknowledge_generation(&policy,gate,dir,&ops,13),"ack-uncertain"));
    expect(gate,dir,"state-stable",14);
    puts("PASS acknowledgement retry after uncertain promotion and reconciliation after uncertain acknowledgement");

    finished=attempt;
    active='A';
    save_receipt(dir,&staged);
    assert(transition(&finished,"recover",0,"")==0 && store(dir,&finished)==STORE_DURABLE);
    expect(gate,dir,"state-incomplete-pending",13);
    advanced=staged;
    advanced.gen=14;
    save_receipt(dir,&advanced);
    expect(gate,dir,"state-uncertain",13);
    assert(eq(brick_acknowledge_generation(&policy,gate,dir,&ops,13),"transaction-uncertain"));
    save_receipt(dir,&staged);
    assert(!brick_acknowledge_generation(&policy,gate,dir,&ops,13));
    expect(gate,dir,"state-stable",14);

    assert(load(dir,&base)==1);
    strcpy(staged.phase,"attempted"); /* Previous confirmed fixture. */
    save_receipt(dir,&staged);
    assert(eq(brick_restore_generation(&policy,gate,dir,&ops,1,13),"transaction-changed"));
    write_envelope(dir,false);
    assert(eq(brick_restore_generation(&policy,gate,dir,&ops,1,14),"signature-invalid"));
    write_envelope(dir,true);
    assert(!brick_restore_generation(&policy,gate,dir,&ops,1,14) &&
           eq(last,"restore-eligible") && eq(manifest_version,"2.0-fixture"));
    assert(publish_record(dir,"inventory-B","malformed",9)==STORE_DURABLE);
    assert(eq(brick_restore_generation(&policy,gate,dir,&ops,1,14),"transaction-uncertain"));
    save_receipt(dir,&staged);
    cancelled_at_readback=1;
    assert(eq(brick_restore_generation(&policy,gate,dir,&ops,0,14),"cancelled"));
    cancelled_at_readback=0;
    expect(gate,dir,"state-stable",14);
    fail_trial_sync=2;
    assert(eq(brick_restore_generation(&policy,gate,dir,&ops,0,14),"trial-uncertain"));
    expect(gate,dir,"state-staged",15);
    assert(store(dir,&base)==STORE_DURABLE);
    save_receipt(dir,&staged);
    assert(!brick_restore_generation(&policy,gate,dir,&ops,0,14));
    expect(gate,dir,"state-staged",15);
    assert(!physical_writes);
    puts("PASS reconciliation after visible or durable staging");
    for(const char *name=RECORD;;) {
        assert(unlinkat(dir,name,0)==0);
        if(eq(name,RECORD)) name="inventory-B";
        else if(eq(name,"inventory-B")) name="signed-B";
        else break;
    }
    assert(unlinkat(gate,"armed",0)==0 && close(gate)==0 &&
           unlinkat(dir,"gate",AT_REMOVEDIR)==0 && close(dir)==0 && rmdir(path)==0);
    puts("PASS native transaction reconciliation, eligibility, cancellation and guarded restore/ack durability fixtures");
}
