/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "updater.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define TAG "r0000000007-stable"
#define HASH "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define SECRET "github_pat_synthetic_u1"
#define CHECKING "BBOTA1\tchecking\n"
#define AVAILABLE "BBOTA1\tavailable\t" TAG "\t71\t81\t8388608\t" HASH "\n"
#define RESOLVE "BBOTA1\tdiscovering\t" TAG "\nBBOTA1\tdiscovered\t" TAG "\t81\t8388608\n"
#define DOWNLOAD "BBOTA1\tdownloading\t4194304\t8388608\n"
#define HANDOFF "BBOTA1\tdownloaded\t8388608\t" HASH "\nBBOTA1\thandoff\n"
#define WRITE "BBINSTALL1\tauthenticating\t0\nBBINSTALL1\tverified\t0\n" \
              "BBINSTALL1\tinvalidating\t0\nBBINSTALL1\twriting\t0\nBBINSTALL1\twriting\t16777216\n"
#define STAGING "BBINSTALL1\tflushing\t268435456\nBBINSTALL1\treadback\t0\n" \
                "BBINSTALL1\treadback\t268435456\nBBINSTALL1\tstaging\t268435456\n"
#define READY STAGING "BBINSTALL1\tready\t268435456\n"
#define OUTER_REFUSAL "BBOTA1\tinstaller-exit\t1\n" ERROR("installer-refused-inspect-bbinstall1")
#define FINISH "BBOTA1\tinstaller-exit\t0\n"
#define ERROR(detail) "BBOTA1\terror\t" detail "\n"

extern char **environ;
static volatile sig_atomic_t interrupted;
static void on_term(int signal_number) { (void)signal_number; interrupted = 1; }

static void emit(const char *s)
{
    size_t n = strlen(s);
    while (n) {
        ssize_t sent = write(STDOUT_FILENO,s,n);
        if (sent < 0 && errno == EINTR) continue;
        assert(sent > 0);
        s += sent;
        n -= (size_t)sent;
    }
}

static void tick(void)
{
    nanosleep(&(struct timespec){.tv_nsec=1000000L},NULL);
}

static void mark(const char *name)
{
    int fd=open(name,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    assert(fd>=0 && close(fd)==0);
}

static void wait_mark(const char *name)
{
    for (unsigned n=0; n<4000; n++) {
        if (access(name,F_OK)==0) return;
        tick();
    }
    abort();
}

static void wait_term(void)
{
    for (unsigned n=0; n<4000; n++) {
        if (interrupted) return;
        tick();
    }
    abort();
}

static int fixture(int argc,char **argv)
{
    assert(environ && !environ[0]);
    assert(!strcmp(argv[0],"/proc/self/exe"));
    assert(fcntl(42,F_GETFD)<0 && errno==EBADF);
    assert(fcntl(STDERR_FILENO,F_GETFD)>=0);
    bool install=!strcmp(argv[1],"install");
    assert((install && argc==3 && !strcmp(argv[2],TAG)) ||
           (!install && argc==2 && !strcmp(argv[1],"discover")));
    FILE *input=fopen("case","r");
    char name[64];
    assert(input && fgets(name,sizeof name,input) && fclose(input)==0);
    if (!strcmp(name,"credential")) {
        char secret[sizeof SECRET+1]={0};
        assert(!install);
        assert(read(STDIN_FILENO,secret,sizeof secret)==sizeof secret);
        assert(!memcmp(secret,SECRET "\n",sizeof secret));
        assert(read(STDIN_FILENO,secret,1)==0);
        assert(write(STDERR_FILENO,secret,sizeof secret)==sizeof secret);
        explicit_bzero(secret,sizeof secret);
    } else {
        assert(fcntl(STDIN_FILENO,F_GETFD)<0 && errno==EBADF);
    }

    struct sigaction sa={.sa_handler=on_term};
    sigemptyset(&sa.sa_mask);
    assert(sigaction(SIGTERM,&sa,NULL)==0);
    if (!install) {
        if (!strcmp(name,"early-error")) { emit(ERROR("delivery-busy")); return 12; }
        if (!strcmp(name,"misplaced-error")) { emit(ERROR("network")); return 13; }
        if (!strcmp(name,"fragment")) {
            emit("BBOT");
            mark("fragment-sent");
            wait_mark("resume");
            emit("A1\tchecking\n" AVAILABLE);
            return 0;
        }
        if (!strcmp(name,"unexpected-before-check")) { emit(AVAILABLE); return 0; }
        emit(CHECKING);
        if (!strcmp(name,"no-update")) emit("BBOTA1\tno-update\n");
        else if (!strcmp(name,"network")) { emit(ERROR("network")); return 13; }
        else if (!strcmp(name,"insufficient-memory")) { emit(ERROR("insufficient-memory")); return 16; }
        else if (!strcmp(name,"connector-failed")) { emit(ERROR("connector-failed")); return 13; }
        else if (!strcmp(name,"connector-isolation")) { emit(ERROR("connector-isolation")); return 14; }
        else if (!strcmp(name,"missing-asset")) { emit(ERROR("selected-asset-missing")); return 10; }
        else if (!strcmp(name,"malformed")) emit("BBOTA1\tavailable\t" TAG "\t18446744073709551616\t5\t1\t" HASH "\n");
        else if (!strcmp(name,"bad-tag")) emit("BBOTA1\tavailable\tr0000000007-../a\t1\t5\t1\t" HASH "\n");
        else if (!strcmp(name,"incomplete")) emit("BBOTA1\tno-update");
        else if (!strcmp(name,"duplicate")) emit(AVAILABLE "BBOTA1\tno-update\n");
        else if (!strcmp(name,"mismatch")) { emit(AVAILABLE); return 14; }
        else if (!strcmp(name,"error-mismatch")) { emit(ERROR("network")); return 0; }
        else if (!strcmp(name,"untyped")) emit(SECRET "\n");
        else if (!strcmp(name,"oversized")) {
            char line[300];
            memset(line,'a',sizeof line-1);
            line[sizeof line-1]=0;
            emit(line);
        } else if (!strcmp(name,"cancel")) { wait_term(); emit(ERROR("cancelled")); return 17; }
        else if (!strcmp(name,"stalled")) { mark("stalled"); wait_mark("resume"); emit(AVAILABLE); }
        else if (strcmp(name,"missing")) emit(AVAILABLE);
        return 0;
    }

    if (!strcmp(name,"not-ready") || !strcmp(name,"unknown-preflight")) {
        emit(!strcmp(name,"not-ready") ? "BBINSTALL1\terror\ttransaction-busy\n" :
                                        "BBINSTALL1\terror\tfuture-preflight-error\n");
        emit(ERROR("installer-not-ready"));
        return 12;
    }
    if (!strcmp(name,"low-initial-memory")) { emit(ERROR("insufficient-memory")); return 16; }
    emit(RESOLVE DOWNLOAD);
    if (!strcmp(name,"insufficient-memory")) { emit(ERROR("insufficient-memory")); return 16; }
    if (!strcmp(name,"connector-failed") || !strcmp(name,"connector-bad-exit")) {
        emit(ERROR("connector-failed"));
        return !strcmp(name,"connector-failed")?13:14;
    }
    if (!strcmp(name,"download-cancel")) { wait_term(); emit(ERROR("cancelled")); return 17; }
    if (!strcmp(name,"aggregate-cap")) {
        for (unsigned i=4194305;i<4197000;i++) {
            char line[64];
            snprintf(line,sizeof line,"BBOTA1\tdownloading\t%u\t8388608\n",i);
            emit(line);
        }
    }
    if (!strcmp(name,"progress")) { mark("download-sent"); wait_mark("resume"); }
    emit(HANDOFF);
    if (!strcmp(name,"cancel-at-handoff")) {
        emit("BBOTA1\tinstaller-exit\t17\n" ERROR("installer-cancelled"));
        return 17;
    }
    if (!strcmp(name,"refused")) {
        emit("BBINSTALL1\tauthenticating\t0\nBBINSTALL1\terror\tsignature-invalid\n"
             "BBOTA1\tinstaller-exit\t1\n" ERROR("installer-refused-inspect-bbinstall1"));
        return 18;
    }
    if (!strcmp(name,"unknown-authentication") || !strcmp(name,"unknown-outer-mismatch")) {
        emit("BBINSTALL1\tauthenticating\t0\nBBINSTALL1\terror\tfuture-authentication-error\n" OUTER_REFUSAL);
        return !strcmp(name,"unknown-authentication") ? 18 : 17;
    }
    if (!strcmp(name,"bad-progress")) {
        emit("BBINSTALL1\tready\t268435456\n" FINISH);
        return 0;
    }
    emit(WRITE);
    if (!strcmp(name,"unknown-staging")) {
        emit(STAGING "BBINSTALL1\terror\tfuture-trial-publication-error\n" OUTER_REFUSAL);
        return 18;
    }
    if (!strcmp(name,"known-unpublished")) {
        emit(STAGING "BBINSTALL1\terror\ttrial-unpublished\n" OUTER_REFUSAL);
        return 18;
    }
    if (!strcmp(name,"progress")) { mark("write-sent"); wait_mark("finish"); }
    if (!strcmp(name,"install-cancel")) {
        wait_term();
        emit("BBINSTALL1\terror\tcancelled\nBBOTA1\tinstaller-exit\t17\n" ERROR("installer-cancelled"));
        return 17;
    }
    if (!strcmp(name,"metadata-uncertain")) {
        emit("BBINSTALL1\terror\tmetadata-uncertain\nBBOTA1\tinstaller-exit\t1\n"
             ERROR("installer-refused-inspect-bbinstall1"));
        return 18;
    }
    if (!strcmp(name,"trial-uncertain") || !strcmp(name,"uncertain-exit-mismatch")) {
        emit("BBINSTALL1\terror\ttrial-uncertain\nBBOTA1\tinstaller-exit\t19\n"
             ERROR("installer-publication-uncertain"));
        return !strcmp(name,"trial-uncertain") ? 19 : 17;
    }
    if (!strcmp(name,"lost-installer")) return 18;
    if (!strcmp(name,"cancel-but-ready")) { mark("write-sent"); wait_term(); }
    emit(READY FINISH);
    if (!strcmp(name,"duplicate-install-terminal")) emit(FINISH);
    if (!strcmp(name,"install-exit-mismatch")) return 17;
    return 0;
}

static void setup(const char *name)
{
    FILE *out=fopen("case","w");
    assert(out && fputs(name,out)>=0 && fclose(out)==0);
}

static void pump_to(enum updater_phase phase,uint64_t bytes)
{
    for (unsigned i=0;i<4000;i++) {
        updater_poll();
        const struct updater_view *view=updater_status();
        assert(view->state==UPDATER_RUNNING);
        if (view->phase==phase && view->bytes==bytes) return;
        tick();
    }
    abort();
}

static void finish(const char *name,enum updater_state expected,const char *detail)
{
    for (unsigned i=0;i<6000 && updater_status()->state==UPDATER_RUNNING;i++) {
        updater_poll();
        tick();
    }
    const struct updater_view *view=updater_status();
    if (view->state!=expected || (detail ? !view->detail || strcmp(view->detail,detail) : view->detail!=NULL)) {
        fprintf(stderr,"%s: observed state %d, phase %d, reason %s\n",name,view->state,view->phase,
                view->detail ? view->detail : "none");
        abort();
    }
    if (expected==UPDATER_AVAILABLE) {
        assert(!strcmp(view->release.tag,TAG) && !strcmp(view->release.sha256,HASH) &&
               view->release.release_id==71 && view->release.asset_id==81 && view->release.size==8388608);
    } else assert(!view->release.release_id && !view->release.tag[0]);
    assert(!view->cancel_pending && !updater_cancel());
    assert(waitpid(-1,NULL,WNOHANG)<0 && errno==ECHILD);
    assert(unlink("case")==0);
    printf("PASS %s\n",name);
}

static void begin(const char *name,bool install,int credential)
{
    setup(name);
    assert(updater_start(install?UPDATER_INSTALL:UPDATER_DISCOVER,install?TAG:NULL,
                         credential,false)==UPDATER_STARTED);
}

static void ordinary_cases(void)
{
    static const struct {
        const char *name;
        bool install;
        enum updater_state result;
        const char *detail;
    } cases[]={
        {"available",false,UPDATER_AVAILABLE,NULL},
        {"no-update",false,UPDATER_NO_UPDATE,NULL},
        {"network",false,UPDATER_FAILED,"network"},
        {"connector-failed",false,UPDATER_FAILED,"connector-failed"},
        {"insufficient-memory",false,UPDATER_FAILED,"protocol"},
        {"connector-isolation",false,UPDATER_FAILED,"connector-isolation"},
        {"missing-asset",false,UPDATER_FAILED,"selected-asset-missing"},
        {"early-error",false,UPDATER_FAILED,"delivery-busy"},
        {"misplaced-error",false,UPDATER_FAILED,"protocol"},
        {"malformed",false,UPDATER_FAILED,"protocol"},
        {"bad-tag",false,UPDATER_FAILED,"protocol"},
        {"oversized",false,UPDATER_FAILED,"protocol"},
        {"missing",false,UPDATER_FAILED,"protocol"},
        {"incomplete",false,UPDATER_FAILED,"protocol"},
        {"duplicate",false,UPDATER_FAILED,"protocol"},
        {"mismatch",false,UPDATER_FAILED,"protocol"},
        {"error-mismatch",false,UPDATER_FAILED,"protocol"},
        {"unexpected-before-check",false,UPDATER_FAILED,"protocol"},
        {"untyped",false,UPDATER_FAILED,"protocol"},
        {"install",true,UPDATER_INSTALLED,NULL},
        {"connector-failed",true,UPDATER_FAILED,"connector-failed"},
        {"low-initial-memory",true,UPDATER_FAILED,"insufficient-memory"},
        {"insufficient-memory",true,UPDATER_FAILED,"insufficient-memory"},
        {"connector-bad-exit",true,UPDATER_UNCERTAIN,"protocol"},
        {"not-ready",true,UPDATER_FAILED,"installer-not-ready"},
        {"unknown-preflight",true,UPDATER_FAILED,"installer-not-ready"},
        {"refused",true,UPDATER_FAILED,"installer-refused"},
        {"known-unpublished",true,UPDATER_FAILED,"installer-refused"},
        {"unknown-authentication",true,UPDATER_UNCERTAIN,"unknown-installer-error"},
        {"unknown-staging",true,UPDATER_UNCERTAIN,"unknown-installer-error"},
        {"unknown-outer-mismatch",true,UPDATER_UNCERTAIN,"protocol"},
        {"cancel-at-handoff",true,UPDATER_CANCELLED,"cancelled"},
        {"trial-uncertain",true,UPDATER_UNCERTAIN,"publication-uncertain"},
        {"metadata-uncertain",true,UPDATER_UNCERTAIN,"publication-uncertain"},
        {"uncertain-exit-mismatch",true,UPDATER_UNCERTAIN,"protocol"},
        {"install-exit-mismatch",true,UPDATER_UNCERTAIN,"protocol"},
        {"duplicate-install-terminal",true,UPDATER_UNCERTAIN,"protocol"},
        {"lost-installer",true,UPDATER_UNCERTAIN,"protocol"},
        {"bad-progress",true,UPDATER_UNCERTAIN,"protocol"},
        {"aggregate-cap",true,UPDATER_UNCERTAIN,"protocol"},
    };
    for (size_t i=0;i<sizeof cases/sizeof cases[0];i++) {
        begin(cases[i].name,cases[i].install,-1);
        finish(cases[i].name,cases[i].result,cases[i].detail);
    }
}

int main(int argc,char **argv)
{
    if (argc>1) {
        int status=fixture(argc,argv);
        /* The module deliberately strips the sanitizer environment at exec. */
        _exit(status);
    }
    assert(argc==1);
    char scratch[]="/tmp/brick-updater-check.XXXXXX";
    int cwd=open(".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    int extra=open("/dev/null",O_RDONLY);
    assert(cwd>=0 && extra>=0 && dup2(extra,42)==42 && close(extra)==0);
    assert(mkdtemp(scratch) && chdir(scratch)==0);
    assert(setenv("BRICKBY_TEST_ENV",SECRET,1)==0);
    assert(updater_status()->state==UPDATER_IDLE && !updater_cancel());
    assert(updater_start(UPDATER_DISCOVER,NULL,-1,true)==UPDATER_RESTRICTED);
    assert(updater_start(UPDATER_INSTALL,TAG,-1,true)==UPDATER_RESTRICTED);
    assert(updater_start(UPDATER_INSTALL,"r0000000007-$(bad)",-1,false)==UPDATER_ARGUMENT);
    assert(updater_start(UPDATER_DISCOVER,NULL,42,false)==UPDATER_ARGUMENT);
    puts("PASS Activity Lock and invalid launch arguments refuse to spawn");
    ordinary_cases();

    begin("fragment",false,-1);
    wait_mark("fragment-sent");
    updater_poll();
    assert(updater_status()->phase==UPDATER_STARTING);
    mark("resume");
    finish("fragmented records",UPDATER_AVAILABLE,NULL);
    assert(unlink("fragment-sent")==0 && unlink("resume")==0);

    begin("stalled",false,-1);
    wait_mark("stalled");
    for (unsigned i=0;i<100;i++) updater_poll(); /* Fixture cannot exit until resume. */
    assert(updater_status()->state==UPDATER_RUNNING);
    assert(updater_start(UPDATER_INSTALL,TAG,-1,false)==UPDATER_BUSY);
    mark("resume");
    finish("nonblocking pump and concurrent refusal",UPDATER_AVAILABLE,NULL);
    assert(unlink("stalled")==0 && unlink("resume")==0);

    int pipefd[2];
    assert(pipe2(pipefd,O_CLOEXEC)==0 && pipefd[0]>=3);
    assert(write(pipefd[1],SECRET "\n",sizeof SECRET+1)==sizeof SECRET+1 && close(pipefd[1])==0);
    begin("credential",false,pipefd[0]);
    assert(fcntl(pipefd[0],F_GETFD)>=0 && close(pipefd[0])==0);
    finish("credential confined to stdin and stderr discarded",UPDATER_AVAILABLE,NULL);

    begin("progress",true,-1);
    pump_to(UPDATER_DOWNLOADING,4194304);
    assert(updater_status()->total==8388608);
    mark("resume");
    pump_to(UPDATER_WRITING,16777216);
    assert(updater_status()->total==268435456);
    mark("finish");
    finish("download and installation progress",UPDATER_INSTALLED,NULL);
    assert(unlink("download-sent")==0 && unlink("write-sent")==0 &&
           unlink("resume")==0 && unlink("finish")==0);

    begin("cancel",false,-1);
    assert(updater_cancel());
    finish("queued discovery cancellation",UPDATER_CANCELLED,"cancelled");
    begin("download-cancel",true,-1);
    pump_to(UPDATER_DOWNLOADING,4194304);
    assert(updater_cancel());
    finish("download cancellation",UPDATER_CANCELLED,"cancelled");
    begin("install-cancel",true,-1);
    pump_to(UPDATER_WRITING,16777216);
    assert(updater_cancel());
    finish("installer cancellation",UPDATER_CANCELLED,"cancelled");
    begin("cancel-but-ready",true,-1);
    pump_to(UPDATER_WRITING,16777216);
    assert(updater_cancel());
    finish("durable success wins over cancellation request",UPDATER_INSTALLED,NULL);
    assert(unlink("write-sent")==0);

    assert(close(42)==0 && fchdir(cwd)==0 && close(cwd)==0 && rmdir(scratch)==0);
}
