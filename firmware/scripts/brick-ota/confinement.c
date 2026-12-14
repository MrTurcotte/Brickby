/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "ota.h"
#include <errno.h>
#include <grp.h>
#include <linux/audit.h>
#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <fcntl.h>

static int make_input_parent(const char *path)
{
    /* The dropped role must be able to traverse synthetic directories
     * even when the owner launches with a restrictive umask. Never chmod
     * existing directories or the resources covered by the binds. */
    if(mkdir(path,0755)==0) return chmod(path,0755);
    return errno==EEXIST ? 0 : -1;
}

static int mount_input(const char *path,bool directory)
{
    char parent[256];
    size_t n=strlen(path);
    if(!n || n>=sizeof parent) return -1;
    memcpy(parent,path,n+1);
    /* Destination is within the new cwd; source stays on the host root. */
    for(char *p=parent+1;*p;p++) if(*p=='/') {
        *p=0;
        if(make_input_parent(parent+1)<0) return -1;
        *p='/';
    }
    if(directory) {
        if(mkdir(path+1,0755)<0) return -1;
    } else {
        int fd=open(path+1,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
        if(fd<0 || close(fd)<0) return -1;
    }
    return mount(path,path+1,NULL,MS_BIND,NULL)<0 ||
           mount(NULL,path+1,NULL,MS_BIND|MS_REMOUNT|MS_RDONLY|MS_NODEV|MS_NOSUID,NULL)<0 ? -1:0;
}

int ota_socket_filter(int channel,bool connector)
{
#if defined(__aarch64__)
    const unsigned architecture=AUDIT_ARCH_AARCH64;
#elif defined(__x86_64__)
    const unsigned architecture=AUDIT_ARCH_X86_64;
#else
    errno=ENOTSUP;
    return -1;
#endif
#if (defined(__aarch64__) || defined(__x86_64__)) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define LD(field) BPF_STMT(BPF_LD|BPF_W|BPF_ABS,offsetof(struct seccomp_data,field))
#define HI(field) BPF_STMT(BPF_LD|BPF_W|BPF_ABS,offsetof(struct seccomp_data,field)+4)
#define EQ(code,yes,no) BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K,code,yes,no)
#define RET(code) BPF_STMT(BPF_RET|BPF_K,code)
#define DENY RET(SECCOMP_RET_ERRNO|EPERM)
#define BLOCK(call) EQ(SYS_##call,0,1),DENY
#define ALLOW RET(SECCOMP_RET_ALLOW)
    struct sock_filter code[]={
        LD(arch),EQ(architecture,1,0),RET(SECCOMP_RET_KILL),
        LD(nr),BPF_JUMP(BPF_JMP|BPF_JGE|BPF_K,0x40000000,0,1),DENY,
#ifdef SYS_fork
        BLOCK(fork),
#endif
#ifdef SYS_vfork
        BLOCK(vfork),
#endif
#ifdef SYS_clone3
        EQ(SYS_clone3,0,1),RET(SECCOMP_RET_ERRNO|ENOSYS),
#endif
        BLOCK(clone),BLOCK(execve),
#ifdef SYS_execveat
        BLOCK(execveat),
#endif
        BLOCK(socketpair),BLOCK(ptrace),BLOCK(process_vm_readv),BLOCK(process_vm_writev),
        BLOCK(bpf),BLOCK(unshare),BLOCK(setns),
#ifdef SYS_pidfd_getfd
        BLOCK(pidfd_getfd),
#endif
#ifdef SYS_io_uring_setup
        BLOCK(io_uring_setup),BLOCK(io_uring_enter),BLOCK(io_uring_register),
#endif
        EQ(SYS_prctl,0,3),LD(args[0]),EQ(PR_SET_PDEATHSIG,0,1),DENY,
        ALLOW,
    };
    struct sock_fprog program={.len=(unsigned short)(sizeof code/sizeof code[0]),.filter=code};
    if(prctl(PR_SET_SECCOMP,SECCOMP_MODE_FILTER,&program,0,0)<0) return -1;
    struct sock_filter helper[]={
        LD(nr),EQ(SYS_socket,0,5),LD(args[0]),
        EQ(AF_INET,3,0),EQ(AF_INET6,2,0),EQ(AF_NETLINK,1,0),DENY,ALLOW,
    };
    struct sock_filter worker[]={
        LD(nr),BLOCK(socket),BLOCK(connect),BLOCK(bind),BLOCK(listen),
        BLOCK(accept),
#ifdef SYS_accept4
        BLOCK(accept4),
#endif
        BLOCK(sendmsg),BLOCK(sendmmsg),BLOCK(recvmmsg),BLOCK(setsockopt),
        EQ(SYS_recvmsg,0,3),LD(args[0]),EQ((unsigned)channel,1,0),DENY,
        EQ(SYS_sendto,0,7),LD(args[4]),EQ(0,0,4),HI(args[4]),EQ(0,0,2),
        LD(args[5]),EQ(0,1,0),DENY,
        EQ(SYS_ioctl,0,4),LD(args[1]),EQ(FIONBIO,2,0),EQ(FIONREAD,1,0),DENY,
        ALLOW,
    };
    program.filter=connector?helper:worker;
    program.len=(unsigned short)(connector?sizeof helper/sizeof helper[0]:sizeof worker/sizeof worker[0]);
    return prctl(PR_SET_SECCOMP,SECCOMP_MODE_FILTER,&program,0,0);
#else
    errno=ENOTSUP;
    return -1;
#endif
}

bool ota_watch_parent(pid_t parent)
{
    return prctl(PR_SET_PDEATHSIG,SIGKILL,0,0,0)==0 && getppid()==parent;
}

int ota_confine(const char *root,int channel,pid_t parent,bool connector)
{
    rlim_t cap=connector?0:OTA_CAP;
    uid_t uid=connector?OTA_CONNECTOR_UID:OTA_WORKER_UID;
    struct rlimit files={cap,cap}, no_core={0,0}, descriptors={64,64};
    if(!ota_watch_parent(parent) || setrlimit(RLIMIT_CORE,&no_core)<0 || setrlimit(RLIMIT_FSIZE,&files)<0 ||
       setrlimit(RLIMIT_NOFILE,&descriptors)<0 ||
       unshare(CLONE_NEWNS)<0 || mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL)<0 ||
       mount("tmpfs",root,"tmpfs",MS_NOSUID|MS_NODEV,"mode=0755,size=1m")<0 ||
       chdir(root)<0 ||
       mount_input("/lib",true)<0 || mount_input("/usr/lib",true)<0 ||
       mount_input(connector?"/etc/resolv.conf":OTA_CA,false)<0 ||
       chroot(".")<0 || chdir("/")<0) return -1;
    for(unsigned capnum=0;capnum<64;capnum++) {
        int present=prctl(PR_CAPBSET_READ,capnum,0,0,0);
        if(present<0) {if(errno==EINVAL) break; return -1;}
        if(present && prctl(PR_CAPBSET_DROP,capnum,0,0,0)<0) return -1;
    }
    struct __user_cap_header_struct cap_header={_LINUX_CAPABILITY_VERSION_3,0};
    struct __user_cap_data_struct caps[2]={{0}};
    /* CONFIG_ANDROID_PARANOID_NETWORK requires AID_INET for connector sockets. */
    const gid_t inet_group=3003;
    if(prctl(PR_CAP_AMBIENT,PR_CAP_AMBIENT_CLEAR_ALL,0,0,0)<0 ||
       setgroups(connector?1:0,connector?&inet_group:NULL)<0 ||
       setresgid(uid,uid,uid)<0 ||
       setresuid(uid,uid,uid)<0 ||
       syscall(SYS_capset,&cap_header,caps)<0 ||
       prctl(PR_SET_DUMPABLE,0,0,0,0)<0 || !ota_watch_parent(parent) ||
       prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)<0 || ota_socket_filter(channel,connector)<0)
        return -1;
    return 0;
}
