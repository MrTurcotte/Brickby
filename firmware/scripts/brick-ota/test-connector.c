/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "ota.h"
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/rtnetlink.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int fixture_dns(const char *,const char *,const struct addrinfo *,struct addrinfo **);
static int fixture_interfaces(struct ifaddrs **);
static int fixture_socket(int,int,int);
static int fixture_connect(int,const struct sockaddr *,socklen_t);
static int fixture_option(int,int,int,void *,socklen_t *);
static int fixture_peer(int,struct sockaddr *,socklen_t *);
static ssize_t fixture_route_query(int,const void *,size_t,int,const struct sockaddr *,socklen_t);
static ssize_t fixture_route_answer(int,void *,size_t,int,struct sockaddr *,socklen_t *);

#define getaddrinfo fixture_dns
#define freeaddrinfo(...) ((void)0)
#define getifaddrs fixture_interfaces
#define freeifaddrs(...) ((void)0)
#define socket fixture_socket
#define connect fixture_connect
#define getsockopt fixture_option
#define getpeername fixture_peer
#define sendto fixture_route_query
#define recvfrom fixture_route_answer
#include "connector.c"
#undef getaddrinfo
#undef freeaddrinfo
#undef getifaddrs
#undef freeifaddrs
#undef socket
#undef connect
#undef getsockopt
#undef getpeername
#undef sendto
#undef recvfrom

enum behavior { PUBLIC, LOCAL_ROUTE, LOCAL_ADDRESS, SUBSTITUTE, PRIVATE, WRONG_PORT, NO_ROUTE, FOUR_ATTEMPTS, SLOW_DNS };
static enum behavior behavior;
static enum ota_host expected;
static struct sockaddr_in address;
static unsigned attempts;

static int fixture_dns(const char *name,const char *service,const struct addrinfo *hints,struct addrinfo **out)
{
    assert(!strcmp(name,expected==OTA_API?OTA_HOST ".":OTA_CDN ".") && !strcmp(service,"443"));
    assert(hints->ai_protocol==IPPROTO_TCP && hints->ai_flags==AI_NUMERICSERV);
    if(behavior==SLOW_DNS) for(;;) pause();
    static struct addrinfo entries[5];
    for(unsigned i=0;i<5;i++) {
        entries[i]=(struct addrinfo){.ai_addr=(struct sockaddr *)&address,.ai_addrlen=sizeof address};
        if(behavior==FOUR_ATTEMPTS && i<4) entries[i].ai_next=&entries[i+1];
    }
    *out=entries;
    return 0;
}

static int fixture_interfaces(struct ifaddrs **out)
{
    static struct ifaddrs local;
    local.ifa_addr=behavior==LOCAL_ADDRESS?(struct sockaddr *)&address:NULL;
    *out=&local;
    return 0;
}

static int fixture_socket(int domain,int type,int protocol)
{
    if(domain==AF_NETLINK) {
        assert(protocol==NETLINK_ROUTE && (type&SOCK_CLOEXEC));
        return open("/dev/null",O_RDONLY|O_CLOEXEC);
    }
    assert(domain==AF_INET && protocol==IPPROTO_TCP && (type&SOCK_CLOEXEC));
    assert(behavior==PUBLIC || behavior==SUBSTITUTE || behavior==FOUR_ATTEMPTS);
    assert(++attempts<=4);
    return socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
}

static int fixture_connect(int fd,const struct sockaddr *peer,socklen_t length)
{
    assert(fd>=0 && length==sizeof address && !memcmp(peer,&address,length));
    if(behavior==FOUR_ATTEMPTS) {errno=ECONNREFUSED; return -1;}
    return 0;
}

static int fixture_option(int fd,int level,int option,void *value,socklen_t *size)
{
    struct stat status;
    if(level==SOL_SOCKET && (option==SO_PROTOCOL || option==SO_TYPE) &&
       fstat(fd,&status)==0 && S_ISSOCK(status.st_mode)) {
        *(int *)value=option==SO_PROTOCOL?IPPROTO_TCP:SOCK_STREAM;
        *size=sizeof(int);
        return 0;
    }
    return getsockopt(fd,level,option,value,size);
}

static int fixture_peer(int fd,struct sockaddr *peer,socklen_t *length)
{
    assert(fd>=0 && *length>=sizeof address);
    struct sockaddr_in actual=address;
    if(behavior==SUBSTITUTE) actual.sin_addr.s_addr=htonl(0x08080808);
    memcpy(peer,&actual,sizeof actual);
    *length=sizeof actual;
    return 0;
}

static ssize_t fixture_route_query(int fd,const void *buffer,size_t length,int flags,
                                   const struct sockaddr *peer,socklen_t size)
{
    (void)flags;
    assert(fd>=0 && size==sizeof(struct sockaddr_nl) && peer->sa_family==AF_NETLINK);
    const struct nlmsghdr *header=buffer;
    assert(header->nlmsg_type==RTM_GETROUTE && header->nlmsg_len==length);
    const struct rtmsg *route=NLMSG_DATA(header);
    const struct rtattr *destination=RTM_RTA(route);
    assert(route->rtm_family==AF_INET && route->rtm_dst_len==32 && destination->rta_type==RTA_DST);
    assert(!memcmp(RTA_DATA(destination),&address.sin_addr,4));
    return (ssize_t)length;
}

static ssize_t fixture_route_answer(int fd,void *buffer,size_t length,int flags,
                                    struct sockaddr *peer,socklen_t *size)
{
    (void)flags;
    assert(fd>=0 && length>=NLMSG_LENGTH(sizeof(struct rtmsg)) && *size==sizeof(struct sockaddr_nl));
    struct sockaddr_nl sender={.nl_family=AF_NETLINK,.nl_pid=behavior==NO_ROUTE?7:0};
    memcpy(peer,&sender,sizeof sender);
    struct nlmsghdr header={.nlmsg_len=NLMSG_LENGTH(sizeof(struct rtmsg)),
                           .nlmsg_type=RTM_NEWROUTE,.nlmsg_seq=1};
    memcpy(buffer,&header,sizeof header);
    struct rtmsg route={.rtm_family=AF_INET,.rtm_type=behavior==LOCAL_ROUTE?RTN_LOCAL:RTN_UNICAST};
    memcpy(NLMSG_DATA((struct nlmsghdr *)buffer),&route,sizeof route);
    return header.nlmsg_len;
}

static int reap(pid_t child)
{
    int status;
    assert(waitpid(child,&status,0)==child);
    return WIFEXITED(status)?WEXITSTATUS(status):128+WTERMSIG(status);
}

static int fixture_pair(int pair[2])
{
    int link[2];
    if(ota_connector_pair(link)<0) return -1;
    pair[0]=link[1];
    pair[1]=link[0];
    return 0;
}

static pid_t start(int pair[2])
{
    assert(fixture_pair(pair)==0);
    pid_t child=fork();
    assert(child>=0);
    if(!child) {close(pair[0]);_exit(ota_connector(pair[1]));}
    close(pair[1]);
    return child;
}

static void exchange(enum ota_host host,enum behavior mode,const char *ip,unsigned port)
{
    expected=host;
    behavior=mode;
    address=(struct sockaddr_in){.sin_family=AF_INET,.sin_port=htons(port)};
    assert(inet_pton(AF_INET,ip,&address.sin_addr)==1);
    int pair[2];
    pid_t child=start(pair);
    struct sockaddr_storage peer;
    socklen_t length;
    int fd=ota_connected_socket(pair[0],host,1000,&peer,&length);
    if(mode==PUBLIC) {
        assert(fd>=0 && (fcntl(fd,F_GETFD)&FD_CLOEXEC) && length==sizeof address &&
               !memcmp(&peer,&address,length));
        close(fd);
    } else assert(fd==OTA_SOCKET_UNAVAILABLE);
    close(pair[0]);
    assert(reap(child)==0);
}

static void invalid_descriptor(void)
{
    int pair[2],before=open("/dev/null",O_RDONLY|O_CLOEXEC);
    assert(before>=0);
    for(unsigned kind=0;kind<3;kind++) {
        assert(fixture_pair(pair)==0);
        int lowest=dup(before);
        assert(lowest>=0 && close(lowest)==0);
        if(kind==0) assert(send_reply(pair[1],OTA_API,before));
        if(kind==1) assert(send_reply(pair[1],OTA_ASSET,before));
        if(kind==2) {
            int rights[]={before,before,before};
            unsigned char bytes[]={OTA_API,OTA_API};
            struct iovec body={.iov_base=bytes,.iov_len=sizeof bytes};
            union { struct cmsghdr align; unsigned char bytes[CMSG_SPACE(sizeof rights)]; } control={0};
            struct msghdr message={.msg_iov=&body,.msg_iovlen=1,.msg_control=control.bytes,
                                   .msg_controllen=sizeof control.bytes};
            struct cmsghdr *item=CMSG_FIRSTHDR(&message);
            item->cmsg_level=SOL_SOCKET;
            item->cmsg_type=SCM_RIGHTS;
            item->cmsg_len=CMSG_LEN(sizeof rights);
            memcpy(CMSG_DATA(item),rights,sizeof rights);
            assert(sendmsg(pair[1],&message,0)==sizeof bytes);
        }
        struct sockaddr_storage peer;
        socklen_t length;
        int wanted=kind==0?OTA_SOCKET_DESCRIPTOR:OTA_SOCKET_PROTOCOL;
        assert(ota_connected_socket(pair[0],OTA_API,100,&peer,&length)==wanted);
        assert(dup(before)==lowest && close(lowest)==0);
        unsigned char request=0;
        assert(read(pair[1],&request,1)==1 && request==OTA_API);
        close(pair[0]);
        close(pair[1]);
    }
    close(before);
}

static void empty_reply(void)
{
    int pair[2];
    assert(fixture_pair(pair)==0);
    pid_t child=fork();
    assert(child>=0);
    if(!child) {
        close(pair[0]);
        unsigned char request;
        assert(read(pair[1],&request,1)==1 && request==OTA_API);
        size_t bytes=0;
#ifdef OTA_TEST_PASSCRED_WRAP
        extern bool ota_test_mock_passcred;
        bytes=ota_test_mock_passcred;
#endif
        assert(write(pair[1],"",bytes)==(ssize_t)bytes);
        _exit(0);
    }
    close(pair[1]);
    struct sockaddr_storage peer;
    socklen_t length;
    assert(ota_connected_socket(pair[0],OTA_API,1000,&peer,&length)==OTA_SOCKET_PROTOCOL);
    assert(reap(child)==0 && close(pair[0])==0);
}

static void worker_filter(void)
{
    int pair[2],other[2];
    assert(socketpair(AF_UNIX,SOCK_SEQPACKET,0,pair)==0);
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,other)==0);
    pid_t child=fork();
    assert(child>=0);
    if(!child) {
        close(pair[1]);
        close(other[1]);
        assert(prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)==0 && ota_socket_filter(pair[0],false)==0);
        struct sockaddr address={.sa_family=AF_UNSPEC};
        struct msghdr empty={0};
        assert(socket(AF_INET,SOCK_STREAM,0)<0 && errno==EPERM);
        assert(socket(AF_INET6,SOCK_DGRAM,0)<0 && errno==EPERM);
        assert(connect(other[0],&address,sizeof address)<0 && errno==EPERM);
        assert(sendto(other[0],"x",1,0,&address,sizeof address)<0 && errno==EPERM);
        assert(sendmsg(pair[0],&empty,0)<0 && errno==EPERM);
        assert(recvmsg(other[0],&empty,MSG_DONTWAIT)<0 && errno==EPERM);
        assert(write(pair[0],"x",1)==1);
        assert(recvmsg(pair[0],&empty,0)==0);
        _exit(0);
    }
    close(pair[0]);
    close(other[0]);
    char byte;
    assert(read(pair[1],&byte,1)==1 && byte=='x');
    close(pair[1]);
    close(other[1]);
    assert(reap(child)==0);
}

static void parent_exit(bool connector)
{
    int ready[2],guard[2];
    assert(prctl(PR_SET_CHILD_SUBREAPER,1,0,0,0)==0 && pipe(ready)==0 && pipe(guard)==0);
    pid_t controller=fork();
    assert(controller>=0);
    if(!controller) {
        close(ready[0]);
        pid_t parent=getpid(),child=fork();
        assert(child>=0);
        if(!child) {
            close(guard[0]);
            sigset_t signals;
            sigemptyset(&signals);
            sigaddset(&signals,SIGTERM);
            assert(sigprocmask(SIG_BLOCK,&signals,NULL)==0 && signal(SIGTERM,SIG_IGN)!=SIG_ERR);
            assert(ota_watch_parent(parent) && prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)==0 &&
                   ota_socket_filter(-1,connector)==0);
            int death_signal=0;
            assert(prctl(PR_SET_PDEATHSIG,0,0,0,0)<0 && errno==EPERM);
            assert(prctl(PR_SET_PDEATHSIG,SIGTERM,0,0,0)<0 && errno==EPERM);
            assert(prctl(PR_GET_PDEATHSIG,&death_signal,0,0,0)==0 && death_signal==SIGKILL);
            assert(write(guard[1],"r",1)==1);
            for(;;) pause();
        }
        close(guard[1]);
        char byte;
        assert(read(guard[0],&byte,1)==1 && write(ready[1],&child,sizeof child)==sizeof child);
        _exit(0);
    }
    close(ready[1]);
    close(guard[0]);
    close(guard[1]);
    pid_t child;
    assert(read(ready[0],&child,sizeof child)==sizeof child);
    close(ready[0]);
    assert(reap(controller)==0 && reap(child)==128+SIGKILL);
    assert(prctl(PR_SET_CHILD_SUBREAPER,0,0,0,0)==0);
}

int main(void)
{
    signal(SIGPIPE,SIG_IGN);
    exchange(OTA_API,PUBLIC,"140.82.116.3",443);
    exchange(OTA_ASSET,PUBLIC,"185.199.108.133",443);
    exchange(OTA_API,LOCAL_ROUTE,"140.82.116.3",443);
    exchange(OTA_API,LOCAL_ADDRESS,"140.82.116.3",443);
    exchange(OTA_API,SUBSTITUTE,"140.82.116.3",443);
    exchange(OTA_API,NO_ROUTE,"140.82.116.3",443);
    exchange(OTA_API,FOUR_ATTEMPTS,"140.82.116.3",443);
    exchange(OTA_API,WRONG_PORT,"140.82.116.3",80);
    const char *blocked[]={"127.0.0.1","10.0.0.1","169.254.1.1","192.0.2.1","100.64.0.1","224.0.0.1"};
    for(unsigned i=0;i<sizeof blocked/sizeof blocked[0];i++) exchange(OTA_API,PRIVATE,blocked[i],443);
    int pair[2];
    pid_t child=start(pair);
    assert(write(pair[0],"\x01\x02",2)==2 && reap(child)==1);
    close(pair[0]);
    child=start(pair);
    assert(write(pair[0],"\x03",1)==1 && reap(child)==1);
    close(pair[0]);
    child=start(pair);
    assert(send_reply(pair[0],OTA_API,STDOUT_FILENO) && reap(child)==1);
    close(pair[0]);
    expected=OTA_API;
    behavior=PRIVATE;
    child=start(pair);
    struct sockaddr_storage peer;
    socklen_t length;
    for(unsigned i=0;i<OTA_CONNECT_REQUESTS;i++)
        assert(ota_connected_socket(pair[0],OTA_API,1000,&peer,&length)<0);
    assert(write(pair[0],"\x01",1)==1 && reap(child)==1);
    close(pair[0]);
    behavior=SLOW_DNS;
    child=start(pair);
    assert(ota_connected_socket(pair[0],OTA_API,100,&peer,&length)==OTA_SOCKET_TIMEOUT);
    assert(reap(child)==128+SIGALRM);
    close(pair[0]);
    child=start(pair);
    assert(kill(child,SIGTERM)==0 && reap(child)==128+SIGTERM);
    assert(ota_connected_socket(pair[0],OTA_API,100,&peer,&length)==OTA_SOCKET_CHANNEL);
    close(pair[0]);
    invalid_descriptor();
    empty_reply();
    puts("PASS: connector timeout, EOF, malformed records and rejected descriptors stay distinct");
    worker_filter();
    parent_exit(false);
    parent_exit(true);
    puts("PASS: both role filters preserve SIGKILL on parent death with SIGTERM blocked and ignored");
    puts("PASS: connector fixed IDs, routing, descriptor validation and cleanup, request/DNS limits and worker seccomp");
}
