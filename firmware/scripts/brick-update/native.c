/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "install.h"
#include "transaction.h"
#include <dirent.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>

#define STATE "/var/lib/state"
#define GATE "/run/brickby-update"
#define POLICY "/usr/share/brickby/update-policy"
#define MIB UINT64_C(1048576)

struct native {
    dev_t partitions[6];
    ino_t sysfs_inode[6];
    char active;
};

static volatile sig_atomic_t stop;
static void cancel(int sig) { (void)sig; stop=1; }
static int cancelled(void *context) { (void)context; return stop; }

static int safe_directory(int fd)
{
    struct stat st;
    return fstat(fd,&st)==0 && S_ISDIR(st.st_mode) && st.st_uid==0 &&
        !(st.st_mode&0022);
}

static int open_gate(void)
{
    struct statfs fs;
    int fd;
    do {
        fd=open(GATE,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    } while(fd<0 && errno==EINTR);
    if(fd>=0 && (!safe_directory(fd) || fstatfs(fd,&fs)<0 || fs.f_type!=TMPFS_MAGIC)) {
        close(fd);
        errno=EINVAL;
        return -1;
    }
    return fd;
}

static int shutdown_gate(void)
{
    int gate=open_gate();
    if(gate<0 && errno==ENOENT) return 0; /* A missing gate cannot admit installs. */
    if(gate>=0 && brick_latch_shutdown(gate)==0) {
        close(gate);
        return 0;
    }
    /* BusyBox init proceeds after any exit status. Wait on a broken gate;
     * if disarming failed, retain the lock to keep new installers out. */
    perror("brickby-update: shutdown gate could not be latched");
    for(;;) pause();
}

static int read_small(const char *path,char *buf,size_t capacity)
{
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0) return 0;
    size_t offset=0;
    while(offset<capacity-1) {
        ssize_t size=read(fd,buf+offset,capacity-1-offset);
        if(size<0 && errno==EINTR) continue;
        if(size<0) break;
        if(!size) {
            close(fd);
            buf[offset]=0;
            return !memchr(buf,0,offset);
        }
        offset+=(size_t)size;
    }
    close(fd);
    return 0;
}

static int namespace_matches_init(void)
{
    struct stat self, init;
    return stat("/proc/self/ns/mnt",&self)==0 && stat("/proc/1/ns/mnt",&init)==0 &&
        self.st_dev==init.st_dev && self.st_ino==init.st_ino;
}

static void devpath(char path[32], unsigned part)
{
    snprintf(path,32,"/dev/mmcblk0p%u",part);
}

static int sys_part(unsigned part,const char *field,const char *value)
{
    char path[128], buffer[1024];
    snprintf(path,sizeof path,"/sys/class/block/mmcblk0p%u/%s",part,field);
    return read_small(path,buffer,sizeof buffer) && eq(buffer,value);
}

static int partition_unique(const struct native *system,unsigned p)
{
    for(unsigned prior=1;prior<p;prior++)
        if(system->partitions[prior]==system->partitions[p]) return 0;
    return 1;
}

static int identify(struct native *system)
{
    static const char *names[]={NULL,"boot","plastron-root","plastron-root-b","plastron-state","tortos"};
    static const char *starts[]={NULL,"8192\n","139264\n","663552\n","1187840\n","1220608\n"};
    static const char *sizes[]={NULL,"131072\n","524288\n","524288\n","32768\n",NULL};
    struct stat st;
    for(unsigned p=1;p<=5;p++) {
        char path[128], field[128], buffer[1024];
        devpath(path,p);
        if(lstat(path,&st)<0 || !S_ISBLK(st.st_mode)) return 0;
        system->partitions[p]=st.st_rdev;
        snprintf(path,sizeof path,"/sys/class/block/mmcblk0p%u",p);
        if(stat(path,&st)<0) return 0;
        system->sysfs_inode[p]=st.st_ino;
        if(!partition_unique(system,p)) return 0;
        snprintf(field,sizeof field,"%u:%u\n",major(system->partitions[p]),minor(system->partitions[p]));
        if(!sys_part(p,"dev",field)) return 0;
        snprintf(field,sizeof field,"%u\n",p);
        if(!sys_part(p,"partition",field) || (!sys_part(p,"start",starts[p])) ||
           (sizes[p] && !sys_part(p,"size",sizes[p]))) return 0;
        snprintf(path,sizeof path,"/sys/class/block/mmcblk0p%u/uevent",p);
        snprintf(field,sizeof field,"\nPARTNAME=%s\n",names[p]);
        if(!read_small(path,buffer,sizeof buffer) || !strstr(buffer,field)) return 0;
    }
    if(stat("/",&st)<0) return 0;
    system->active=st.st_dev==system->partitions[2]?'A':st.st_dev==system->partitions[3]?'B':0;
    return system->active!=0;
}

static int option(const char *options,const char *word)
{
    size_t length=strlen(word);
    while(*options) {
        size_t n=strcspn(options,",");
        if(n==length && !memcmp(options,word,n)) return 1;
        options+=n;
        if(*options==',') options++;
    }
    return 0;
}

static int mounts(const char *path,const struct native *system,unsigned target)
{
    FILE *f=fopen(path,"re");
    if(!f) return 0;
    char line[4096];
    unsigned seen=0;
    for(unsigned count=0;fgets(line,sizeof line,f);count++) {
        char root[256], point[256], opt[256], type[32], super[256];
        unsigned maj,min;
        char *separator=strstr(line," - ");
        if(count>=512 || !strchr(line,'\n') || !separator ||
           sscanf(line,"%*u %*u %u:%u %255s %255s %255s",&maj,&min,root,point,opt)!=5 ||
           sscanf(separator+3,"%31s %*255s %255s",type,super)!=2)
            goto fail;
        dev_t dev=makedev(maj,min);
        if(dev==system->partitions[target]) goto fail;
        unsigned p=eq(point,"/")?(system->active=='A'?2:3):
            eq(point,STATE)?4:eq(point,"/mnt/SDCARD")?5:0;
        if(!p) continue;
        const char *mode=p<4?"ro":"rw";
        if((seen&(1U<<p)) || dev!=system->partitions[p] || !eq(root,"/") ||
           !eq(type,p<4?"squashfs":p==4?"ext4":"exfat") ||
           !option(opt,mode) || !option(super,mode) ||
           (p==4 && (!option(opt,"nosuid") || !option(opt,"nodev")))) goto fail;
        seen|=1U<<p;
    }
    int ok=!ferror(f) && seen==((1U<<(system->active=='A'?2:3))|(1U<<4)|(1U<<5));
    fclose(f);
    return ok;
fail:
    fclose(f);
    return 0;
}

static int no_swap(const char *meminfo,const char *swaps)
{
    char data[8192], word[32], unit[32], extra[2];
    unsigned seen=0;
    if(!read_small(meminfo,data,sizeof data)) return 0;
    char *next=NULL;
    for(char *line=strtok_r(data,"\n",&next);line;line=strtok_r(NULL,"\n",&next)) {
        if(strncmp(line,"SwapTotal",9)) continue;
        if(strncmp(line,"SwapTotal:",10) || ++seen!=1 ||
           sscanf(line+10,"%31s %31s %1s",word,unit,extra)!=2 ||
           !eq(word,"0") || !eq(unit,"kB")) return 0;
    }
    if(seen!=1) return 0;
    struct stat st;
    if(lstat(swaps,&st)<0) return errno==ENOENT;
    if(!read_small(swaps,data,sizeof data)) return 0;
    next=NULL;
    static const char *expected[]={"Filename","Type","Size","Used","Priority"};
    for(unsigned i=0;i<5;i++) {
        char *token=strtok_r(i?NULL:data," \t\n",&next);
        if(!token || !eq(token,expected[i])) return 0;
    }
    return strtok_r(NULL," \t\n",&next)==NULL;
}

static int no_holders(unsigned p)
{
    char path[128];
    snprintf(path,sizeof path,"/sys/class/block/mmcblk0p%u/holders",p);
    DIR *dir=opendir(path);
    if(!dir) return 0;
    struct dirent *entry;
    errno=0;
    while((entry=readdir(dir)) && (eq(entry->d_name,".") || eq(entry->d_name,".."))) {}
    int empty=!entry && !errno;
    closedir(dir);
    return empty;
}

static int authorize(void *ctx,int state_dir,char active,char target)
{
    struct native *system=ctx, now={0};
    struct stat state, live;
    unsigned p=target=='A'?2:3;
    return identify(&now) && now.active==active && system->active==active && active!=target &&
        !memcmp(now.partitions,system->partitions,sizeof now.partitions) &&
        !memcmp(now.sysfs_inode,system->sysfs_inode,sizeof now.sysfs_inode) &&
        safe_directory(state_dir) && fstat(state_dir,&state)==0 &&
        lstat(STATE "/brickby-ab/" INTEGRATED,&live)==0 && state.st_ino==live.st_ino &&
        state.st_dev==live.st_dev && state.st_dev==system->partitions[4] &&
        mounts("/proc/1/mountinfo",system,p) && mounts("/proc/self/mountinfo",system,p) &&
        no_swap("/proc/meminfo","/proc/swaps") && no_holders(p);
}

static int open_target(void *ctx,char slot_id)
{
    (void)ctx;
    char path[32];
    devpath(path,slot_id=='A'?2:3);
    return open(path,O_RDWR|O_EXCL|O_CLOEXEC|O_NOFOLLOW);
}

static int open_previous(void *ctx,char id)
{
    struct native *system=ctx;
    char path[32];
    if(id==system->active) return -1;
    devpath(path,id=='A'?2:3);
    return open(path,O_RDONLY|O_EXCL|O_DIRECT|O_CLOEXEC|O_NOFOLLOW);
}

static int open_confirmed(void *ctx,char id)
{
    struct native *system=ctx;
    char path[32];
    unsigned p=id=='A'?2:3;
    struct stat st;
    uint64_t bytes;
    if(id!=system->active) return -1;
    devpath(path,p);
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
    if(fd>=0 && (fstat(fd,&st)<0 || !S_ISBLK(st.st_mode) ||
                 st.st_rdev!=system->partitions[p] ||
                 ioctl(fd,BLKGETSIZE64,&bytes)<0 || bytes!=BBUP_SLOT_BYTES)) {
        close(fd);
        return -1;
    }
    return fd;
}

static int check_target(void *ctx,int fd,char slot_id)
{
    struct native *system=ctx;
    struct stat st;
    uint64_t bytes;
    int flags=fcntl(fd,F_GETFL), ro;
    return flags>=0 && fstat(fd,&st)==0 && S_ISBLK(st.st_mode) &&
        st.st_rdev==system->partitions[slot_id=='A'?2:3] &&
        ioctl(fd,BLKGETSIZE64,&bytes)==0 && bytes==BBUP_SLOT_BYTES &&
        ((flags&O_ACCMODE)==O_RDONLY || (ioctl(fd,BLKROGET,&ro)==0 && !ro));
}

static ssize_t write_target(void *ctx,int fd,const void *buf,size_t size)
{ (void)ctx; return write(fd,buf,size); }

static ssize_t read_target(void *ctx,int fd,void *buf,size_t size)
{ (void)ctx; return read(fd,buf,size); }

static int flush_target(void *ctx,int fd)
{
    (void)ctx;
    /* Drain writes, then invalidate the block cache before readback. */
    if(fsync(fd)<0) return -1;
    return ioctl(fd,BLKFLSBUF);
}

static void report(void *ctx,const char *phase,uint64_t bytes)
{
    (void)ctx;
    printf("BBINSTALL1\t%s\t%llu\n",phase,(unsigned long long)bytes);
    fflush(stdout);
}

static void report_version(void *ctx,const char *version)
{
    (void)ctx;
    printf("BBINSTALL1\tprevious-version\t%s\n",version);
    fflush(stdout);
}

static void to_hex(const unsigned char raw[32],char hex[65])
{
    for(unsigned i=0;i<32;i++) snprintf(hex+i*2,3,"%02x",raw[i]);
}

static int boot_file(int directory,const char *name,dev_t device,EVP_MD_CTX *profile)
{
    int fd=openat(directory,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0) return 0;
    EVP_MD_CTX *md=EVP_MD_CTX_new();
    unsigned char buf[65536], digest[32];
    char hex[65], line[128];
    uint64_t size=0;
    unsigned length;
    struct stat st;
    int ok=0;
    if(!md || fstat(fd,&st)<0 || st.st_dev!=device || !S_ISREG(st.st_mode) ||
       st.st_size<=0 || (uint64_t)st.st_size>64*MIB ||
       EVP_DigestInit_ex(md,EVP_sha256(),NULL)!=1) goto out;
    while(!stop) {
        ssize_t n=read(fd,buf,sizeof buf);
        if(n<0 && errno==EINTR) continue;
        if(n<0) goto out;
        if(n==0) break;
        size+=(uint64_t)n;
        if(size>(uint64_t)st.st_size || EVP_DigestUpdate(md,buf,(size_t)n)!=1) goto out;
    }
    if(stop || size!=(uint64_t)st.st_size ||
       EVP_DigestFinal_ex(md,digest,&length)!=1 || length!=sizeof digest) goto out;
    to_hex(digest,hex);
    int n=snprintf(line,sizeof line,"%s\t%llu\t%s\n",name,(unsigned long long)size,hex);
    ok=n>0 && (size_t)n<sizeof line && EVP_DigestUpdate(profile,line,(size_t)n)==1;
out:
    EVP_MD_CTX_free(md);
    close(fd);
    return ok;
}

static int boot_profile(const struct native *system,char hex[65])
{
    static const char *assets[]={"Image","Image.lz4","boot.scr","brick.dtb","initramfs.cpio.gz"};
    char directory[]="/run/brickby-update/boot.XXXXXX";
    char device[32];
    int mounted=0, fd=-1, ok=0;
    struct stat st;
    unsigned char hash[32];
    unsigned length;
    EVP_MD_CTX *md=EVP_MD_CTX_new();
    /* Inspect shared boot without making a runtime mount visible to PID 1. */
    if(!md || unshare(CLONE_NEWNS)<0 || mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL)<0 ||
       !mkdtemp(directory)) goto out;
    devpath(device,1);
    if(mount(device,directory,"vfat",MS_RDONLY|MS_NOSUID|MS_NODEV|MS_NOEXEC,NULL)<0) goto remove;
    mounted=1;
    fd=open(directory,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0 || fstat(fd,&st)<0 || st.st_dev!=system->partitions[1] ||
       EVP_DigestInit_ex(md,EVP_sha256(),NULL)!=1 ||
       EVP_DigestUpdate(md,"BBBOOT1\n",8)!=1) goto remove;
    for(unsigned i=0;i<sizeof assets/sizeof assets[0];i++)
        if(!boot_file(fd,assets[i],st.st_dev,md)) goto remove;
    ok=EVP_DigestFinal_ex(md,hash,&length)==1 && length==sizeof hash;
    if(ok) to_hex(hash,hex);
remove:
    if(fd>=0) close(fd);
    if(mounted && umount(directory)<0) ok=0;
    if(rmdir(directory)<0) ok=0;
out:
    EVP_MD_CTX_free(md);
    return ok;
}

/* Keep headroom for the running system while retaining the signed
 * package's compressed snapshot. This is a budget, not a kernel guarantee. */
static uint64_t staging_budget(void)
{
    char data[8192];
    if(!read_small("/proc/meminfo",data,sizeof data)) return 0;
    const char *field=strstr(data,"\nMemAvailable:");
    if(!field) return 0;
    unsigned long long kib;
    char line[80], extra[2], unit[8];
    if(sscanf(field+14,"%79[^\n]",line)!=1 ||
       sscanf(line,"%llu %7s %1s",&kib,unit,extra)!=2 || !eq(unit,"kB") ||
       kib<=48*1024) return 0;
    kib-=48*1024;
    return kib>=BBUP_COMPRESSED_CAP/1024 ? BBUP_COMPRESSED_CAP : kib*1024;
}

struct trust {
    char key_id[33], state[33], boot[65];
    EVP_PKEY *key;
    uint64_t order;
};

static int load_trust(const struct native *system,struct trust *trust)
{
    struct stat st;
    char text[256], key[65], order[11], canonical[256];
    if(lstat(POLICY,&st)<0 || !S_ISREG(st.st_mode) ||
       st.st_dev!=system->partitions[system->active=='A'?2:3] || st.st_uid ||
       st.st_mode&0222 || !read_small(POLICY,text,sizeof text) ||
       sscanf(text,"BBTRUST2\nkey=%32s\npublic=%64s\nstate=%32s\norder=%10[0-9]\n",
              trust->key_id,key,trust->state,order)!=4 || !valid_hex(key,64) || strlen(order)!=10)
        return 0;
    snprintf(canonical,sizeof canonical,"BBTRUST2\nkey=%s\npublic=%s\nstate=%s\norder=%s\n",
             trust->key_id,key,trust->state,order);
    trust->order=strtoull(order,NULL,10);
    if(!eq(text,canonical)) return 0;
    unsigned char bytes[32];
    for(unsigned i=0;i<32;i++) {
        char pair[]={key[i*2],key[i*2+1],0};
        bytes[i]=(unsigned char)strtoul(pair,NULL,16);
    }
    trust->key=EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519,NULL,bytes,sizeof bytes);
    return trust->key!=NULL;
}

static unsigned expected_generation(const char *text)
{
    if(!*text || *text=='0' || strlen(text)>9) return 0;
    unsigned value=0;
    for(;*text;text++) {
        unsigned digit=(unsigned char)*text-'0';
        if(digit>9) return 0;
        value=value*10+digit;
    }
    return value;
}

int main(int argc,char **argv)
{
    struct native system={0};
    struct trust trust={0};
    const char *error="runtime-identity";
    int source=-1, state=-1, gate=-1, preparation=-1;
    struct sigaction handler={.sa_handler=cancel};
    sigemptyset(&handler.sa_mask);
    sigaction(SIGTERM,&handler,NULL);
    sigaction(SIGINT,&handler,NULL);
    signal(SIGPIPE,SIG_IGN);
    if(geteuid()!=0) return 1;
    if(argc==2 && eq(argv[1],"shutdown-gate")) return shutdown_gate();
    if(argc==2 && eq(argv[1],"init-gate")) {
        if(mkdir(GATE,0700)<0) return errno!=EEXIST;
        gate=open_gate();
        if(gate<0) return 1;
        int prep=openat(gate,"prepare",O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,0600);
        int armed=prep<0 ? -1 :
            openat(gate,"armed",O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,0600);
        if(prep>=0) close(prep);
        if(armed>=0) close(armed);
        close(gate);
        if(armed<0) return 1;
        return 0;
    }
    /* Status is advisory. An unread pipe must not hold the shutdown gate. */
    int flags=fcntl(STDOUT_FILENO,F_GETFL);
    if(flags<0 || fcntl(STDOUT_FILENO,F_SETFL,flags|O_NONBLOCK)<0) return 1;
    int status=argc==2 && eq(argv[1],"install-status");
    int floor_query=argc==2 && eq(argv[1],"release-floor");
    int from_fd=argc==6 && eq(argv[1],"install-fd") && eq(argv[2],"--expect-release") &&
        valid_id(argv[3]) && eq(argv[4],"--expect-sha256") && valid_hex(argv[5],64);
    unsigned generation=argc==3?expected_generation(argv[2]):0;
    int ack=(argc==2 || generation) && eq(argv[1],"ack");
    int transaction=argc==2 && eq(argv[1],"transaction-status");
    int inventory=argc==2 && eq(argv[1],"inventory");
    int restoring=(argc==2 || generation) && (eq(argv[1],"restore") || eq(argv[1],"restore-status"));
    if(!transaction && !status && !floor_query && !from_fd && !ack && !inventory && !restoring && (argc!=3 || !eq(argv[1],"install"))) {
        fprintf(stderr,"usage: brickby-update install PACKAGE | transaction-status | ack [GEN] | inventory | release-floor | restore-status [GEN] | restore [GEN]\n");
        return 2;
    }
    if(from_fd && fcntl(3,F_GETFD)<0) {error="package-open"; goto out;}
    if(!namespace_matches_init() || !identify(&system)) goto out;
    error="shutdown-gate";
    gate=open_gate();
    if(gate<0) goto out;
    error="crypto-initialization";
    if(OPENSSL_init_crypto(OPENSSL_INIT_NO_LOAD_CONFIG,NULL)!=1) goto out;
    error="state-directory";
    state=open(STATE "/brickby-ab/" INTEGRATED,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(state<0 || !safe_directory(state)) goto out;
    const struct install_ops ops={&system,authorize,open_target,open_previous,open_confirmed,check_target,write_target,
                                  read_target,flush_target,cancelled,report,report_version};
    if(status || floor_query) {
        struct stat armed;
        if(fstatat(gate,"armed",&armed,AT_SYMLINK_NOFOLLOW)<0 || !S_ISREG(armed.st_mode) || armed.st_size) {
            error="shutdown-or-busy";
            goto out;
        }
    }
    if(inventory) {
        error=brick_inventory(state,&ops);
        goto out;
    }
    if(!transaction && !restoring && !floor_query && !ack && !status) {
        error="preparation-busy";
        preparation=openat(gate,"prepare",O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
        if(preparation<0 || flock(preparation,LOCK_EX|LOCK_NB)<0) goto out;
        error="package-open";
        if(from_fd) {
            int flags=fcntl(3,F_GETFL);
            if(flags>=0 && !(flags&O_PATH) && (flags&O_ACCMODE)==O_RDONLY)
                source=fcntl(3,F_DUPFD_CLOEXEC,4);
            close(3);
        } else source=open(argv[2],O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
        if(source<0) goto out;
    }
    error="immutable-trust";
    if(!load_trust(&system,&trust)) goto out;
    error="boot-profile";
    if(!boot_profile(&system,trust.boot)) goto out;
    struct bbup_policy policy={trust.key_id,trust.key,"brick-ab-v1",trust.boot,
                               trust.state,0};
    if(status) {
        error=brick_install_status(&policy,state,&ops);
        goto out;
    }
    if(transaction) {
        error=brick_transaction_status(&policy,gate,state,&ops,system.active);
        goto out;
    }
    if(ack) {
        error=brick_acknowledge_generation(&policy,gate,state,&ops,generation);
        goto out;
    }
    if(restoring) {
        error=brick_restore_generation(&policy,gate,state,&ops,eq(argv[1],"restore-status"),generation);
        goto out;
    }
    if(floor_query) {
        uint64_t floor=0;
        error=brick_release_floor(state,&policy,&ops,trust.order,&floor);
        if(!error) report(NULL,"release-floor",floor);
        goto out;
    }
    uint64_t budget=staging_budget();
    error="staging-memory-budget";
    if(!budget) goto out;
    policy.compressed_cap=budget;
    error=brick_install_bound(source,&policy,gate,state,&ops,trust.order,
                              from_fd?argv[3]:NULL,from_fd?argv[5]:NULL);
out:
    EVP_PKEY_free(trust.key);
    if(source>=0) close(source);
    if(preparation>=0) close(preparation);
    if(state>=0) close(state);
    if(gate>=0) close(gate);
    if(error) {
        printf("BBINSTALL1\terror\t%s\n",error);
        if((from_fd || (restoring && generation)) && eq(error,"trial-uncertain")) return 19;
        if(ack && generation && (eq(error,"ack-uncertain") || eq(error,"promotion-uncertain"))) return 19;
        if((from_fd || (generation && (restoring || ack))) && eq(error,"cancelled")) return 17;
        return 1;
    }
    if(ack) report(NULL,"acknowledged",0);
    return 0;
}
