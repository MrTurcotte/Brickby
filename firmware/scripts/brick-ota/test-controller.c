/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include <assert.h>
#include <signal.h>
#include <sys/wait.h>

static pid_t waiting_for;
static unsigned wait_calls, relayed;

static pid_t fixture_waitpid(pid_t child,int *status,int options)
{
    if(child==waiting_for) {
        /* Deliver cancellation after await checked stop, before it waits. */
        if(++wait_calls==1) assert(raise(SIGTERM)==0);
        if(wait_calls==2) assert(raise(SIGHUP)==0);
        assert(options==WNOHANG);
    }
    return waitpid(child,status,options);
}

static int fixture_kill(pid_t child,int sig)
{
    if(child==waiting_for) {
        assert(sig==SIGTERM && relayed++==0);
    }
    return kill(child,sig);
}

#define waitpid fixture_waitpid
#define kill fixture_kill
#define INSTALLER "/proc/self/exe"
#define main ota_main
#include "main.c"
#undef main
#undef kill
#undef waitpid
#include <sys/resource.h>

static void cancel_at_wait(int status)
{
    struct sigaction action={.sa_handler=cancel},term,hangup;
    sigemptyset(&action.sa_mask);
    assert(sigaction(SIGTERM,&action,&term)==0 && sigaction(SIGHUP,&action,&hangup)==0);
    sigset_t signals,previous;
    sigemptyset(&signals);
    sigaddset(&signals,SIGTERM);
    assert(sigprocmask(SIG_BLOCK,&signals,&previous)==0);
    pid_t child=fork();
    assert(child>=0);
    if(!child) {
        int sig;
        assert(sigwait(&signals,&sig)==0 && sig==SIGTERM);
        _exit(status);
    }
    assert(sigprocmask(SIG_SETMASK,&previous,NULL)==0);
    waiting_for=child;
    relayed=wait_calls=0;
    assert(await(child,-1,-1,NULL,NULL,NULL)==status);
    assert(relayed==1 && wait_calls>=2);
    int result;
    assert(waitpid(child,&result,WNOHANG)<0 && errno==ECHILD);
    waiting_for=0;
    stop=0;
    assert(sigaction(SIGTERM,&term,NULL)==0 && sigaction(SIGHUP,&hangup,NULL)==0);
}

static void input_policy(void)
{
    pid_t child=fork();
    assert(child>=0);
    if(!child) {
        assert(close(STDIN_FILENO)==0 || errno==EBADF);
        assert(prepare_input()==(bool)OTA_PUBLIC);
        assert(open("/dev/null",O_RDONLY|O_CLOEXEC)==STDIN_FILENO);
        assert(prepare_input()==(bool)OTA_PUBLIC);
        if(!OTA_PUBLIC) close(STDIN_FILENO);

        int input[2];
        assert(pipe(input)==0 && input[0]==STDIN_FILENO);
        assert(prepare_input());
        if(OTA_PUBLIC) {
            assert(fcntl(STDIN_FILENO,F_GETFD)<0 && errno==EBADF);
            /* The controller can reuse fd 0 for an internal descriptor. */
            assert(open("/dev/null",O_RDONLY|O_CLOEXEC)==STDIN_FILENO);
        }

        int retained=fcntl(input[1],F_DUPFD_CLOEXEC,3);
        assert(retained>=3 && worker_descriptors(-1,retained,-1,-1));
        assert(fcntl(retained,F_GETFD)>=0);
        assert(fcntl(input[1],F_GETFD)<0 && errno==EBADF);
        if(OTA_PUBLIC) {
            assert(fcntl(STDIN_FILENO,F_GETFD)<0 && errno==EBADF);
        } else {
            assert(write(retained,"x",1)==1);
            char byte;
            assert(read(STDIN_FILENO,&byte,1)==1 && byte=='x');
        }
        _exit(0);
    }
    int status;
    assert(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==0);
    puts(OTA_PUBLIC?"PASS: public coordinator discards stdin and worker drops unneeded fd 0":
                    "PASS: development coordinator requires a read-only pipe and worker retains stdin");
}

int main(int argc,char **argv)
{
    if(argc==2 && !strcmp(argv[1],"install-status")) {
        assert(fcntl(STDIN_FILENO,F_GETFD)<0 && errno==EBADF);
        return 0;
    }
    if(argc>1) {
        assert(argc==6 && !strcmp(argv[1],"install-fd") &&
               !strcmp(argv[2],"--expect-release") && !strcmp(argv[3],"r0000000004-test") &&
               !strcmp(argv[4],"--expect-sha256") && ota_hex(argv[5]));
        char bytes[3];
        assert(fcntl(3,F_GETFL)>=0 && (fcntl(3,F_GETFL)&O_ACCMODE)==O_RDONLY &&
               pread(3,bytes,sizeof bytes,0)==sizeof bytes && !memcmp(bytes,"ABC",3));
        puts("BBINSTALL1\tfixture");
        return argv[5][0]=='a'?19:argv[5][0]=='b'?0:17;
    }
    input_policy();
    cancel_at_wait(17);
    cancel_at_wait(19);
    cancel_at_wait(0);
    puts("PASS: wait transition relays one cancellation and preserves cancelled, uncertain and ready exits");
    assert(installer(-1,NULL,NULL)==0);
    char path[]="/tmp/ota-controller.XXXXXX";
    assert(mkdtemp(path));
    int dir=open(path,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(dir>=0);
    int owner=openat(dir,"unrelated",O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    assert(owner>=0 && write(owner,"preserve",8)==8);
    assert(symlinkat("unrelated",dir,PART)==0);
    assert(new_part(dir)<0);
    assert(unlinkat(dir,PART,0)==0);
    int stale=new_part(dir);
    assert(stale>=0 && write(stale,"partial",7)==7 && close(stale)==0);
    int part=new_part(dir);
    assert(part>=0 && write(part,"ABC",3)==3);
    int completed=openat(dir,PART,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
    assert(completed>=0);
    struct ota_result expected={.id=1,.size=3,
        .digest="b5d4045c3f466fa91fe2cc6abe79232a1a57cdf104f7a26e716e0a1e2789df78"};
    assert(check_bytes(completed,part,&expected));
    assert(same_mount(dir,part) && same_entry(dir,PART,completed));
    const char *tag="r0000000004-test";
    assert(installer(completed,tag,expected.digest)==0);
    expected.digest[0]='a';
    assert(installer(completed,tag,expected.digest)==19);
    expected.digest[0]='c';
    assert(installer(completed,tag,expected.digest)==17);
    expected.digest[0]='b';
    stop=SIGTERM;
    assert(installer(completed,tag,expected.digest)==17);
    stop=0;
    assert(lseek(completed,0,SEEK_SET)==0);
    stop=SIGTERM;
    assert(!check_bytes(completed,part,&expected));
    stop=0;
    int replacement=openat(dir,"replacement",O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    assert(replacement>=0 && write(replacement,"ABC",3)==3 && lseek(replacement,0,SEEK_SET)==0);
    assert(!check_bytes(replacement,part,&expected));
    assert(lseek(completed,0,SEEK_SET)==0 && pwrite(part,"D",1,0)==1);
    assert(!check_bytes(completed,part,&expected));
    assert(!free_space(dir,UINT64_MAX)); /* huge but non-overflowing */
    pid_t parent=getpid(), child=fork();
    assert(child>=0);
    if(!child) {
        assert(ota_confine("/no-such-ota-fixture",-1,parent,false)<0);
        struct rlimit resources={0};
        assert(getrlimit(RLIMIT_FSIZE,&resources)==0 && resources.rlim_cur==OTA_CAP &&
               resources.rlim_max==OTA_CAP);
        signal(SIGXFSZ,SIG_IGN);
        assert(ftruncate(part,OTA_CAP+1)<0 && errno==EFBIG);
        _exit(0);
    }
    assert(await(child,part,-1,NULL,NULL,NULL)==0);
    child=fork();
    assert(child>=0);
    if(!child) {default_signals(); for(;;) pause();}
    stop=SIGTERM;
    assert(await(child,part,-1,NULL,NULL,NULL)==128+SIGTERM);
    stop=0;
    char guard[9]={0};
    assert(pread(owner,guard,8,0)==8 && !strcmp(guard,"preserve"));
    close(replacement);
    close(completed);
    close(part);
    close(owner);
    assert(unlinkat(dir,PART,0)==0 && unlinkat(dir,"replacement",0)==0 &&
           unlinkat(dir,"unrelated",0)==0 && close(dir)==0 && rmdir(path)==0);
    puts("PASS: regular-file bounds, stale and hostile names, substitution, cancellation and hard worker cap");
}
