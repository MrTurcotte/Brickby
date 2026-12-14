/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "ota.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/rtnetlink.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

static bool host_valid(unsigned char host)
{
    return host==OTA_API || host==OTA_ASSET;
}

static bool route_unicast(const struct sockaddr *addr)
{
    struct {
        struct nlmsghdr header;
        struct rtmsg route;
        struct rtattr destination;
        unsigned char bytes[16];
    } query={0};
    const void *ip;
    unsigned size;
    if(addr->sa_family==AF_INET) {
        ip=&((const struct sockaddr_in *)addr)->sin_addr;
        size=4;
    } else {
        ip=&((const struct sockaddr_in6 *)addr)->sin6_addr;
        size=16;
    }
    query.header.nlmsg_len=NLMSG_LENGTH(sizeof query.route)+RTA_LENGTH(size);
    query.header.nlmsg_type=RTM_GETROUTE;
    query.header.nlmsg_flags=NLM_F_REQUEST;
    query.header.nlmsg_seq=1;
    query.route.rtm_family=addr->sa_family;
    query.route.rtm_dst_len=size*8;
    query.destination.rta_type=RTA_DST;
    query.destination.rta_len=RTA_LENGTH(size);
    memcpy(query.bytes,ip,size);

    int fd=socket(AF_NETLINK,SOCK_RAW|SOCK_CLOEXEC,NETLINK_ROUTE);
    if(fd<0) return false;
    struct sockaddr_nl kernel={.nl_family=AF_NETLINK}, sender={0};
    socklen_t sender_size=sizeof sender;
    union { struct nlmsghdr header; unsigned char bytes[4096]; } response;
    bool valid=false;
    if(sendto(fd,&query,query.header.nlmsg_len,0,(struct sockaddr *)&kernel,sizeof kernel)==
       (ssize_t)query.header.nlmsg_len) {
        ssize_t n=recvfrom(fd,response.bytes,sizeof response.bytes,MSG_TRUNC,
                           (struct sockaddr *)&sender,&sender_size);
        if(n>=(ssize_t)NLMSG_LENGTH(sizeof(struct rtmsg)) && n<=(ssize_t)sizeof response &&
           sender_size==sizeof sender && sender.nl_family==AF_NETLINK && !sender.nl_pid &&
           !sender.nl_groups && NLMSG_OK(&response.header,n) &&
           response.header.nlmsg_len>=NLMSG_LENGTH(sizeof(struct rtmsg)) &&
           response.header.nlmsg_seq==1 && response.header.nlmsg_type==RTM_NEWROUTE) {
            const struct rtmsg *route=NLMSG_DATA(&response.header);
            valid=route->rtm_family==addr->sa_family && route->rtm_type==RTN_UNICAST;
        }
    }
    close(fd);
    return valid;
}

static bool nonlocal(const struct sockaddr *addr)
{
    if(!route_unicast(addr)) return false;
    struct ifaddrs *interfaces;
    if(getifaddrs(&interfaces)<0) return false;
    bool remote=true;
    for(const struct ifaddrs *i=interfaces;i;i=i->ifa_next) {
        const struct sockaddr *local=i->ifa_addr;
        if(!local || local->sa_family!=addr->sa_family) continue;
        if(addr->sa_family==AF_INET)
            remote=((const struct sockaddr_in *)local)->sin_addr.s_addr!=
                   ((const struct sockaddr_in *)addr)->sin_addr.s_addr;
        else
            remote=memcmp(&((const struct sockaddr_in6 *)local)->sin6_addr,
                          &((const struct sockaddr_in6 *)addr)->sin6_addr,16)!=0;
        if(!remote) break;
    }
    freeifaddrs(interfaces);
    return remote;
}

static bool peer_tcp(int fd,struct sockaddr_storage *peer,socklen_t *length)
{
    int type=0,protocol=0;
    socklen_t size=sizeof type;
    *length=sizeof *peer;
    memset(peer,0,sizeof *peer);
    if(getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&size)<0 || size!=sizeof type || type!=SOCK_STREAM)
        return false;
    size=sizeof protocol;
    return getsockopt(fd,SOL_SOCKET,SO_PROTOCOL,&protocol,&size)==0 &&
        size==sizeof protocol && protocol==IPPROTO_TCP &&
        getpeername(fd,(struct sockaddr *)peer,length)==0 &&
        ota_public((struct sockaddr *)peer,*length);
}

static int dial(const struct sockaddr *addr,socklen_t length)
{
    if(!ota_public(addr,length) || !nonlocal(addr)) return -1;
    int fd=socket(addr->sa_family,SOCK_STREAM|SOCK_CLOEXEC|SOCK_NONBLOCK,IPPROTO_TCP);
    if(fd<0) return -1;
    int result=connect(fd,addr,length);
    struct pollfd ready={.fd=fd,.events=POLLOUT};
    int error;
    socklen_t size=sizeof error;
    if(result==0 || (errno==EINPROGRESS && poll(&ready,1,1500)>0 &&
                     getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&size)==0 && !error)) {
        struct sockaddr_storage peer;
        socklen_t peer_length;
        if(peer_tcp(fd,&peer,&peer_length) && peer_length==length &&
           !memcmp(&peer,addr,length) && nonlocal((struct sockaddr *)&peer)) return fd;
    }
    close(fd);
    return -1;
}

static int connect_host(unsigned char host)
{
    const char *name=host==OTA_API?OTA_HOST ".":OTA_CDN ".";
    struct addrinfo hints={.ai_socktype=SOCK_STREAM,.ai_protocol=IPPROTO_TCP,.ai_flags=AI_NUMERICSERV}, *addresses;
    if(getaddrinfo(name,"443",&hints,&addresses)!=0) return -1;
    int fd=-1;
    unsigned checked=0;
    for(const struct addrinfo *a=addresses;a && checked<4;a=a->ai_next,checked++) {
        fd=dial(a->ai_addr,a->ai_addrlen);
        if(fd>=0) break;
    }
    freeaddrinfo(addresses);
    return fd;
}

static bool send_reply(int channel,unsigned char host,int fd)
{
    struct iovec body={.iov_base=&host,.iov_len=1};
    union { struct cmsghdr align; unsigned char bytes[CMSG_SPACE(sizeof(int))]; } control={0};
    struct msghdr message={.msg_iov=&body,.msg_iovlen=1};
    if(fd>=0) {
        message.msg_control=control.bytes;
        message.msg_controllen=sizeof control.bytes;
        struct cmsghdr *item=CMSG_FIRSTHDR(&message);
        item->cmsg_level=SOL_SOCKET;
        item->cmsg_type=SCM_RIGHTS;
        item->cmsg_len=CMSG_LEN(sizeof fd);
        memcpy(CMSG_DATA(item),&fd,sizeof fd);
    }
    return sendmsg(channel,&message,MSG_NOSIGNAL|MSG_DONTWAIT)==1;
}

int ota_connector(int channel)
{
    if(signal(SIGALRM,SIG_DFL)==SIG_ERR) return 1;
    for(unsigned count=0;;count++) {
        unsigned char host=0;
        struct iovec body={.iov_base=&host,.iov_len=1};
        struct msghdr message={.msg_iov=&body,.msg_iovlen=1};
        ssize_t n=recvmsg(channel,&message,0);
        if(n==0 && !message.msg_flags) return 0;
        if(n!=1 || message.msg_flags&(MSG_TRUNC|MSG_CTRUNC) ||
           !host_valid(host) || count>=OTA_CONNECT_REQUESTS) return 1;
        /* Bound libc DNS, kernel route queries and the TCP attempts together. */
        alarm(10);
        int fd=connect_host(host);
        alarm(0);
        bool sent=send_reply(channel,host,fd);
        if(fd>=0) close(fd);
        if(!sent) return 1;
    }
}

int ota_connector_pair(int link[2])
{
    if(socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,link)<0) return -1;
    /* The kernel marks each reply packet, including empty packets. EOF has
     * no credentials. Set this before confinement and before any replies. */
    const int enabled=1;
    if(fcntl(link[1],F_SETFL,O_NONBLOCK)==0 &&
       setsockopt(link[1],SOL_SOCKET,SO_PASSCRED,&enabled,sizeof enabled)==0) return 0;
    close(link[0]);
    close(link[1]);
    return -1;
}

int ota_connected_socket(int channel,enum ota_host host,int timeout,
                         struct sockaddr_storage *peer,socklen_t *length)
{
    unsigned char request=(unsigned char)host,reply=0;
    if((host!=OTA_API && host!=OTA_ASSET) || timeout<=0) return OTA_SOCKET_PROTOCOL;
    if(write(channel,&request,1)!=1) return OTA_SOCKET_CHANNEL;
    struct pollfd response={.fd=channel,.events=POLLIN};
    int ready=poll(&response,1,timeout);
    /* The caller abandons a timed-out or failed channel. A late reply
     * must never be interpreted as a response to a subsequent request. */
    if(!ready) return OTA_SOCKET_TIMEOUT;
    if(ready<0) return OTA_SOCKET_CHANNEL;
    struct iovec body={.iov_base=&reply,.iov_len=1};
    union {
        struct cmsghdr align;
        unsigned char bytes[CMSG_SPACE(sizeof(struct ucred))+CMSG_SPACE(2*sizeof(int))];
    } control={0};
    struct msghdr message={.msg_iov=&body,.msg_iovlen=1,.msg_control=control.bytes,
                           .msg_controllen=sizeof control.bytes};
    ssize_t n=recvmsg(channel,&message,MSG_CMSG_CLOEXEC|MSG_DONTWAIT);
    if(n<0 || (!n && !message.msg_controllen && !(message.msg_flags&(MSG_TRUNC|MSG_CTRUNC))))
        return OTA_SOCKET_CHANNEL;
    int fd=-1;
    bool packet_marker=false;
    bool valid=n==1 && reply==request && !(message.msg_flags&(MSG_TRUNC|MSG_CTRUNC));
    /* Even a malformed or truncated record can deliver descriptors. */
    for(struct cmsghdr *item=CMSG_FIRSTHDR(&message);item;item=CMSG_NXTHDR(&message,item)) {
        if(item->cmsg_level==SOL_SOCKET && item->cmsg_type==SCM_CREDENTIALS &&
           item->cmsg_len==CMSG_LEN(sizeof(struct ucred)) && !packet_marker) {
            packet_marker=true;
            continue;
        }
        if(item->cmsg_level!=SOL_SOCKET || item->cmsg_type!=SCM_RIGHTS ||
           item->cmsg_len<CMSG_LEN(sizeof(int))) {valid=false;continue;}
        size_t count=(item->cmsg_len-CMSG_LEN(0))/sizeof(int);
        for(size_t i=0;i<count;i++) {
            int received;
            memcpy(&received,CMSG_DATA(item)+i*sizeof received,sizeof received);
            if(fd<0) fd=received;
            else {close(received);valid=false;}
        }
    }
    valid=valid && packet_marker;
    if(fd<0) return valid?OTA_SOCKET_UNAVAILABLE:OTA_SOCKET_PROTOCOL;
    if(valid && fcntl(fd,F_GETFD)==FD_CLOEXEC && peer_tcp(fd,peer,length)) return fd;
    close(fd);
    return valid?OTA_SOCKET_DESCRIPTOR:OTA_SOCKET_PROTOCOL;
}
