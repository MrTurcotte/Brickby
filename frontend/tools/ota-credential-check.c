/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "brick_native/updates_menu.h"
#if !BRICK_NATIVE_OTA_PUBLIC
#include "brick_native/ota_credential.h"
#endif
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define TAG "r0000000007-fixture"
#define HASH "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define SCAN_PAT "github_pat_synthetic_scan"
#define INSTALL_PAT "github_pat_synthetic_install"
extern char **environ;

static int child(int argc,char **argv)
{
    assert(environ && !environ[0] && !strcmp(argv[0],"/proc/self/exe"));
    bool local=!strcmp(argv[1],"transaction-status");
    bool install=!strcmp(argv[1],"install");
    assert(install ? argc==3 && !strcmp(argv[2],TAG) : argc==2);
    if (local || BRICK_NATIVE_OTA_PUBLIC) {
        assert(fcntl(STDIN_FILENO,F_GETFD)<0 && errno==EBADF);
    } else {
        const char *want=install?INSTALL_PAT "\n":SCAN_PAT "\n";
        char input[258]={0};
        assert(read(STDIN_FILENO,input,sizeof input)==(ssize_t)strlen(want) && !strcmp(input,want));
        assert(read(STDIN_FILENO,input,1)==0);
        assert(write(STDERR_FILENO,input,strlen(input))==(ssize_t)strlen(input));
        explicit_bzero(input,sizeof input);
    }
    const char *output=local?"BBINSTALL1\tstate-stable\t6\n":
        install?"BBINSTALL1\terror\ttransaction-busy\nBBOTA1\terror\tinstaller-not-ready\n":
        "BBOTA1\tchecking\nBBOTA1\tavailable\t" TAG "\t71\t81\t8388608\t" HASH "\n";
    assert(write(STDOUT_FILENO,output,strlen(output))==(ssize_t)strlen(output));
    return install?12:0;
}

static void finish(enum updater_state state)
{
    for (unsigned i=0;i<4000 && updater_status()->state==UPDATER_RUNNING;i++) {
        updater_poll();
        nanosleep(&(struct timespec){.tv_nsec=1000000},NULL);
    }
    const struct updater_view *view=updater_status();
    assert(view->state==state);
    assert(!view->detail || !strstr(view->detail,"github_pat_"));
    assert(!strstr(view->release.tag,"github_pat_"));
    assert(waitpid(-1,NULL,WNOHANG)<0 && errno==ECHILD);
}

#if !BRICK_NATIVE_OTA_PUBLIC
static bool fail_lock,fail_pipe,fail_fork;
static unsigned wiped;

int __real_mlock(const void *addr,size_t length);
int __wrap_mlock(const void *addr,size_t length)
{
    if (fail_lock) { errno=EPERM; return -1; }
    return __real_mlock(addr,length);
}

int __real_munmap(void *addr,size_t length);
int __wrap_munmap(void *addr,size_t length)
{
    const unsigned char *secret=addr;
    assert(length==258);
    for (size_t i=0;i<length;i++) assert(!secret[i]);
    wiped++;
    return __real_munmap(addr,length);
}

int __real_pipe2(int p[2],int flags);
int __wrap_pipe2(int p[2],int flags)
{
    if (fail_pipe) { errno=EMFILE; return -1; }
    return __real_pipe2(p,flags);
}

pid_t __real_fork(void);
pid_t __wrap_fork(void)
{
    if (fail_fork) { errno=EAGAIN; return -1; }
    return __real_fork();
}

struct entry {
    const char *input;
    struct updates_session *session;
    enum updates_action action;
    bool cancel, restricted, confirmed, inspect;
    unsigned edits, submissions;
    int borrowed;
    enum updater_start_result launch;
};

static bool edit(char *buffer,int capacity,void *context)
{
    struct entry *e=context;
    assert(capacity==258 && !buffer[0] && prctl(PR_GET_DUMPABLE,0,0,0,0)==0);
    memcpy(buffer,e->input,strlen(e->input)+1);
    e->edits++;
    return !e->cancel;
}

static void submit(int fd,void *context)
{
    struct entry *e=context;
    struct stat st;
    assert(prctl(PR_GET_DUMPABLE,0,0,0,0)==0);
    assert(fd>=3 && fcntl(fd,F_GETFD)==FD_CLOEXEC && (fcntl(fd,F_GETFL)&O_ACCMODE)==O_RDONLY);
    assert(fstat(fd,&st)==0 && S_ISFIFO(st.st_mode));
    e->submissions++;
    e->borrowed=fd;
    if (e->inspect) {
        char input[258];
        size_t length=strlen(e->input);
        assert(read(fd,input,sizeof input)==(ssize_t)(length+1) &&
               !memcmp(input,e->input,length) && input[length]=='\n');
        assert(read(fd,input,1)==0); /* Writer was closed before submission. */
        explicit_bzero(input,sizeof input);
        return;
    }
    e->launch=updates_begin(e->session,updater_status(),false,e->restricted,
                            e->action,e->confirmed,fd);
}

static void attempt(struct entry *e,enum ota_credential_result expected)
{
    int dumpable=prctl(PR_GET_DUMPABLE,0,0,0,0);
    unsigned before=wiped;
    e->borrowed=-1;
    e->edits=e->submissions=0;
    assert(ota_credential_prompt(edit,submit,e)==expected);
    assert(wiped==before+1 && prctl(PR_GET_DUMPABLE,0,0,0,0)==dumpable);
    assert(e->submissions==(expected==OTA_CREDENTIAL_SUBMITTED));
    if (e->borrowed>=0) assert(fcntl(e->borrowed,F_GETFD)<0 && errno==EBADF);
}
#endif

int main(int argc,char **argv)
{
    if (argc>1) _exit(child(argc,argv));
    struct updates_session session={0};
    assert(updates_begin(&session,updater_status(),BRICK_NATIVE_OTA_PUBLIC,false,
                         UPDATES_RECONCILE,false,-1)==UPDATER_STARTED);
    finish(UPDATER_LOCAL_STATUS);
#if BRICK_NATIVE_OTA_PUBLIC
    int channel[2];
    assert(pipe2(channel,O_CLOEXEC)==0);
    assert(updater_start(UPDATER_DISCOVER,NULL,channel[0],false)==UPDATER_ARGUMENT);
    assert(close(channel[0])==0 && close(channel[1])==0);
    assert(updates_begin(&session,updater_status(),true,false,UPDATES_CHECK,false,-1)==UPDATER_STARTED);
    finish(UPDATER_AVAILABLE);
    assert(updates_begin(&session,updater_status(),true,false,UPDATES_INSTALL,true,-1)==UPDATER_STARTED);
    finish(UPDATER_FAILED);
    puts("PASS public mode rejects credential descriptors and invokes discovery, install and local status without stdin");
#else
    struct entry e={.input=SCAN_PAT,.session=&session,.action=UPDATES_CHECK,.cancel=true};
    attempt(&e,OTA_CREDENTIAL_CANCELLED);
    assert(e.edits==1 && updater_status()->state==UPDATER_LOCAL_STATUS);
    e.cancel=false;
    const char *invalid[]={"","github_pat_","github_pat_a\nb","github_pat_a b","github_pat_a-","ghp_synthetic"};
    for (unsigned i=0;i<sizeof invalid/sizeof invalid[0];i++) {
        e.input=invalid[i];
        attempt(&e,OTA_CREDENTIAL_INVALID);
    }
    char longest[258]="github_pat_";
    memset(longest+11,'x',246);
    e.input=longest;
    attempt(&e,OTA_CREDENTIAL_INVALID);
    longest[256]=0;
    e.inspect=true;
    attempt(&e,OTA_CREDENTIAL_SUBMITTED);
    e.inspect=false;
    e.input=SCAN_PAT;
    fail_lock=true;
    attempt(&e,OTA_CREDENTIAL_UNAVAILABLE);
    assert(!e.edits);
    fail_lock=false;
    fail_pipe=true;
    attempt(&e,OTA_CREDENTIAL_UNAVAILABLE);
    fail_pipe=false;
    e.restricted=true;
    attempt(&e,OTA_CREDENTIAL_SUBMITTED);
    assert(e.launch==UPDATER_RESTRICTED && updater_status()->state==UPDATER_LOCAL_STATUS);
    e.restricted=false;
    fail_fork=true;
    attempt(&e,OTA_CREDENTIAL_SUBMITTED);
    assert(e.launch==UPDATER_SPAWN_FAILED && updater_status()->state==UPDATER_LOCAL_STATUS);
    fail_fork=false;

    assert(updates_begin(&session,updater_status(),false,false,UPDATES_CHECK,false,-1)==UPDATER_ARGUMENT);
    attempt(&e,OTA_CREDENTIAL_SUBMITTED);
    assert(e.launch==UPDATER_STARTED);
    finish(UPDATER_AVAILABLE);
    e.input=INSTALL_PAT;
    e.action=UPDATES_INSTALL;
    assert(updates_begin(&session,updater_status(),false,false,UPDATES_INSTALL,true,-1)==UPDATER_ARGUMENT);
    attempt(&e,OTA_CREDENTIAL_SUBMITTED);
    assert(e.launch==UPDATER_ARGUMENT && updater_status()->state==UPDATER_AVAILABLE);
    e.confirmed=true;
    attempt(&e,OTA_CREDENTIAL_SUBMITTED);
    assert(e.launch==UPDATER_STARTED);
    finish(UPDATER_FAILED);
    puts("PASS private grammar, cancellation, scrub and fd ownership on every exit; each native invocation uses a fresh PAT");
#endif
}
