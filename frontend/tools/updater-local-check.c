/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "brick_native/updater.h"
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

#define NATIVE(phase) "BBINSTALL1\t" phase "\n"
#define RESTORE_BEGIN NATIVE("restore-authenticating\t0") NATIVE("previous-version\t2.0-fixture")
#define READBACK NATIVE("readback\t0") NATIVE("readback\t268435456")
#define READY NATIVE("staging\t268435456") NATIVE("ready\t268435456")
static volatile sig_atomic_t interrupted;
static void term(int sig) { (void)sig; interrupted=1; }

static void delay(void) { nanosleep(&(struct timespec){.tv_nsec=1000000L},NULL); }

static void prepare(const char *record)
{
    FILE *f=fopen("scenario","w");
    assert(f && fputs(record,f)>=0 && fclose(f)==0);
}

static void wait_term(void)
{
    for(unsigned i=0;i<4000 && !interrupted;i++) delay();
    assert(interrupted);
}

static int fixture(int argc,char **argv)
{
    assert(fcntl(0,F_GETFD)<0 && errno==EBADF && !getenv("AB11_TEST_SECRET"));
    FILE *f=fopen("scenario","r");
    char name[48];
    assert(f && fgets(name,sizeof name,f) && fclose(f)==0);
    struct sigaction sig={.sa_handler=term};
    sigemptyset(&sig.sa_mask);
    assert(sigaction(SIGTERM,&sig,NULL)==0);
    if(!strcmp(argv[1],"transaction-status")) {
        assert(argc==2);
        if(!strcmp(name,"parked")) for (;;) pause();
        if(!strcmp(name,"missing")) return 0;
        if(!strcmp(name,"bad")) { fputs(NATIVE("state-stable\t000000006"),stdout); goto done; }
        if(!strcmp(name,"duplicate")) { fputs(NATIVE("state-stable\t6") NATIVE("state-stable\t6"),stdout); goto done; }
        if(!strcmp(name,"inaccessible")) { fputs(NATIVE("error\ttransaction-state"),stdout); return 1+fflush(stdout); }
        printf("BBINSTALL1\tstate-%s\t6\n",name);
        goto done;
    }
    assert(argc==3 && !strcmp(argv[2],"6"));
    if(!strcmp(argv[1],"restore-status")) {
        if(!strcmp(name,"ineligible") || !strcmp(name,"wrong-exit-ineligible")) {
            fputs(NATIVE("error\trestore-not-confirmed"),stdout);
            assert(fflush(stdout)==0);
            return !strcmp(name,"ineligible");
        }
        if(!strcmp(name,"changed") || !strcmp(name,"transaction-uncertain")) {
            printf("BBINSTALL1\terror\t%s\n",!strcmp(name,"changed")?"transaction-changed":name);
            assert(fflush(stdout)==0);
            return 1;
        }
        if(!strcmp(name,"missing")) return 0;
        fputs(NATIVE("restore-authenticating\t0"),stdout);
        if(!strcmp(name,"missing-version")) { fputs(NATIVE("restore-eligible\t0"),stdout); goto done; }
        if(!strcmp(name,"malformed-version")) { fputs(NATIVE("previous-version\tbad version"),stdout); goto done; }
        fputs(NATIVE("previous-version\t2.0-fixture"),stdout);
        if(!strcmp(name,"missing-terminal")) goto done;
        if(!strcmp(name,"late-ineligible")) {
            fputs(NATIVE("error\trestore-not-confirmed"),stdout);
            assert(fflush(stdout)==0);
            return 1;
        }
        fputs(NATIVE("restore-eligible\t0"),stdout);
        if(!strcmp(name,"duplicate-terminal")) fputs(NATIVE("restore-eligible\t0"),stdout);
        goto done;
    }
    if(!strcmp(argv[1],"restore")) {
        fputs(RESTORE_BEGIN NATIVE("readback\t0"),stdout);
        if(!strcmp(name,"cancel")) {
            assert(fflush(stdout)==0);
            wait_term();
            fputs(NATIVE("error\tcancelled"),stdout);
            assert(fflush(stdout)==0);
            return 17;
        }
        if(!strcmp(name,"lost")) goto done;
        fputs(NATIVE("readback\t268435456") NATIVE("staging\t268435456"),stdout);
        if(!strcmp(name,"uncertain")) {
            fputs(NATIVE("error\ttrial-uncertain"),stdout);
            assert(fflush(stdout)==0);
            return 19;
        }
        fputs(NATIVE("ready\t268435456"),stdout);
        goto done;
    }
    assert(!strcmp(argv[1],"ack"));
    fputs(NATIVE("acknowledging\t0"),stdout);
    if(!strcmp(name,"ack-failure")) {
        fputs(NATIVE("error\ttransaction-changed"),stdout);
        assert(fflush(stdout)==0);
        return 1;
    }
    if(!strcmp(name,"ack-lost")) goto done;
    if(!strcmp(name,"ack-uncertain")) {
        fputs(READBACK NATIVE("error\tack-uncertain"),stdout);
        assert(fflush(stdout)==0);
        return 19;
    }
    if(strcmp(name,"ack-incomplete")) fputs(READBACK,stdout);
    fputs(NATIVE("acknowledged\t0"),stdout);
done:
    assert(fflush(stdout)==0);
    return 0;
}

static void start(enum updater_operation operation,const char *scenario)
{
    prepare(scenario);
    assert(updater_start(operation,NULL,-1,false)==UPDATER_STARTED);
    assert(updater_start(UPDATER_INSTALL,"r0000000007-stable",-1,false)==UPDATER_BUSY);
}

static void finish(enum updater_state state)
{
    for(unsigned i=0;i<5000 && updater_status()->state==UPDATER_RUNNING;i++) {
        updater_poll();
        delay();
    }
    assert(updater_status()->state==state);
    assert(waitpid(-1,NULL,WNOHANG)<0 && errno==ECHILD);
}

static void reconcile(const char *scenario,enum updater_local_state state)
{
    start(UPDATER_RECONCILE,scenario);
    finish(state==UPDATER_LOCAL_UNKNOWN ? UPDATER_FAILED : UPDATER_LOCAL_STATUS);
    assert(updater_local_status()->state==state);
    if(state!=UPDATER_LOCAL_UNKNOWN) assert(updater_local_status()->generation==6);
}

static void eligibility(void)
{
    reconcile("stable",UPDATER_LOCAL_STABLE);
    start(UPDATER_RESTORE_STATUS,"eligible");
    finish(UPDATER_RESTORE_ELIGIBLE);
    assert(!strcmp(updater_local_status()->previous_version,"2.0-fixture"));
}

int main(int argc,char **argv)
{
    if(argc==2 && !strcmp(argv[1],"restart-test")) {
        assert(updater_local_status()->state==UPDATER_LOCAL_UNKNOWN);
        reconcile("staged",UPDATER_LOCAL_STAGED);
        _exit(0);
    }
    if(argc>1) _exit(fixture(argc,argv));

    char scratch[]="/tmp/ab11-local-process.XXXXXX";
    int cwd=open(".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(cwd>=0 && mkdtemp(scratch) && chdir(scratch)==0);
    assert(setenv("AB11_TEST_SECRET","fixture-secret",1)==0);
    assert(updater_start(UPDATER_RECONCILE,NULL,-1,true)==UPDATER_RESTRICTED);
    assert(updater_start(UPDATER_RECONCILE,NULL,0,false)==UPDATER_ARGUMENT);
    reconcile("stable",UPDATER_LOCAL_STABLE);
    reconcile("staged",UPDATER_LOCAL_STAGED);
    pid_t restart=fork();
    assert(restart>=0);
    if(!restart) { execl("/proc/self/exe","/proc/self/exe","restart-test",(char *)NULL); _exit(127); }
    int status;
    assert(waitpid(restart,&status,0)==restart && WIFEXITED(status) && WEXITSTATUS(status)==0);
    reconcile("trial",UPDATER_LOCAL_TRIAL);
    assert(updater_start(UPDATER_ACK,NULL,-1,false)==UPDATER_ARGUMENT);
    reconcile("uncertain",UPDATER_LOCAL_UNCERTAIN);
    reconcile("missing",UPDATER_LOCAL_UNKNOWN);
    reconcile("bad",UPDATER_LOCAL_UNKNOWN);
    reconcile("duplicate",UPDATER_LOCAL_UNKNOWN);
    reconcile("inaccessible",UPDATER_LOCAL_UNKNOWN);
    puts("PASS local status, session restart, malformed streams and unconfirmed acknowledge refusal");

    const char *const unknown[]={"changed","transaction-uncertain","missing","missing-version",
        "malformed-version","missing-terminal","late-ineligible","duplicate-terminal",
        "wrong-exit-ineligible"};
    for(unsigned i=0;i<sizeof unknown/sizeof unknown[0];i++) {
        eligibility(); /* Previously actionable permission must be revoked. */
        start(UPDATER_RESTORE_STATUS,unknown[i]);
        assert(updater_local_status()->state==UPDATER_LOCAL_UNKNOWN);
        finish(UPDATER_FAILED);
        assert(updater_local_status()->state==UPDATER_LOCAL_UNKNOWN &&
               !updater_local_status()->generation && !updater_local_status()->previous_version[0]);
        assert(updater_start(UPDATER_RESTORE,NULL,-1,false)==UPDATER_ARGUMENT);
        assert(updater_start(UPDATER_RESTORE_STATUS,NULL,-1,false)==UPDATER_ARGUMENT);
    }
    eligibility();
    start(UPDATER_RESTORE_STATUS,"ineligible");
    finish(UPDATER_FAILED);
    assert(!strcmp(updater_status()->detail,"restore-not-confirmed"));
    assert(updater_local_status()->state==UPDATER_LOCAL_STABLE &&
           updater_local_status()->generation==6 && !updater_local_status()->previous_version[0]);
    assert(updater_start(UPDATER_RESTORE,NULL,-1,false)==UPDATER_ARGUMENT);
    puts("PASS invalid eligibility clears prior permissions; definitive ineligibility retains stable snapshot");
    eligibility();
    start(UPDATER_RESTORE,"restore");
    finish(UPDATER_INSTALLED);
    assert(updater_local_status()->state==UPDATER_LOCAL_UNKNOWN);
    eligibility();
    start(UPDATER_RESTORE,"cancel");
    assert(updater_cancel());
    finish(UPDATER_CANCELLED);
    eligibility();
    start(UPDATER_RESTORE,"uncertain");
    finish(UPDATER_UNCERTAIN);
    reconcile("staged",UPDATER_LOCAL_STAGED);
    eligibility();
    start(UPDATER_RESTORE,"lost");
    finish(UPDATER_UNCERTAIN);
    puts("PASS generation-bound offline restore, progress cancellation and uncertain or lost result");

    reconcile("success-pending",UPDATER_LOCAL_SUCCESS_PENDING);
    start(UPDATER_ACK,"ack-failure");
    finish(UPDATER_FAILED);
    assert(updater_start(UPDATER_ACK,NULL,-1,false)==UPDATER_ARGUMENT);
    reconcile("success-pending",UPDATER_LOCAL_SUCCESS_PENDING);
    start(UPDATER_ACK,"ack-uncertain");
    finish(UPDATER_UNCERTAIN);
    reconcile("success-pending",UPDATER_LOCAL_SUCCESS_PENDING);
    start(UPDATER_ACK,"ack-lost");
    finish(UPDATER_UNCERTAIN);
    reconcile("success-pending",UPDATER_LOCAL_SUCCESS_PENDING);
    start(UPDATER_ACK,"ack");
    updater_stop_reconcile();
    finish(UPDATER_ACKNOWLEDGED);
    reconcile("incomplete-pending",UPDATER_LOCAL_INCOMPLETE_PENDING);
    start(UPDATER_ACK,"ack-incomplete");
    finish(UPDATER_ACKNOWLEDGED);
    reconcile("stable",UPDATER_LOCAL_STABLE);

    puts("PASS guarded acknowledgement, uncertainty and required post-mutation reconciliation");
    start(UPDATER_RECONCILE,"parked");
    updater_stop_reconcile();
    assert(updater_status()->state==UPDATER_IDLE && waitpid(-1,NULL,WNOHANG)<0 && errno==ECHILD);
    puts("PASS startup teardown reaps its status child and leaves acknowledgement alone");
    assert(unlink("scenario")==0 && fchdir(cwd)==0 && close(cwd)==0 && rmdir(scratch)==0);
}
