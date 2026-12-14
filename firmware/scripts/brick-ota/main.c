/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "ota.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <linux/magic.h>
#include <openssl/evp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef INSTALLER
#define INSTALLER "/usr/sbin/brickby-update"
#endif
#ifndef RUNTIME
#define RUNTIME "/run/brickby-ota"
#endif
#define STAGING "staging"
#define STAGING_SOURCE "brickby-ota"
#define PART "download.part"

static volatile sig_atomic_t stop;
static void cancel(int signal_number) {stop=signal_number;}

static bool close_other(bool keep_input,int first,int second,int third,int fourth)
{
    DIR *dir=opendir("/proc/self/fd");
    if(!dir) return false;
    for(;;) {
        errno=0;
        struct dirent *entry=readdir(dir);
        if(!entry) {
            bool complete=errno==0;
            return closedir(dir)==0 && complete;
        }
        char *end;
        long fd=strtol(entry->d_name,&end,10);
        if(!*end && fd>=0 && (fd!=STDIN_FILENO || !keep_input) &&
           fd!=first && fd!=second && fd!=third && fd!=fourth && fd!=dirfd(dir)) close((int)fd);
    }
}

static bool valid_result(const struct ota_result *result)
{
    return result->id && result->size && result->size<=OTA_CAP &&
        !result->digest[64] && ota_hex(result->digest);
}

static void discovered(const char *tag,const struct ota_result *result)
{
    printf("BBOTA1\tdiscovered\t%s\t%" PRIu64 "\t%" PRIu64 "\n",tag,result->id,result->size);
}

/* Tmpfs on the native Brick has no swap. Fail closed on missing or
 * malformed memory figures, or if swap could make staging persistent. */
static bool memory_available(uint64_t required)
{
    FILE *info=fopen("/proc/meminfo","re");
    if(!info) return false;
    char line[256], unit[8], extra;
    uint64_t available=0, swap=0;
    bool have_available=false, have_swap=false;
    for(unsigned i=0;i<64 && fgets(line,sizeof line,info);i++) {
        uint64_t *value;
        bool *seen;
        const char *field;
        if(!strncmp(line,"MemAvailable:",13)) {
            value=&available; seen=&have_available; field=line+13;
        } else if(!strncmp(line,"SwapTotal:",10)) {
            value=&swap; seen=&have_swap; field=line+10;
        } else continue;
        while(*field==' ' || *field=='\t') field++;
        if(*seen || *field<'0' || *field>'9' || !strchr(line,'\n')) break;
        char *end;
        errno=0;
        *value=strtoull(field,&end,10);
        if(errno || (*end!=' ' && *end!='\t') ||
           sscanf(end," %7s %c",unit,&extra)!=1 || strcmp(unit,"kB")) break;
        *seen=true;
        if(have_available && have_swap) {
            fclose(info);
            return !swap && available<=UINT64_MAX/1024 &&
                available>=required/1024+(required%1024!=0);
        }
    }
    fclose(info);
    return false;
}

struct delivery_budget { uint64_t page; bool refused; };

static uint64_t rounded(uint64_t size,uint64_t page)
{
    return (size/page+(size%page!=0))*page;
}

/* MemAvailable already accounts for resident tmpfs data. Credit only pages
 * observed in the owned partial, never the nominal length of a sparse file.
 * The complete second copy is still needed for the installer's snapshot. */
static bool download_memory(uint64_t size,uint64_t page,const struct stat *part)
{
    uint64_t copy=rounded(size,page), resident=0;
    if(part && part->st_size>0 && part->st_blocks>0) {
        uint64_t written=(uint64_t)part->st_size;
        resident=rounded(written<size?written:size,page);
        if((uint64_t)part->st_blocks<resident/512)
            resident=(uint64_t)part->st_blocks*512;
    }
    return memory_available(OTA_RESERVE+2*copy-resident);
}

static int await(pid_t child,int progress,int events,const char *tag,bool *announced,
                 struct delivery_budget *budget)
{
    bool sent=false;
    uint64_t marked=0, total=0;
    struct timespec started={0}, stopping={0};
    if(progress>=0 && clock_gettime(CLOCK_MONOTONIC,&started)<0) kill(child,SIGKILL);
    for(;;) {
        if(stop && !sent) {
            kill(child,(int)stop);
            sent=true;
            if(progress>=0 && clock_gettime(CLOCK_MONOTONIC,&stopping)<0) kill(child,SIGKILL);
        }
        if(events>=0 && !*announced) {
            struct ota_result metadata;
            if(read(events,&metadata,sizeof metadata)==sizeof metadata &&
               !metadata.error && valid_result(&metadata)) {
                discovered(tag,&metadata);
                total=metadata.size;
                *announced=true;
            }
        }
        int status;
        /* Never sleep indefinitely in waitpid after checking stop. A signal
         * can arrive between that check and the syscall. */
        pid_t result=waitpid(child,&status,WNOHANG);
        if(result==child) {
            return WIFEXITED(status)?WEXITSTATUS(status):128+WTERMSIG(status);
        }
        if(result<0 && errno!=EINTR) return 125;
        if(progress>=0 && !result) {
            struct timespec now=started;
            if(clock_gettime(CLOCK_MONOTONIC,&now)<0 ||
               now.tv_sec-started.tv_sec>=330 || (sent && now.tv_sec-stopping.tv_sec>=2))
                kill(child,SIGKILL);
            struct stat st;
            bool measured=(total || budget) && fstat(progress,&st)==0;
            if(!sent && budget &&
               !download_memory(total?total:OTA_CAP,budget->page,measured?&st:NULL)) {
                budget->refused=true;
                kill(child,SIGTERM);
                sent=true;
                stopping=now;
            }
            if(!sent && total && measured && st.st_size>0 &&
               (uint64_t)st.st_size<=total && (uint64_t)st.st_size>=marked+4*1024*1024) {
                marked=(uint64_t)st.st_size;
                printf("BBOTA1\tdownloading\t%" PRIu64 "\t%" PRIu64 "\n",marked,total);
            }
        }
        if(!result) nanosleep(&(struct timespec){.tv_nsec=125000000},NULL);
    }
}

static void default_signals(void)
{
    signal(SIGINT,SIG_DFL);
    signal(SIGTERM,SIG_DFL);
    signal(SIGHUP,SIG_DFL);
}

static void confined_signals(void)
{
    default_signals();
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals,SIGTERM);
    sigaddset(&signals,SIGINT);
    sigaddset(&signals,SIGHUP);
    sigaddset(&signals,SIGALRM);
    if(sigprocmask(SIG_UNBLOCK,&signals,NULL)<0) _exit(125);
}

static int installer(int fd,const char *tag,const char *digest)
{
    if(stop) return 17;
    pid_t child=fork();
    if(child<0) return 125;
    if(!child) {
        default_signals();
        if(fd<0) close(STDIN_FILENO);
        if(fd>=0) {
            if(fd!=3 && dup2(fd,3)<0) _exit(125);
            if(fcntl(3,F_SETFD,0)<0) _exit(125);
            close(STDIN_FILENO);
            execl(INSTALLER,INSTALLER,"install-fd","--expect-release",tag,"--expect-sha256",digest,(char *)NULL);
        } else execl(INSTALLER,INSTALLER,"install-status",(char *)NULL);
        _exit(125);
    }
    return await(child,-1,-1,NULL,NULL,NULL);
}

enum { FLOOR_TIMEOUT_MS = 15000, DISCOVERY_TIMEOUT_MS = 50000, WAIT_SLICE_MS = 20 };
static const char floor_prefix[] = "BBINSTALL1\trelease-floor\t";

static int64_t monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) return -1;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* A reaped PID is cleared before any cleanup can signal it. */
static bool reap_ready(pid_t *pid, int *status)
{
    int wait_status;
    pid_t r = waitpid(*pid, &wait_status, WNOHANG);
    if (!r || (r < 0 && errno == EINTR)) return false;
    *status = r < 0 ? 125 :
              WIFEXITED(wait_status) ? WEXITSTATUS(wait_status) : 128 + WTERMSIG(wait_status);
    *pid = -1;
    return true;
}

static void terminate_child(pid_t pid)
{
    if (pid <= 0) return;
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}

static bool parse_floor(const char *line, size_t size, uint64_t *floor)
{
    size_t prefix = sizeof floor_prefix - 1;
    if (size <= prefix + 1 || size > prefix + 11 ||
        memcmp(line, floor_prefix, prefix) || line[size - 1] != '\n' ||
        (line[prefix] == '0' && size != prefix + 2)) return false;
    uint64_t value = 0;
    for (size_t i = prefix; i < size - 1; i++) {
        unsigned digit = (unsigned char)line[i] - '0';
        if (digit > 9) return false;
        value = value * 10 + digit;
    }
    *floor = value;
    return true;
}

static bool authenticated_floor(uint64_t *floor)
{
    int64_t start = monotonic_ms();
    int output[2];
    if (stop || start < 0 || pipe2(output, O_CLOEXEC | O_NONBLOCK) < 0) return false;
    pid_t parent = getpid(), child = fork();
    if (!child) {
        confined_signals();
        if (!ota_watch_parent(parent) || dup2(output[1], STDOUT_FILENO) < 0 ||
            dup2(output[1], STDERR_FILENO) < 0 ||
            fcntl(STDOUT_FILENO, F_SETFD, 0) < 0 || fcntl(STDERR_FILENO, F_SETFD, 0) < 0 ||
            !close_other(false, STDOUT_FILENO, STDERR_FILENO, -1, -1)) _exit(125);
        char *const args[] = {INSTALLER, "release-floor", NULL};
        char *const empty_env[] = {NULL};
        execve(INSTALLER, args, empty_env);
        _exit(125);
    }
    close(output[1]);
    char record[sizeof floor_prefix + 11]; /* One byte beyond the longest valid record. */
    size_t used = 0;
    int status = 125;
    bool complete = false, eof = false;
    while (child > 0 || (!status && !eof)) {
        int64_t now = monotonic_ms();
        if (stop || now < start || now - start >= FLOOR_TIMEOUT_MS) break;

        if (!eof) {
            ssize_t n = read(output[0], record + used, sizeof record - used);
            if (n > 0) {
                used += (size_t)n;
                if (used == sizeof record) break;
            } else if (!n) eof = true;
            else if (errno != EAGAIN && errno != EINTR) break;
        }
        if (child > 0) reap_ready(&child, &status);
        if (child < 0 && (status || eof)) {
            complete = !status && eof && !stop && parse_floor(record, used, floor);
            break;
        }
        struct timespec delay = {.tv_nsec = WAIT_SLICE_MS * 1000000L};
        nanosleep(&delay, NULL);
    }
    close(output[0]);
    terminate_child(child);
    return complete;
}

struct discovery_reply {
    int error;
    struct ota_discovered_release release;
};
_Static_assert(sizeof(struct discovery_reply) <= PIPE_BUF, "one atomic discovery result");

static bool empty_field(const char *field, size_t length)
{
    for (size_t i = 0; i < length; i++)
        if (field[i]) return false;
    return true;
}

static bool valid_discovery(const struct discovery_reply *reply, uint64_t floor)
{
    const struct ota_discovered_release *release = &reply->release;
    const struct ota_result *asset = &release->asset;
    switch (reply->error) {
    case OTA_OK: {
        if (!release->id || release->tag[64] || !ota_tag(release->tag) ||
            asset->error || !valid_result(asset)) return false;
        uint64_t order = 0;
        for (unsigned i = 1; i <= 10; i++) order = order * 10 + (unsigned)(release->tag[i] - '0');
        return order > floor;
    }
    case OTA_METADATA: case OTA_NETWORK: case OTA_AUTH: case OTA_TLS: case OTA_RATE:
    case OTA_ISOLATION: case OTA_NO_UPDATE: case OTA_ASSET_MISSING:
    case OTA_CONNECTOR_TIMEOUT: case OTA_CONNECTOR_CHANNEL:
        return !release->id && empty_field(release->tag, sizeof release->tag) &&
               !asset->id && !asset->size && !asset->error &&
               empty_field(asset->digest, sizeof asset->digest);
    default:
        return false;
    }
}

static int connector_failure(int status,const char **reason)
{
    if(status==125) { *reason="connector-isolation"; return 14; }
    /* await/reap_ready encode signal termination as 128 + signal.
     * The connector itself returns only 0 or 1 after setup. */
    *reason=status==128+SIGALRM?"network":"connector-failed";
    return 13;
}

static int finish_discovery(pid_t worker, pid_t connector, int fd, uint64_t floor,
                            const char **reason)
{
    int64_t start = monotonic_ms();
    int worker_status = 0, connector_status = 0;
    while (!stop) {
        if (worker > 0) reap_ready(&worker, &worker_status);
        if (connector > 0) reap_ready(&connector, &connector_status);
        if (worker_status || connector_status || (worker < 0 && connector < 0)) break;
        int64_t now = monotonic_ms();
        if (start < 0 || now < start || now - start >= DISCOVERY_TIMEOUT_MS) {
            *reason = worker > 0 ? "worker-timeout" : "connector-timeout";
            break;
        }
        nanosleep(&(struct timespec){.tv_nsec = WAIT_SLICE_MS * 1000000L}, NULL);
    }
    bool complete = worker < 0 && connector < 0;
    if (worker > 0) kill(worker, SIGKILL);
    terminate_child(connector);
    terminate_child(worker);
    if (stop) { *reason = "cancelled"; return 17; }
    if (connector_status) return connector_failure(connector_status,reason);
    if (worker_status) { *reason = "worker-failed"; return 13; }
    if (!complete) return 13;

    struct discovery_reply reply;
    char trailing;
    bool valid = read(fd, &reply, sizeof reply) == sizeof reply && read(fd, &trailing, 1) == 0 &&
                 valid_discovery(&reply, floor);
    if (stop) { *reason = "cancelled"; return 17; }
    if (!valid) { *reason = "worker-result"; return 13; }
    const struct ota_discovered_release *release = &reply.release;
    switch (reply.error) {
    case OTA_OK:
        if (printf("BBOTA1\tavailable\t%s\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%s\n",
                   release->tag, release->id, release->asset.id, release->asset.size,
                   release->asset.digest) >= 0) return 0;
        *reason = "protocol-output";
        return 13;
    case OTA_NO_UPDATE:
        if (puts("BBOTA1\tno-update") != EOF) return 0;
        *reason = "protocol-output";
        return 13;
    case OTA_ASSET_MISSING: *reason = "selected-asset-missing"; return 10;
    case OTA_METADATA: *reason = "metadata-or-transport-integrity"; return 11;
    case OTA_NETWORK: case OTA_CONNECTOR_TIMEOUT: *reason = "network"; return 13;
    case OTA_CONNECTOR_CHANNEL: return connector_failure(0,reason);
    case OTA_AUTH: *reason = "authorization-or-inaccessible"; return 14;
    case OTA_TLS: *reason = "tls-or-clock"; return 15;
    case OTA_RATE: *reason = "rate-limited"; return 13;
    default: *reason = "worker-isolation"; return 14;
    }
}

static unsigned mount_id(int fd)
{
    char path[64], line[128];
    snprintf(path,sizeof path,"/proc/self/fdinfo/%d",fd);
    FILE *info=fopen(path,"re");
    if(!info) return 0;
    unsigned id=0;
    while(fgets(line,sizeof line,info))
        if(sscanf(line,"mnt_id: %u",&id)==1) break;
    fclose(info);
    return id;
}

static bool same_mount(int a,int b)
{
    unsigned id=mount_id(a);
    return id && id==mount_id(b);
}

static bool staging_mount(unsigned id,unsigned parent)
{
    FILE *info=fopen("/proc/self/mountinfo","re");
    if(!info) return false;
    char line[1024], root[16], point[128], type[16], source[32];
    unsigned seen, owner;
    bool valid=false;
    for(unsigned n=0;n<512 && fgets(line,sizeof line,info);n++) {
        if(sscanf(line,"%u %u %*u:%*u %15s %127s",&seen,&owner,root,point)!=4 || seen!=id)
            continue;
        char *separator=strstr(line," - ");
        valid=owner==parent && !strcmp(root,"/") && !strcmp(point,RUNTIME "/" STAGING) &&
            strchr(line,'\n') && separator &&
            sscanf(separator+3,"%15s %31s",type,source)==2 && !strcmp(type,"tmpfs") &&
            !strcmp(source,STAGING_SOURCE);
        break;
    }
    fclose(info);
    return valid;
}

static bool private_directory(const struct stat *st)
{
    return S_ISDIR(st->st_mode) && !st->st_uid && !st->st_gid && (st->st_mode&07777)==0700;
}

static int staging_dir(int runtime,bool create)
{
    struct stat parent,st;
    unsigned parent_id=mount_id(runtime);
    if(!parent_id || fstat(runtime,&parent)<0 || !private_directory(&parent)) return -1;
    if(create && mkdirat(runtime,STAGING,0700)<0 && errno!=EEXIST) return -1;
    int dir=openat(runtime,STAGING,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0) return -1;
    unsigned id=mount_id(dir);
    if(create && id==parent_id && fstat(dir,&st)==0 && private_directory(&st)) {
        close(dir);
        /* install-status has already checked PID 1's mount namespace.
         * Keep this mount there so the native installer can still enter. */
        if(mount(STAGING_SOURCE,RUNTIME "/" STAGING,"tmpfs",MS_NODEV|MS_NOSUID|MS_NOEXEC,
                 "size=96m,uid=0,gid=0,mode=0700")<0) return -1;
        dir=openat(runtime,STAGING,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        if(dir<0) return -1;
        id=mount_id(dir);
    }
    struct statfs fs;
    struct statvfs limits;
    const unsigned long flags=ST_NODEV|ST_NOSUID|ST_NOEXEC;
    if(id && id!=parent_id && fstat(dir,&st)==0 && private_directory(&st) &&
       st.st_dev!=parent.st_dev && fstatfs(dir,&fs)==0 && fs.f_type==TMPFS_MAGIC &&
       fstatvfs(dir,&limits)==0 && (limits.f_flag&(flags|ST_RDONLY))==flags &&
       limits.f_frsize && OTA_CAP%limits.f_frsize==0 &&
       limits.f_blocks==OTA_CAP/limits.f_frsize && staging_mount(id,parent_id))
        return dir;
    close(dir);
    return -1;
}

static bool same_entry(int dir,const char *name,int fd)
{
    struct stat opened,named;
    return fstat(fd,&opened)==0 && fstatat(dir,name,&named,AT_SYMLINK_NOFOLLOW)==0 &&
        opened.st_dev==named.st_dev && opened.st_ino==named.st_ino;
}

static bool staging_current(int runtime,int dir)
{
    int current=staging_dir(runtime,false);
    if(current<0) return false;
    bool valid=same_mount(current,dir) && same_entry(current,".",dir);
    close(current);
    return valid;
}

static bool free_space(int fd,uint64_t need)
{
    struct statvfs data;
    return fstatvfs(fd,&data)==0 && data.f_frsize!=0 &&
        data.f_bavail>=need/data.f_frsize+(need%data.f_frsize!=0);
}

static int new_part(int dir)
{
    struct stat st;
    if(fstatat(dir,PART,&st,AT_SYMLINK_NOFOLLOW)==0) {
        if(!S_ISREG(st.st_mode) || st.st_nlink!=1 || st.st_size<0 || (uint64_t)st.st_size>OTA_CAP ||
           unlinkat(dir,PART,0)<0) return -1;
    } else if(errno!=ENOENT) return -1;
    return openat(dir,PART,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
}

static bool check_bytes(int fd,int original,const struct ota_result *result)
{
    struct stat a,b;
    if(fstat(fd,&a)<0 || fstat(original,&b)<0 || !S_ISREG(a.st_mode) || a.st_nlink!=1 ||
       a.st_dev!=b.st_dev || a.st_ino!=b.st_ino || a.st_size!=(off_t)result->size) return false;
    EVP_MD_CTX *hash=EVP_MD_CTX_new();
    unsigned char bytes[65536],digest[32];
    unsigned length;
    char hex[65];
    uint64_t total=0;
    bool valid=false;
    if(!hash || EVP_DigestInit_ex(hash,EVP_sha256(),NULL)!=1) goto done;
    while(total<result->size && !stop) {
        size_t want=result->size-total>sizeof bytes?sizeof bytes:(size_t)(result->size-total);
        ssize_t n=read(fd,bytes,want);
        if(n<0 && errno==EINTR) continue;
        if(n<=0 || EVP_DigestUpdate(hash,bytes,(size_t)n)!=1) goto done;
        total+=(uint64_t)n;
    }
    if(stop || total!=result->size || read(fd,bytes,1)!=0 ||
       EVP_DigestFinal_ex(hash,digest,&length)!=1 || length!=sizeof digest) goto done;
    for(unsigned i=0;i<sizeof digest;i++) snprintf(hex+2*i,3,"%02x",digest[i]);
    valid=!strcmp(hex,result->digest);
done:
    EVP_MD_CTX_free(hash);
    return valid;
}

static int result_code(int error,const char *detail)
{
    printf("BBOTA1\terror\t%s\n",detail);
    return error;
}

static bool prepare_input(void)
{
#if OTA_PUBLIC
    /* Discard caller input before allocating any internal descriptors. */
    close(STDIN_FILENO);
    return true;
#else
    struct stat input;
    int flags=fcntl(STDIN_FILENO,F_GETFL);
    return flags>=0 && (flags&O_ACCMODE)==O_RDONLY &&
           fstat(STDIN_FILENO,&input)==0 && S_ISFIFO(input.st_mode);
#endif
}

static bool worker_descriptors(int part,int result,int events,int link)
{
    return close_other(!OTA_PUBLIC,part,result,events,link);
}

int main(int argc,char **argv)
{
    bool scan=argc==2 && !strcmp(argv[1],"discover");
    if(!scan && (argc!=3 || !ota_tag(argv[2]) || (strcmp(argv[1],"inspect") && strcmp(argv[1],"install"))))
        return result_code(11,"usage-discover-or-inspect-or-install-canonical-tag");
    if(geteuid()!=0) return result_code(14,"owner-required");
    if(!prepare_input()) return result_code(14,"protected-stdin-required");
    bool inspect=!strcmp(argv[1],"inspect");
    bool install=!scan && !inspect;
    struct sigaction handler={.sa_handler=cancel};
    sigemptyset(&handler.sa_mask);
    sigaction(SIGTERM,&handler,NULL);
    sigaction(SIGINT,&handler,NULL);
    sigaction(SIGHUP,&handler,NULL);
    signal(SIGPIPE,SIG_IGN);
    setvbuf(stdout,NULL,_IONBF,0);
    int flags=fcntl(STDOUT_FILENO,F_GETFL);
    if(flags<0 || fcntl(STDOUT_FILENO,F_SETFL,flags|O_NONBLOCK)<0 ||
       prctl(PR_SET_DUMPABLE,0,0,0,0)<0) return 14;

    if(mkdir(RUNTIME,0700)<0 && errno!=EEXIST) return result_code(16,"runtime-directory");
    int runtime=open(RUNTIME,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    struct stat st;
    struct statfs fs;
    if(runtime<0 || fstat(runtime,&st)<0 || st.st_uid || (st.st_mode&077) ||
       fstatfs(runtime,&fs)<0 || fs.f_type!=TMPFS_MAGIC) return result_code(16,"runtime-directory");
    if(flock(runtime,LOCK_EX|LOCK_NB)<0) return result_code(12,"delivery-busy");
    if(install && installer(-1,NULL,NULL)!=0) return result_code(12,"installer-not-ready");

    int directory=-1,part=-1,final=-1,ret=16;
    bool jail_created=false, connector_created=false;
    char jail[]=RUNTIME "/worker.XXXXXX";
    char connector_jail[]=RUNTIME "/connector.XXXXXX";
    const char *reason=scan?"discovery-ipc":"download-storage";
    uint64_t floor=0;
    struct delivery_budget budget={0};
    if(scan) {
        if(puts("BBOTA1\tchecking")==EOF) {
            ret=13;
            reason="protocol-output";
            goto out;
        }
        if(!authenticated_floor(&floor) || stop) {
            ret=stop?17:14;
            reason=stop?"cancelled":"release-floor-unavailable";
            goto out;
        }
    }
    if(install) {
        directory=staging_dir(runtime,true);
        if(directory<0 || (part=new_part(directory))<0 || !free_space(directory,OTA_CAP)) goto out;
        long page=sysconf(_SC_PAGESIZE);
        if(page<512 || (uint64_t)page>OTA_CAP || OTA_CAP%(uint64_t)page) goto out;
        budget.page=(uint64_t)page;
        if(!download_memory(OTA_CAP,budget.page,NULL)) {
            reason="insufficient-memory";
            goto out;
        }
    }
    if(!mkdtemp(jail)) goto out;
    jail_created=true;
    if(!mkdtemp(connector_jail)) goto out;
    connector_created=true;
    int channel[2];
    if(pipe2(channel,O_CLOEXEC|O_NONBLOCK)<0) goto out;
    int events[2]={-1,-1};
    if(install && pipe2(events,O_CLOEXEC|O_NONBLOCK)<0) {
        close(channel[0]);
        close(channel[1]);
        goto out;
    }
    int link[2];
    if(ota_connector_pair(link)<0) {
        close(channel[0]);
        close(channel[1]);
        if(events[0]>=0) {close(events[0]);close(events[1]);}
        ret=connector_failure(0,&reason);
        goto out;
    }
    if(stop) {
        close(channel[0]);
        close(channel[1]);
        close(link[0]);
        close(link[1]);
        ret=17;
        reason="cancelled";
        goto out;
    }
    if(!scan) printf("BBOTA1\tdiscovering\t%s\n",argv[2]);
    pid_t parent=getpid();
    pid_t connector=fork();
    if(!connector) {
        confined_signals();
        if(!close_other(false,link[0],-1,-1,-1) || clearenv()!=0 ||
           ota_confine(connector_jail,link[0],parent,true)!=0) _exit(125);
        _exit(ota_connector(link[0]));
    }
    close(link[0]);
    pid_t child=connector<0?-1:fork();
    if(!child) {
        confined_signals();
        if(scan) {
            struct discovery_reply response={.error=OTA_ISOLATION};
            if(worker_descriptors(-1,channel[1],-1,link[1]) && clearenv()==0 &&
               ota_confine(jail,link[1],parent,false)==0)
                response.error=ota_discover_release(floor,link[1],&response.release);
            _exit(write(channel[1],&response,sizeof response)==sizeof response?0:125);
        }
        struct ota_result response={0};
        response.error=OTA_ISOLATION;
        if(worker_descriptors(part,channel[1],events[1],link[1]) && clearenv()==0 &&
           ota_confine(jail,link[1],parent,false)==0) {
            response.error=ota_exchange(argv[2],part,inspect,events[1],link[1],&response);
        }
        _exit(write(channel[1],&response,sizeof response)==sizeof response?0:125);
    }
    close(link[1]);
    close(channel[1]);
    if(events[1]>=0) close(events[1]);
    if(child<0) {
        close(channel[0]);
        if(events[0]>=0) close(events[0]);
        if(scan) {
            terminate_child(connector);
            ret=stop?17:13;
            reason=stop?"cancelled":connector<0?"connector-failed":"worker-failed";
            goto out;
        }
        if(connector>0) {
            kill(connector,SIGTERM);
            await(connector,runtime,-1,NULL,NULL,NULL);
        }
        goto out;
    }
#if !OTA_PUBLIC
    close(STDIN_FILENO);
#endif
    if(scan) {
        ret=finish_discovery(child,connector,channel[0],floor,&reason);
        close(channel[0]);
        goto out;
    }
    bool announced=false;
    int child_result=await(child,part>=0?part:runtime,events[0],argv[2],&announced,install?&budget:NULL);
    struct ota_result result={0};
    ssize_t received=read(channel[0],&result,sizeof result);
    if(events[0]>=0) close(events[0]);
    close(channel[0]);
    if(budget.refused) {
        terminate_child(connector);
        ret=stop?17:16;
        reason=stop?"cancelled":"insufficient-memory";
        goto out;
    }
    bool delivery_ok=!stop && !child_result && received==(ssize_t)sizeof result && !result.error;
    if(!delivery_ok) kill(connector,SIGTERM);
    int connector_result=await(connector,runtime,-1,NULL,NULL,NULL);
    if(stop) {ret=17; reason="cancelled"; goto out;}
    if(connector_result==125 || (delivery_ok && connector_result)) {
        ret=connector_failure(connector_result,&reason);
        goto out;
    }
    if(child_result || received!=(ssize_t)sizeof result) {
        ret=13;
        reason="worker-failed";
        goto out;
    }
    if(result.error==OTA_CONNECTOR_CHANNEL && connector_result==128+SIGALRM)
        result.error=OTA_CONNECTOR_TIMEOUT;
    static const struct {int status; const char *reason;} errors[]={
        {0,NULL},{11,"metadata-or-transport-integrity"},{13,"network"},{14,"authorization-or-inaccessible"},
        {15,"tls-or-clock"},{16,"storage"},{17,"cancelled"},{13,"rate-limited"},
        {14,"worker-isolation"},{10,"no-selected-asset"},
        [OTA_CONNECTOR_TIMEOUT]={13,"network"},
        [OTA_CONNECTOR_CHANNEL]={13,"connector-failed"},
    };
    if(result.error<0 || (unsigned)result.error>=sizeof errors/sizeof errors[0]) goto out;
    if(result.error) {ret=errors[result.error].status; reason=errors[result.error].reason; goto out;}
    if(!valid_result(&result)) goto out;
    if(!announced) discovered(argv[2],&result);
    if(inspect) {ret=0; goto out;}
    final=openat(directory,PART,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(final<0 || fsync(part)<0 || !check_bytes(final,part,&result)) {
        if(stop) {ret=17; reason="cancelled";}
        goto out;
    }
    /* Drop the only name before handoff, never recover a package by path. */
    if(!staging_current(runtime,directory) || !same_entry(directory,PART,part) ||
       unlinkat(directory,PART,0)<0) goto out;
    close(part);
    part=-1;
    close(directory);
    directory=-1;
    if(stop) {ret=17; reason="cancelled"; goto out;}
    if(!memory_available(OTA_RESERVE+rounded(result.size,budget.page))) {
        reason="insufficient-memory";
        goto out;
    }
    if(stop) {ret=17; reason="cancelled"; goto out;}
    printf("BBOTA1\tdownloaded\t%" PRIu64 "\t%s\nBBOTA1\thandoff\n",result.size,result.digest);
    /* Native output/exit is authoritative. Do not turn a durable success
     * into cancellation, or assume a nonzero exit was safely unpublished. */
    int native=installer(final,argv[2],result.digest);
    printf("BBOTA1\tinstaller-exit\t%d\n",native);
    ret=native==0?0:native==17?17:native==19?19:18;
    reason=native==17?"installer-cancelled":native==19?"installer-publication-uncertain":
        "installer-refused-inspect-bbinstall1";
out:
    if(final>=0) close(final);
    if(part>=0) {
        if(same_entry(directory,PART,part)) unlinkat(directory,PART,0);
        close(part);
    }
    if(directory>=0) close(directory);
    if(jail_created) rmdir(jail);
    if(connector_created) rmdir(connector_jail);
    close(runtime);
    return ret?result_code(ret,reason):0;
}
