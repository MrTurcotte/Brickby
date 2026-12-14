/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "ota.h"
#include <arpa/inet.h>
#include <assert.h>
#include <curl/curl.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/statvfs.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>
#include "test-repository.h"

enum test_mode { SUCCESS, NETWORK, TIMEOUT, LATE_FIRST, EXIT, ALARM, BAD_FD, WORKER_SETUP,
                 CONNECTOR_SETUP, CANCEL, LOW_INITIAL, LOW_METADATA, LOW_DELIVERY, LOW_HANDOFF, SIZED,
                 SWAP, MOUNT_MISSING, WRONG_FS, WRONG_FLAGS, WRONG_CAP, WRONG_NAME, WRONG_OWNER,
                 REPLACED_MOUNT, FULL, WRITE_FULL };

static enum test_mode mode;
static bool completes(void)
{
    return mode==SUCCESS || mode==LOW_HANDOFF || mode==SIZED || mode==REPLACED_MOUNT;
}
static struct trace {
    unsigned requests, partial, retry, worker, connector;
    atomic_bool expired, late, pressure, sampled;
    bool mounted;
} *trace;
static int fixture_connected(int,enum ota_host,int,struct sockaddr_storage *,socklen_t *);
static CURLcode fixture_option(CURL *,CURLoption,...);
static CURLcode fixture_http(CURL *);
static ssize_t fixture_write(int,const void *,size_t);

#undef curl_easy_setopt
#define curl_easy_setopt fixture_option
#define curl_easy_perform fixture_http
#define ota_connected_socket fixture_connected
#define write fixture_write
#include "transport.c"
#undef write
#undef ota_connected_socket
#undef curl_easy_perform
#undef curl_easy_setopt

#define RUNTIME "runtime"
#define STAGE_PATH RUNTIME "/staging"
#define INSTALLER "/proc/self/exe"
static uid_t fixture_euid(void);
static int fixture_fstat(int,struct stat *);
static int fixture_fstatat(int,const char *,struct stat *,int);
static int fixture_fstatfs(int,struct statfs *);
static int fixture_fstatvfs(int,struct statvfs *);
static FILE *fixture_fopen(const char *,const char *);
static int fixture_mount(const char *,const char *,const char *,unsigned long,const void *);
static int fixture_confine(const char *,int,pid_t,bool);
static int fixture_connector(int);

#define main ota_main
#define geteuid fixture_euid
#define fstat fixture_fstat
#define fstatat fixture_fstatat
#define fstatfs fixture_fstatfs
#define fstatvfs fixture_fstatvfs
#define fopen fixture_fopen
#define mount fixture_mount
#define ota_confine fixture_confine
#define ota_connector fixture_connector
#include "main.c"
#undef ota_connector
#undef ota_confine
#undef mount
#undef fopen
#undef fstatvfs
#undef fstatfs
#undef fstatat
#undef fstat
#undef geteuid
#undef main

#define TAG "r0000000004-test"
#define DIGEST "b5d4045c3f466fa91fe2cc6abe79232a1a57cdf104f7a26e716e0a1e2789df78"
static struct response *transfer;

static uid_t fixture_euid(void) { return 0; }
static bool named(int fd,const char *path)
{
    struct stat a,b;
    return fstat(fd,&a)==0 && stat(path,&b)==0 && a.st_dev==b.st_dev && a.st_ino==b.st_ino;
}
static int fixture_fstat(int fd,struct stat *s)
{
    int result=fstat(fd,s);
    if(!result && named(fd,RUNTIME)) s->st_uid=s->st_gid=0;
    if(!result && named(fd,STAGE_PATH)) {
        s->st_uid=mode==WRONG_OWNER?65532:0;
        s->st_gid=0;
        if(trace->mounted) s->st_dev++;
    }
    return result;
}
static int fixture_fstatat(int fd,const char *name,struct stat *st,int flags)
{
    int rc=fstatat(fd,name,st,flags);
    if(!rc && named(fd,STAGE_PATH) && !strcmp(name,".") && trace->mounted) st->st_dev++;
    return rc;
}
static int fixture_fstatfs(int fd,struct statfs *s)
{
    int result=fstatfs(fd,s);
    assert(named(fd,RUNTIME) || named(fd,STAGE_PATH));
    if(!result) s->f_type=named(fd,RUNTIME) || mode!=WRONG_FS?TMPFS_MAGIC:0x2011BAB0;
    return result;
}
static int fixture_fstatvfs(int fd,struct statvfs *s)
{
    assert(named(fd,STAGE_PATH));
    *s=(struct statvfs){.f_frsize=4096,.f_blocks=OTA_CAP/4096,.f_bavail=OTA_CAP/4096,
                        .f_flag=ST_NODEV|ST_NOSUID|ST_NOEXEC};
    if(mode==WRONG_FLAGS) s->f_flag&=~ST_NOEXEC;
    if(mode==WRONG_CAP) s->f_blocks++;
    if(mode==FULL) s->f_bavail=0;
    return 0;
}
static FILE *fixture_fopen(const char *path,const char *access_mode)
{
    static char text[512]; /* The coordinator reads one fixture at a time. */
    int fd;
    if(!strcmp(path,"/proc/meminfo")) {
        unsigned kib=320*1024, swap=mode==SWAP?1024:0;
        if(mode==LOW_INITIAL) kib--;
        if(mode==LOW_METADATA && atomic_load(&trace->pressure)) kib=319*1024;
        if(mode==LOW_DELIVERY && atomic_load(&trace->pressure)) kib=128*1024+3;
        if(mode==LOW_HANDOFF && trace->partial==3 && access(STAGE_PATH "/" PART,F_OK)<0)
            kib=128*1024+3;
        if(mode==SIZED && atomic_load(&trace->pressure)) {
            kib=128*1024+(unsigned)sysconf(_SC_PAGESIZE)/1024;
            atomic_store(&trace->sampled,true);
        }
        snprintf(text,sizeof text,"MemTotal: 1000000 kB\nMemAvailable: %u kB\nSwapTotal: %u kB\n",kib,swap);
    } else if(!strcmp(path,"/proc/self/mountinfo")) {
        const char *source=mode==WRONG_NAME || (mode==REPLACED_MOUNT && trace->partial==3)?
            "other-tmpfs":STAGING_SOURCE;
        snprintf(text,sizeof text,"22 21 0:11 / " STAGE_PATH " rw,nosuid,nodev,noexec - tmpfs %s rw,size=98304k\n",source);
    } else if(sscanf(path,"/proc/self/fdinfo/%d",&fd)==1) {
        bool stage=named(fd,STAGE_PATH);
        assert(stage || named(fd,RUNTIME));
        snprintf(text,sizeof text,"mnt_id: %u\n",stage && trace->mounted?22:21);
    } else return fopen(path,access_mode);
    return fmemopen(text,strlen(text),"r");
}
static int fixture_mount(const char *source,const char *target,const char *type,unsigned long flags,const void *options)
{
    assert(!trace->mounted && !strcmp(source,STAGING_SOURCE) && !strcmp(target,STAGE_PATH) &&
           !strcmp(type,"tmpfs") && flags==(MS_NODEV|MS_NOSUID|MS_NOEXEC) &&
           !strcmp(options,"size=96m,uid=0,gid=0,mode=0700"));
    if(mode==MOUNT_MISSING) {errno=EPERM;return -1;}
    trace->mounted=true;
    return 0;
}
static ssize_t fixture_write(int fd,const void *data,size_t length)
{
    if(mode==WRITE_FULL && named(fd,STAGE_PATH "/" PART)) {errno=ENOSPC;return -1;}
    return write(fd,data,length);
}
static int fixture_confine(const char *root,int channel,pid_t parent,bool connector)
{
    (void)root;
    assert(channel>=0 && getppid()==parent);
    if(connector) {
        trace->connector++;
        return mode==CONNECTOR_SETUP?-1:0;
    }
    trace->worker++;
    return mode==WORKER_SETUP?-1:0;
}
static int fixture_connected(int channel,enum ota_host host,int timeout,
                             struct sockaddr_storage *peer,socklen_t *length)
{
    assert(host==OTA_API && timeout>0 && timeout<=10000);
    unsigned request=++trace->requests;
    if(mode==CONNECTOR_SETUP) {
        assert(request==1);
        return ota_connected_socket(channel,host,timeout,peer,length);
    }
    if(mode==LATE_FIRST && request==4)
        return ota_connected_socket(channel,host,timeout,peer,length);
    if(request==5) {
        struct stat st;
        assert(transfer && fstat(transfer->fd,&st)==0 && !st.st_size);
        trace->retry++;
        return ota_connected_socket(channel,host,timeout,peer,length);
    }
    assert(request<=4);
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(443),
                             .sin_addr={.s_addr=htonl(0x8c527403)}};
    memcpy(peer,&addr,sizeof addr);
    *length=sizeof addr;
    return open("/dev/null",O_RDONLY|O_CLOEXEC);
}
static CURLcode fixture_option(CURL *handle,CURLoption option,...)
{
    (void)handle;
    if(option==CURLOPT_WRITEDATA) {
        va_list args;
        va_start(args,option);
        transfer=va_arg(args,struct response *);
        va_end(args);
    }
    return CURLE_OK;
}
static CURLcode fixture_http(CURL *handle)
{
    (void)handle;
    static const char *const metadata[]={repository_fixture,
        "{\"id\":1,\"tag_name\":\"" TAG "\",\"draft\":false,\"prerelease\":false,\"published_at\":\"x\"}",
        "[{\"id\":3,\"size\":3,\"name\":\"brick-ab-v1-" TAG ".bbup\",\"state\":\"uploaded\","
        "\"digest\":\"sha256:" DIGEST "\"}]"};
    unsigned request=trace->requests;
    assert(request>=1 && request<=4);
    static char header[]="HTTP/2 200\r\n", bytes[]="ABC";
    assert(headers(header,1,sizeof header-1,transfer)==sizeof header-1);
    if(request<4) {
        if(mode==LOW_METADATA) {
            atomic_store(&trace->pressure,true);
            for(;;) pause();
        }
        const char *json=metadata[request-1];
        assert(body((char *)json,1,strlen(json),transfer)==strlen(json));
        return CURLE_OK;
    }
    if(mode==WRITE_FULL) {
        assert(body(bytes,1,1,transfer)==0);
        return CURLE_WRITE_ERROR;
    }
    size_t length=completes() && mode!=SIZED?3:1;
    assert(body(bytes,1,length,transfer)==length);
    trace->partial=(unsigned)length;
    if(mode==SIZED) {
        atomic_store(&trace->pressure,true);
        for(unsigned i=0;!atomic_load(&trace->sampled) && i<2000;i++) usleep(1000);
        assert(atomic_load(&trace->sampled) && body(bytes+1,1,2,transfer)==2);
        trace->partial=3;
    }
    if(mode==LOW_DELIVERY || mode==CANCEL) {
        if(mode==CANCEL) assert(kill(getppid(),SIGTERM)==0);
        else atomic_store(&trace->pressure,true);
        for(;;) pause();
    }
    return completes()?CURLE_OK:CURLE_RECV_ERROR;
}

static int fixture_connector(int channel)
{
    unsigned char host;
    /* Only a retry uses the real IPC. Earlier socket acquisitions are mocked. */
    ssize_t n=read(channel,&host,1);
    if(!n) return 0;
    assert(n==1 && host==OTA_API && trace->requests==(mode==LATE_FIRST?4:5));
    if(mode==EXIT) return 1;
    if(mode==ALARM) {raise(SIGALRM);abort();}
    if(mode==TIMEOUT || mode==LATE_FIRST) {
        for(unsigned i=0;!atomic_load(&trace->expired) && i<2000;i++) usleep(1000);
        assert(atomic_load(&trace->expired) && write(channel,&host,1)==1);
        atomic_store(&trace->late,true);
    } else if(mode==NETWORK) {
        assert(write(channel,&host,1)==1);
    } else {
        assert(mode==BAD_FD);
        int fd=open("/dev/null",O_RDONLY|O_CLOEXEC);
        struct iovec body={.iov_base=&host,.iov_len=1};
        union {struct cmsghdr align; unsigned char buf[CMSG_SPACE(sizeof fd)];} control={0};
        struct msghdr msg={.msg_iov=&body,.msg_iovlen=1,.msg_control=control.buf,
                           .msg_controllen=sizeof control.buf};
        struct cmsghdr *rights=CMSG_FIRSTHDR(&msg);
        rights->cmsg_level=SOL_SOCKET;
        rights->cmsg_type=SCM_RIGHTS;
        rights->cmsg_len=CMSG_LEN(sizeof fd);
        memcpy(CMSG_DATA(rights),&fd,sizeof fd);
        assert(fd>=0 && sendmsg(channel,&msg,0)==1 && close(fd)==0);
    }
    assert(read(channel,&host,1)==0); /* Never resynchronize after ambiguity. */
    return 0;
}

int __real_poll(struct pollfd *,nfds_t,int);
int __wrap_poll(struct pollfd *fd,nfds_t count,int timeout)
{
    struct stat st;
    if((mode!=TIMEOUT && mode!=LATE_FIRST) || count!=1 ||
       fstat(fd[0].fd,&st)<0 || !S_ISSOCK(st.st_mode)) return __real_poll(fd,count,timeout);
    assert(timeout==10000 && __real_poll(fd,count,10)==0);
    atomic_store(&trace->expired,true);
    /* Deliberately queue a late reply before returning the expired wait. */
    for(unsigned i=0;!atomic_load(&trace->late) && i<2000;i++) usleep(1000);
    assert(atomic_load(&trace->late));
    return 0;
}

static void run(enum test_mode item,int wanted,const char *terminal,unsigned requests)
{
    mode=item;
    *trace=(struct trace){0};
    trace->mounted=item>=WRONG_FS && item<=WRONG_OWNER;
    int input[2], output[2];
    assert(pipe(input)==0 && pipe(output)==0);
    static const char token[]="github_pat_synthetic\n";
    assert(write(input[1],token,sizeof token-1)==sizeof token-1 && close(input[1])==0);
    fflush(stdout);
    pid_t child=fork();
    assert(child>=0);
    if(!child) {
        close(output[0]);
        assert(dup2(output[1],STDOUT_FILENO)==STDOUT_FILENO &&
               dup2(input[0],STDIN_FILENO)==STDIN_FILENO);
        close(output[1]);
        close(input[0]);
        char *argv[]={"brickby-ota","install",TAG,NULL};
        int rc=ota_main(3,argv), status;
        assert(waitpid(-1,&status,WNOHANG)<0 && errno==ECHILD);
        _exit(rc);
    }
    close(output[1]);
    close(input[0]);
    int status;
    assert(waitpid(child,&status,0)==child && WIFEXITED(status));
    char records[512]={0};
    ssize_t length=read(output[0],records,sizeof records-1);
    close(output[0]);
    assert(length>0);
    if(WEXITSTATUS(status)!=wanted || !strstr(records,terminal)) {
        fprintf(stderr,"fixture %d status %d output <%s>\n",item,WEXITSTATUS(status),records);
        abort();
    }
    assert(trace->requests==requests && trace->retry==(requests==5) &&
           trace->partial==(completes()?3:requests>=4 && item!=LATE_FIRST && item!=WRITE_FULL?1:0));
    if(item==TIMEOUT || item==LATE_FIRST) assert(atomic_load(&trace->expired) && atomic_load(&trace->late));
    bool handed=item==SUCCESS || item==SIZED;
    assert((strstr(records,"\thandoff\n")!=NULL)==handed);
    assert((access("installer-called",F_OK)==0)==handed);
    if(handed) assert(unlink("installer-called")==0);
    if(!requests && item!=WORKER_SETUP) assert(!trace->worker && !trace->connector);
    assert(access(STAGE_PATH "/" PART,F_OK)<0 && errno==ENOENT);
    FILE *guard=fopen(STAGE_PATH "/unrelated","r");
    assert(guard && fgetc(guard)=='Z' && fgetc(guard)==EOF && fclose(guard)==0);
    guard=fopen("target","r");
    assert(guard && fgetc(guard)=='K' && fgetc(guard)==EOF && fclose(guard)==0);
    static const char *const names[]={
        [SUCCESS]="verified transfer", [NETWORK]="partial then clean no-socket reply",
        [TIMEOUT]="partial then retry timeout with late reply", [LATE_FIRST]="first asset request expired with no retry",
        [EXIT]="partial then connector exit", [ALARM]="partial then connector alarm",
        [BAD_FD]="partial then invalid descriptor", [WORKER_SETUP]="worker confinement failure",
        [CONNECTOR_SETUP]="connector confinement failure", [CANCEL]="transfer cancellation",
        [LOW_INITIAL]="initial memory below reserve plus two capped copies",
        [LOW_METADATA]="memory falls before validated metadata",
        [LOW_DELIVERY]="memory falls after a partial write", [LOW_HANDOFF]="memory falls at handoff",
        [SIZED]="validated actual package size and resident page credit",
        [SWAP]="staging refused with swap", [MOUNT_MISSING]="dedicated mount unavailable",
        [WRONG_FS]="incorrect staging filesystem", [WRONG_FLAGS]="missing staging protection",
        [WRONG_CAP]="incorrect staging capacity", [WRONG_NAME]="incorrect staging mount identity",
        [WRONG_OWNER]="incorrect staging ownership", [REPLACED_MOUNT]="mount replaced before handoff",
        [FULL]="insufficient free tmpfs capacity", [WRITE_FULL]="tmpfs ENOSPC while writing"};
    printf("PASS transfer: %s -> %d (%s)\n",names[item],wanted,terminal);
}

int main(int argc,char **argv)
{
    if(argc>1) {
        if(argc==2 && !strcmp(argv[1],"install-status")) _exit(0);
        char content[3];
        assert(argc==6 && !strcmp(argv[1],"install-fd") && !strcmp(argv[3],TAG) &&
               !strcmp(argv[5],DIGEST) && pread(3,content,3,0)==3 && !memcmp(content,"ABC",3));
        int record=open("installer-called",O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,0600);
        assert(record>=0 && close(record)==0);
        _exit(0);
    }
    char work[]="/tmp/ota-transfer.XXXXXX";
    int cwd=open(".",O_RDONLY|O_DIRECTORY);
    assert(cwd>=0 && mkdtemp(work) && chdir(work)==0 && mkdir(RUNTIME,0700)==0 &&
           mkdir(STAGE_PATH,0700)==0);
    int guard=open(STAGE_PATH "/unrelated",O_CREAT|O_EXCL|O_WRONLY,0600);
    assert(guard>=0 && write(guard,"Z",1)==1 && close(guard)==0);
    guard=open("target",O_CREAT|O_EXCL|O_WRONLY,0600);
    assert(guard>=0 && write(guard,"K",1)==1 && close(guard)==0);
    trace=mmap(NULL,sizeof *trace,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    assert(trace!=MAP_FAILED);
    run(SUCCESS,0,"installer-exit\t0",4);
    run(NETWORK,13,"error\tnetwork",5);
    run(TIMEOUT,13,"error\tnetwork",5);
    run(LATE_FIRST,13,"error\tnetwork",4);
    run(EXIT,13,"error\tconnector-failed",5);
    run(ALARM,13,"error\tnetwork",5);
    run(BAD_FD,14,"error\tworker-isolation",5);
    run(WORKER_SETUP,14,"error\tworker-isolation",0);
    run(CONNECTOR_SETUP,14,"error\tconnector-isolation",1);
    run(CANCEL,17,"error\tcancelled",4);
    run(LOW_INITIAL,16,"error\tinsufficient-memory",0);
    run(LOW_METADATA,16,"error\tinsufficient-memory",1);
    run(LOW_DELIVERY,16,"error\tinsufficient-memory",4);
    run(LOW_HANDOFF,16,"error\tinsufficient-memory",4);
    run(SIZED,0,"installer-exit\t0",4);
    run(SWAP,16,"error\tinsufficient-memory",0);
    run(MOUNT_MISSING,16,"error\tdownload-storage",0);
    run(WRONG_FS,16,"error\tdownload-storage",0);
    run(WRONG_FLAGS,16,"error\tdownload-storage",0);
    run(WRONG_CAP,16,"error\tdownload-storage",0);
    run(WRONG_NAME,16,"error\tdownload-storage",0);
    run(WRONG_OWNER,16,"error\tdownload-storage",0);
    run(REPLACED_MOUNT,16,"error\tdownload-storage",4);
    run(FULL,16,"error\tdownload-storage",0);
    run(WRITE_FULL,16,"error\tstorage",4);
    assert(unlink("target")==0 && unlink(STAGE_PATH "/unrelated")==0 &&
           rmdir(STAGE_PATH)==0 && rmdir(RUNTIME)==0 &&
           fchdir(cwd)==0 && close(cwd)==0 && rmdir(work)==0 && munmap(trace,sizeof *trace)==0);
}
