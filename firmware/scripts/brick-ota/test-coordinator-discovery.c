/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "ota.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define RUNTIME "runtime"
#define INSTALLER "/proc/self/exe"
#define FLOOR_6 "BBINSTALL1\trelease-floor\t6\n"
#define DIGEST "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"

static const struct test_case {
    const char *name, *floor_mode, *terminal;
    int exit_code;
    enum { OK, NONE, MISSING, BAD_METADATA, NETWORK, AUTH, RATE, TLS, ISOLATION,
           BAD_TAG, LOW_TAG, EQUAL_TAG, RELEASE_ID, ASSET_ID, SIZE, HASH, ASSET_STATUS,
           SHORT, EXTRA, UNKNOWN, INCONSISTENT, WORKER_FAIL, CONNECTOR_FAIL,
           WORKER_TIMEOUT, CONNECTOR_TIMEOUT, REPLY_TIMEOUT, CHANNEL_LOST, CONNECTOR_SETUP, CANCEL } worker;
    bool expect_network, busy;
} *test;
static struct counters { unsigned confine[2], requests; } *calls;

static uid_t fixture_euid(void) { return 0; }

static int fixture_fstat(int fd, struct stat *st)
{
    int r = fstat(fd, st);
    struct stat runtime;
    if (!r && stat(RUNTIME, &runtime)==0 &&
        st->st_dev==runtime.st_dev && st->st_ino==runtime.st_ino) st->st_uid=0;
    return r;
}

static int fixture_fstatfs(int fd, struct statfs *fs)
{
    int r = fstatfs(fd, fs);
    if (!r) fs->f_type=0x01021994; /* Coordinator fixture for the runtime tmpfs gate. */
    return r;
}

static int fixture_open(const char *path, int flags, ...)
{
    assert(!strcmp(path,RUNTIME)); /* Discovery must never enter cache_dir. */
    assert(!(flags & O_CREAT));
    return open(path,flags);
}

static int fixture_clock(clockid_t clock, struct timespec *now)
{
    static time_t simulated;
    if (!strcmp(test->floor_mode,"timeout") || test->worker==WORKER_TIMEOUT ||
        test->worker==CONNECTOR_TIMEOUT) {
        *now=(struct timespec){.tv_sec=++simulated};
        return 0;
    }
    return clock_gettime(clock,now);
}

int ota_exchange(const char *tag, int fd, bool inspect, int events, int channel,
                 struct ota_result *result)
{
    (void)tag; (void)fd; (void)inspect; (void)events; (void)channel; (void)result;
    abort();
}

static ssize_t fixture_write(int, const void *, size_t);
static int fixture_confine(const char *, int, pid_t, bool);
static int fixture_connector(int);
static int fixture_discover(uint64_t, int, struct ota_discovered_release *);

#define main ota_main
#define geteuid fixture_euid
#define fstat fixture_fstat
#define fstatfs fixture_fstatfs
#define open fixture_open
#define clock_gettime fixture_clock
#define write fixture_write
#define ota_confine fixture_confine
#define ota_connector fixture_connector
#define ota_discover_release fixture_discover
#include "main.c"
#undef ota_discover_release
#undef ota_connector
#undef ota_confine
#undef write
#undef clock_gettime
#undef open
#undef fstatfs
#undef fstat
#undef geteuid
#undef main

static int fixture_confine(const char *jail, int channel, pid_t parent, bool connector)
{
    (void)jail;
    assert(channel>=0 && getppid()==parent);
    assert(fcntl(42,F_GETFD)<0 && errno==EBADF);
    calls->confine[connector]++;
    if (connector || OTA_PUBLIC) {
        assert(fcntl(STDIN_FILENO,F_GETFD)<0 && errno==EBADF);
    } else {
        struct stat input;
        assert(fstat(STDIN_FILENO,&input)==0 && S_ISFIFO(input.st_mode));
        char token[24];
        static const char expected[]="github_pat_synthetic\n";
        assert(read(STDIN_FILENO,token,sizeof token)==sizeof expected-1);
        assert(!memcmp(token,expected,sizeof expected-1));
    }
    return connector && test->worker==CONNECTOR_SETUP?-1:0;
}

static int fixture_connector(int channel)
{
    if (test->worker==CONNECTOR_FAIL) return 1;
    if (test->worker==CONNECTOR_TIMEOUT) for (;;) pause();
    char request;
    ssize_t length=read(channel,&request,1);
    if (length==1) {
        assert(request=='G');
        calls->requests++;
        assert(read(channel,&request,1)==0);
    } else assert(length==0);
    return 0;
}

static int fixture_discover(uint64_t floor, int channel, struct ota_discovered_release *out)
{
    assert(floor==6);
    if (test->worker==CONNECTOR_SETUP) return OTA_CONNECTOR_CHANNEL;
    if (test->worker==CONNECTOR_FAIL) for (;;) pause();
    assert(write(channel,"G",1)==1);
    switch (test->worker) {
    case WORKER_FAIL: _exit(1);
    case WORKER_TIMEOUT: for (;;) pause();
    case CANCEL:
        assert(kill(getppid(),SIGTERM)==0);
        for (;;) pause();
    case NONE: return OTA_NO_UPDATE;
    case MISSING: return OTA_ASSET_MISSING;
    case BAD_METADATA: return OTA_METADATA;
    case NETWORK: return OTA_NETWORK;
    case AUTH: return OTA_AUTH;
    case RATE: return OTA_RATE;
    case TLS: return OTA_TLS;
    case ISOLATION: return OTA_ISOLATION;
    case REPLY_TIMEOUT: return OTA_CONNECTOR_TIMEOUT;
    case CHANNEL_LOST: return OTA_CONNECTOR_CHANNEL;
    case UNKNOWN: return OTA_CANCELLED;
    default: break;
    }
    *out=(struct ota_discovered_release){.id=71,.tag="r0000000007-stable",
                                       .asset={.id=81,.size=1234,.digest=DIGEST}};
    switch (test->worker) {
    case BAD_TAG: memset(out->tag,'r',sizeof out->tag); break;
    case LOW_TAG: out->tag[10]='5'; break;
    case EQUAL_TAG: out->tag[10]='6'; break;
    case RELEASE_ID: out->id=0; break;
    case ASSET_ID: out->asset.id=0; break;
    case SIZE: out->asset.size=OTA_CAP+1; break;
    case HASH: out->asset.digest[64]='x'; break;
    case ASSET_STATUS: out->asset.error=OTA_METADATA; break;
    case INCONSISTENT: return OTA_NO_UPDATE;
    default: break;
    }
    return OTA_OK;
}

static ssize_t fixture_write(int fd, const void *data, size_t length)
{
    if (test->worker==SHORT && length==sizeof(struct discovery_reply))
        return write(fd,data,length-1)==(ssize_t)(length-1)?(ssize_t)length:-1;
    if (test->worker==EXTRA && length==sizeof(struct discovery_reply)) {
        unsigned char oversized[sizeof(struct discovery_reply)+1];
        memcpy(oversized,data,length);
        oversized[length]=0;
        return write(fd,oversized,sizeof oversized)==sizeof oversized?(ssize_t)length:-1;
    }
    return write(fd,data,length);
}

static int floor_program(void)
{
    assert(fcntl(STDIN_FILENO,F_GETFD)<0 && errno==EBADF);
    assert(fcntl(42,F_GETFD)<0 && errno==EBADF);
    assert(!getenv("BRICKBY_TEST_AMBIENT"));
    FILE *mode=fopen("floor-mode","r");
    char name[32];
    assert(mode && fgets(name,sizeof name,mode) && fclose(mode)==0);
    if (!strcmp(name,"missing")) return 0;
    if (!strcmp(name,"malformed")) { puts("BBINSTALL1\tother\t6"); return 0; }
    if (!strcmp(name,"duplicates")) { fputs(FLOOR_6 FLOOR_6,stdout); return 0; }
    if (!strcmp(name,"overflow")) { puts("BBINSTALL1\trelease-floor\t18446744073709551616"); return 0; }
    if (!strcmp(name,"noise")) { fputs(FLOOR_6,stdout); fputs("unexpected\n",stderr); return 0; }
    if (!strcmp(name,"leading-zero")) { puts("BBINSTALL1\trelease-floor\t06"); return 0; }
    if (!strcmp(name,"timeout")) for (;;) pause();
    if (!strcmp(name,"cancel")) {
        assert(kill(getppid(),SIGTERM)==0);
        for (;;) pause();
    }
    assert(!strcmp(name,"good") || !strcmp(name,"nonzero"));
    fputs(FLOOR_6,stdout);
    return !strcmp(name,"nonzero");
}

static void run(const struct test_case *item)
{
    test=item;
    *calls=(struct counters){0};
    FILE *mode=fopen("floor-mode","w");
    assert(mode && fputs(test->floor_mode,mode)>=0 && fclose(mode)==0);
    int lock=-1;
    if (test->busy) {
        lock=open(RUNTIME,O_RDONLY|O_DIRECTORY);
        assert(lock>=0 && flock(lock,LOCK_EX|LOCK_NB)==0);
    }
    int output[2], input[2];
    assert(pipe(output)==0 && pipe(input)==0);
    static const char token[]="github_pat_synthetic\n";
    assert(write(input[1],token,sizeof token-1)==sizeof token-1);
    close(input[1]);
    assert(fflush(stdout)==0);
    pid_t child=fork();
    assert(child>=0);
    if (!child) {
        close(output[0]);
        assert(dup2(output[1],STDOUT_FILENO)==STDOUT_FILENO);
        assert(dup2(input[0],STDIN_FILENO)==STDIN_FILENO && dup2(input[0],42)==42);
        close(output[1]);
        close(input[0]);
        assert(setenv("BRICKBY_TEST_AMBIENT","discard",1)==0);
        char *argv[]={"brickby-ota","discover",NULL};
        _exit(ota_main(2,argv));
    }
    close(output[1]);
    close(input[0]);
    int status;
    assert(waitpid(child,&status,0)==child);
    char text[512]={0};
    ssize_t length=read(output[0],text,sizeof text-1);
    close(output[0]);
    assert(length>0);
    char expected[512];
    snprintf(expected,sizeof expected,"%s%s",test->busy?"":"BBOTA1\tchecking\n",test->terminal);
    if (!WIFEXITED(status) || WEXITSTATUS(status)!=test->exit_code || strcmp(text,expected)) {
        fprintf(stderr,"%s wait=%d expected exit=%d, output <%s>, expected <%s>\n",
                test->name,status,test->exit_code,text,expected);
        abort();
    }
    if (test->expect_network) {
        assert(calls->confine[0]==1 && calls->confine[1]==1 && calls->requests==1);
    } else if (test->worker==CONNECTOR_SETUP) {
        assert(calls->confine[1]==1 && !calls->requests);
    } else if (test->worker!=CONNECTOR_FAIL && test->worker!=CONNECTOR_TIMEOUT &&
               test->worker!=WORKER_TIMEOUT && test->worker!=WORKER_FAIL && test->worker!=CANCEL) {
        assert(!calls->confine[0] && !calls->confine[1] && !calls->requests);
    }
    if (lock>=0) close(lock);
    DIR *dir=opendir(RUNTIME);
    assert(dir);
    struct dirent *entry;
    while ((entry=readdir(dir))) assert(!strcmp(entry->d_name,".") || !strcmp(entry->d_name,".."));
    assert(closedir(dir)==0 && unlink("floor-mode")==0);
    printf("PASS discover: %s\n",test->name);
}

int main(int argc,char **argv)
{
    if (argc==2 && !strcmp(argv[1],"release-floor")) {
        int status=floor_program();
        /* The exec has an empty environment. Skip the LeakSanitizer exit
         * hook in this synthetic helper, while keeping ASan/UBSan active. */
        assert(fflush(stdout)==0);
        _exit(status);
    }
    assert(argc==1); /* Any installer-status or install-fd handoff is a failure. */
    char root[]="/tmp/ota-discover.XXXXXX";
    int cwd=open(".",O_RDONLY|O_DIRECTORY);
    assert(cwd>=0 && mkdtemp(root) && chdir(root)==0 && mkdir(RUNTIME,0700)==0);
    calls=mmap(NULL,sizeof *calls,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    assert(calls!=MAP_FAILED);

#define ERROR(reason) "BBOTA1\terror\t" reason "\n"
#define FLOOR_FAILURE(label, mode) {label,mode,ERROR("release-floor-unavailable"),14,OK,false,false}
#define NETWORK_CASE(label, result, status, reason) {label,"good",ERROR(reason),status,result,true,false}
    static const struct test_case cases[]={
        {"authenticated floor then advisory metadata","good",
         "BBOTA1\tavailable\tr0000000007-stable\t71\t81\t1234\t" DIGEST "\n",0,OK,true,false},
        {"complete check with no eligible update","good","BBOTA1\tno-update\n",0,NONE,true,false},
        FLOOR_FAILURE("missing floor","missing"),
        FLOOR_FAILURE("malformed floor","malformed"),
        FLOOR_FAILURE("duplicate floor records","duplicates"),
        FLOOR_FAILURE("overflowing floor","overflow"),
        FLOOR_FAILURE("extra stderr","noise"),
        FLOOR_FAILURE("noncanonical numeric floor","leading-zero"),
        FLOOR_FAILURE("valid record with nonzero exit","nonzero"),
        FLOOR_FAILURE("floor subprocess timeout","timeout"),
        {"floor subprocess cancellation","cancel",ERROR("cancelled"),17,OK,false,false},
        {"runtime serialization","good",ERROR("delivery-busy"),12,OK,false,true},
        NETWORK_CASE("missing asset",MISSING,10,"selected-asset-missing"),
        NETWORK_CASE("invalid network metadata",BAD_METADATA,11,"metadata-or-transport-integrity"),
        NETWORK_CASE("network failure",NETWORK,13,"network"),
        NETWORK_CASE("connector reply timeout",REPLY_TIMEOUT,13,"network"),
        NETWORK_CASE("connector channel lost",CHANNEL_LOST,13,"connector-failed"),
        {"connector setup failure","good",ERROR("connector-isolation"),14,CONNECTOR_SETUP,false,false},
        NETWORK_CASE("authorization failure",AUTH,14,"authorization-or-inaccessible"),
        NETWORK_CASE("rate limit",RATE,13,"rate-limited"),
        NETWORK_CASE("TLS failure",TLS,15,"tls-or-clock"),
        NETWORK_CASE("worker isolation failure",ISOLATION,14,"worker-isolation"),
        NETWORK_CASE("unterminated tag",BAD_TAG,13,"worker-result"),
        NETWORK_CASE("sequence below floor",LOW_TAG,13,"worker-result"),
        NETWORK_CASE("sequence equal to floor",EQUAL_TAG,13,"worker-result"),
        NETWORK_CASE("missing release ID",RELEASE_ID,13,"worker-result"),
        NETWORK_CASE("missing asset ID",ASSET_ID,13,"worker-result"),
        NETWORK_CASE("invalid size",SIZE,13,"worker-result"),
        NETWORK_CASE("unterminated digest",HASH,13,"worker-result"),
        NETWORK_CASE("unexpected nested status",ASSET_STATUS,13,"worker-result"),
        NETWORK_CASE("incomplete worker record",SHORT,13,"worker-result"),
        NETWORK_CASE("extra worker record bytes",EXTRA,13,"worker-result"),
        NETWORK_CASE("unexpected worker status",UNKNOWN,13,"worker-result"),
        NETWORK_CASE("failure with populated metadata",INCONSISTENT,13,"worker-result"),
        {"nonzero worker exit","good",ERROR("worker-failed"),13,WORKER_FAIL,false,false},
        {"nonzero connector exit","good",ERROR("connector-failed"),13,CONNECTOR_FAIL,false,false},
        {"worker timeout","good",ERROR("worker-timeout"),13,WORKER_TIMEOUT,false,false},
        {"connector timeout after valid result","good",ERROR("connector-timeout"),13,CONNECTOR_TIMEOUT,false,false},
        {"discovery cancellation","good",ERROR("cancelled"),17,CANCEL,false,false},
    };
    for (size_t i=0;i<sizeof cases/sizeof cases[0];i++) run(&cases[i]);
    assert(rmdir(RUNTIME)==0 && fchdir(cwd)==0 && close(cwd)==0 && rmdir(root)==0);
    assert(munmap(calls,sizeof *calls)==0);
    puts("PASS discovery isolation: no credentials in floor child, no cache access or installer handoff");
}
