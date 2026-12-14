/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Owner-only canary. Build separately from the shipped executable. */
#define main ota_main
#include "main.c"
#undef main
#include "transport.c"
#include <linux/capability.h>
#include <grp.h>
#include <sys/resource.h>
#include <sys/syscall.h>

static bool probe(const char *jail,int inherited,int channel,pid_t parent,bool connector)
{
    struct __user_cap_header_struct header={_LINUX_CAPABILITY_VERSION_3,0};
    struct __user_cap_data_struct caps[2]={0};
    struct rlimit cap,core;
    uid_t real,effective,saved;
    gid_t group,active,previous,supplementary;
    char cwd[8];
    uid_t role=connector?OTA_CONNECTOR_UID:OTA_WORKER_UID;
    if(!close_other(false,channel,-1,-1,-1) || fcntl(inherited,F_GETFD)>=0 ||
       fcntl(STDIN_FILENO,F_GETFD)>=0 ||
       clearenv()!=0 || ota_confine(jail,channel,parent,connector)!=0) return false;
    if(getresuid(&real,&effective,&saved)<0 || real!=role || effective!=real || saved!=real ||
       getresgid(&group,&active,&previous)<0 || group!=role || active!=group || previous!=group ||
       getgroups(1,&supplementary)!=(connector?1:0) || (connector && supplementary!=3003) ||
       syscall(SYS_capget,&header,caps)<0 ||
       prctl(PR_GET_NO_NEW_PRIVS,0,0,0,0)!=1 || prctl(PR_GET_DUMPABLE,0,0,0,0)!=0 ||
       getrlimit(RLIMIT_FSIZE,&cap)<0 || cap.rlim_cur!=(connector?0:OTA_CAP) || cap.rlim_max!=cap.rlim_cur ||
       getrlimit(RLIMIT_CORE,&core)<0 || core.rlim_cur || core.rlim_max ||
       !getcwd(cwd,sizeof cwd) || strcmp(cwd,"/") ||
       access(connector?"/etc/resolv.conf":OTA_CA,R_OK)!=0 ||
       access(connector?OTA_CA:"/etc/resolv.conf",F_OK)==0) return false;
    for(unsigned i=0;i<2;i++)
        if(caps[i].effective || caps[i].permitted || caps[i].inheritable) return false;
    for(unsigned i=0;i<64;i++) {
        int bounded=prctl(PR_CAPBSET_READ,i,0,0,0);
        if(bounded<0 && errno==EINVAL) break;
        if(bounded!=0 || prctl(PR_CAP_AMBIENT,PR_CAP_AMBIENT_IS_SET,i,0,0)!=0) return false;
    }
    const char *hidden[]={jail,"/dev","/proc","/sys","/var/lib/state","/mnt/SDCARD",INSTALLER};
    for(unsigned i=0;i<sizeof hidden/sizeof hidden[0];i++) {
        struct stat st;
        if(lstat(hidden[i],&st)==0 || errno!=ENOENT) return false;
    }
    if(setuid(0)>=0 || errno!=EPERM || socket(AF_UNIX,SOCK_STREAM,0)>=0 || errno!=EPERM)
        return false;
    if(fork()>=0 || errno!=EPERM || syscall(SYS_ptrace,0,parent,0,0)>=0 || errno!=EPERM)
        return false;
    char *const args[]={"canary",NULL};
    execve("/canary-nonexistent",args,args+1);
    return errno==EPERM;
}

int main(void)
{
    if(geteuid()!=0) {puts("SKIP: requires approved root namespace fixture"); return 77;}
    char jail[]="/run/brickby-ota-canary.XXXXXX";
    if(!mkdtemp(jail)) return 1;
    int inherited=open(jail,O_DIRECTORY|O_RDONLY|O_CLOEXEC),link[2];
    if(inherited<0 || ota_connector_pair(link)<0) {
        if(inherited>=0) close(inherited);
        rmdir(jail);
        return 1;
    }
    signal(SIGPIPE,SIG_IGN);
    pid_t parent=getpid(),connector=fork();
    if(connector==0) {
        confined_signals();
        _exit(probe(jail,inherited,link[0],parent,true)?ota_connector(link[0]):125);
    }
    close(link[0]);
    pid_t worker=connector<0?-1:fork();
    if(worker==0) {
        confined_signals();
        if(!probe(jail,inherited,link[1],parent,false) ||
           socket(AF_INET,SOCK_STREAM,0)>=0 || errno!=EPERM) _exit(1);
        struct sockaddr_storage peer;
        socklen_t length;
        int fd=ota_connected_socket(link[1],OTA_ASSET,10000,&peer,&length);
        if(fd<0 || kill(connector,0)>=0 || errno!=EPERM) _exit(1);
        struct sockaddr unspec={.sa_family=AF_UNSPEC};
        if(connect(fd,&unspec,sizeof unspec)>=0 || errno!=EPERM ||
           sendto(fd,"x",1,0,&unspec,sizeof unspec)>=0 || errno!=EPERM) _exit(1);
        close(fd);
        if(curl_global_init(CURL_GLOBAL_DEFAULT)!=0) _exit(1);
        struct response response;
        int result=json(link[1],"https://" OTA_HOST "/zen",NULL,&response,millis()+15000);
        curl_global_cleanup();
        _exit(result==OTA_OK?0:1);
    }
    close(link[1]);
    int result=worker<0?1:await(worker,-1,-1,NULL,NULL,NULL);
    if(connector>0) {
        if(result) kill(connector,SIGTERM);
        if(await(connector,-1,-1,NULL,NULL,NULL)) result=1;
    }
    close(inherited);
    if(rmdir(jail)<0) result=1;
    puts(result?"FAIL: OTA worker and connector canary":"PASS: OTA worker and connector canary");
    return result;
}
