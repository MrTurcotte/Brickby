/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <stddef.h>
#include "trial_channel.h"

#if defined(__linux__)
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define ENDPOINT "brickby-trial-v1"
#define NS_SECOND UINT64_C(1000000000)

static uint64_t now_ns(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC,&now) < 0) return 0;
    return (uint64_t)now.tv_sec * NS_SECOND + now.tv_nsec;
}

uint64_t trial_short_deadline(uint64_t deadline)
{
    uint64_t now=now_ns();
    if (!now) return 0;
    uint64_t stop=now+2*NS_SECOND;
    return stop<deadline ? stop : deadline;
}

static bool same_inode(const struct stat *a,const struct stat *b)
{
    return a->st_dev==b->st_dev && a->st_ino==b->st_ino;
}

static bool expected_supervisor(int socket_fd)
{
    struct ucred owner;
    socklen_t width=sizeof owner;
    if (getsockopt(socket_fd,SOL_SOCKET,SO_PEERCRED,&owner,&width)<0) {
        trial_log_failure("supervisor-credentials",errno);
        return false;
    }
    if (width!=sizeof owner || owner.pid<=1 || owner.uid || owner.gid) {
        trial_log_failure("supervisor-credentials",0);
        return false;
    }
    char proc[64];
    snprintf(proc,sizeof proc,"/proc/%ld",(long)owner.pid);
    int dir=open(proc,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if (dir<0) {
        trial_log_failure("supervisor-rdinit",errno);
        return false;
    }
    struct stat exe,rdinit,watchdog,descriptor,mine,other;
    bool found=false;
    if (fstatat(dir,"exe",&exe,0)<0 || fstatat(dir,"root/rdinit",&rdinit,0)<0)
        trial_log_failure("supervisor-rdinit",errno);
    else if (!S_ISREG(exe.st_mode) || exe.st_uid!=0 || (exe.st_mode & 022) || !same_inode(&exe,&rdinit))
        trial_log_failure("supervisor-rdinit",0);
    else if (fstatat(dir,"ns/mnt",&other,0)<0 || stat("/proc/self/ns/mnt",&mine)<0)
        trial_log_failure("supervisor-mount-namespace",errno);
    else if (!same_inode(&other,&mine))
        trial_log_failure("supervisor-mount-namespace",0);
    else if (stat("/dev/watchdog",&watchdog)<0)
        trial_log_failure("supervisor-watchdog",errno);
    else if (!S_ISCHR(watchdog.st_mode))
        trial_log_failure("supervisor-watchdog",0);
    else {
        int fds=openat(dir,"fd",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
        DIR *entries=fds<0 ? NULL : fdopendir(fds);
        if (!entries) {
            trial_log_failure("supervisor-watchdog",errno);
            if (fds>=0) close(fds);
        } else {
            struct dirent *entry;
            for (unsigned count=0;count<64 && (entry=readdir(entries));count++) {
                if (fstatat(dirfd(entries),entry->d_name,&descriptor,0)==0 &&
                    S_ISCHR(descriptor.st_mode) && descriptor.st_rdev==watchdog.st_rdev) {
                    found=true;
                    break;
                }
            }
            closedir(entries);
            if (!found) trial_log_failure("supervisor-watchdog",0);
        }
    }
    close(dir);
    return found;
}

uint64_t trial_process_start(pid_t pid)
{
    char path[64],text[2048];
    if (pid<=1) return 0;
    snprintf(path,sizeof path,"/proc/%ld/stat",(long)pid);
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if (fd<0) return 0;
    ssize_t size=read(fd,text,sizeof text-1);
    close(fd);
    if (size<=0 || size==sizeof text-1) return 0;
    text[size]=0;
    char *field=strrchr(text,')');
    if (!field) return 0;
    for (unsigned number=3;number<=22;number++) {
        field=strchr(field+1,' ');
        if (!field || !field[1]) return 0;
    }
    char *end;
    uint64_t ticks=strtoull(field+1,&end,10);
    return end>field+1 && *end==' ' ? ticks : 0;
}

static ssize_t receive(int fd,char msg[256],uint64_t deadline)
{
    uint64_t now=now_ns();
    errno=0;
    if (!now || now>=deadline) return -1;
    struct pollfd io={fd,POLLIN,0};
    if (poll(&io,1,(int)((deadline-now+999999)/1000000))<=0 ||
        io.revents & (POLLHUP|POLLERR|POLLNVAL) || now_ns()>=deadline) return -1;
    ssize_t length=recv(fd,msg,256,MSG_DONTWAIT|MSG_TRUNC);
    if (length<1 || length>=256 || memchr(msg,0,(size_t)length)) return -1;
    msg[length]=0;
    return length;
}

static bool token(const char *text,const char *alphabet,size_t length)
{
    return strlen(text)==length && strspn(text,alphabet)==length;
}

static bool challenge(struct trial_channel *channel,char packet[256],size_t size)
{
    char boot[37], id[65], payload[65], nonce[65], target, good, canonical[256];
    unsigned generation;
    const char hex[]="0123456789abcdef";
    if (sscanf(packet,"BBH1C\t%36s\t%9u\t%c\t%c\t%64s\t%64s\t%64s",
               boot,&generation,&target,&good,id,payload,nonce)!=7 ||
        !generation || !((target=='A' && good=='B') || (target=='B' && good=='A')) ||
        strlen(boot)!=36 ||
        strspn(id,"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._-")!=strlen(id) ||
        !strcmp(id,"-") || !token(payload,hex,64) || !token(nonce,hex,64) || strspn(nonce,"0")==64)
        return false;
    char local[38];
    int fd=open("/proc/sys/kernel/random/boot_id",O_RDONLY|O_CLOEXEC);
    if (fd<0) return false;
    ssize_t n=read(fd,local,sizeof local);
    close(fd);
    if (n!=37 || local[36]!='\n' || memcmp(local,boot,36)) return false;
    int length=snprintf(canonical,sizeof canonical,"BBH1C\t%s\t%09u\t%c\t%c\t%s\t%s\t%s\n",
                        boot,generation,target,good,id,payload,nonce);
    if (length!=(int)size || memcmp(canonical,packet,size)) return false;
    memcpy(channel->nonce,nonce,sizeof nonce);
    memcpy(channel->response,packet,size);
    channel->response[4]='R';
    channel->response_size=size;
    return true;
}

bool trial_channel_open(struct trial_channel *channel)
{
    struct sockaddr_un addr={.sun_family=AF_UNIX,.sun_path="\0" ENDPOINT};
    char packet[256], canonical[256], deadline_text[21];
    int fd=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if (fd<0) {
        trial_log_failure("supervisor-socket",errno);
        return false;
    }
    const char *reason=NULL;
    int error=0;
    if (connect(fd,(struct sockaddr *)&addr,offsetof(struct sockaddr_un,sun_path)+sizeof ENDPOINT)<0) {
        reason="supervisor-connect";
        error=errno;
        goto failed;
    }
    if (!expected_supervisor(fd)) goto failed;
    uint64_t now=now_ns(), deadline;
    uint64_t initial=now+2*NS_SECOND;
    ssize_t count=receive(fd,packet,initial);
    if (count<=0) {
        reason="deadline-receive";
        error=errno;
        goto failed;
    }
    reason="deadline-invalid";
    if (!now || sscanf(packet,"BBDL1\t%20[0-9]",deadline_text)!=1)
        goto failed;
    errno=0;
    deadline=strtoull(deadline_text,NULL,10);
    if (errno || deadline<=now || deadline-now>90*NS_SECOND) goto failed;
    if (snprintf(canonical,sizeof canonical,"BBDL1\t%" PRIu64 "\n",deadline)!=count ||
        memcmp(canonical,packet,(size_t)count)) goto failed;
    count=receive(fd,packet,deadline<initial ? deadline : initial);
    if (count<=0) {
        reason="challenge-receive";
        error=errno;
        goto failed;
    }
    reason="challenge-invalid";
    if (!challenge(channel,packet,(size_t)count)) goto failed;
    channel->fd=fd;
    channel->deadline=deadline;
    return true;
failed:
    if (reason) trial_log_failure(reason,error);
    close(fd);
    return false;
}

static bool send_packet(int fd,const char *packet,size_t size)
{
    return size && size<256 && send(fd,packet,size,MSG_DONTWAIT|MSG_NOSIGNAL)==(ssize_t)size;
}

bool trial_channel_report(const struct trial_channel *channel,
                          const struct trial_diatom_peer *peer,uint64_t peer_start)
{
    char packet[256];
    uint64_t now=now_ns();
    if (!now || now>=channel->deadline) {
        trial_log_failure("health-response-deadline",0);
        return false;
    }
    if (!peer_start || !trial_resident_peer_current(peer) || trial_process_start(peer->pid)!=peer_start) {
        trial_log_failure("health-response-peer",0);
        return false;
    }
    int length=snprintf(packet,sizeof packet,"BBPE1\t%s\t%ld\t%u\t%u\t%" PRIu64 "\n",
                        channel->nonce,(long)peer->pid,(unsigned)peer->uid,(unsigned)peer->gid,peer_start);
    errno=0;
    if (length<=0 || !send_packet(channel->fd,packet,(size_t)length)) {
        trial_log_failure("health-peer-send",errno);
        return false;
    }
    if (!trial_resident_peer_current(peer)) {
        trial_log_failure("health-response-peer",0);
        return false;
    }
    errno=0;
    if (!send_packet(channel->fd,channel->response,channel->response_size)) {
        trial_log_failure("health-response-send",errno);
        return false;
    }
    return true;
}
#else
bool trial_channel_open(struct trial_channel *channel) { (void)channel; return false; }
bool trial_channel_report(const struct trial_channel *channel,
    const struct trial_diatom_peer *peer,uint64_t start)
{ (void)channel; (void)peer; (void)start; return false; }
uint64_t trial_process_start(pid_t pid) { (void)pid; return 0; }
uint64_t trial_short_deadline(uint64_t deadline) { (void)deadline; return 0; }
#endif
