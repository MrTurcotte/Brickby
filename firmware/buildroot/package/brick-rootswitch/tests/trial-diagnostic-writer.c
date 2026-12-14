/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Live production writer and socket lifecycle. Only the p4 block device
 * lookup and deliberate syscall failures are synthetic. No device access. */
#define main rootswitch_main
#include "../src/rootswitch.c"
#undef main
#include <assert.h>

#define BOOT "01234567-89ab-cdef-0123-456789abcdef"
#define HEX "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

static int gate[2], entered[2], discarded[3];
static int fail_socketpair, fail_fork;
static pid_t writer_pid;
static dev_t fixture_device;
static int checked_receive;

int __real_socketpair(int,int,int,int[2]);
pid_t __real_fork(void);
ssize_t __real_recv(int,void *,size_t,int);
int __real_fstatat(int,const char *,struct stat *,int);

int __wrap_socketpair(int domain,int type,int protocol,int pair[2])
{
    if(fail_socketpair) {errno=EMFILE; return -1;}
    return __real_socketpair(domain,type,protocol,pair);
}

pid_t __wrap_fork(void)
{
    if(fail_fork) {errno=EAGAIN; return -1;}
    writer_pid=__real_fork();
    return writer_pid;
}

int __wrap_fstatat(int fd,const char *name,struct stat *st,int flags)
{
    if(eq(name,"dev/mmcblk0p4")) {
        *st=(struct stat){.st_mode=S_IFBLK,.st_rdev=fixture_device};
        return 0;
    }
    return __real_fstatat(fd,name,st,flags);
}

ssize_t __wrap_recv(int fd,void *buf,size_t size,int flags)
{
    if(writer_pid==0 && !checked_receive++) {
        struct sigaction action;
        assert(sigaction(SIGTERM,NULL,&action)==0 && action.sa_handler==SIG_DFL);
        for(size_t i=0;i<sizeof discarded/sizeof discarded[0];i++)
            assert(fcntl(discarded[i],F_GETFD)<0 && errno==EBADF);
        close(entered[0]);
        close(gate[1]);
        assert(write(entered[1],"R",1)==1);
        close(entered[1]);
        char release;
        assert(read(gate[0],&release,1)==1);
        close(gate[0]);
    }
    return __real_recv(fd,buf,size,flags);
}

/* The writer must be gone and automatically reaped. A waitable exit is a
 * failure, as is a live child after the bounded observation period. */
static void reaped(void)
{
    for(unsigned i=0;i<400;i++) {
        pid_t result=waitpid(writer_pid,NULL,WNOHANG);
        if(result<0 && errno==ECHILD) return;
        assert(result==0);
        usleep(5000);
    }
    assert(!"diagnostic child was not reaped");
}

static int start_writer(int proc)
{
    assert(pipe(gate)==0 && pipe(entered)==0);
    int writer=diag_writer(proc,discarded,sizeof discarded/sizeof discarded[0]);
    assert(writer>=0 && writer_pid>0);
    close(entered[1]);
    close(gate[0]);
    char ready;
    assert(read(entered[0],&ready,1)==1 && ready=='R');
    close(entered[0]);
    for(size_t i=0;i<sizeof discarded/sizeof discarded[0];i++)
        assert(fcntl(discarded[i],F_GETFD)>=0);
    return writer;
}

int main(void)
{
    alarm(12);
    int probe[2];
    if(socketpair(AF_UNIX,SOCK_SEQPACKET,0,probe)<0) {
        assert(errno==EPERM || errno==EACCES);
        puts("SKIP: diagnostic socketpair denied");
        return 0;
    }
    close(probe[0]); close(probe[1]);

    char directory[]="/tmp/brick-diag-lifecycle.XXXXXX";
    assert(mkdtemp(directory));
    int proc=open(directory,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(proc>=0);
    const char *paths[]={"1","1/root","1/root/var","1/root/var/lib",
        "1/root/var/lib/state","1/root/var/lib/state/brickby-ab","1/root/" DIAG_STATE};
    for(size_t i=0;i<sizeof paths/sizeof paths[0];i++) assert(mkdirat(proc,paths[i],0700)==0);
    int dir=openat(proc,"1/root/" DIAG_STATE,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(dir>=0);
    struct stat st;
    assert(fstat(dir,&st)==0);
    fixture_device=st.st_dev;
    for(size_t i=0;i<sizeof discarded/sizeof discarded[0];i++)
        assert((discarded[i]=open("/dev/null",O_RDONLY|O_CLOEXEC))>=0);

    struct sigaction shutdown={.sa_handler=supervisor_signal}, pipe_default={.sa_handler=SIG_DFL};
    assert(sigaction(SIGTERM,&shutdown,NULL)==0 && sigaction(SIGPIPE,&pipe_default,NULL)==0);
    assert(diag_reap_children());
    struct state state={.gen=7,.good='A',.trial='B',.phase="attempted",.result="pending",
        .id="fixture",.expected={.version="v2",.payload=HEX,.image=HEX}}, current;
    struct trial_diagnostic diag={.boot=BOOT,.milestone="challenge-sent",.event="none",.terminal="none"};
    assert(store(dir,&state)==STORE_DURABLE);

    fail_socketpair=1;
    assert(diag_writer(proc,discarded,3)<0 && errno==EMFILE);
    fail_socketpair=0;
    fail_fork=1;
    assert(diag_writer(proc,discarded,3)<0);
    fail_fork=0;
    assert(!diag_send(-1,&diag,&state));
    assert(load(dir,&current)==1 && current.gen==7 && eq(current.phase,"attempted"));

    int writer=start_writer(proc);
    int sent=diag_send(writer,&diag,&state);
    if(sent) {
        diag.terminal="peer-eof";
        assert(diag_send(writer,&diag,&state));
        /* The child is blocked before recv. Saturate the queue and check
         * that the production sender fails immediately instead of waiting. */
        unsigned count=0;
        while(count<4096 && diag_send(writer,&diag,&state)) count++;
        assert(count<4096 && (errno==EAGAIN || errno==EWOULDBLOCK));
    } else {
        assert(errno==EPERM || errno==EACCES);
        puts("SKIP: sandbox denied live diagnostic sends");
    }
    assert(write(gate[1],"G",1)==1);
    close(gate[1]);
    close(writer);
    reaped();
    if(sent) {
        char final[DIAG_LIMIT];
        assert(read_text(dir,DIAGNOSTIC,final,sizeof final) && strstr(final,"\tpeer-eof\t"));
        assert(unlinkat(dir,DIAGNOSTIC,0)==0);
    }

    writer=start_writer(proc);
    assert(kill(writer_pid,SIGTERM)==0);
    reaped();
    close(gate[1]);
    /* SIGPIPE is at its default disposition. MSG_NOSIGNAL must protect us. */
    assert(!diag_send(writer,&diag,&state));
    if(sent) assert(errno==EPIPE || errno==ECONNRESET);
    close(writer);

    assert(load(dir,&current)==1);
    struct health_challenge challenge={0};
    uint64_t now=monotonic_ns();
    assert(health_begin(&challenge,&state,BOOT,HEX,now,now,1));
    char response[HEALTH_PACKET];
    int size=health_frame(&challenge,1,response,sizeof response);
    const char *failure=NULL;
    assert(size>0 && flock(dir,LOCK_EX)==0);
    assert(publish_health(dir,&current,&challenge,response,(size_t)size,&failure)==STORE_DURABLE);
    assert(load(dir,&current)==1 && current.good=='B' && current.gen==8 && eq(current.result,"success"));

    assert(!shutdown_requested);
    assert(raise(SIGTERM)==0 && shutdown_requested);
    assert(unlinkat(dir,RECORD,0)==0 && close(dir)==0);
    for(size_t i=sizeof paths/sizeof paths[0];i>0;i--) assert(unlinkat(proc,paths[i-1],AT_REMOVEDIR)==0);
    for(size_t i=0;i<sizeof discarded/sizeof discarded[0];i++) close(discarded[i]);
    assert(close(proc)==0 && rmdir(directory)==0);
    printf("PASS: production writer closes inherited descriptors, resets SIGTERM, is auto-reaped; diagnostic failures leave confirmation intact%s\n",
           sent ? "; nonblocking saturation and SIGPIPE protection verified" : "");
}
